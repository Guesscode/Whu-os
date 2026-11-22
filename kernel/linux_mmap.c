#include "types.h"
#include "param.h"
#include "arch.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "linux_mmap.h"
#include "linux_shm.h"
#include "sleeplock.h"
#include "fs.h"
#include "file.h"
#include "stat.h"
#include "disk.h"

#define SHARED_PAGES 128
static struct {
  struct spinlock lock; // index/slot reservation only; never held over I/O
  struct shared_page {
    struct inode *ip;
    uint offset, refs;
    // Sticky for this cache lifetime: a writable mapping may have stored here.
    uint may_dirty;
    char *data;
  } page[SHARED_PAGES];
} shared;

static int
cached_shared_mapping(const struct linux_vma *v)
{
  return v->file && v->flags == LINUX_MAP_SHARED && v->file->type != FD_EXT4;
}

void
linux_mmap_init(void)
{
  initlock(&shared.lock, "mmap index");
  linux_shm_init();
}

// All callers hold ip->lock. It stabilizes same-inode entries after the
// index lock is dropped. Different inodes may perform I/O independently.
static struct shared_page *
cached(struct inode *ip, uint offset)
{
  struct shared_page *found = 0;
  acquire(&shared.lock);
  for (int i = 0; i < SHARED_PAGES; i++)
    if (shared.page[i].ip == ip && shared.page[i].offset == offset) {
      found = &shared.page[i];
      break;
    }
  release(&shared.lock);
  return found;
}

// readi/writei call these with an inode lock and a single filesystem block.
int
linux_mmap_cached_read(struct inode *ip, int user, uint64 dst, uint off, uint n)
{
  if (!ip->mmap_refs) return 0;
  struct shared_page *s = cached(ip, PGROUNDDOWN(off));
  if (!s || !s->data) return 0;
  return either_copyout(user, dst, s->data + off % PGSIZE, n) < 0 ? -1 : 1;
}

void
linux_mmap_cached_write(struct inode *ip, const char *src, uint off, uint n,
                        uint64 kernel_src)
{
  if (!ip->mmap_refs) return;
  struct shared_page *s = cached(ip, PGROUNDDOWN(off));
  if (s && s->data) {
    char *dst = s->data + off % PGSIZE;
    // Writeback must not copy an older disk-buffer snapshot over a concurrent
    // user's store to the shared page. Ordinary file writes update the cache.
    if (kernel_src != (uint64)dst) memmove(dst, src, n);
  }
}

static char *
shared_get(struct inode *ip, uint off, int writable)
{
  struct shared_page *s = cached(ip, off);
  if (s) {
    if (!s->data || !s->refs) panic("mmap shared reservation");
    s->refs++;
    s->may_dirty |= !!writable;
    return s->data;
  }
  acquire(&shared.lock);
  for (int i = 0; i < SHARED_PAGES; i++)
    if (!shared.page[i].ip) {
      s = &shared.page[i];
      *s = (struct shared_page){.ip = ip, .offset = off, .refs = 1,
                               .may_dirty = !!writable};
      break;
    }
  release(&shared.lock);
  if (!s) return 0;
  char *data = kalloc();
  if (data) {
    memset(data, 0, PGSIZE);
    uint n = ip->size - off;
    if (n > PGSIZE) n = PGSIZE;
    if (readi(ip, 0, (uint64)data, off, n) != n) {
      kfree(data);
      data = 0;
    }
  }
  acquire(&shared.lock);
  if (data) s->data = data;
  else memset(s, 0, sizeof(*s));
  release(&shared.lock);
  return data;
}

static void
shared_put(struct inode *ip, uint off)
{
  struct shared_page *s = cached(ip, off);
  if (!s || !s->refs) panic("mmap shared put");
  if (--s->refs) return;
  char *data = s->data;
  acquire(&shared.lock);
  memset(s, 0, sizeof(*s));
  release(&shared.lock);
  kfree(data);
}

// The caller retains an inode reference and holds no inode/VM/PT lock. An
// fsync must include mappings in other address spaces, even if its own mm has
// no mapping of this file. Pin the bounded inode cache before I/O, rather than
// walking task page tables or keeping a raw cache pointer across an unlock.
int
linux_mmap_sync_inode(struct inode *ip)
{
  uint offsets[SHARED_PAGES], count = 0;
  ilock(ip);
  acquire(&shared.lock);
  for (int i = 0; i < SHARED_PAGES; i++) {
    struct shared_page *s = &shared.page[i];
    if (s->ip != ip || !s->may_dirty) continue;
    if (!s->data || !s->refs) panic("sync shared page reference");
    offsets[count++] = s->offset;
    s->refs++;
  }
  release(&shared.lock);
  // Keep writei/readi coherent with these pins after the final VMA disappears,
  // and prevent truncation from removing their blocks during writeback.
  if (count) ip->mmap_refs++;
  iunlock(ip);
  if (!count) return 0;

  int result = 0;
  for (uint i = 0; i < count && !result; i++) {
    for (uint j = 0; j < PGSIZE; j += BSIZE) {
      begin_op();
      ilock(ip);
      struct shared_page *s = cached(ip, offsets[i]);
      if (!s || !s->data) panic("sync lost pinned page");
      uint off = offsets[i] + j;
      uint n = off < ip->size ? ip->size - off : 0;
      if (n > BSIZE) n = BSIZE;
      int rc = n ? writei(ip, 0, (uint64)s->data + j, off, n) : 0;
      iunlock(ip);
      end_op();
      if (rc != n) { result = -5; break; }
    }
  }

  ilock(ip);
  for (uint i = 0; i < count; i++) shared_put(ip, offsets[i]);
  if (!ip->mmap_refs) panic("sync mmap reference");
  ip->mmap_refs--;
  iunlock(ip);
  return result;
}

int
linux_mmap_sync_all(void)
{
  // Pin identities while the cache index is stable, then do sleeping I/O
  // without its spinlock. A concurrent unmap cannot retire these inodes.
  struct inode **inodes=(void *)kalloc();
  if(!inodes)return -12;
  uint count=0;
  acquire(&shared.lock);
  for(uint i=0;i<SHARED_PAGES;i++) {
    struct shared_page *s=&shared.page[i];
    if(!s->ip || !s->data || !s->may_dirty)continue;
    uint j=0;while(j<count && inodes[j]!=s->ip)j++;
    if(j==count)inodes[count++]=idup(s->ip);
  }
  release(&shared.lock);
  int result=0;
  for(uint i=0;i<count;i++) {
    int rc=linux_mmap_sync_inode(inodes[i]);
    if(!result)result=rc;
    begin_op();iput(inodes[i]);end_op();
  }
  kfree(inodes);return result;
}

