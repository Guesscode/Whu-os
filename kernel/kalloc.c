#include "types.h"
#include "param.h"
#include "arch.h"
#include "memlayout.h"
#include "spinlock.h"
#include "defs.h"
#include "boot/boot.h"
#include "page.h"

struct run { struct run *next; };
struct page_range {
  uint64 start, end;
  uint *refs;
};
static struct {
  struct spinlock lock;
  struct run *free;
  struct page_range usable[BOOT_MAX_RAM+BOOT_MAX_RESERVED];
  uint usable_count;
  struct page_stats stats;
} kmem;

static void add_usable(uint64 first,uint64 end)
{
  if(first>~0UL-(PGSIZE-1))return;
  first=PGROUNDUP(first); end=PGROUNDDOWN(end);
  if(first>=end)return;
  if(kmem.usable_count==BOOT_MAX_RAM+BOOT_MAX_RESERVED)panic("usable memory capacity");
  kmem.usable[kmem.usable_count++]=(struct page_range){first,end,0};
}
void kinit(void)
{
  initlock(&kmem.lock,"pages");
  const struct boot_resources *b=&boot_info.resources;
  // 初始化门内一次做区间减法；不对每页重复扫描 FDT/保留区或获取全局锁。
  for(uint i=0;i<b->ram_count;i++) {
    uint64 cursor=b->ram[i].start, end=b->ram[i].end;
    for(uint j=0;j<b->reserved_count && cursor<end;j++) {
      uint64 lo=PGROUNDDOWN(b->reserved[j].start);
      if(b->reserved[j].end>~0UL-(PGSIZE-1))panic("reserved memory overflow");
      uint64 hi=PGROUNDUP(b->reserved[j].end);
      if(hi<=cursor || lo>=end)continue;
      if(lo>cursor)add_usable(cursor,lo<end?lo:end);
      if(hi>cursor)cursor=hi;
    }
    add_usable(cursor,end);
  }
  uint64 total=0, longest=0;
  struct page_range *metadata=0;
  for(uint i=0;i<kmem.usable_count;i++) {
    struct page_range *range=&kmem.usable[i];
    uint64 size=range->end-range->start;
    total+=size/PGSIZE;
    if(size>longest) { metadata=range;longest=size; }
  }
  uint64 bytes=PGROUNDUP(total*sizeof(uint));
  if(!metadata || bytes>=longest || total-bytes/PGSIZE<512)
    panic("insufficient usable RAM");
  // Index only real RAM; reserve the reference array before publishing pages.
  uint *refs=(void *)pa_to_kva(metadata->start);
  memset(refs,0,bytes);
  metadata->start+=bytes;
  for(uint i=0;i<kmem.usable_count;i++) {
    struct page_range *range=&kmem.usable[i];
    range->refs=refs;
    for(uint64 pa=range->start;pa<range->end;pa+=PGSIZE) {
      struct run *r=(void *)pa_to_kva(pa);
      r->next=kmem.free;kmem.free=r;kmem.stats.free_pages++;
      refs++;
    }
  }
  kmem.stats.managed_pages=kmem.stats.free_pages;
}
static uint *page_ref(void *page)
{
  uint64 pa=kva_to_pa((uint64)page);
  if(!page || (pa&(PGSIZE-1)) || pa_to_kva(pa)!=(uint64)page)return 0;
  uint lo=0,hi=kmem.usable_count;
  while(lo<hi) {
    uint mid=lo+(hi-lo)/2;
    if(pa<kmem.usable[mid].start)hi=mid;
    else if(pa>=kmem.usable[mid].end)lo=mid+1;
    else return kmem.usable[mid].refs+(pa-kmem.usable[mid].start)/PGSIZE;
  }
  return 0;
}

void page_get(void *page)
{
  uint *ref=page_ref(page);
  if(!ref)panic("page_get: ownership");
  uint old=__atomic_fetch_add(ref,1,__ATOMIC_RELAXED);
  if(!old || old==~0U)panic("page_get: reference count");
}

uint page_refs(void *page)
{
  uint *ref=page_ref(page);
  uint count=ref?__atomic_load_n(ref,__ATOMIC_ACQUIRE):0;
  if(!count)panic("page_refs: no live reference");
  return count;
}

