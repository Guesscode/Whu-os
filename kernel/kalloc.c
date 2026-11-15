#include "types.h"
#include "param.h"
#include "arch.h"
#include "memlayout.h"
#include "spinlock.h"
#include "defs.h"
#include "boot/boot.h"
#include "page.h"

struct run { struct run *next; };
static struct {
  struct spinlock lock;
  struct run *free;
  struct boot_range usable[BOOT_MAX_RAM+BOOT_MAX_RESERVED];
  uint usable_count;
  struct page_stats stats;
} kmem;

static void add_usable(uint64 first,uint64 end)
{
  if(first>~0UL-(PGSIZE-1))return;
  first=PGROUNDUP(first); end=PGROUNDDOWN(end);
  if(first>=end)return;
  if(kmem.usable_count==BOOT_MAX_RAM+BOOT_MAX_RESERVED)panic("usable memory capacity");
  kmem.usable[kmem.usable_count++]=(struct boot_range){first,end};
  for(uint64 pa=first;pa<end;pa+=PGSIZE) {
    struct run *r=(void *)pa_to_kva(pa);
    r->next=kmem.free;kmem.free=r;kmem.stats.free_pages++;kmem.stats.managed_pages++;
  }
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
  if(kmem.stats.free_pages<512)panic("insufficient usable RAM");
}
static int owns_page(uint64 pa)
{
  if(pa&(PGSIZE-1))return 0;
  uint lo=0,hi=kmem.usable_count;
  while(lo<hi) {
    uint mid=lo+(hi-lo)/2;
    if(pa<kmem.usable[mid].start)hi=mid;
    else if(pa>=kmem.usable[mid].end)lo=mid+1;
    else return 1;
  }
  return 0;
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
  if(order || !p || pa_to_kva(kva_to_pa((uint64)p))!=(uint64)p || !owns_page(kva_to_pa((uint64)p)))return -22;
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
uint page_batch_alloc(void **pages,uint count,uint flags)
{
  if(!pages || flags&~(PAGE_ZERO|PAGE_DMA32))return 0;
  uint n=0;
  acquire(&kmem.lock);
#ifdef PERF_DIAG
  kmem.stats.global_locks++;
#endif
  while(n<count) {
    struct run **link=&kmem.free;
    if(flags&PAGE_DMA32)
      while(*link && kva_to_pa((uint64)*link)>=0x100000000UL)link=&(*link)->next;
    if(!*link)break;
    struct run *r=*link;*link=r->next;pages[n++]=r;kmem.stats.free_pages--;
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
void page_batch_free(void **pages,uint count)
{
  for(uint i=0;i<count;i++) {
    if(!pages[i] || pa_to_kva(kva_to_pa((uint64)pages[i]))!=(uint64)pages[i] || !owns_page(kva_to_pa((uint64)pages[i])))panic("batch free ownership");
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