// VM ownership stabilizes the mapping while the inode lock stabilizes cache
// entries. Mark before publishing writable PTEs, with no PT lock held.
static void
mark_shared_writable(struct linux_vma *v, uint64 start, uint64 end)
{
  if (!cached_shared_mapping(v) || v->rw_mapping) return;
  ilock(v->file->ip);
  for (uint64 va = start; va < end; va += PGSIZE) {
    uint64 off = v->offset + va - v->start;
    // EOF-hole VMAs intentionally have no resident shared cache page.
    if (off >= v->file->ip->size) continue;
    struct shared_page *s = cached(v->file->ip, off);
    if (!s || !s->data) panic("mprotect shared page reference");
    s->may_dirty = 1;
  }
  iunlock(v->file->ip);
}

static void
hold_vma(struct linux_vma *v)
{
  if(v->shm){linux_shm_get(v->shm);return;}
  if (!v->file) return;
  if(v->rw_mapping)ext4_rw_mapping_get(v->rw_mapping);
  filedup(v->file);
  if (v->file->type == FD_INODE) {
    ilock(v->file->ip);
    v->file->ip->mmap_refs++;
    iunlock(v->file->ip);
  }
}

static void
drop_vma(struct linux_vma *v)
{
  if(v->shm){linux_shm_put(v->shm);return;}
  if (!v->file) return;
  if(v->rw_mapping)ext4_rw_mapping_put(v->rw_mapping);
  if (v->file->type == FD_INODE) {
    ilock(v->file->ip);
    if (!v->file->ip->mmap_refs) panic("mmap inode reference");
    v->file->ip->mmap_refs--;
    iunlock(v->file->ip);
  }
  fileclose(v->file);
}

// Flush before removing any PTE. An I/O failure leaves all VMA/PTEs intact.
// A read-only mapping cannot dirty pages; writable peers flush their own refs.
static int
flush_range(struct linux_vma *v, uint64 start, uint64 end)
{
  if (!cached_shared_mapping(v)) return 0;
  if (v->rw_mapping)
    return ext4_rw_shared_flush(v->rw_mapping, v->offset + start - v->start,
                               v->offset + end - v->start, 0);
  if (!(v->prot & 2)) return 0;
  struct inode *ip = v->file->ip;
  for (uint64 va = start; va < end; va += PGSIZE) {
    uint off = v->offset + va - v->start;
    for (uint j = 0; j < PGSIZE; j += BSIZE) {
      // Never wait for a transaction while holding an inode/cache lock.
      begin_op();
      ilock(ip);
      struct shared_page *s = cached(ip, off);
      if (!s || !s->data) panic("mmap flush missing page");
      uint n = off + j < ip->size ? ip->size - off - j : 0;
      if (n > BSIZE) n = BSIZE;
      int rc = n ? writei(ip, 0, (uint64)s->data + j, off + j, n) : 0;
      iunlock(ip);
      end_op();
      if (rc != n) return -5;
    }
  }
  return 0;
}

static void
remove_pages(pagetable_t root, struct linux_vma *v, uint64 lo, uint64 hi)
{
  int shared_file = cached_shared_mapping(v);
  uvmunmap(root, lo, (hi - lo) / PGSIZE, !shared_file && !v->shm);
  // uvmunmap has completed TLB invalidation; the last reference may now free.
  if (shared_file && !v->rw_mapping) {
    ilock(v->file->ip);
    for (uint64 a = lo; a < hi; a += PGSIZE)
      shared_put(v->file->ip, v->offset + a - v->start);
    iunlock(v->file->ip);
  }
}

static struct linux_vma *
find_vma_mm(struct mm_context *mm, uint64 va)
{
  uint lo=0,hi=mm->vma.count;
  while(lo<hi) {
    uint mid=lo+(hi-lo)/2;
    struct linux_vma *v=linux_vma_at(&mm->vma,mid);
    if(va<v->start)hi=mid;
    else if(va>=v->end)lo=mid+1;
    else return v->detached ? 0 : v;
  }
  return 0;
}

static struct linux_vma *
find_vma(struct proc *p, uint64 va)
{
  return find_vma_mm(p->mm, va);
}

// Resize holds the mount lock, which excludes publishing a new ext4 leaf.
int
linux_mmap_ext4_alias(struct mm_context *mm, struct ext4_rw_mapping *mapping,
                      uint64 va, int revoke)
{
  mm_pt_lock(mm);
  struct linux_vma *v = find_vma_mm(mm, va);
  int found = v && v->rw_mapping == mapping;
  if (found && revoke) {
    pte_t *pte = walk(mm->root, va, 0);
    if (pte && (*pte & PTE_V)) {
      *pte = 0;
      tlb_flush_mm_range(mm, va, PGSIZE);
      if (mm->published_resident_pages)
        mm_set_resident_pages(mm, mm->published_resident_pages - 1);
    }
  }
  mm_pt_unlock(mm);
  return found;
}

static int
anonymous_discarded(struct linux_vma *v)
{
  return v && !v->file && v->discarded &&
    v->flags == (LINUX_MAP_PRIVATE | LINUX_MAP_ANONYMOUS);
}

static int
demand_file(struct linux_vma *v)
{
  return v && v->file && (v->file->type == FD_EXT4 || v->rw_mapping);
}

static int
pte_allows(pte_t pte, uint access)
{
  return pte_is_leaf(pte) && pte_is_user(pte) && !(pte & PTE_NONE) &&
         (!(access & 1) || (pte & PTE_R)) &&
         (!(access & 2) || (pte & PTE_W)) &&
         (!(access & 4) || (pte & PTE_X));
}

uint64
linux_mmap_fault_locked(struct proc *p, uint64 address, uint access)
{
  if (!mm_pt_holding(p->mm)) panic("anonymous fault without PT lock");
  uint64 va = PGROUNDDOWN(address);
  struct linux_vma *v = find_vma(p, va);
  if (!anonymous_discarded(v) || !access || (v->prot & access) != access)
    return 0;
  pte_t *pte = walk(p->mm->root, va, 0);
  if (pte && (*pte & PTE_V)) {
    // Another CPU may have resolved the same fault before this CPU acquired
    // PT. Retry its legitimate mapping; never turn that race into SIGSEGV.
    if (!pte_allows(*pte, access)) return 0;
    arch_tlb_flush_local_all();
    return pa_to_kva(PTE2PA(*pte));
  }
  char *page = kalloc();
  if (!page) return 0;
  memset(page, 0, PGSIZE);
  int perm = PTE_U | ((v->prot & 1) ? PTE_R : 0) |
    ((v->prot & 2) ? PTE_W : 0) | ((v->prot & 4) ? PTE_X : 0);
  // Clear stale instructions before another CPU can observe the new X PTE.
  // The existing fence mailbox/SBI path never takes VM, task or FS locks.
  if (v->prot & 4) arch_icache_sync();
  if (mappages(p->mm->root, va, PGSIZE, (uint64)page, perm)) {
    kfree(page);
    return 0;
  }
  tlb_flush_mm_range(p->mm, va, PGSIZE);
  mm_set_resident_pages(p->mm, p->mm->published_resident_pages + 1);
  return (uint64)page;
}