static void page_acquire_free(struct run *page)
{
  uint *ref=page_ref(page);
  if(!ref || __atomic_load_n(ref,__ATOMIC_RELAXED))panic("page_alloc: reference count");
  __atomic_store_n(ref,1,__ATOMIC_RELAXED);
}

int page_alloc(uint order,uint flags,void **out)
{
  if(!out || order || flags&~(PAGE_ZERO|PAGE_DMA32))return -95;
  *out=0;
  acquire(&kmem.lock);
#ifdef PERF_DIAG
  kmem.stats.global_locks++;
#endif
  struct run **link=&kmem.free,*r;
  if(flags&PAGE_DMA32)
    while(*link && kva_to_pa((uint64)*link)>=0x100000000UL)link=&(*link)->next;
  r=*link;
  if(r) {
    *link=r->next;kmem.stats.free_pages--;
    page_acquire_free(r);
#ifdef PERF_DIAG
    kmem.stats.allocations++;
#endif
  }
  release(&kmem.lock);
  if(!r)return -12;
  if(flags&PAGE_ZERO)memset(r,0,PGSIZE);
#ifdef PAGE_POISON
  else memset(r,5,PGSIZE);
#endif
  *out=r;return 0;
}
int page_free(void *p,uint order)
{
  uint *ref=order?0:page_ref(p);
  if(!ref)return -22;
  uint old=__atomic_fetch_sub(ref,1,__ATOMIC_ACQ_REL);
  if(!old)panic("page_free: reference underflow");
  if(old>1)return 0;
#ifdef PAGE_POISON
  memset(p,1,PGSIZE);
#endif
  struct run *r=p;
  acquire(&kmem.lock);
#ifdef PERF_DIAG
  kmem.stats.global_locks++;
#endif
  r->next=kmem.free;kmem.free=r;kmem.stats.free_pages++;
  release(&kmem.lock);return 0;
}
void *kalloc(void)
{ void *p;return page_alloc(0,0,&p)?0:p; }
void kfree(void *p)
{ if(page_free(p,0))panic("kfree: page not owned by allocator"); }
// A speculative batch stops before dipping into reserve under the same
// lock as ordinary allocation. The caller can still allocate a needed page.
uint page_batch_alloc_above(void **pages,uint count,uint flags,uint64 reserve)
{
  if(!pages || flags&~(PAGE_ZERO|PAGE_DMA32))return 0;
  uint n=0;
  acquire(&kmem.lock);
#ifdef PERF_DIAG
  kmem.stats.global_locks++;
#endif
  while(n<count && kmem.stats.free_pages>reserve) {
    struct run **link=&kmem.free;
    if(flags&PAGE_DMA32)
      while(*link && kva_to_pa((uint64)*link)>=0x100000000UL)link=&(*link)->next;
    if(!*link)break;
    struct run *r=*link;*link=r->next;pages[n++]=r;kmem.stats.free_pages--;
    page_acquire_free(r);
#ifdef PERF_DIAG
    kmem.stats.allocations++;
#endif
  }
  release(&kmem.lock);
  for(uint i=0;i<n;i++) {
    if(flags&PAGE_ZERO)memset(pages[i],0,PGSIZE);
#ifdef PAGE_POISON
    else memset(pages[i],5,PGSIZE);
#endif
  }
  return n;
}
uint page_batch_alloc(void **pages,uint count,uint flags)
{ return page_batch_alloc_above(pages,count,flags,0); }
void page_batch_free(void **pages,uint count)
{
  for(uint i=0;i<count;i++) {
    uint *ref=page_ref(pages[i]);
    uint expected=1;
    if(!ref || !__atomic_compare_exchange_n(ref,&expected,0,0,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED))
      panic("batch free: expected one reference");
#ifdef PAGE_POISON
    memset(pages[i],1,PGSIZE);
#endif
  }
  acquire(&kmem.lock);
#ifdef PERF_DIAG
  kmem.stats.global_locks++;
#endif
  for(uint i=0;i<count;i++) {
    struct run *r=pages[i];r->next=kmem.free;kmem.free=r;kmem.stats.free_pages++;
  }
  release(&kmem.lock);
}
void page_get_stats(struct page_stats *s)
{ acquire(&kmem.lock);*s=kmem.stats;release(&kmem.lock); }