// Whole-page EOF checks use the current extent of shared mappings.
// Whole pages after EOF have no resident page; the partial tail is zero-filled.
static int
file_eof_page(struct linux_vma *v, uint64 va)
{
  if(v && v->rw_mapping)return v->offset+va-v->start>=PGROUNDUP(ext4_rw_mapping_size(v->rw_mapping));
  return v && v->file && v->file->type == FD_EXT4 &&
    v->offset + va - v->start >= PGROUNDUP(v->file->ext4_inode.size);
}

int
linux_mmap_file_access_locked(struct proc *p, uint64 address, uint access)
{
  if (!mm_pt_holding(p->mm)) panic("file access without PT lock");
  struct linux_vma *v = find_vma(p, address);
  return demand_file(v) && (v->prot & access) == access &&
         !file_eof_page(v, PGROUNDDOWN(address));
}

static int
read_file_page(struct file *file, struct ext4_rw_mapping *mapping,
               uint64 offset, char *page)
{
  if (mapping) return ext4_rw_mapping_read(mapping, offset, page);
  char *scratch = kalloc();
  if (!scratch) return -12;
  uint64 left = file->ext4_inode.size - offset;
  uint n = left > PGSIZE ? PGSIZE : left, actual = 0;
  memset(page, 0, PGSIZE);
  int result = ext4_ro_pread(&file->ext4_volume, &file->ext4_inode, offset,
                             page, n, scratch, &actual);
  kfree(scratch);
  return result || actual != n ? -5 : 0;
}

int
linux_mmap_file_fault(struct proc *p, uint64 address, uint access)
{
  if (p->syscall_abi != ABI_LINUX || address < linux_mmap_base(p) ||
      address >= SIGTRAMP || !access) return 0;
  struct mm_context *mm = p->mm;
  uint64 va = PGROUNDDOWN(address);
  mm_pt_lock(mm);
  struct linux_vma *v = find_vma(p, va);
  if (!demand_file(v) || (v->prot & access) != access) {
    mm_pt_unlock(mm);
    return 0;
  }
  pte_t *pte = walk(mm->root, va, 0);
  if (pte && (*pte & PTE_V)) {
    int allowed = pte_allows(*pte, access);
    if (allowed) arch_tlb_flush_local_all();
    mm_pt_unlock(mm);
    return allowed;
  }
  if (file_eof_page(v, va)) {
    mm_pt_unlock(mm);
    return -6;
  }

  struct file *file = filedup(v->file);
  struct ext4_rw_mapping *mapping = v->rw_mapping;
  int shared = mapping && v->flags == LINUX_MAP_SHARED;
  if (mapping) ext4_rw_mapping_get(mapping);
  uint64 offset = v->offset + (va - v->start);
  mm_pt_unlock(mm);

  char *page = 0;
  int result;
  if (shared) {
    ext4_rw_shared_lock();
    result = ext4_rw_shared_page(mapping, offset, &page);
  } else {
    page = kalloc();
    result = page ? read_file_page(file, mapping, offset, page) : -12;
  }
  mm_pt_lock(mm);
  v = find_vma(p, va);
  if (!v || v->file != file || v->rw_mapping != mapping ||
      v->offset + (va - v->start) != offset || (v->prot & access) != access) {
    result = 0;
  } else {
    pte = walk(mm->root, va, 0);
    if (pte && (*pte & PTE_V)) {
      result = pte_allows(*pte, access);
      if (result) arch_tlb_flush_local_all();
    } else if (!result) {
      int perm = PTE_U | ((v->prot & 1) ? PTE_R : 0) |
                         ((v->prot & 2) ? PTE_W : 0) |
                         ((v->prot & 4) ? PTE_X : 0);
      if (v->prot & 4) arch_icache_sync();
      if (mappages(mm->root, va, PGSIZE, (uint64)page, perm)) {
        result = -12;
      } else {
        if (shared && (v->prot & 2)) ext4_rw_shared_dirty(mapping, file, offset);
        mm_set_resident_pages(mm, mm->published_resident_pages + 1);
        tlb_flush_mm_range(mm, va, PGSIZE);
        page = 0;
        result = 1;
      }
    }
  }
  mm_pt_unlock(mm);
  if (shared) ext4_rw_shared_unlock();
  else if (page) kfree(page);
  if (mapping) ext4_rw_mapping_put(mapping);
  fileclose(file);
  return result;
}

int
linux_mmap_prefault_file(struct proc *p, uint64 address, uint64 length, uint access)
{
  if (!length || address >= SIGTRAMP || length > SIGTRAMP - address) return 0;
  uint64 end = address + length;
  int found = 0;
  for (uint64 page = PGROUNDDOWN(address); page < end; page += PGSIZE) {
    int result = linux_mmap_file_fault(p, page, access);
    if (result < 0) return result;
    if (result > 0) found = 1;
  }
  return found;
}

int
linux_mmap_fault_signal(struct proc *p,uint64 va,uint access)
{
  int own=!mm_pt_holding(p->mm);if(own)mm_pt_lock(p->mm);
  struct linux_vma *v=find_vma(p,va);
  int sig=!v?0:!(v->prot&access)?11:file_eof_page(v,PGROUNDDOWN(va))?7:11;
  if(own)mm_pt_unlock(p->mm);
  return sig;
}
uint64
linux_mmap_hole_pages(struct mm_context *mm)
{
  int own=!mm_pt_holding(mm);if(own)mm_pt_lock(mm);
  uint64 pages=0;
  for(uint i=0;i<mm->vma.count;i++) {
    struct linux_vma *v=linux_vma_at(&mm->vma,i);
    if (!v->detached && (anonymous_discarded(v) || demand_file(v))) {
      for (uint64 va = v->start; va < v->end; va += PGSIZE) {
        pte_t *pte = walk(mm->root, va, 0);
        if (!pte || !(*pte & PTE_V)) pages++;
      }
    }
  }
  if(own)mm_pt_unlock(mm);
  return pages;
}

uint64
linux_mmap_base(struct proc *p)
{
  return PGROUNDUP(p->mm->linux_brk_min + LINUX_BRK_LIMIT);
}

// First fit in the mmap arena. The ELF/stack and brk reservation stay below it.
static uint64
find_hole(struct proc *p, uint64 length)
{
  uint64 base = linux_mmap_base(p);
  for(uint i=0;i<p->mm->vma.count;i++) {
    struct linux_vma *v=linux_vma_at(&p->mm->vma,i);
    if(base>=SIGTRAMP || length>SIGTRAMP-base)return 0;
    if(v->start>=base+length)return base;
    if(v->end>base)base=v->end;
  }
  return base<SIGTRAMP && length<=SIGTRAMP-base?base:0;
}

static void
merge_anonymous(struct proc *p)
{
  struct linux_vma_table *t=&p->mm->vma;
  uint count=0,previous=t->count;
  for(uint i=0;i<previous;i++) {
    struct linux_vma v=*linux_vma_at(t,i);
    struct linux_vma *a=count?linux_vma_at(t,count-1):0;
    if(a && !a->file && !v.file && !a->shm && !v.shm && a->end==v.start &&
       a->prot==v.prot && a->flags==v.flags) {
      a->end=v.end;a->discarded|=v.discarded;
    } else *linux_vma_at(t,count++)=v;
  }
  for(uint i=count;i<previous;i++)memset(linux_vma_at(t,i),0,sizeof(struct linux_vma));
  t->count=count;
}

static int
append_vma(struct linux_vma_table *next, int *count, struct linux_vma v)
{
  if (*count == LINUX_VMAS) return -12;
  // Source intervals are ordered; only a replacement may insert before the
  // tail. Keep the published table sorted for linear hole search/coalescing.
  int slot=*count;
  while(slot && linux_vma_at(next,slot-1)->start>v.start) {
    *linux_vma_at(next,slot)=*linux_vma_at(next,slot-1);slot--;
  }
  *linux_vma_at(next,slot)=v;next->count=++*count;
  return 0;
}

// Build the final interval table before touching old mappings. Entries borrow
// their references until commit, so a capacity failure changes no ownership.
static int
replacement_vmas(struct proc *p, struct linux_vma_table *next, struct linux_vma *new)
{
  int count = 0;
  linux_vma_table_zero(next);
  for (int i = 0; i < p->mm->vma.count; i++) {
    struct linux_vma old = *linux_vma_at(&p->mm->vma,i);
    if (!old.end) continue;
    if (old.start >= new->end || old.end <= new->start) {
      if (append_vma(next, &count, old)) return -12;
      continue;
    }
    if (old.start < new->start) {
      struct linux_vma head = old;
      head.end = new->start;
      if (append_vma(next, &count, head)) return -12;
    }
    if (old.end > new->end) {
      struct linux_vma tail = old;
      tail.start = new->end;
      tail.offset += new->end - old.start;
      if (append_vma(next, &count, tail)) return -12;
    }
  }
  return append_vma(next, &count, *new);
}

static int
populate(pagetable_t root, struct linux_vma *v, uint64 *prepared)
{
  struct file *f = v->file;
  int result = -12;
  if (demand_file(v)) return 0;
  int perm = PTE_R | ((v->prot & 2) ? PTE_W : 0) | ((v->prot & 4) ? PTE_X : 0);
  perm |= v->prot ? PTE_U : PTE_NONE;
  for (uint64 a = v->start; a < v->end; a += PGSIZE) {
    uint64 off = v->offset + a - v->start;
    if (!f && !v->prot && !v->shm) {
      *prepared = a + PGSIZE;
      continue;
    }
    char *page;
    if(v->shm)page=linux_shm_page(v->shm,off);
    else if (f && v->flags == LINUX_MAP_SHARED) {
      ilock(f->ip);
      page = shared_get(f->ip, off, v->prot & 2);
      iunlock(f->ip);
    } else {
      page = kalloc();
      if (page) {
        memset(page, 0, PGSIZE);
        if (f) {
          ilock(f->ip);
          uint n = f->ip->size - off;
          if (n > PGSIZE) n = PGSIZE;
          int rc = readi(f->ip, 0, (uint64)page, off, n);
          iunlock(f->ip);
          if (rc != n) { result = -5; kfree(page); page = 0; }
        }
      }
    }
    if (!page) goto done;
    if (mappages(root, a, PGSIZE, (uint64)page, perm)) {
      if (f && v->flags == LINUX_MAP_SHARED) {
        ilock(f->ip); shared_put(f->ip, off); iunlock(f->ip);
      } else if(!v->shm)kfree(page);
      goto done;
    }
    *prepared = a + PGSIZE;
  }
  result = 0;
done:
  return result;
}

// VM ownership stabilizes VMA/file references while I/O sleeps. A nested
// lifecycle caller may already own the transaction and/or have paused users.
static int
vm_begin(struct proc *p)
{
  int own=!mm_vm_holding(p->mm);
  if(own)mm_vm_lock(p->mm);
  mm_user_pause(p->mm);
  return own;
}
static void
vm_end(struct proc *p,int own)
{
  mm_user_resume(p->mm);
  if(own)mm_vm_unlock(p->mm);
}

// DONTNEED drops resident leaves while retaining the original page source.
int
linux_madvise(struct proc *p, uint64 start, uint64 len, int advice)
{
  int discard = advice == 4;
  if ((!discard && (advice < 0 || advice > 2)) || start % PGSIZE || start >= SIGTRAMP ||
      len > SIGTRAMP - start) return -22;
  if (!len) return 0;
  uint64 end = start + PGROUNDUP(len);
  if (end > SIGTRAMP) return -22;
  int own = vm_begin(p), result = 0;
  mm_pt_lock(p->mm);
  // Preflight the entire range before changing any VMA, PTE or data page.
  for (uint64 va = start; va < end; va += PGSIZE) {
    struct linux_vma *v = find_vma(p, va);
    if (!v) { result = -12; break; }
    if (!discard) { va = v->end - PGSIZE; continue; }
    if (!demand_file(v) && v->flags != (LINUX_MAP_PRIVATE | LINUX_MAP_ANONYMOUS)) {
      result = -22; break;
    }
    pte_t *pte = walk(p->mm->root, va, 0);
    if (pte && (*pte & PTE_V)) {
      if (!pte_is_leaf(*pte) || (!pte_is_user(*pte) && !(*pte & PTE_NONE))) {
        result = -12; break;
      }
    } else if (!anonymous_discarded(v) && !demand_file(v)) { result = -12; break; }
  }
  if (!result && discard) {
    for (int i = 0; i < p->mm->vma.count; i++) {
      struct linux_vma *v = linux_vma_at(&p->mm->vma,i);
      if (!v->end || v->start >= end || v->end <= start) continue;
      if (!v->file) v->discarded = 1;
      uint64 lo = v->start > start ? v->start : start;
      uint64 hi = v->end < end ? v->end : end;
      // Shared ext4 pages remain coherent in the cache when a leaf drops.
      uvmunmap(p->mm->root, lo, (hi - lo) / PGSIZE, !cached_shared_mapping(v));
    }
  }
  mm_pt_unlock(p->mm);
  if (!result && discard) mm_publish_vm(p->mm, 1);
  vm_end(p, own);
  return result;
}
_Static_assert(LINUX_VMAS % LINUX_VMA_CHUNK == 0 &&
               LINUX_VMA_CHUNK * sizeof(struct linux_vma) <= PGSIZE,
               "VMA table chunks fit order-0 pages");
void linux_vma_table_zero(struct linux_vma_table *v)
{ for(uint i=0;i<v->pages;i++)memset(v->page[i],0,LINUX_VMA_CHUNK*sizeof(struct linux_vma));v->count=0; }
void linux_vma_table_free(struct linux_vma_table *v)
{ for(uint i=0;i<v->pages;i++)kfree(v->page[i]);memset(v,0,sizeof(*v)); }
int linux_vma_table_alloc(struct linux_vma_table *v,uint slots)
{
  memset(v,0,sizeof(*v));
  if(slots>LINUX_VMAS)return -12;
  uint pages=(slots+LINUX_VMA_CHUNK-1)/LINUX_VMA_CHUNK;
  if(!pages)pages=1;
  while(v->pages<pages) {
    char *page=kalloc();
    if(!page) {linux_vma_table_free(v);return -12;}
    memset(page,0,PGSIZE);v->page[v->pages++]=(void *)page;
  }
  return 0;
}
static void hold_vmas(struct linux_vma_table *v)
{ for(uint i=0;i<v->count;i++)hold_vma(linux_vma_at(v,i)); }
static void put_vmas(struct linux_vma_table *v)
{ for(uint i=0;i<v->count;i++)drop_vma(linux_vma_at(v,i)); }
// At most two extra intervals can arise from either boundary split. Prepare
// all order-0 pages before references/PTEs change. Old storage moves at commit.
static int alloc_vma_snapshots(struct proc *p,struct linux_vma_table *next,struct linux_vma_table *old)
{
  uint slots=p->mm->vma.count+2;
  if(slots>LINUX_VMAS)slots=LINUX_VMAS;
  memset(old,0,sizeof(*old));
  return linux_vma_table_alloc(next,slots);
}
static void commit_vmas(struct proc *p,struct linux_vma_table *next)
{ p->mm->vma=*next;memset(next,0,sizeof(*next)); }

static void
unmap_only(pagetable_t root,struct linux_vma *v,uint64 lo,uint64 hi)
{
  int shared_file=cached_shared_mapping(v);
  uvmunmap(root,lo,(hi-lo)/PGSIZE,!shared_file && !v->shm);
}
static void
release_shared(struct linux_vma *v,uint64 lo,uint64 hi)
{
  if(!cached_shared_mapping(v))return;
  if (v->rw_mapping) { ext4_rw_shared_collect(v->rw_mapping); return; }
  ilock(v->file->ip);
  for(uint64 a=lo;a<hi;a+=PGSIZE)
    shared_put(v->file->ip,v->offset+a-v->start);
  iunlock(v->file->ip);
}
// Final teardown cannot allocate: exec has already committed and exit/fork
// rollback must also work under OOM. Keep references in the VM-owned table
// until release_all_vmas extracts them one slot at a time. The PT lock excludes
// kernel copies until every leaf and TLB entry is detached. Disable DONTNEED
// restoration before unlocking, so a later kernel copy cannot recreate a page
// while the now-unmapped metadata is waiting for reference release.
static void
detach_all_vmas(struct proc *p)
{
  if(!mm_pt_holding(p->mm))panic("detach mappings without PT lock");
  if(!mm_vm_holding(p->mm) || !p->mm->user_gate)
    panic("detach mappings without VM transaction");
  for(int i=0;i<p->mm->vma.count;i++) {
    struct linux_vma *v=linux_vma_at(&p->mm->vma,i);
    if(v->end)unmap_only(p->mm->root,v,v->start,v->end);
    v->discarded=0;
    v->detached=1;
  }
}
// Dropping the last shared page/file reference can take inode/log locks and
// sleep, so clear the published slot under PT before dropping its references
// outside PT. VM ownership and the user gate cover the entire teardown.
static void
release_all_vmas(struct proc *p)
{
  if(!mm_vm_holding(p->mm) || !p->mm->user_gate)
    panic("release mappings without VM transaction");
  for(int i=0;i<p->mm->vma.count;i++) {
    mm_pt_lock(p->mm);
    struct linux_vma old=*linux_vma_at(&p->mm->vma,i);
    memset(linux_vma_at(&p->mm->vma,i),0,sizeof(old));
    mm_pt_unlock(p->mm);
    if(old.end) {
      release_shared(&old,old.start,old.end);
      drop_vma(&old);
    }
  }
  mm_pt_lock(p->mm);p->mm->vma.count=0;mm_pt_unlock(p->mm);
}
// Success returns with PT held. EIO has changed no VMA/PTE. Kernel copies
// never wait for the user gate, so reflush when one wrote during disk I/O.
static int
flush_and_lock(struct proc *p,uint64 start,uint64 end,int writeback)
{
  for(;;) {
    mm_pt_lock(p->mm);
    uint64 seq=p->mm->copy_seq;
    if(!writeback)return 0;
    mm_pt_unlock(p->mm);
    for(int i=0;i<p->mm->vma.count;i++) {
      struct linux_vma *v=linux_vma_at(&p->mm->vma,i);
      if(!v->end || v->start>=end || v->end<=start)continue;
      if(flush_range(v,v->start>start?v->start:start,v->end<end?v->end:end))return -5;
    }
    mm_pt_lock(p->mm);
    if(seq==p->mm->copy_seq)return 0;
    mm_pt_unlock(p->mm);
  }
}
static int
range_vmas(struct proc *p,struct linux_vma_table *next,uint64 start,uint64 end,
           int protect,uint prot)
{
  int count=0;
  linux_vma_table_zero(next);
  for(int i=0;i<p->mm->vma.count;i++) {
    struct linux_vma old=*linux_vma_at(&p->mm->vma,i);
    if(!old.end)continue;
    if(old.start>=end || old.end<=start || (protect && old.prot==prot)) {
      if(append_vma(next,&count,old))return -12;
      continue;
    }
    uint64 lo=old.start>start?old.start:start,hi=old.end<end?old.end:end;
    if(old.start<lo) {
      struct linux_vma head=old;head.end=lo;
      if(append_vma(next,&count,head))return -12;
    }
    if(protect) {
      struct linux_vma mid=old;
      mid.start=lo;mid.end=hi;mid.offset+=lo-old.start;mid.prot=prot;
      if(append_vma(next,&count,mid))return -12;
    }
    if(hi<old.end) {
      struct linux_vma tail=old;tail.start=hi;tail.offset+=hi-old.start;
      if(append_vma(next,&count,tail))return -12;
    }
  }
  return 0;
}
static uint64
mmap_locked(struct proc *p,uint64 hint,uint64 len,uint64 prot,
            uint64 flags,uint64 fd,uint64 off,struct linux_shm_attachment *shm)
{
  if(!len || len>LINUX_RESERVE_LIMIT || (prot&~7UL) || off%PGSIZE ||
     off>~0UL-PGROUNDUP(len))return -22;
  if(prot && !(prot&1))return -95;
  if(flags&~(LINUX_MAP_PRIVATE|LINUX_MAP_SHARED|LINUX_MAP_ANONYMOUS|
             LINUX_MAP_FIXED|LINUX_MAP_DENYWRITE|LINUX_MAP_STACK|LINUX_MAP_NORESERVE))return -22;
  uint type=flags&(LINUX_MAP_PRIVATE|LINUX_MAP_SHARED);
  int anonymous=flags&LINUX_MAP_ANONYMOUS,fixed=flags&LINUX_MAP_FIXED;
  if((type!=LINUX_MAP_PRIVATE && type!=LINUX_MAP_SHARED) ||
     (anonymous && type!=LINUX_MAP_PRIVATE && !shm) || (anonymous && (fd!=~0UL || off)))return -22;
  if(len>LINUX_MAP_LIMIT && (!anonymous || type!=LINUX_MAP_PRIVATE || prot))return -22;
  uint64 size=PGROUNDUP(len),base;
  if(fixed) {
    if(hint%PGSIZE || hint<linux_mmap_base(p) || hint>=SIGTRAMP || size>SIGTRAMP-hint)return -22;
    base=hint;
  } else {base=find_hole(p,size);if(!base)return -12;}
  struct linux_vma v={.start=base,.end=base+size,.offset=off,.prot=prot,
    .shm=shm,.flags=type|(anonymous?LINUX_MAP_ANONYMOUS:0),.discarded=anonymous && !prot && !shm};
  struct linux_vma_table next,old;
  int result=alloc_vma_snapshots(p,&next,&old),held=0;
  if(result)return result;
  result=replacement_vmas(p,&next,&v);
  if(result)goto done;
  if(shm){linux_shm_set_start(shm,base);linux_shm_get(shm);}
  if(!anonymous) {
    struct file *f=fd<NOFILE?proc_fdget(p,(int)fd):0;
    if(!f) {result=-9;goto done;}
    int error=0;
    if(f->type==FD_FAT || f->type==FD_PROC)error=-95;
    else if(f->type!=FD_INODE && f->type!=FD_EXT4 && f->type!=FD_EXT4_RW)error=-19;
    else if(!f->readable || (type==LINUX_MAP_SHARED && (prot&2) && !f->writable))error=-13;
    if(error) {fileclose(f);result=error;goto done;}
    if(f->type==FD_EXT4_RW) {
      error=ext4_rw_mapping_pin(f,off,size,p->mm,base,type==LINUX_MAP_SHARED,&v.rw_mapping);
    } else if(f->type==FD_EXT4) {
      if((f->ext4_inode.mode&0170000)!=0100000)error=-19;
    } else {
      ilock(f->ip);
      if(f->ip->type!=T_FILE)error=-19;
      else if(off>=f->ip->size || size>PGROUNDUP((uint64)f->ip->size)-off)error=-22;
      if(!error)f->ip->mmap_refs++;
      iunlock(f->ip);
    }
    if(error) {fileclose(f);result=error;goto done;}
    v.file=f;
  }
  pagetable_t staged=uvmcreate();
  uint64 prepared=base;
  if(!staged) {drop_vma(&v);result=-12;goto done;}
  result=populate(staged,&v,&prepared);
  if(result)goto fail;
  for(uint64 a=base;a<v.end;a+=PGSIZE) {
    pte_t *src=walk(staged,a,0);
    if(src && (*src&PTE_V)) {
      mm_pt_lock(p->mm);
      int ready=walk(p->mm->root,a,1)!=0;
      mm_pt_unlock(p->mm);
      if(!ready) {result=-12;goto fail;}
    }
  }
  if(replacement_vmas(p,&next,&v))panic("mmap changed interval table");
  hold_vmas(&next);held=1;
  result=flush_and_lock(p,base,v.end,1);
  if(result)goto fail;
  old=p->mm->vma;
  for(uint i=0;i<old.count;i++) {
    struct linux_vma *o=linux_vma_at(&old,i);
    if(o->end && o->start<v.end && o->end>base)
      unmap_only(p->mm->root,o,o->start>base?o->start:base,o->end<v.end?o->end:v.end);
  }
  for(uint64 a=base;a<v.end;a+=PGSIZE) {
    pte_t *src=walk(staged,a,0);
    if(src && (*src&PTE_V)) {
      pte_t *dst=walk(p->mm->root,a,0);*dst=*src;*src=0;
    }
  }
  commit_vmas(p,&next);merge_anonymous(p);
  if(p->mm->sz<base+size)p->mm->sz=base+size;
  tlb_flush_mm_range(p->mm,base,size);
  mm_pt_unlock(p->mm);
  for(uint i=0;i<old.count;i++) {
    struct linux_vma *o=linux_vma_at(&old,i);
    if(o->end && o->start<v.end && o->end>base)
      release_shared(o,o->start>base?o->start:base,o->end<v.end?o->end:v.end);
  }
  put_vmas(&old);uvmfree(staged,0);drop_vma(&v);
  if(prot&4)arch_icache_sync();
  linux_vma_table_free(&old);linux_vma_table_free(&next);
  return base;
fail:
  if(held)put_vmas(&next);
  remove_pages(staged,&v,base,prepared);uvmfree(staged,0);
  uvmprune(p->mm->root);drop_vma(&v);
done:
  linux_vma_table_free(&old);linux_vma_table_free(&next);return result;
}
uint64
linux_mmap(struct proc *p,uint64 hint,uint64 len,uint64 prot,uint64 flags,uint64 fd,uint64 off)
{
  int own=vm_begin(p);
  uint64 result=mmap_locked(p,hint,len,prot,flags,fd,off,0);
  vm_end(p,own);return result;
}
int
linux_munmap(struct proc *p,uint64 start,uint64 len)
{
  if(!len || start%PGSIZE || start>=SIGTRAMP || len>SIGTRAMP-start)return -22;
  uint64 end=start+PGROUNDUP(len);
  if(end>SIGTRAMP || start<linux_mmap_base(p))return -22;
  struct linux_vma_table next,old;
  int own=vm_begin(p);
  int result=alloc_vma_snapshots(p,&next,&old);
  if(result) {vm_end(p,own);return result;}
  result=range_vmas(p,&next,start,end,0,0);
  if(result)goto done;
  hold_vmas(&next);
  result=flush_and_lock(p,start,end,1);
  if(result) {put_vmas(&next);goto done;}
  old=p->mm->vma;
  for(uint i=0;i<old.count;i++) {
    struct linux_vma *v=linux_vma_at(&old,i);
    if(v->end && v->start<end && v->end>start)
      unmap_only(p->mm->root,v,v->start>start?v->start:start,v->end<end?v->end:end);
  }
  commit_vmas(p,&next);
  mm_pt_unlock(p->mm);
  for(uint i=0;i<old.count;i++) {
    struct linux_vma *v=linux_vma_at(&old,i);
    if(v->end && v->start<end && v->end>start)
      release_shared(v,v->start>start?v->start:start,v->end<end?v->end:end);
  }
  put_vmas(&old);
done:
  linux_vma_table_free(&old);linux_vma_table_free(&next);
  vm_end(p,own);return result;
}
int
linux_mprotect(struct proc *p,uint64 start,uint64 len,uint64 prot)
{
  if(start%PGSIZE || start>=SIGTRAMP || (prot&~7UL) || len>SIGTRAMP-start)return -22;
  if(prot && !(prot&1))return -95;
  if(!len)return 0;
  uint64 end=start+PGROUNDUP(len);if(end>SIGTRAMP)return -22;
  struct linux_vma_table next,old;
  int own=vm_begin(p),executable=0,ext4_write=0;
  int result=alloc_vma_snapshots(p,&next,&old);
  if(result) {vm_end(p,own);return result;}
  mm_pt_lock(p->mm);
  for(uint64 a=start;a<end;a+=PGSIZE) {
    pte_t *pte=walk(p->mm->root,a,0);
    if(!pte || !(*pte&PTE_V)) {
      struct linux_vma *v=find_vma(p,a);
      if(!demand_file(v) && !anonymous_discarded(v)) {result=-12;break;}
      continue;
    }
    if(!pte_is_leaf(*pte) || (!pte_is_user(*pte) && !(*pte&PTE_NONE))) {result=-12;break;}
    if((prot&4) && !(*pte&PTE_X))executable=1;
  }
  mm_pt_unlock(p->mm);
  if(result)goto done;
  for(int i=0;i<p->mm->vma.count;i++) {
    struct linux_vma *v=linux_vma_at(&p->mm->vma,i);
    if(v->end && v->start<end && v->end>start && v->shm &&
       (prot&~linux_shm_prot(v->shm))) {result=-13;goto done;}
    if(v->end && v->start<end && v->end>start && v->file &&
       v->flags==LINUX_MAP_SHARED && (prot&2) && !v->file->writable) {result=-13;goto done;}
    if (v->end && v->start<end && v->end>start && v->rw_mapping &&
        v->flags==LINUX_MAP_SHARED && (prot&2)) ext4_write=1;
  }
  result=range_vmas(p,&next,start,end,1,prot);if(result)goto done;
  hold_vmas(&next);
  if(prot&2) {
    for(int i=0;i<p->mm->vma.count;i++) {
      struct linux_vma *v=linux_vma_at(&p->mm->vma,i);
      if(v->end && v->start<end && v->end>start)
        mark_shared_writable(v,v->start>start?v->start:start,v->end<end?v->end:end);
    }
  }
  if (ext4_write) ext4_rw_shared_lock();
  result=flush_and_lock(p,start,end,!(prot&2));
  if(result) {if(ext4_write)ext4_rw_shared_unlock();put_vmas(&next);goto done;}
  old=p->mm->vma;
  commit_vmas(p,&next);merge_anonymous(p);
  int perm=((prot&1)?PTE_R:0)|((prot&2)?PTE_W:0)|((prot&4)?PTE_X:0);
  for(uint64 a=start;a<end;a+=PGSIZE) {
    pte_t *pte=walk(p->mm->root,a,0);
    if(pte && (*pte&PTE_V)) {
      if (ext4_write) {
        struct linux_vma *v = find_vma(p,a);
        if (v && v->rw_mapping && v->flags == LINUX_MAP_SHARED)
          ext4_rw_shared_dirty(v->rw_mapping, v->file, v->offset + a - v->start);
      }
      *pte=pte_reprotect(*pte,perm);
    }
  }
  tlb_flush_mm_range(p->mm,start,end-start);
  mm_pt_unlock(p->mm);
  if (ext4_write) ext4_rw_shared_unlock();
  put_vmas(&old);
  if(executable)arch_icache_sync();
done:
  linux_vma_table_free(&old);linux_vma_table_free(&next);
  vm_end(p,own);return result;
}
int
linux_msync(struct proc *p, uint64 start, uint64 length, int flags)
{
  enum { MS_ASYNC = 1, MS_INVALIDATE = 2, MS_SYNC = 4 };
  if (start % PGSIZE || (flags & ~(MS_ASYNC | MS_INVALIDATE | MS_SYNC)) ||
      ((flags & MS_ASYNC) && (flags & MS_SYNC))) return -22;
  if (!length) return 0;
  if (start >= SIGTRAMP || length > SIGTRAMP - start) return -12;
  uint64 end = start + PGROUNDUP(length);
  int own = vm_begin(p), result = 0, native = 0;
  for (uint64 va = start; va < end;) {
    struct linux_vma *v = find_vma(p, va);
    if (!v) { result = -12; break; }
    va = v->end;
  }
  if (!result && (flags & MS_SYNC)) {
    for (uint64 va = start; va < end;) {
      struct linux_vma *v = find_vma(p, va);
      uint64 next = v->end < end ? v->end : end;
      if (cached_shared_mapping(v)) {
        if (v->rw_mapping)
          result = ext4_rw_shared_flush(v->rw_mapping, v->offset + va - v->start,
                                        v->offset + next - v->start, 1);
        else { native = 1; result = linux_mmap_sync_inode(v->file->ip); }
        if (result) break;
      }
      va = next;
    }
  }
  if (!result && native) { log_sync(); result = disk_flush(DISK_NATIVE); }
  vm_end(p, own);
  return result;
}

int
linux_mmap_flush(struct proc *p)
{
  int own=vm_begin(p),result=flush_and_lock(p,0,SIGTRAMP,1);
  if(!result)mm_pt_unlock(p->mm);
  vm_end(p,own);return result;
}

int
linux_mmap_exec_prepare(struct proc *p)
{
  if (!mm_vm_holding(p->mm) || !p->mm->user_gate)
    panic("exec writeback without VM transaction");
  int result = linux_mmap_flush(p);
  if (result) return result;
  // The normal flush above allocates any mapped sparse blocks while failure
  // is still recoverable. Native mappings pin against truncation. Check every
  // existing byte before terminating peers; later append cannot remove blocks.
  for (int i = 0; i < p->mm->vma.count; i++) {
    struct linux_vma *v = linux_vma_at(&p->mm->vma,i);
    if (!v->end || !v->file || v->rw_mapping || v->flags != LINUX_MAP_SHARED || !(v->prot & 2))
      continue;
    struct inode *ip = v->file->ip;
    ilock(ip);
    uint64 length = v->end - v->start;
    uint64 bytes = v->offset < ip->size ? ip->size - v->offset : 0;
    if (bytes > length) bytes = length;
    result = inode_overwrite_prepare(ip, v->offset, bytes);
    iunlock(ip);
    if (result) return result;
  }
  return 0;
}

static void
exec_writeback(struct proc *p)
{
  for (int i = 0; i < p->mm->vma.count; i++) {
    struct linux_vma *v = linux_vma_at(&p->mm->vma,i);
    if (!v->end || !v->file || v->flags != LINUX_MAP_SHARED || !(v->prot & 2))
      continue;
    if (v->rw_mapping) {
      // If late writeback fails, the cache retains the writer for a retry.
      flush_range(v, v->start, v->end);
      continue;
    }
    struct inode *ip = v->file->ip;
    for (uint64 va = v->start; va < v->end; va += PGSIZE) {
      uint off = v->offset + va - v->start;
      for (uint j = 0; j < PGSIZE; j += BSIZE) {
        begin_op();
        ilock(ip);
        struct shared_page *s = cached(ip, off);
        if (!s || !s->data) panic("exec shared page reference");
        // Re-read EOF under the inode lock: an append may have made the old
        // tail's bytes real since prepare, with their blocks already allocated.
        uint n = off + j < ip->size ? ip->size - off - j : 0;
        if (n > BSIZE) n = BSIZE;
        if (n) inode_overwrite_commit(ip, s->data + j, off + j, n);
        iunlock(ip);
        end_op();
      }
    }
  }
}

// Release the exec owner's old live-mm attachment only after a stable flush.
// A different CLONE_VM group can finish a kernel copy/clear-TID while user
// execution is paused. Keep the sequence recheck and last-live decision in
// one PT critical section: a later copy must then still have another live
// owner, which will perform the eventual final normal writeback itself.
void
linux_mmap_exec_release(struct proc *p)
{
  struct mm_context *mm=p->mm;
  if(!mm_vm_holding(mm) || !mm->user_gate)
    panic("exec release without VM transaction");
  for(;;) {
    mm_pt_lock(mm);
    uint64 seq=mm->copy_seq;
    mm_pt_unlock(mm);
    exec_writeback(p);
    mm_pt_lock(mm);
    if(seq==mm->copy_seq)break;
    mm_pt_unlock(mm);
  }
  int last=mm_live_put(mm);
  if(last)detach_all_vmas(p);
  mm_pt_unlock(mm);
  if(last)release_all_vmas(p);
}
int
linux_mmap_clear(struct proc *p,int writeback)
{
  int own=vm_begin(p),result=flush_and_lock(p,0,SIGTRAMP,writeback);
  if(result) {vm_end(p,own);return result;}
  detach_all_vmas(p);
  mm_pt_unlock(p->mm);
  release_all_vmas(p);vm_end(p,own);return 0;
}
int
linux_mmap_fork(struct proc *src,struct proc *dst)
{
  int own=vm_begin(src),result=-1;
  struct linux_vma_table table;
  if(linux_vma_table_alloc(&table,src->mm->vma.count))goto fail;
  linux_vma_table_free(&dst->mm->vma);dst->mm->vma=table;
  for(uint i=0;i<src->mm->vma.count;i++) {
    struct linux_vma *v=linux_vma_at(&src->mm->vma,i),*child=linux_vma_at(&dst->mm->vma,i);
    if(!v->end)continue;
    if (v->rw_mapping && v->flags == LINUX_MAP_SHARED) {
      struct linux_vma copy = *v;
      ext4_rw_shared_lock();
      int rc = ext4_rw_mapping_pin(copy.file,copy.offset,copy.end-copy.start,
                                  dst->mm,copy.start,1,&copy.rw_mapping);
      if (!rc) {
        filedup(copy.file);
        mm_pt_lock(dst->mm);
        *child = copy;
        dst->mm->vma.count = i + 1;
        mm_pt_unlock(dst->mm);
      }
      ext4_rw_shared_unlock();
      if (rc) goto fail;
      continue;
    }
    struct linux_vma copy = *v;
    hold_vma(&copy);
    mm_pt_lock(dst->mm);
    *child=copy;child->end=child->start;dst->mm->vma.count=i+1;
    mm_pt_unlock(dst->mm);
    for(uint64 va=v->start;va<v->end;va+=PGSIZE) {
      mm_pt_lock(src->mm);
      pte_t *pte=walk(src->mm->root,va,0);
      int present=pte && (*pte&PTE_V);
      uint flags=present?PTE_FLAGS(*pte):0;
      mm_pt_unlock(src->mm);
      if(!present) {
        if(!demand_file(v) && !anonymous_discarded(v))panic("mmap fork missing page");
        mm_pt_lock(dst->mm);
        child->end+=PGSIZE;
        mm_pt_unlock(dst->mm);
        continue;
      }
      int share=v->shm || cached_shared_mapping(v);
      char *page;
      if(v->shm)page=linux_shm_page(v->shm,v->offset+va-v->start);
      else if(share) {
        ilock(v->file->ip);page=shared_get(v->file->ip,v->offset+va-v->start,v->prot&2);iunlock(v->file->ip);
      } else {
        page=kalloc();
        if(page) {
          mm_pt_lock(src->mm);pte=walk(src->mm->root,va,0);
          memmove(page,(void *)pa_to_kva(PTE2PA(*pte)),PGSIZE);
          mm_pt_unlock(src->mm);
        }
      }
      if(!page)goto fail;
      if(mappages(dst->mm->root,va,PGSIZE,(uint64)page,flags)) {
        if(share && !v->shm) {ilock(v->file->ip);shared_put(v->file->ip,v->offset+va-v->start);iunlock(v->file->ip);}
        else if(!share)kfree(page);
        goto fail;
      }
      mm_pt_lock(dst->mm);
      child->end+=PGSIZE;
      mm_pt_unlock(dst->mm);
    }
  }
  result=0;
fail:
  if(result)linux_mmap_clear(dst,0);
  vm_end(src,own);return result;
}

uint linux_cached_pages(void)
{
  uint pages = 0;
  acquire(&shared.lock);
  for (uint i = 0; i < SHARED_PAGES; i++) if (shared.page[i].data) pages++;
  release(&shared.lock);
  return pages;
}


uint64 linux_shm_map(struct proc *p,struct linux_shm_attachment *shm,uint64 size,uint prot)
{
  int own=vm_begin(p);
  uint64 result=mmap_locked(p,0,size,prot,LINUX_MAP_SHARED|LINUX_MAP_ANONYMOUS,~0UL,0,shm);
  vm_end(p,own);return result;
}
int linux_shm_detach(struct proc *p,uint64 address)
{
  if(!address || address%PGSIZE || address>=SIGTRAMP)return -22;
  int own=vm_begin(p),result=-22;
  struct linux_shm_attachment *target=0;
  struct linux_vma *v=find_vma(p,address);
  if(v && v->shm && linux_shm_start(v->shm)==address)target=v->shm;
  for(uint i=0;!target && i<p->mm->vma.count;i++) {
    v=linux_vma_at(&p->mm->vma,i);
    if(v->shm && linux_shm_start(v->shm)==address)target=v->shm;
  }
  if(!target){vm_end(p,own);return result;}
  struct linux_vma_table next,old;
  result=linux_vma_table_alloc(&next,p->mm->vma.count);
  if(result){vm_end(p,own);return result;}
  int count=0;
  for(uint i=0;i<p->mm->vma.count;i++) {
    v=linux_vma_at(&p->mm->vma,i);
    if(v->shm!=target && append_vma(&next,&count,*v))panic("shmdt table capacity");
  }
  hold_vmas(&next);
  mm_pt_lock(p->mm);old=p->mm->vma;
  for(uint i=0;i<old.count;i++) {
    v=linux_vma_at(&old,i);
    if(v->shm==target)unmap_only(p->mm->root,v,v->start,v->end);
  }
  commit_vmas(p,&next);mm_pt_unlock(p->mm);
  put_vmas(&old);linux_vma_table_free(&old);linux_vma_table_free(&next);
  vm_end(p,own);return 0;
}
