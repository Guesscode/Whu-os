#include "types.h"
#include "param.h"
#include "arch.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "linux_mmap.h"
#include "linux_shm.h"
#include "linux_memfd.h"
#include "sleeplock.h"
#include "fs.h"
#include "file.h"
#include "stat.h"
#include "page.h"
#include "boot/boot.h"

#define SHARED_PAGES 128

static int
memfd_vma_open(struct linux_vma *v, struct file *f, struct mm_context *mm)
{
  struct linux_memfd_mapping *map = kalloc();
  if (!map) return -12;
  int error = linux_memfd_map_open(f->memfd, map, mm, v->flags == LINUX_MAP_SHARED,
                                  f->writable, !!(v->prot & 2));
  if (error)
    kfree(map);
  else
    v->memfd = map;
  return error;
}

static void
memfd_vma_get(struct linux_memfd_mapping *map)
{
  if (!__atomic_fetch_add(&map->refs, 1, __ATOMIC_RELAXED))
    panic("dead memfd mapping");
}

static void
memfd_vma_put(struct linux_memfd_mapping *map)
{
  uint old = __atomic_fetch_sub(&map->refs, 1, __ATOMIC_ACQ_REL);
  if (!old)
    panic("memfd mapping underflow");
  if (old == 1) {
    linux_memfd_map_close(map);
    kfree(map);
  }
}

static int
memfd_private(struct linux_vma *v)
{
  return v && v->memfd && v->flags == LINUX_MAP_PRIVATE;
}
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

// The official lower volume is immutable for this boot. Each occupied entry
// owns its allocation and an OFD identity pin; refs count staged/live PTEs.
// Serialize cold reads with a sleep lock, never a PT/cache spinlock. Native
// writable pages keep their existing inode lock and writeback protocol.
static struct {
  struct sleeplock lock;
  uint pages; // atomic snapshot for non-sleeping /proc statistics
  struct ro_shared_page {
    struct file *file;
    uint64 offset;
    uint refs;
    char *data;
  } page[SHARED_PAGES];
} ro_shared;

void
linux_mmap_init(void)
{
  initlock(&shared.lock, "mmap index");
  initsleeplock(&ro_shared.lock, "readonly shared pages");
  linux_shm_init();
}

static int
same_ro_file(struct file *a, struct file *b)
{
  return a->ext4_volume.read == b->ext4_volume.read &&
    a->ext4_volume.ctx == b->ext4_volume.ctx &&
    a->ext4_volume.capacity == b->ext4_volume.capacity &&
    !memcmp(a->ext4_volume.geometry.uuid, b->ext4_volume.geometry.uuid, 16) &&
    a->ext4_inode.number == b->ext4_inode.number;
}

static char *
ro_shared_get(struct file *f, uint64 off, char *scratch, int *error)
{
  struct ro_shared_page *free = 0;
  acquiresleep(&ro_shared.lock);
  for (uint i = 0; i < SHARED_PAGES; i++) {
    struct ro_shared_page *s = &ro_shared.page[i];
    if (!s->file) { if (!free) free = s; continue; }
    if (s->offset == off && same_ro_file(s->file, f)) {
      if (!s->data || !s->refs) panic("readonly shared reference");
      s->refs++;
      char *data = s->data;
      releasesleep(&ro_shared.lock);
      return data;
    }
  }
  // Fork can only retain a source page already pinned by its parent PTE.
  if (!scratch) panic("readonly fork missing source");
  char *page = free ? kalloc() : 0;
  if (!page) { *error = -12; goto done; }
  memset(page, 0, PGSIZE);
  uint64 left = f->ext4_inode.size - off;
  uint n = left > PGSIZE ? PGSIZE : left, actual = 0;
  int rc = ext4_ro_pread(&f->ext4_volume, &f->ext4_inode, off,
                        page, n, scratch, &actual);
  if (rc || actual != n) {
    *error = rc == EXT4_RO_UNSUPPORTED ? -95 : -5;
    kfree(page); page = 0;
    goto done;
  }
  *free = (struct ro_shared_page){.file=filedup(f), .offset=off,
                                 .refs=1, .data=page};
  __atomic_fetch_add(&ro_shared.pages, 1, __ATOMIC_RELEASE);
done:
  releasesleep(&ro_shared.lock);
  return page;
}

static void
ro_shared_put(struct file *f, uint64 off)
{
  char *page = 0;
  struct file *pin = 0;
  acquiresleep(&ro_shared.lock);
  struct ro_shared_page *found = 0;
  for (uint i = 0; i < SHARED_PAGES; i++) {
    struct ro_shared_page *s = &ro_shared.page[i];
    if (s->file && s->offset == off && same_ro_file(s->file, f)) { found = s; break; }
  }
  if (!found || !found->refs) panic("readonly shared put");
  if (!--found->refs) {
    page = found->data; pin = found->file;
    memset(found, 0, sizeof(*found));
    __atomic_fetch_sub(&ro_shared.pages, 1, __ATOMIC_RELEASE);
  }
  releasesleep(&ro_shared.lock);
  // The caller has detached the PTE and completed its TLB acknowledgement.
  // Final file put stays outside the cache lock as well as outside PT.
  if (page) { kfree(page); fileclose(pin); }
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

static char *
file_shared_get(struct linux_vma *v, uint64 off, char *scratch, int *error)
{
  struct file *f = v->file;
  if (f->type == FD_EXT4) return ro_shared_get(f, off, scratch, error);
  if (f->type == FD_EXT4_RW)
    return ext4_rw_shared_get(v->rw_mapping, off, error);
  if (f->type != FD_INODE) panic("unsupported shared source");
  ilock(f->ip);
  char *page = shared_get(f->ip, off, v->prot & 2);
  iunlock(f->ip);
  return page;
}

static void
file_shared_put(struct linux_vma *v, uint64 off)
{
  struct file *f = v->file;
  if (f->type == FD_EXT4) { ro_shared_put(f, off); return; }
  if (f->type == FD_EXT4_RW) { ext4_rw_shared_put(v->rw_mapping, off); return; }
  if (f->type != FD_INODE) panic("unsupported shared release");
  ilock(f->ip); shared_put(f->ip, off); iunlock(f->ip);
}

// The caller retains an inode reference and holds no inode/VM/PT lock. An
// fsync must include mappings in other address spaces, even if its own mm has
// no mapping of this file. Pin the bounded inode cache before I/O, rather than
// walking task page tables or keeping a raw cache pointer across an unlock.
int
linux_mmap_sync_inode_range(struct inode *ip, uint64 start, uint64 end)
{
  uint offsets[SHARED_PAGES], count = 0;
  ilock(ip);
  acquire(&shared.lock);
  for (int i = 0; i < SHARED_PAGES; i++) {
    struct shared_page *s = &shared.page[i];
    if (s->ip != ip || !s->may_dirty || s->offset < start || s->offset >= end)
      continue;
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
linux_mmap_sync_inode(struct inode *ip)
{
  return linux_mmap_sync_inode_range(ip, 0, ~0UL);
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
mark_shared_writable(struct mm_context *mm,struct linux_vma *v,uint64 start,uint64 end)
{
  if (!v->file || v->memfd || v->flags != LINUX_MAP_SHARED) return;
  if (v->rw_mapping) {
    mm_pt_lock(mm);
    for(uint64 va=start;va<end;va+=PGSIZE) {
      pte_t *pte=walk(mm->root,va,0);
      if(pte && (*pte&PTE_V))
        ext4_rw_shared_mark_writable(v->rw_mapping,v->offset+va-v->start);
    }
    mm_pt_unlock(mm);
    return;
  }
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
  if(v->memfd)memfd_vma_get(v->memfd);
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
  if(v->memfd)memfd_vma_put(v->memfd);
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
  if (!v->file || v->memfd || v->flags != LINUX_MAP_SHARED || !(v->prot & 2)) return 0;
  if(v->rw_mapping)
    return ext4_rw_shared_flush(v->rw_mapping,v->offset+start-v->start,
                               v->offset+end-v->start);
  struct inode *ip = v->file->ip;
  for (uint64 va = start; va < end; va += PGSIZE) {
    uint off = v->offset + va - v->start;
    // The mapping is block aligned. Reserve one inode block, a data and
    // bitmap block per write, and two more if bmap may allocate an indirect
    // block. A direct page fits in one transaction on the native profiles.
    uint metadata = (uint64)off + PGSIZE <= NDIRECT * BSIZE ? 1 : 3;
    uint chunk = ((MAXOPBLOCKS - metadata) / 2) * BSIZE;
    for (uint j = 0; j < PGSIZE; j += chunk) {
      // Never wait for a transaction while holding an inode/cache lock.
      begin_op();
      ilock(ip);
      struct shared_page *s = cached(ip, off);
      if (!s || !s->data) panic("mmap flush missing page");
      uint n = off + j < ip->size ? ip->size - off - j : 0;
      if (n > PGSIZE - j) n = PGSIZE - j;
      if (n > chunk) n = chunk;
      int rc = n ? writei_mmap(ip, s->data + j, off + j, n) : 0;
      iunlock(ip);
      end_op();
      if (rc != n) return -5;
    }
  }
  return 0;
}

static void release_shared(struct linux_vma *, uint64, uint64);
static uint64 unmap_only(pagetable_t, struct linux_vma *, uint64, uint64);

static int
p3_shared(struct linux_vma *v)
{
  return v && v->rw_mapping && v->flags == LINUX_MAP_SHARED;
}

static void
remove_pages(pagetable_t root, struct linux_vma *v, uint64 lo, uint64 hi)
{
  unmap_only(root, v, lo, hi);
  // uvmunmap has completed TLB invalidation; the last reference may now free.
  release_shared(v, lo, hi);
}

static struct linux_vma *
find_vma(struct proc *p, uint64 va)
{
  uint lo=0,hi=p->mm->vma.count;
  while(lo<hi) {
    uint mid=lo+(hi-lo)/2;
    struct linux_vma *v=linux_vma_at(&p->mm->vma,mid);
    if(va<v->start)hi=mid;
    else if(va>=v->end)lo=mid+1;
    else return v;
  }
  return 0;
}

// Only private pages may be lent to a queued datagram. The PT lock and
// user-active mask keep hardware and kernel writers out while changing PTEs.
static int
private_mapping(const struct linux_vma *v)
{
  return v && !v->shm &&
         (v->flags & LINUX_MAP_SHARED_VALIDATE) == LINUX_MAP_PRIVATE;
}

static int
private_buffer(struct proc *p, uint64 addr, uint bytes, int same_only)
{
  if (addr >= SIGTRAMP || !bytes || bytes > SIGTRAMP - addr ||
      ((addr | bytes) & (PGSIZE - 1))) return 0;
  // Same-tail requests run IRQ-off on the sole hart and never edit a PTE.
  if (!same_only && __atomic_load_n(&p->mm->user_active, __ATOMIC_ACQUIRE))
    return 0;
  // The private heap lives below the mmap arena. Restrict sharing to
  // whole live heap pages, then validate every leaf just as for a VMA.
  if (p->mm->linux_brk_min && addr >= p->mm->linux_brk_min &&
      addr + bytes <= p->mm->linux_brk) return 1;
  struct linux_vma *v = find_vma(p, addr);
  return private_mapping(v) && !v->memfd && v->prot == 3 && addr + bytes <= v->end;
}

static int
buffer_leaf(pte_t pte)
{
  return (pte & PTE_V) && pte_is_leaf(pte) && pte_is_user(pte) &&
         (pte & PTE_R) && pte_can_write(pte) && !(pte & (PTE_NONE | PTE_X));
}

// A sole address-space user cannot edit its heap or anonymous VMA
// while blocked in the synchronous write. Other address spaces only
// share these private leaves through COW. Pin the order-0 frame before
// restoring IRQs. The caller drops the reference after the backend
// has consumed the bytes, including on an error or short write.
const char *
linux_pin_private_read(struct proc *p, uint64 address, uint length)
{
  struct mm_context *mm = p->mm;
  if (boot_info.cpu_count != 1 || address >= SIGTRAMP ||
      !length || length > PGSIZE - address % PGSIZE ||
      __atomic_load_n(&mm->live, __ATOMIC_ACQUIRE) != 1) return 0;
  int enabled = arch_irq_save();
  char *source = 0;
  if (!mm->user_active && !mm->vm_busy && !mm->user_gate) {
    int heap = mm->linux_brk_min && address >= mm->linux_brk_min &&
               address + length <= mm->linux_brk;
    struct linux_vma *v = heap ? 0 : find_vma(p, address);
    if (heap || (private_mapping(v) && !v->file && !v->memfd &&
                 (v->prot & 1) && address + length <= v->end)) {
      source = vm_resident_span_irqoff(mm->root, address, length, 0);
      if (source) page_get((void *)PGROUNDDOWN((uint64)source));
    }
  }
  if (enabled) intr_on();
  return source;
}

// Datagram buffers fit within two leaf tables. The PT lock keeps both table
// pages alive until the caller has finished using the validated entries.
struct buffer_ptes {
  pte_t *first, *second;
  uint split;
};

static inline pte_t *
buffer_pte(const struct buffer_ptes *span, uint page)
{
  return page < span->split ? span->first + page : span->second + (page - span->split);
}

static int
buffer_ptes(pagetable_t root, uint64 addr, uint count, struct buffer_ptes *span,
            void *const *tail, int *same_tail)
{
  span->split = PXMASK + 1 - PX(0, addr);
  span->first = walk(root, addr, 0);
  if (!span->first) return 0;
  if (count > span->split) {
    if (count - span->split > PXMASK + 1) return 0;
    span->second = walk(root, addr + (uint64)span->split * PGSIZE, 0);
    if (!span->second) return 0;
  }
  // A matching tail remains read-only in this address space. Check its
  // physical identity while validating the permissions of every page.
  int same = tail != 0;
  for (uint i = 0; i < count; i++) {
    pte_t pte = *buffer_pte(span, i);
    if (!buffer_leaf(pte)) return 0;
    if (i && same && (!pte_is_cow(pte) || (void *)pa_to_kva(PTE2PA(pte)) != tail[i]))
      same = 0;
  }
  *same_tail = same;
  return 1;
}

// Both pages are exclusively pinned and disjoint for the duration of the
// copy. Keep the entire inner loop in one instruction page on the emulator.
static __attribute__((noinline, aligned(256))) void
copy_datagram_page(void *restrict to, const void *restrict from)
{
  typedef uint64 word __attribute__((may_alias));
  word *out = to;
  const word *in = from;
  for (uint i = 0; i < PGSIZE / sizeof(word); i += 16) {
#pragma GCC unroll 16
    for (uint j = 0; j < 16; j++)
      out[i + j] = in[i + j];
  }
}

// Copy the frequently modified prefix and hold the remaining pages read-only.
// Full validation precedes allocation, references and permission changes.
int
linux_mmap_snapshot_pages(struct proc *p, uint64 addr, void **pages, uint bytes,
                          void *const *previous, int same_only)
{
  struct mm_context *mm = p->mm;
  int result = 0, changed = 0;
  mm_pt_lock(mm);
  if (!private_buffer(p, addr, bytes, same_only)) goto out;
  struct buffer_ptes span;
  uint count = bytes / PGSIZE;
  int same_tail;
  if (!buffer_ptes(mm->root, addr, count, &span, previous, &same_tail)) goto out;
  if (same_only && !same_tail) goto out;
  void *head = kalloc();
  if (!head) { result = -12; goto out; }
  copy_datagram_page(head, (void *)pa_to_kva(PTE2PA(*span.first)));
  pages[0] = head;
  if (same_tail) { result = SNAPSHOT_SAME_TAIL; goto out; }
  for (uint i = 1; i < count; i++) {
    pte_t *pte = buffer_pte(&span, i);
    pages[i] = (void *)pa_to_kva(PTE2PA(*pte));
    page_get(pages[i]);
    if (!pte_is_cow(*pte)) {
      *pte = pte_as_cow(*pte);
      changed = 1;
    }
  }
  if (changed) tlb_flush_mm_users_locked(mm, addr + PGSIZE, bytes - PGSIZE);
  result = SNAPSHOT_NEW;
out:
  mm_pt_unlock(mm);
  return result;
}

// A unique tail transfers its references into the receiver's mapping. For a
// shared tail, take a reference only for a PTE that actually changes. The
// caller supplies scratch space for displaced pages until TLB invalidation.
int
linux_mmap_deliver_snapshot(struct proc *p, uint64 addr, void *head, void **pages,
                            uint bytes, void **retired, int same_only)
{
  struct mm_context *mm = p->mm;
  int result = 0, changed = 0;
  uint nretired = 0;
  mm_pt_lock(mm);
  if (!private_buffer(p, addr, bytes, same_only)) goto out;
  struct buffer_ptes span;
  uint count = bytes / PGSIZE;
  int same_tail;
  if (!buffer_ptes(mm->root, addr, count, &span, pages, &same_tail)) goto out;
  if (same_only && !same_tail) goto out;
  pte_t *first = span.first;
  // A shared prefix must take the normal COW write path before modification.
  if (pte_is_cow(*first)) goto out;
  copy_datagram_page((void *)pa_to_kva(PTE2PA(*first)), head);
  for (uint i = same_tail ? count : 1; i < count; i++) {
    pte_t *pte = buffer_pte(&span, i);
    void *prior = (void *)pa_to_kva(PTE2PA(*pte));
    void *next = pages[i];
    if (prior == next && pte_is_cow(*pte)) continue;
    if (retired) {
      page_get(next);
      retired[nretired++] = prior;
    } else {
      pages[i] = prior;
    }
    *pte = pte_as_cow(pte_leaf(kva_to_pa((uint64)next), PTE_R | PTE_W | PTE_U));
    changed = 1;
  }
  mm->copy_seq++;
  if (changed) tlb_flush_mm_users_locked(mm, addr + PGSIZE, bytes - PGSIZE);
  result = 1;
out:
  mm_pt_unlock(mm);
  for (uint i = 0; i < nretired; i++) kfree(retired[i]);
  return result;
}

// Replace complete initialized pages of an exclusively owned private mapping.
// On success the caller owns the displaced pages and must release them.
// Validate the whole range before changing the first PTE.
int
linux_mmap_exchange_pages(struct proc *p, uint64 addr, void **pages, uint bytes)
{
  if (!bytes || ((addr | bytes) & (PGSIZE - 1)) || addr >= SIGTRAMP ||
      bytes > SIGTRAMP - addr) return 0;
  struct mm_context *mm = p->mm;
  mm_pt_lock(mm);
  struct linux_vma *v = find_vma(p, addr);
  if (!private_mapping(v) || v->memfd ||
      v->prot != 3 || v->end < addr + bytes ||
      __atomic_load_n(&mm->user_active, __ATOMIC_ACQUIRE)) goto fallback;
  for (uint off = 0; off < bytes; off += PGSIZE) {
    pte_t *pte = walk(mm->root, addr + off, 0);
    if (!pte || !(*pte & PTE_V) || !pte_is_user(*pte) || !pte_is_leaf(*pte) ||
        !(*pte & PTE_W) || !(*pte & PTE_R) || (*pte & (PTE_X | PTE_NONE)) ||
        pte_is_cow(*pte) || page_refs((void *)pa_to_kva(PTE2PA(*pte))) != 1)
      goto fallback;
  }
  for (uint off = 0; off < bytes; off += PGSIZE) {
    pte_t *pte = walk(mm->root, addr + off, 0);
    void *old = (void *)pa_to_kva(PTE2PA(*pte));
    *pte = pte_leaf(kva_to_pa((uint64)pages[off / PGSIZE]), PTE_FLAGS(*pte));
    pages[off / PGSIZE] = old;
  }
  mm->copy_seq++;
  tlb_flush_mm_users_locked(mm, addr, bytes);
  mm_pt_unlock(mm);
  return 1;
fallback:
  mm_pt_unlock(mm);
  return 0;
}

// Both targets allow reads through write-only Linux mappings. Architecture
// policy also describes whether PROT_EXEC permits data loads.
static int
mapping_permissions(uint prot)
{
  return ((prot & 3) ? PTE_R : 0) | ((prot & 2) ? PTE_W : 0) |
    ((prot & 4) ? PTE_LINUX_EXEC : 0);
}

static int
vma_allows(const struct linux_vma *v, uint access)
{
  uint prot = v->prot;
  if (mapping_permissions(prot) & PTE_R) prot |= 1;
  return (prot & access) == access;
}

static int
anonymous_discarded(struct linux_vma *v)
{
  return v && !v->file && v->discarded &&
    v->flags == (LINUX_MAP_PRIVATE | LINUX_MAP_ANONYMOUS);
}

// Memfd backing and leaf references use allocator pages. The memfd state
// lock does not sleep or acquire a PT lock, so user copies may refault here.
static uint64
memfd_fault_locked(struct mm_context *mm, struct linux_vma *v, uint64 va, uint access)
{
  if (v->detached || !access || !vma_allows(v, access))
    return 0;
  pte_t *pte = walk(mm->root, va, 0);
  if (pte && (*pte & PTE_V)) {
    if (!pte_is_user(*pte) || !pte_is_leaf(*pte) || (*pte & PTE_NONE))
      return 0;
    if (access & 2) {
      uint64 page = vm_write_page_locked(mm, va, pte);
      if (page)
        arch_tlb_flush_local_all();
      return page;
    }
    if (((access & 1) && !(*pte & PTE_R)) || ((access & 4) && !(*pte & PTE_X)))
      return 0;
    arch_tlb_flush_local_all();
    return pa_to_kva(PTE2PA(*pte));
  }

  char *page;
  if (linux_memfd_map_page(v->memfd->object, v->offset + va - v->start, &page) || !page)
    return 0;
  pte = walk(mm->root, va, 1);
  if (!pte) {
    kfree(page);
    return 0;
  }
  int perm = PTE_U | mapping_permissions(v->prot);
  uint64 entry = pte_leaf(kva_to_pa((uint64)page), perm);
  if (memfd_private(v) && (perm & PTE_W))
    entry = pte_as_cow(entry);
  if (perm & PTE_X)
    arch_icache_sync();
  __atomic_store_n(pte, entry, __ATOMIC_RELEASE);
  tlb_flush_mm_users_locked(mm, va, PGSIZE);
  mm->published_resident_pages++;
  return access & 2 ? vm_write_page_locked(mm, va, pte) : (uint64)page;
}

// Coalesce sequential private write faults only inside an existing leaf
// table. The PT lock serializes publication. Sparse starts and memory
// pressure retain single-page demand allocation.
static uint64
anon_write_run(struct mm_context *mm, struct linux_vma *v, uint64 va, pte_t *pte)
{
  enum { WINDOW = 8, HISTORY = 4, RESERVE = 1024 };
  if (v->prot != 3 || va - v->start < HISTORY * PGSIZE || PX(0, va) < HISTORY ||
      mm->vm_busy || mm->user_gate ||
      __atomic_load_n(&mm->live, __ATOMIC_ACQUIRE) != 1)
    return 0;
  for (int i = 1; i <= HISTORY; ++i) {
    pte_t prev = pte[-i];
    if (!(prev & PTE_V) || !(prev & PTE_W) || !pte_is_user(prev) ||
        !pte_is_leaf(prev) || (prev & PTE_NONE) || pte_is_cow(prev))
      return 0;
  }
  uint count = 1;
  while (count < WINDOW && count <= PXMASK - PX(0, va) &&
         count < (v->end - va) / PGSIZE && !pte[count])
    count++;
  if (count == 1) return 0;
  void *pages[WINDOW];
  uint got = page_batch_alloc_above(pages, count, PAGE_ZERO, RESERVE);
  if (!got) return 0;
  int perm = PTE_U | mapping_permissions(v->prot);
  for (uint i = 0; i < got; ++i)
    __atomic_store_n(pte + i, pte_leaf(kva_to_pa((uint64)pages[i]), perm), __ATOMIC_RELEASE);
  mm->published_resident_pages += got;
  tlb_flush_mm_users_locked(mm, va, got * PGSIZE);
  return (uint64)pages[0];
}

uint64
linux_mmap_fault_locked(struct proc *p, uint64 address, uint access, int user_fault)
{
  if (!mm_pt_holding(p->mm)) panic("mmap fault without PT lock");
  uint64 va = PGROUNDDOWN(address);
  struct linux_vma *v = find_vma(p, va);
  if (v && v->memfd)
    return memfd_fault_locked(p->mm, v, va, access);
  if (!v || !access || !vma_allows(v, access)) return 0;
  pte_t *pte = walk(p->mm->root, va, 0);
  if (access == 2 && private_mapping(v) && pte && (*pte & PTE_V) &&
      pte_is_leaf(*pte) && pte_is_user(*pte) && !(*pte & PTE_NONE) &&
      pte_can_write(*pte)) {
    if (pte_is_cow(*pte)) return vm_write_page_locked(p->mm, va, pte);
    // Another thread may have already made this private page writable.
    arch_tlb_flush_local_all();
    return pa_to_kva(PTE2PA(*pte));
  }
  if (!anonymous_discarded(v)) return 0;
  if (pte && (*pte & PTE_V)) {
    // Another CPU may have resolved the same fault before this CPU acquired
    // PT. Retry its legitimate mapping; never turn that race into SIGSEGV.
    if (!pte_is_leaf(*pte) || !pte_is_user(*pte) || (*pte & PTE_NONE) ||
        ((access & 1) && !(*pte & PTE_R)) ||
        ((access & 2) && !(*pte & PTE_W)) ||
        ((access & 4) && !(*pte & PTE_X))) return 0;
    arch_tlb_flush_local_all();
    return pa_to_kva(PTE2PA(*pte));
  }
  if (user_fault && access == 2 && pte && !*pte && boot_info.cpu_count == 1 &&
      !__atomic_load_n(&p->mm->user_active, __ATOMIC_RELAXED)) {
    uint64 run = anon_write_run(p->mm, v, va, pte);
    if (run) return run;
  }
  void *page;
  if (page_alloc(0, PAGE_ZERO, &page)) return 0;
  int perm = PTE_U | mapping_permissions(v->prot);
  // Clear stale instructions before another CPU can observe the new X PTE.
  // The existing fence mailbox/SBI path never takes VM, task or FS locks.
  if (v->prot & 4) arch_icache_sync();
  int local = user_fault && boot_info.cpu_count == 1 &&
              !__atomic_load_n(&p->mm->user_active, __ATOMIC_RELAXED);
  // Only a pre-existing leaf table permits a single-VA fence on RV.
  // The PT lock pins the slot from the first lookup until publication.
  int fresh = local && pte && !*pte;
  if (fresh) {
    __atomic_store_n(pte, pte_leaf(kva_to_pa((uint64)page), perm), __ATOMIC_RELEASE);
  } else {
    if (mappages(p->mm->root, va, PGSIZE, (uint64)page, perm)) {
      kfree(page);
      return 0;
    }
#if defined(__riscv)
    local = 0;
#endif
  }
  if (local) {
    // Do not acknowledge any unrelated pending generation change here.
#if defined(__riscv)
    // RISC-V permits a lazy fence on an invalid-to-valid leaf change.
    // Limit it to a new RW data page of the single user. A stale
    // negative translation faults again and the present-leaf checks
    // above flush before retrying. No old valid mapping is replaced.
    if (!fresh || v->prot != 3 || (access != 1 && access != 2) ||
        p->mm->vm_busy || p->mm->user_gate ||
        __atomic_load_n(&p->mm->live, __ATOMIC_ACQUIRE) != 1)
      asm volatile("sfence.vma %0, zero" :: "r"(va) : "memory");
#else
    // Only repair the current address space's previously empty half.
    // Never replace an older valid mapping via a refill operation.
    if (fresh && p->mm->la_asid_token &&
        la_pgdl() == kva_to_pa((uint64)p->mm->root) &&
        (la_asid() & LA_ASID_MASK) == mm_user_asid(p->mm)) {
      la_publish_new_leaf(va, pte);
    } else {
      uint64 pair = va & ~(2UL * PGSIZE - 1);
      uint64 asid = mm_user_asid(p->mm);
      io_fence();
      asm volatile("invtlb 0x5, %0, %1" :: "r"(asid), "r"(pair) : "memory");
    }
#endif
#if defined(__loongarch__)
  } else if (boot_info.cpu_count == 1) {
    tlb_flush_mm_users_locked(p->mm, va, PGSIZE);
#endif
  } else {
    tlb_flush_mm_range(p->mm, va, PGSIZE);
  }
  p->mm->published_resident_pages++;
  return (uint64)page;
}

// Lower ext4 is immutable; writable-ext4 pins containing holes freeze size.
// Whole pages after EOF have no resident page; the partial tail is zero-filled.
static int
file_eof_page(struct linux_vma *v, uint64 va)
{
  if (v && v->memfd)
    return linux_memfd_map_eof(v->memfd->object, v->offset + va - v->start);
  if(v && v->rw_mapping)return v->offset+va-v->start>=PGROUNDUP(ext4_rw_mapping_size(v->rw_mapping));
  return v && v->file && v->file->type == FD_EXT4 &&
    v->offset + va - v->start >= PGROUNDUP(v->file->ext4_inode.size);
}

// A 128 KiB window fits one 32-bit mask and one leaf table. Supplying only
// cached neighbours leaves demand errors and the backing I/O unchanged.
#define P3_FAULT_AROUND_PAGES EXT4_RW_FAULT_PAGES
_Static_assert(P3_FAULT_AROUND_PAGES <= sizeof(uint) * 8, "fault window fits mask");

// The VM transaction pins the VMA and its file range while the volume sleeps.
static int
p3_file_fault(struct proc *p, uint64 va, uint access, int user_fault)
{
  struct mm_context *mm = p->mm;
  mm_pt_lock(mm);
  struct linux_vma *v = find_vma(p, va);
  int result = 0;
  if (!p3_shared(v) || !vma_allows(v, access) || file_eof_page(v, va))
    goto unlock;
  pte_t *pte = walk(mm->root, va, 0);
  if (pte && (*pte & PTE_V)) {
    result = 1;
    goto unlock;
  }
  uint64 off = v->offset + va - v->start;
  uint count = 1;
  uint neighbours = 0;
  if (user_fault && access == 1 && v->prot == 1 && !v->file->writable &&
      ext4_rw_mapping_is_p3(v->rw_mapping)) {
    count = P3_FAULT_AROUND_PAGES - (va / PGSIZE) % P3_FAULT_AROUND_PAGES;
    uint64 vma_pages = (v->end - va) / PGSIZE;
    if (count > vma_pages) count = vma_pages;
    if (count > PXMASK + 1 - PX(0, va)) count = PXMASK + 1 - PX(0, va);
    // The mapping pins the file size. Only full pages can be cache hits.
    uint64 size = ext4_rw_mapping_size(v->rw_mapping);
    uint64 full = size > off ? (size - off) / PGSIZE : 0;
    if (count > full) count = full ? full : 1;
    for (uint i = 1; i < count; i++) {
      if (!pte || !pte[i]) neighbours |= 1U << i;
    }
  }
  mm_pt_unlock(mm);
  int error = -12;
  char *page = ext4_rw_shared_get(v->rw_mapping, off, &error);
  if (!page) return error;
  char *adjacent[P3_FAULT_AROUND_PAGES];
  uint acquired = ext4_rw_shared_get_cached(v->rw_mapping, off, neighbours, adjacent);
  mm_pt_lock(mm);
  // All file faults and VMA changes serialize on this VM transaction.
  pte = walk(mm->root, va, 1);
  if (!pte) {
    ext4_rw_shared_put(v->rw_mapping, off);
    for (uint i = 1; i < count; i++)
      if (acquired & (1U << i)) ext4_rw_shared_put(v->rw_mapping, off + (uint64)i * PGSIZE);
    result = -12;
    goto unlock;
  }
  if (*pte & PTE_V) panic("p3 shared fault remap");
  int perm = PTE_U | mapping_permissions(v->prot);
  if (perm & PTE_W)
    ext4_rw_shared_mark_writable(v->rw_mapping, off);
  // A lazy instruction fault publishes X only after the cached bytes are
  // visible to instruction fetch on every CPU.
  if (perm & PTE_X) arch_icache_sync();
  __atomic_store_n(pte, pte_leaf(kva_to_pa((uint64)page), perm), __ATOMIC_RELEASE);
  uint installed = 1;
  uint range = 1;
  for (uint i = 1; i < count; i++) {
    if (!(acquired & (1U << i))) continue;
    if (pte[i]) {
      ext4_rw_shared_put(v->rw_mapping, off + (uint64)i * PGSIZE);
      continue;
    }
    __atomic_store_n(pte + i, pte_leaf(kva_to_pa((uint64)adjacent[i]), perm), __ATOMIC_RELEASE);
    installed++;
    range = i + 1;
  }
  tlb_flush_mm_range(mm, va, (uint64)range * PGSIZE);
  mm->published_resident_pages += installed;
  result = 1;
unlock:
  mm_pt_unlock(mm);
  return result;
}

// Call only from a sleepable user-fault or user-copy preparation point.
static int
mmap_file_fault(struct proc *p, uint64 address, uint access, int user_fault)
{
  if (!p || p->syscall_abi != ABI_LINUX || address >= SIGTRAMP ||
      !__atomic_load_n(&p->mm->used_p3_shared,__ATOMIC_ACQUIRE) ||
      mm_vm_holding(p->mm)) return 0;
  struct mm_context *mm = p->mm;
  uint64 va = PGROUNDDOWN(address);
  mm_pt_lock(mm);
  int candidate = p3_shared(find_vma(p, va));
  mm_pt_unlock(mm);
  if (!candidate) return 0;
  mm_vm_lock(mm);
  int result = p3_file_fault(p, va, access, user_fault);
  mm_vm_unlock(mm);
  return result;
}

int
linux_mmap_file_fault(struct proc *p, uint64 address, uint access)
{
  return mmap_file_fault(p, address, access, 0);
}

int
linux_mmap_user_file_fault(struct proc *p, uint64 address, uint access)
{
  return mmap_file_fault(p, address, access, 1);
}

// Prepare file-backed fragments before file/pipe/wait locks. Leave actual
// user-copy and partial progress decisions with the original consumer.
void
linux_mmap_prepare_user(struct proc *p, uint64 start, uint64 count, uint access)
{
  if (!count || start >= SIGTRAMP ||
      !__atomic_load_n(&p->mm->used_p3_shared,__ATOMIC_ACQUIRE)) return;
  if(count>SIGTRAMP-start)count=SIGTRAMP-start;
  uint64 end = start + count;
  uint64 next = PGROUNDDOWN(start);
  while (next < end) {
    uint64 lo = end, hi = end;
    mm_pt_lock(p->mm);
    for (uint i = 0; i < p->mm->vma.count; i++) {
      struct linux_vma *v = linux_vma_at(&p->mm->vma, i);
      if (v->start >= end) break;
      if (!p3_shared(v) || !vma_allows(v, access) || v->end <= next)
        continue;
      lo = v->start > next ? v->start : next;
      hi = v->end < end ? v->end : end;
      break;
    }
    mm_pt_unlock(p->mm);
    if (lo == end) return;
    for (uint64 va = lo; va < hi; va += PGSIZE)
      if (linux_mmap_file_fault(p, va, access) < 0) return;
    next = hi;
  }
}

int
linux_mmap_fault_signal(struct proc *p,uint64 va,uint access)
{
  int own=!mm_pt_holding(p->mm);if(own)mm_pt_lock(p->mm);
  struct linux_vma *v=find_vma(p,va);
  int sig=!v?0:!vma_allows(v,access)?11:file_eof_page(v,PGROUNDDOWN(va))?7:11;
  if (!v && mm_has_stack_page(p->mm, va)) sig=11;
  if(own)mm_pt_unlock(p->mm);
  return sig;
}
// walk(..., 0) locates one leaf array, or reports that the array
// does not exist. PT keeps that answer stable until the next boundary.
// The callers pass page-aligned, nonempty, validated user intervals.
static inline uint
leaf_span_pages(uint64 va, uint64 end)
{
  uint room = PXMASK + 1 - PX(0, va);
  uint64 pages = (end - va) / PGSIZE;
  return pages < room ? (uint)pages : room;
}

uint64
linux_mmap_hole_pages(struct mm_context *mm)
{
  int own=!mm_pt_holding(mm);if(own)mm_pt_lock(mm);
  uint64 pages=0;
  for(uint i=0;i<mm->vma.count;i++) {
    struct linux_vma *v=linux_vma_at(&mm->vma,i);
    if (anonymous_discarded(v) || p3_shared(v) || v->memfd) {
      for (uint64 va = v->start; va < v->end;) {
        uint count = leaf_span_pages(va, v->end);
        pte_t *pte = walk(mm->root, va, 0);
        if (!pte) {
          pages += count;
        } else {
          for (uint j = 0; j < count; ++j)
            pages += !(pte[j] & PTE_V);
        }
        va += count * PGSIZE;
      }
      continue;
    }
    if(!v->end || !v->file || (v->file->type!=FD_EXT4 && !v->rw_mapping))continue;
    uint64 last=PGROUNDUP(v->rw_mapping?ext4_rw_mapping_size(v->rw_mapping):v->file->ext4_inode.size),length=v->end-v->start;
    uint64 backed=v->offset<last?last-v->offset:0;
    if(backed<length)pages+=(length-backed)/PGSIZE;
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
  struct linux_vma_table *t = &p->mm->vma;
  uint64 base = linux_mmap_base(p);
  if (t->count && t->dense) {
    base = linux_vma_at(t, t->count - 1)->end;
  } else {
    int dense = 1;
    for (uint i = 0; i < t->count; ++i) {
      struct linux_vma *v = linux_vma_at(t, i);
      if (base >= SIGTRAMP || length > SIGTRAMP - base) return 0;
      if (v->start >= base + length) return base;
      // Even a gap too small for this request could fit a later one.
      if (v->start != base) dense = 0;
      if (v->end > base) base = v->end;
    }
    t->dense = dense;
  }
  return base < SIGTRAMP && length <= SIGTRAMP - base ? base : 0;
}

static int
extend_anonymous(struct linux_vma *left, const struct linux_vma *right)
{
  if (!left || left->file || right->file || left->shm || right->shm ||
      left->end != right->start || left->prot != right->prot ||
      left->flags != right->flags || left->fork_flags != right->fork_flags)
    return 0;
  left->end = right->end;
  left->discarded |= right->discarded;
  return 1;
}

static void
merge_anonymous(struct proc *p)
{
  struct linux_vma_table *t=&p->mm->vma;
  uint count=0,previous=t->count;
  for(uint i=0;i<previous;i++) {
    struct linux_vma v=*linux_vma_at(t,i);
    struct linux_vma *a=count?linux_vma_at(t,count-1):0;
    if (!extend_anonymous(a, &v)) *linux_vma_at(t,count++)=v;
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
  // Memfd faults always read the current backing under PT. A staged
  // leaf could otherwise be published after a concurrent invalidation.
  if (p3_shared(v) || v->memfd || anonymous_discarded(v)) {
    *prepared = v->end;
    return 0;
  }
  char *scratch = 0;
  int result = -12;
  if (f && f->type == FD_EXT4 && !(scratch = kalloc())) return -12;
  int perm = v->prot ? PTE_U | mapping_permissions(v->prot) : PTE_R | PTE_NONE;
  for (uint64 a = v->start; a < v->end; a += PGSIZE) {
    uint64 off = v->offset + a - v->start;
    if (file_eof_page(v, a) || (!f && !v->prot && !v->shm)) {
      *prepared = a + PGSIZE;
      continue;
    }
    char *page;
    if (v->shm) page = linux_shm_page(v->shm, off);
    else if (f && v->flags == LINUX_MAP_SHARED) {
      page = file_shared_get(v, off, scratch, &result);
    } else {
      page = kalloc();
      if (page) {
        memset(page, 0, PGSIZE);
        if (f) {
          uint n, actual = 0;
          int rc;
          if(v->rw_mapping) {
            rc=ext4_rw_mapping_read(v->rw_mapping,off,page);
            if(rc){result=rc;kfree(page);page=0;}
          } else if (f->type == FD_EXT4) {
            uint64 left = f->ext4_inode.size - off;
            n = left > PGSIZE ? PGSIZE : left;
            rc = ext4_ro_pread(&f->ext4_volume, &f->ext4_inode, off,
                                page, n, scratch, &actual);
            if (rc || actual != n) {
              result = rc == EXT4_RO_UNSUPPORTED ? -95 : -5;
              kfree(page); page = 0;
            }
          } else {
            ilock(f->ip);
            n = f->ip->size - off;
            if (n > PGSIZE) n = PGSIZE;
            rc = readi(f->ip, 0, (uint64)page, off, n);
            iunlock(f->ip);
            if (rc != n) { result = -5; kfree(page); page = 0; }
          }
        }
      }
    }
    if (!page) goto done;
    if (mappages(root, a, PGSIZE, (uint64)page, perm)) {
      if (f && v->flags == LINUX_MAP_SHARED) {
        file_shared_put(v, off);
      } else if(!v->shm)kfree(page);
      goto done;
    }
    *prepared = a + PGSIZE;
  }
  result = 0;
done:
  if (scratch) kfree(scratch);
  return result;
}

// VM ownership stabilizes VMA/file references while I/O sleeps. A nested
// lifecycle caller may already own the transaction and/or have paused users.
static int
vm_begin(struct proc *p)
{
  int own=!mm_vm_holding(p->mm);
  if (own) mm_vm_lock_paused(p->mm);
  else mm_user_pause(p->mm);
  return own;
}
static void
vm_end(struct proc *p,int own)
{
  if (own) mm_vm_resume_unlock(p->mm);
  else mm_user_resume(p->mm);
}

static int
mlock_mapped(struct proc *p, uint64 start, uint64 end)
{
  struct mm_context *mm = p->mm;
  mm_pt_lock(mm);
  while (start < end) {
    struct linux_vma *v = find_vma(p, start);
    if (v) {
      start = v->end;
      continue;
    }
    pte_t *slot = walk(mm->root, start, 0);
    pte_t entry = slot ? *slot : 0;
    if ((entry & PTE_V) && pte_is_leaf(entry) &&
        (pte_is_user(entry) || (entry & PTE_NONE))) {
      start += PGSIZE;
    } else if (mm_has_stack_page(mm, start) && pte_is_stack_reservation(entry)) {
      start += PGSIZE;
    } else {
      break;
    }
  }
  mm_pt_unlock(mm);
  return start >= end;
}

uint64
sys_linux_mincore(void)
{
  uint64 start, len, vector;
  argaddr(0, &start);
  argaddr(1, &len);
  argaddr(2, &vector);
  if (start % PGSIZE) return -22;
  if (start > SIGTRAMP || len > SIGTRAMP - start) return -12;
  uint64 pages = PGROUNDUP(len) / PGSIZE;
  if (vector > SIGTRAMP || pages > SIGTRAMP - vector) return -14;
  if (!pages) return 0;

  char *status = kalloc();
  if (!status) return -11;
  struct proc *p = myproc();
  struct mm_context *mm = p->mm;
  int result = 0;
  while (pages) {
    uint count = pages < PGSIZE ? pages : PGSIZE;
    uint done = 0;
    // Check actual leaves of this mm. A VMA or reserved stack page can
    // cover a nonresident address without turning a gap into a mapping.
    mm_pt_lock(mm);
    for (; done < count; done++) {
      uint64 va = start + (uint64)done * PGSIZE;
      pte_t *slot = walk(mm->root, va, 0);
      pte_t entry = slot ? *slot : 0;
      int resident = (entry & PTE_V) && pte_is_leaf(entry) &&
                     (pte_is_user(entry) || (entry & PTE_NONE));
      if (!resident && !find_vma(p, va) &&
          !(mm_has_stack_page(mm, va) && pte_is_stack_reservation(entry)))
        break;
      status[done] = resident;
    }
    mm_pt_unlock(mm);
    if (!done) { result = -12; break; }
    // Copy after sampling so a destination that aliases this range does
    // not populate pages before their status has been collected.
    linux_mmap_prepare_user(p, vector, done, 2);
    if (copyout(mm->root, mm->sz, vector, status, done) < 0) { result = -14; break; }
    pages -= done;
    start += (uint64)done * PGSIZE;
    vector += done;
  }
  kfree(status);
  return result;
}

static int
mlock_populate_page(struct proc *p, uint64 va)
{
  struct mm_context *mm = p->mm;
  mm_pt_lock(mm);
  struct linux_vma *v = find_vma(p, va);
  pte_t *slot = walk(mm->root, va, 0);
  pte_t entry = slot ? *slot : 0;
  int present = (entry & PTE_V) != 0;
  uint access = 0;
  if (v) {
    // Do not request write access for shared mappings just to populate them.
    if ((v->prot & 2) && (v->flags & 3) == LINUX_MAP_PRIVATE) access = 2;
    else if (v->prot & 3) access = 1;
    else if (v->prot & 4) access = 4;
    if (file_eof_page(v, va)) access = 0;
  } else if (!(present && (entry & PTE_NONE))) {
    if (pte_can_write(entry)) access = 2;
    else if (entry & PTE_R) access = 1;
    else if (entry & PTE_X) access = 4;
  }
  int shared_file = p3_shared(v);
  mm_pt_unlock(mm);
  if (!access) return -12;
  if (present && (access != 2 || !pte_is_cow(entry))) return 0;
  if (shared_file) {
    int result = p3_file_fault(p, va, access, 0);
    if (result > 0) return 0;
    if (!result) return -12;
    return result == -12 ? -11 : result;
  }
  return vmfault_access(mm->root, mm->sz, va, access) ? 0 : -11;
}

int
linux_mlock(struct proc *p, uint64 address, uint64 len, enum linux_mlock_mode mode)
{
  uint64 limit = ~0UL;
  if (mode != LINUX_MUNLOCK && !(p->caps.effective & LINUX_CAP_IPC_LOCK)) {
    proc_signal_lock();
    limit = p->group->limits.memlock.current;
    proc_signal_unlock();
    if (!limit) return -1;
  }
  if (len > ~0UL - address || address + len > ~0UL - (PGSIZE - 1))
    return -22;
  uint64 start = PGROUNDDOWN(address), end = PGROUNDUP(address + len);
  if (start != end && end > SIGTRAMP) return -12;
  struct mm_context *mm = p->mm;
  int own = vm_begin(p), result = 0;
  if (limit != ~0UL && !linux_mlock_fits(mm, start, end, limit))
    result = -12;
  else if (!mlock_mapped(p, start, end))
    result = -12;
  else if (mode == LINUX_MUNLOCK) {
    linux_mlock_remove(mm, start, end);
  } else {
    // ONFAULT records the virtual pages without changing their residency.
    // The ordinary fault paths retain installed pages in this no-swap mm.
    if (mode == LINUX_MLOCK_IMMEDIATE) {
      for (uint64 va = start; va < end && !result; va += PGSIZE)
        result = mlock_populate_page(p, va);
    }
    if (!result) result = linux_mlock_add(mm, start, end);
  }
  vm_end(p, own);
  return result;
}

// Check one private anonymous interval under PT. Sparse mappings allow
// absent pages. A valid leaf must be user accessible or PROT_NONE.
static int
discardable_pages(pagetable_t root, uint64 va, uint64 limit, int sparse)
{
  while (va < limit) {
    uint count = leaf_span_pages(va, limit);
    pte_t *pte = walk(root, va, 0);
    if (pte) {
      for (uint i = 0; i < count; ++i) {
        pte_t entry = pte[i];
        if (!(entry & PTE_V)) {
          if (!sparse) return 0;
        } else if (!pte_is_leaf(entry) || (!pte_is_user(entry) && !(entry & PTE_NONE))) {
          return 0;
        }
      }
    } else if (!sparse) {
      return 0;
    }
    va += count * PGSIZE;
  }
  return 1;
}

// Initial mmap stays eager. DONTNEED releases only anonymous PRIVATE pages,
// retaining their VMA/protection for the existing fault/copy path to restore.
static int
madvise_dontneed(struct proc *p, uint64 start, uint64 len)
{
  if (start % PGSIZE || start >= SIGTRAMP ||
      len > SIGTRAMP - start) return -22;
  if (!len) return 0;
  uint64 end = start + PGROUNDUP(len);
  if (end > SIGTRAMP) return -22;
  // In a one-CPU guest, PT covers every change with interrupts masked.
  // A user gate outside that section would block sibling threads even if
  // the current task was preempted after completing all PTE changes.
  int pause = boot_info.cpu_count != 1;
  int own = !mm_vm_holding(p->mm), result = 0;
  if (own) mm_vm_lock(p->mm);
  if (pause) mm_user_pause(p->mm);
  if (linux_mlock_overlap(p->mm, start, end)) {
    result = -22;
    goto out;
  }
  mm_pt_lock(p->mm);
  // Preserve the first error in address order. For the usual single
  // mapping this needs one VMA lookup and no whole-table rescan.
  struct linux_vma *first = find_vma(p, start);
  for (uint64 va = start; va < end;) {
    struct linux_vma *v = va == start ? first : find_vma(p, va);
    if (!v) { result = -12; break; }
    if (v->file || v->flags != (LINUX_MAP_PRIVATE | LINUX_MAP_ANONYMOUS)) {
      result = -22; break;
    }
    uint64 limit = v->end < end ? v->end : end;
    if (!discardable_pages(p->mm->root, va, limit, anonymous_discarded(v))) {
      result = -12; break;
    }
    va = limit;
  }
  if (!result) {
    // VM and PT still pin all intervals checked above.
    first->discarded = 1;
    for (uint64 va = first->end; va < end;) {
      struct linux_vma *v = find_vma(p, va);
      v->discarded = 1;
      va = v->end;
    }
    // uvmunmap completes remote TLB acknowledgement before returning pages.
    // The VMA remains mapped. Only leaves actually removed stop counting
    // as resident; holes and repeated DONTNEED do not change virtual size.
    uint64 removed = uvmunmap(p->mm->root, start, (end - start) / PGSIZE, 1);
    if (p->mm->published_resident_pages < removed)
      panic("madvise resident count");
    p->mm->published_resident_pages -= removed;
  }
  mm_pt_unlock(p->mm);
out:
  if (pause) mm_user_resume(p->mm);
  if (own) mm_vm_unlock(p->mm);
  return result;
}
_Static_assert(LINUX_VMAS % LINUX_VMA_CHUNK == 0 &&
               LINUX_VMA_CHUNK * sizeof(struct linux_vma) <= PGSIZE,
               "VMA table chunks fit order-0 pages");
void linux_vma_table_zero(struct linux_vma_table *v)
{ for(uint i=0;i<v->pages;i++)memset(v->page[i],0,LINUX_VMA_CHUNK*sizeof(struct linux_vma));v->count=0;v->dense=0; }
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
// One new anonymous tail descriptor never moves or drops existing
// references. Hold the VM transaction and PT until the slot is published.
// Allocation failure leaves the old page array and every interval intact.
static int
vma_tail_room(struct linux_vma_table *t)
{
  if (t->count < t->pages * LINUX_VMA_CHUNK) return 0;
  if (t->pages == LINUX_VMA_PAGES) return -12;
  char *page = kalloc();
  if (!page) return -12;
  memset(page, 0, PGSIZE);
  t->page[t->pages++] = (void *)page;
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
static void
commit_vmas(struct proc *p, struct linux_vma_table *next, uint64 start, uint64 end,
            int removing, int adding_shm)
{
  struct mm_context *mm = p->mm;
  if (mm->sysv_vmas || adding_shm)
    mm->sysv_vmas = linux_shm_vmas(&mm->vma, next, start, end, removing, proc_tgid(p));
  mm->vma = *next;
  memset(next, 0, sizeof(*next));
}

static uint64
unmap_only(pagetable_t root,struct linux_vma *v,uint64 lo,uint64 hi)
{
  if (v->memfd)
    return uvmunmap(root, lo, (hi - lo) / PGSIZE, 1);
  if(p3_shared(v)) {
    uint64 removed = 0;
    // Remember which leaves had references before invalidation. Sparse
    // ranges can contain valid NONE leaves as well as never-faulted holes.
    for(uint64 start=lo;start<hi;) {
      uint64 count=(hi-start)/PGSIZE;
      if(count>64)count=64;
      uint64 present;
      removed += uvmunmap_shared(root, start, count, &present);
      if (present)
        ext4_rw_shared_put_mask(v->rw_mapping, v->offset + start - v->start, present);
      start+=count*PGSIZE;
    }
    return removed;
  }
  int shared_file=v->file && v->flags==LINUX_MAP_SHARED;
  return uvmunmap(root,lo,(hi-lo)/PGSIZE,!shared_file && !v->shm);
}
// Ordinary VMA mutations commit the metadata, PTEs and process statistics
// under the same PT lock. Hole pages count toward virtual bytes only.
static void
unmap_interval(struct mm_context *mm, struct linux_vma *v, uint64 lo, uint64 hi)
{
  uint64 removed = unmap_only(mm->root, v, lo, hi);
  mm->published_vm_bytes -= hi - lo;
  mm->published_resident_pages -= removed;
}

static void
unmap_overlaps(struct mm_context *mm, uint64 start, uint64 end)
{
  for (uint i = 0; i < mm->vma.count; i++) {
    struct linux_vma *v = linux_vma_at(&mm->vma, i);
    if (v->start >= end) break;
    if (v->end <= start) continue;
    uint64 lo = v->start > start ? v->start : start;
    uint64 hi = v->end < end ? v->end : end;
    unmap_interval(mm, v, lo, hi);
  }
}

static void
release_shared(struct linux_vma *v,uint64 lo,uint64 hi)
{
  if(!v->file || v->memfd || v->flags!=LINUX_MAP_SHARED)return;
  if(p3_shared(v))return; // unmap_only released precisely the installed leaves.
  if(v->file->type==FD_EXT4) {
    for(uint64 a=lo;a<hi;a+=PGSIZE)
      if(!file_eof_page(v,a))file_shared_put(v,v->offset+a-v->start);
    return;
  }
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
  if (p->mm->sysv_vmas) {
    linux_shm_vmas(&p->mm->vma, 0, 0, SIGTRAMP, 1, proc_tgid(p));
    p->mm->sysv_vmas = 0;
  }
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
  mm_pt_lock(p->mm);p->mm->vma.count=0;p->mm->vma.dense=0;mm_pt_unlock(p->mm);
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
      int rc=flush_range(v,v->start>start?v->start:start,v->end<end?v->end:end);
      if(rc)return rc;
    }
    mm_pt_lock(p->mm);
    if(seq==p->mm->copy_seq)return 0;
    mm_pt_unlock(p->mm);
  }
}
enum vma_change { VMA_REMOVE, VMA_PROTECT, VMA_FORK_ADVICE };
enum { MADV_NORMAL = 0, MADV_WILLNEED = 3, MADV_DONTNEED = 4,
       MADV_DONTFORK = 10, MADV_DOFORK = 11,
       MADV_WIPEONFORK = 18, MADV_KEEPONFORK = 19 };
enum { VMA_WIPE_CHILD = 1, VMA_SKIP_CHILD = 2 };

static uint
fork_advice_flags(uint flags, uint advice)
{
  switch (advice) {
  case MADV_WIPEONFORK: return flags | VMA_WIPE_CHILD;
  case MADV_KEEPONFORK: return flags & ~VMA_WIPE_CHILD;
  case MADV_DONTFORK: return flags | VMA_SKIP_CHILD;
  case MADV_DOFORK: return flags & ~VMA_SKIP_CHILD;
  default: panic("unsupported VMA fork advice");
  }
}

static int
range_vmas(struct proc *p,struct linux_vma_table *next,uint64 start,uint64 end,
           enum vma_change change,uint value)
{
  int count=0;
  linux_vma_table_zero(next);
  for(int i=0;i<p->mm->vma.count;i++) {
    struct linux_vma old=*linux_vma_at(&p->mm->vma,i);
    if(!old.end)continue;
    struct linux_vma mid=old;
    if(change==VMA_PROTECT)mid.prot=value;
    if(change==VMA_FORK_ADVICE)mid.fork_flags=fork_advice_flags(old.fork_flags,value);
    if(old.start>=end || old.end<=start ||
       (change!=VMA_REMOVE && mid.prot==old.prot && mid.fork_flags==old.fork_flags)) {
      if(append_vma(next,&count,old))return -12;
      continue;
    }
    uint64 lo=old.start>start?old.start:start,hi=old.end<end?old.end:end;
    if(old.start<lo) {
      struct linux_vma head=old;head.end=lo;
      if(append_vma(next,&count,head))return -12;
    }
    if(change!=VMA_REMOVE) {
      mid.start=lo;mid.end=hi;mid.offset+=lo-old.start;
      if(append_vma(next,&count,mid))return -12;
    }
    if(hi<old.end) {
      struct linux_vma tail=old;tail.start=hi;tail.offset+=hi-old.start;
      if(append_vma(next,&count,tail))return -12;
    }
  }
  return 0;
}

static int
madvise_normal(struct proc *p, uint64 start, uint64 end)
{
  int result = 0;
  mm_pt_lock(p->mm);
  for (uint64 va = start; va < end;) {
    struct linux_vma *v = find_vma(p, va);
    if (v) {
      va = v->end;
      continue;
    }
    // The ELF, brk and stack are not tracked in the mmap interval table.
    pte_t *pte = va < p->mm->sz && va < SIGTRAMP ? walk(p->mm->root, va, 0) : 0;
    if (!pte || !(*pte & PTE_V) || !pte_is_leaf(*pte) ||
        (!pte_is_user(*pte) && !(*pte & PTE_NONE))) {
      result = -12;
      break;
    }
    va += PGSIZE;
  }
  mm_pt_unlock(p->mm);
  return result;
}

// Linux advises the covered pieces on both sides of a hole, while
// reporting ENOMEM. Keep the VMA table stable without holding the PT lock
// over I/O. Memory-backed pages need no swap readahead on this kernel.
static int
madvise_willneed(struct proc *p, uint64 start, uint64 end)
{
  uint64 budget = 16 * PGSIZE;
  uint64 covered = start;
  int result = 0;
  for (uint i = 0; i < p->mm->vma.count; i++) {
    struct linux_vma *v = linux_vma_at(&p->mm->vma, i);
    if (v->end <= start) continue;
    if (v->start >= end) break;
    if (v->start > covered && madvise_normal(p, covered, v->start))
      result = -12;
    uint64 lo = v->start > start ? v->start : start;
    uint64 hi = v->end < end ? v->end : end;
    uint64 length = hi - lo < budget ? hi - lo : budget;
    if (length && v->file && !v->memfd) {
      uint64 offset = v->offset + (lo - v->start);
      if (v->rw_mapping)
        ext4_rw_mapping_prefetch(v->rw_mapping, offset, length);
      else
        filereadahead(v->file, offset, length);
      budget -= length;
    }
    covered = hi;
  }
  if (covered < end && madvise_normal(p, covered, end)) result = -12;
  return result;
}

// Apply advice through holes, reporting ENOMEM. An incompatible VMA stops
// the operation at that interval, leaving earlier mapped ranges changed.
static int
madvise_fork(struct proc *p, uint64 start, uint64 end, int advice)
{
  uint64 covered = start, finish = end;
  int result = 0, changed = 0;
  for (uint i = 0; i < p->mm->vma.count; i++) {
    struct linux_vma *v = linux_vma_at(&p->mm->vma, i);
    if (v->end <= start) continue;
    if (v->start >= end) break;
    if (v->start > covered) result = -12;
    if (advice == MADV_WIPEONFORK && (v->file || v->shm ||
        v->flags != (LINUX_MAP_PRIVATE | LINUX_MAP_ANONYMOUS))) {
      finish = v->start > start ? v->start : start;
      result = -22;
      break;
    }
    if (v->fork_flags != fork_advice_flags(v->fork_flags, advice)) changed = 1;
    covered = v->end;
  }
  if (!result && covered < end) result = -12;
  if (!changed) return result;

  struct linux_vma_table next, old;
  int error = alloc_vma_snapshots(p, &next, &old);
  if (error) return error;
  error = range_vmas(p, &next, start, finish, VMA_FORK_ADVICE, advice);
  if (error) {
    linux_vma_table_free(&next);
    return error;
  }
  hold_vmas(&next);
  mm_pt_lock(p->mm);
  old = p->mm->vma;
  commit_vmas(p, &next, start, finish, 0, 0);
  merge_anonymous(p);
  mm_pt_unlock(p->mm);
  put_vmas(&old);
  linux_vma_table_free(&old);
  return result;
}

int
linux_madvise(struct proc *p, uint64 start, uint64 len, int advice)
{
  if (advice == MADV_DONTNEED) return madvise_dontneed(p, start, len);
  if (advice != MADV_NORMAL && advice != MADV_WILLNEED && advice != MADV_WIPEONFORK &&
      advice != MADV_KEEPONFORK && advice != MADV_DONTFORK && advice != MADV_DOFORK) return -22;
  if (start % PGSIZE || len > ~0UL - (PGSIZE - 1)) return -22;
  len = PGROUNDUP(len);
  if (len > ~0UL - start) return -22;
  if (!len) return 0;
  int own = vm_begin(p);
  int result;
  if (advice == MADV_NORMAL)
    result = madvise_normal(p, start, start + len);
  else if (advice == MADV_WILLNEED)
    result = madvise_willneed(p, start, start + len);
  else
    result = madvise_fork(p, start, start + len, advice);
  vm_end(p, own);
  return result;
}
static uint64
mmap_locked(struct proc *p,uint64 hint,uint64 len,uint64 prot,
            uint64 flags,struct file *f,uint64 off,struct linux_shm_attachment *shm)
{
  if(!len || len>LINUX_RESERVE_LIMIT || (prot&~7UL) || off%PGSIZE ||
     off>~0UL-PGROUNDUP(len))return -22;
  int anonymous=flags&LINUX_MAP_ANONYMOUS;
  int noreplace = !!(flags & LINUX_MAP_FIXED_NOREPLACE);
  uint type=flags&LINUX_MAP_SHARED_VALIDATE;
  uint64 unsupported=flags&~(LINUX_MAP_SHARED_VALIDATE|LINUX_MAP_ANONYMOUS|LINUX_MAP_POPULATE|
                             LINUX_MAP_FIXED|LINUX_MAP_FIXED_NOREPLACE|LINUX_MAP_DENYWRITE|LINUX_MAP_STACK|
                             LINUX_MAP_NORESERVE);
  if(type==LINUX_MAP_SHARED_VALIDATE) {
    if(anonymous)return -22;
    if(unsupported)return -95;
    type=LINUX_MAP_SHARED;
  } else if(unsupported)return -22;
  if((type!=LINUX_MAP_PRIVATE && type!=LINUX_MAP_SHARED) || (anonymous && off))return -22;
  if(len>LINUX_MAP_LIMIT && (!anonymous || type!=LINUX_MAP_PRIVATE || prot))return -22;
  uint64 size=PGROUNDUP(len),base;
  if(noreplace || (flags & LINUX_MAP_FIXED)) {
    if(hint%PGSIZE || hint<linux_mmap_base(p) || hint>=SIGTRAMP || size>SIGTRAMP-hint)return -22;
    base=hint;
  } else {base=find_hole(p,size);if(!base)return -12;}
  if (noreplace) {
    uint64 end = base + size;
    // The VM transaction pins the interval table until this mmap commits.
    for (uint i = 0; i < p->mm->vma.count; i++) {
      struct linux_vma *existing = linux_vma_at(&p->mm->vma, i);
      if (existing->start >= end) break;
      if (existing->end > base) return -17;
    }
  }
  struct linux_vma v={.start=base,.end=base+size,.offset=off,.prot=prot,
    .shm=shm,.flags=type|(anonymous?LINUX_MAP_ANONYMOUS:0),
    .discarded=anonymous && type==LINUX_MAP_PRIVATE && (!prot || !(flags & LINUX_MAP_POPULATE))};
  // First fit has already proved the interval empty. For a lazy
  // mapping, neither a replacement table nor a staged root is needed
  // for an append, even when it needs one new chunk. Keep non-tail
  // insertions bounded to the existing single-chunk path.
  struct mm_context *mm = p->mm;
  struct linux_vma_table *table = &mm->vma;
  int count = table->count;
  struct linux_vma *last = count ? linux_vma_at(table, count - 1) : 0;
  int at_end = !last || last->end <= base;
  // A read-only shared ext4 mapping installs no leaves here. Transfer
  // the file and range references directly to the new descriptor.
  int lazy_file = !anonymous && !shm && type == LINUX_MAP_SHARED &&
                  prot == 1 && f && f->type == FD_EXT4_RW && f->readable && !f->writable;
  if (!(flags & (LINUX_MAP_FIXED | LINUX_MAP_FIXED_NOREPLACE)) &&
      !mm->sysv_vmas && (anonymous_discarded(&v) || lazy_file) &&
      table->count < LINUX_VMAS &&
      (at_end || (table->pages == 1 && table->count < LINUX_VMA_CHUNK))) {
    if (lazy_file) {
      int error = ext4_rw_mapping_pin(f, off, size, 0, &v.rw_mapping);
      if (error) return error;
      v.file = filedup(f);
    }
    mm_pt_lock(mm);
    int merged = !lazy_file && at_end && extend_anonymous(last, &v);
    if (!merged &&
        (vma_tail_room(table) || append_vma(table, &count, v))) {
      mm_pt_unlock(mm);
      drop_vma(&v);
      return -12;
    }
    if (lazy_file)
      __atomic_store_n(&mm->used_p3_shared, 1, __ATOMIC_RELEASE);
    mm->published_vm_bytes += size;
    if (!at_end) merge_anonymous(p);
    if (mm->sz < v.end) mm->sz = v.end;
    // First fit allocated metadata only. A future fault publishes
    // the actual leaf and performs its own invalidation.
    if (boot_info.cpu_count != 1) tlb_flush_mm_range(mm, base, size);
    mm_pt_unlock(mm);
    if (prot & 4) arch_icache_sync();
    return base;
  }
  struct linux_vma_table next,old;
  int result=alloc_vma_snapshots(p,&next,&old),held=0;
  if(result)return result;
  result=replacement_vmas(p,&next,&v);
  if(result)goto done;
  if(shm){linux_shm_set_start(shm,base);linux_shm_get(shm);}
  else if(anonymous && type==LINUX_MAP_SHARED) {
    // A SysV attachment has a nonzero shmdt address; ordinary mmap has none.
    v.shm=linux_shm_anon(size);
    if(!v.shm){result=-12;goto done;}
  }
  if(!anonymous) {
    int error=0;
    if(f->type==FD_FAT || f->type==FD_PROC)error=-95;
    else if(f->type!=FD_INODE && f->type!=FD_EXT4 && f->type!=FD_EXT4_RW &&
            f->type!=FD_MEMFD)error=-19;
    else if(!f->readable || (type==LINUX_MAP_SHARED && (prot&2) && !f->writable))error=-13;
    if(error) {result=error;goto done;}
    if (f->type == FD_MEMFD) {
      if (off > 0x7fffffffffffffffUL)
        error = -22;
      else
        error = memfd_vma_open(&v, f, p->mm);
    } else if(f->type==FD_EXT4_RW) {
      error=ext4_rw_mapping_pin(f,off,size,type==LINUX_MAP_SHARED && f->writable,
                               &v.rw_mapping);
    } else if(f->type==FD_EXT4) {
      if((f->ext4_inode.mode&0170000)!=0100000)error=-19;
      else if(type==LINUX_MAP_SHARED && (prot&2))error=-13;
    } else {
      ilock(f->ip);
      if(f->ip->type!=T_FILE)error=-19;
      else if(off>=f->ip->size || size>PGROUNDUP((uint64)f->ip->size)-off)error=-22;
      if(!error)f->ip->mmap_refs++;
      iunlock(f->ip);
    }
    if(error) {result=error;goto done;}
    v.file=filedup(f);
  }
  pagetable_t staged = 0;
  uint64 prepared = base, populated_end = base;
  // Shared writable-volume mappings publish leaves only after VMA commit.
  // MAP_POPULATE still uses the normal fault path after the transaction.
  if (!p3_shared(&v) && !anonymous_discarded(&v)) {
    staged = uvmcreate();
    if (!staged) {drop_vma(&v);result=-12;goto done;}
    result = populate(staged,&v,&prepared);
    if (result) goto fail;
    populated_end = v.end;
  }
  for(uint64 a=base;a<populated_end;a+=PGSIZE) {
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
  unmap_overlaps(p->mm, base, v.end);
  uint64 resident = 0;
  for(uint64 a=base;a<populated_end;a+=PGSIZE) {
    pte_t *src=walk(staged,a,0);
    if(src && (*src&PTE_V)) {
      pte_t *dst=walk(p->mm->root,a,0);*dst=*src;*src=0;
      resident++;
    }
  }
  p->mm->published_vm_bytes += size;
  p->mm->published_resident_pages += resident;
  commit_vmas(p, &next, base, base + size, 1, shm != 0);
  merge_anonymous(p);
  if(p3_shared(&v))
    __atomic_store_n(&p->mm->used_p3_shared,1,__ATOMIC_RELEASE);
  if(p->mm->sz<base+size)p->mm->sz=base+size;
  tlb_flush_mm_range(p->mm,base,size);
  mm_pt_unlock(p->mm);
  if (flags & LINUX_MAP_FIXED)
    linux_mlock_remove(p->mm, base, base + size);
  for(uint i=0;i<old.count;i++) {
    struct linux_vma *o=linux_vma_at(&old,i);
    if(o->end && o->start<v.end && o->end>base)
      release_shared(o,o->start>base?o->start:base,o->end<v.end?o->end:v.end);
  }
  put_vmas(&old);
  if (staged) uvmfree(staged);
  drop_vma(&v);
  if(prot&4)arch_icache_sync();
  linux_vma_table_free(&old);linux_vma_table_free(&next);
  return base;
fail:
  if(held)put_vmas(&next);
  if (staged) {
    remove_pages(staged,&v,base,prepared);
    uvmfree(staged);
  }
  uvmprune(p->mm->root);drop_vma(&v);
done:
  linux_vma_table_free(&old);linux_vma_table_free(&next);return result;
}
uint64
linux_mmap(struct proc *p,uint64 hint,uint64 len,uint64 prot,uint64 flags,uint64 fd,uint64 off)
{
  // mmap's byte offset must be aligned. For a file mapping Linux then
  // acquires the descriptor before validating length and mapping flags.
  if(off%PGSIZE)return -22;
  struct file *f=0;
  if(!(flags&LINUX_MAP_ANONYMOUS)) {
    f=fd<NOFILE?proc_fdget(p,(int)fd):0;
    if(!f)return -9;
  }
  int own=vm_begin(p);
  uint64 result=mmap_locked(p,hint,len,prot,flags,f,off,0);
  vm_end(p,own);
  if ((long)result >= 0 && (flags & LINUX_MAP_POPULATE) && prot && f &&
      (f->type == FD_MEMFD ||
       (f->type == FD_EXT4_RW && (flags & LINUX_MAP_SHARED_VALIDATE) != LINUX_MAP_PRIVATE))) {
    // The normal mmap path already populates eagerly. Materialize the two
    // lazy file-backed classes on request, stopping at the first unavailable page.
    uint access = prot & 1 ? 1 : prot & 4 ? 4 : 2;
    if (f->type == FD_MEMFD) {
      for (uint64 page = result; page < result + len; page += PGSIZE)
        if (!vmfault_access(p->mm->root, p->mm->sz, page, access)) break;
    } else {
      linux_mmap_prepare_user(p, result, len, access);
    }
  }
  if(f)fileclose(f);
  return result;
}
static int
private_anonymous_interval(const struct linux_vma *v)
{
  return v && !v->file && !v->shm && !v->memfd && !v->rw_mapping &&
         v->flags == (LINUX_MAP_ANONYMOUS | LINUX_MAP_PRIVATE);
}

// The VM transaction pins the sorted table. A private anonymous interval
// has no external references to duplicate. A hole needs one extra slot;
// only split in place when the current table page has room. All other
// cases retain transactional allocation and rollback.
static int
unmap_anonymous_range(struct proc *p, uint64 start, uint64 end)
{
  struct mm_context *mm = p->mm;
  struct linux_vma_table *t = &mm->vma;
  if (t->pages != 1 || mm->sysv_vmas) return 0;
  struct linux_vma *v = find_vma(p, start);
  if (!private_anonymous_interval(v)) return 0;
  int split = start > v->start && end < v->end;
  if (split && t->count == LINUX_VMA_CHUNK) return 0;

  uint first = v - t->page[0];
  if (end > v->end) {
    if (linux_vma_at(t, t->count - 1)->end != end) return 0;
    uint64 cursor = v->end;
    for (uint i = first + 1; i < t->count; i++) {
      struct linux_vma *next = linux_vma_at(t, i);
      if (next->start != cursor || !private_anonymous_interval(next)) return 0;
      cursor = next->end;
    }
  }

  mm_pt_lock(mm);
  if (end > v->end) {
    // All intervals have identical page ownership, even across protection
    // boundaries. Retire actual leaves once, retaining the original TLB
    // acknowledgement and the 32-page limit on outstanding references.
    uint64 removed = uvmunmap(mm->root, start, (end - start) / PGSIZE, 1);
    mm->published_vm_bytes -= end - start;
    mm->published_resident_pages -= removed;
    if (start > v->start) {
      v->end = start;
      first++;
    }
    memset(t->page[0] + first, 0, (t->count - first) * sizeof(*v));
    t->count = first;
    // Trimming a suffix cannot introduce a gap in a dense prefix.
    mm_pt_unlock(mm);
    linux_mlock_remove(mm, start, end);
    return 1;
  }

  unmap_interval(mm, v, start, end);
  t->dense = 0;
  if (split) {
    uint after = t->count - first - 1;
    if (after) memmove(v + 2, v + 1, after * sizeof(*v));
    v[1] = *v;
    v[1].offset += end - v->start;
    v[1].start = end;
    v->end = start;
    t->count++;
  } else if (start > v->start) {
    v->end = start;
  } else if (end < v->end) {
    v->offset += end - start;
    v->start = end;
  } else {
    uint n = t->count - 1 - (v - t->page[0]);
    memmove(v, v + 1, n * sizeof(*v));
    memset(t->page[0] + --t->count, 0, sizeof(*v));
  }
  mm_pt_unlock(mm);
  linux_mlock_remove(mm, start, end);
  return 1;
}

int
linux_munmap(struct proc *p,uint64 start,uint64 len)
{
  if(!len || start%PGSIZE || start>=SIGTRAMP || len>SIGTRAMP-start)return -22;
  uint64 end=start+PGROUNDUP(len);
  if(end>SIGTRAMP || start<linux_mmap_base(p))return -22;
  struct linux_vma_table next,old;
  int own=vm_begin(p);
  // Removing one whole read-only file interval needs neither a split
  // nor writeback. Keep the mapping pin until every detached leaf has
  // released its frame, then drop the file outside the page-table lock.
  struct mm_context *mm = p->mm;
  struct linux_vma_table *table = &mm->vma;
  if (!mm->sysv_vmas && table->pages == 1) {
    struct linux_vma *v = find_vma(p, start);
    if (p3_shared(v) && v->start == start && v->end == end &&
        v->prot == 1 && !v->file->writable) {
      mm_pt_lock(mm);
      struct linux_vma detached = *v;
      unmap_interval(mm, v, start, end);
      uint after = table->count - 1 - (v - table->page[0]);
      memmove(v, v + 1, after * sizeof(*v));
      memset(table->page[0] + --table->count, 0, sizeof(*v));
      mm_pt_unlock(mm);
      linux_mlock_remove(mm, start, end);
      drop_vma(&detached);
      vm_end(p, own);
      return 0;
    }
  }
  if (unmap_anonymous_range(p, start, end)) {
    vm_end(p, own);
    return 0;
  }
  int result=alloc_vma_snapshots(p,&next,&old);
  if(result) {vm_end(p,own);return result;}
  result=range_vmas(p,&next,start,end,VMA_REMOVE,0);
  if(result)goto done;
  hold_vmas(&next);
  result=flush_and_lock(p,start,end,1);
  if(result) {put_vmas(&next);goto done;}
  old=p->mm->vma;
  unmap_overlaps(p->mm, start, end);
  commit_vmas(p, &next, start, end, 1, 0);
  mm_pt_unlock(p->mm);
  linux_mlock_remove(p->mm, start, end);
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
// Only metadata changes for an untouched suffix of the final private
// anonymous VMA. PT pins the entire lookup and the descriptor append.
// Bound the number of directory walks as well as populated PTE reads.
static int
protect_lazy_tail_locked(struct mm_context *mm, uint64 start, uint64 end, uint prot)
{
  struct linux_vma_table *t = &mm->vma;
  if (!t->count || mm->sysv_vmas || t->count >= LINUX_VMAS ||
      end - start > 4UL * (PXMASK + 1) * PGSIZE)
    return 0;
  struct linux_vma *v = linux_vma_at(t, t->count - 1);
  if (v->start >= start || v->end != end || !anonymous_discarded(v) ||
      v->shm || v->prot == prot) return 0;

  uint budget = PXMASK + 1;
  for (uint64 va = start; va < end;) {
    uint count = PXMASK + 1 - PX(0, va);
    if (count > (end - va) / PGSIZE) count = (end - va) / PGSIZE;
    pte_t *pte = walk(mm->root, va, 0);
    if (pte) {
      if (count > budget) return 0;
      for (uint i = 0; i < count; i++)
        if (pte[i]) return 0;
      budget -= count;
    }
    va += count * PGSIZE;
  }
  if (vma_tail_room(t)) return 0;
  struct linux_vma tail = *v;
  tail.offset += start - tail.start;
  tail.start = start;
  tail.prot = prot;
  v->end = start;
  *linux_vma_at(t, t->count) = tail;
  t->count++;
  // The locked scan above verified that no translation changed.
  if (boot_info.cpu_count != 1) tlb_flush_mm_range(mm, start, end - start);
  return 1;
}

int
linux_mprotect(struct proc *p,uint64 start,uint64 len,uint64 prot)
{
  if(start%PGSIZE || start>=SIGTRAMP || (prot&~7UL) || len>SIGTRAMP-start)return -22;
  if(!len)return 0;
  uint64 end=start+PGROUNDUP(len);if(end>SIGTRAMP)return -22;
  struct linux_vma_table next,old;
  // On UP the PT lock masks interrupts. With no VM owner, waiters
  // or admitted users, the metadata-only split needs no second gate.
  // A miss leaves no pointer or other observation for the slow path.
  struct mm_context *mm = p->mm;
  int checked = 0, split;
  if (boot_info.cpu_count == 1) {
    mm_pt_lock(mm);
    checked = !mm->vm_busy && !mm->vm_waiters && !mm->user_gate &&
              !mm->user_waiters &&
              !__atomic_load_n(&mm->user_active, __ATOMIC_ACQUIRE);
    split = checked && protect_lazy_tail_locked(mm, start, end, prot);
    mm_pt_unlock(mm);
    if (split) return 0;
  }
  int own=vm_begin(p),executable=0;
  if (!checked) {
    mm_pt_lock(mm);
    split = protect_lazy_tail_locked(mm, start, end, prot);
    mm_pt_unlock(mm);
    if (split) {
      vm_end(p, own);
      return 0;
    }
  }
  int result=alloc_vma_snapshots(p,&next,&old);
  if(result) {vm_end(p,own);return result;}
  mm_pt_lock(p->mm);
  for(uint64 a=start;a<end;a+=PGSIZE) {
    pte_t *pte=walk(p->mm->root,a,0);
    if(!pte || !(*pte&PTE_V)) {
      struct linux_vma *v=find_vma(p,a);
      if (pte && pte_is_stack_reservation(*pte)) continue;
      if(!(v && v->memfd) && !file_eof_page(v,a) && !anonymous_discarded(v) &&
         !p3_shared(v)) {result=-12;break;}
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
    if (v->end && v->start < end && v->end > start && v->file) {
      if (v->flags == LINUX_MAP_SHARED && (prot & 2) &&
          (v->memfd ? !v->memfd->may_write : !v->file->writable)) {
        result = -13;
        goto done;
      }
    }
  }
  result=range_vmas(p,&next,start,end,VMA_PROTECT,prot);if(result)goto done;
  hold_vmas(&next);
  if(prot&2) {
    for(int i=0;i<p->mm->vma.count;i++) {
      struct linux_vma *v=linux_vma_at(&p->mm->vma,i);
      if(v->end && v->start<end && v->end>start)
        mark_shared_writable(p->mm,v,v->start>start?v->start:start,v->end<end?v->end:end);
    }
  }
  result=flush_and_lock(p,start,end,!(prot&2));
  if(result) {put_vmas(&next);goto done;}
  old=p->mm->vma;
  commit_vmas(p, &next, start, end, 0, 0);
  merge_anonymous(p);
  int perm=mapping_permissions(prot);
  for(uint64 a=start;a<end;a+=PGSIZE) {
    pte_t *pte=walk(p->mm->root,a,0);
    if (!pte) continue;
    if (pte_is_stack_reservation(*pte)) {
      *pte = PTE_NONE | perm;
      continue;
    }
    if (!(*pte & PTE_V)) continue;
    uint64 entry=pte_reprotect(*pte,perm);
    if ((perm & PTE_W) &&
        (mm_has_cow_page(p->mm, a) || private_mapping(find_vma(p, a))) &&
        page_refs((void *)pa_to_kva(PTE2PA(entry))) > 1)
      entry=pte_as_cow(entry);
    *pte=entry;
  }
  tlb_flush_mm_range(p->mm,start,end-start);
  mm_pt_unlock(p->mm);
  put_vmas(&old);
  if(executable)arch_icache_sync();
done:
  linux_vma_table_free(&old);linux_vma_table_free(&next);
  vm_end(p,own);return result;
}
int
linux_mmap_flush(struct proc *p)
{
  int own=vm_begin(p),result=flush_and_lock(p,0,SIGTRAMP,1);
  if(!result)mm_pt_unlock(p->mm);
  vm_end(p,own);return result;
}

int
linux_msync(struct proc *p, uint64 start, uint64 len, uint64 flags)
{
  const uint async = 1, invalidate = 2, sync = 4;
  if (start % PGSIZE || (flags & ~(uint64)(async | invalidate | sync)) ||
      ((flags & async) && (flags & sync)) || len > ~0UL - (PGSIZE - 1))
    return -22;
  uint64 size = PGROUNDUP(len);
  if (size > ~0UL - start) return -22;
  if (!size) return 0;
  if (start >= SIGTRAMP || size > SIGTRAMP - start) return -12;
  uint64 end = start + size;
  int result = 0, own = vm_begin(p);
  mm_pt_lock(p->mm);
  for (uint64 va = start; va < end;) {
    struct linux_vma *v = find_vma(p, va);
    if (v) {
      if ((flags & sync) && v->file && v->file->type == FD_INODE &&
          v->flags == LINUX_MAP_SHARED) {
        result = -95;
        break;
      }
      va = v->end;
      continue;
    }
    pte_t *pte = walk(p->mm->root, va, 0);
    if (!pte || !(*pte & PTE_V) || !pte_is_leaf(*pte) ||
        (!pte_is_user(*pte) && !(*pte & PTE_NONE))) {
      result = -12;
      break;
    }
    va += PGSIZE;
  }
  mm_pt_unlock(p->mm);
  // Shared aliases already reference one coherent page. INVALIDATE does not
  // turn a never-accessed range into resident pages or discard valid stores.
  if (!result && (flags & sync)) {
    for (uint i = 0; i < p->mm->vma.count; i++) {
      struct linux_vma *v = linux_vma_at(&p->mm->vma, i);
      if (p3_shared(v) && v->start < end && v->end > start) {
        uint64 lo = v->start > start ? v->start : start;
        uint64 hi = v->end < end ? v->end : end;
        result = ext4_rw_shared_sync(v->rw_mapping,v->offset+lo-v->start,
                                    v->offset+hi-v->start);
        if (result) break;
      }
    }
  }
  vm_end(p, own);
  return result;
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
    if (!v->end || !v->file || v->flags != LINUX_MAP_SHARED || !(v->prot & 2) ||
        v->rw_mapping || v->memfd)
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
    if (!v->end || !v->file || v->flags != LINUX_MAP_SHARED || !(v->prot & 2) ||
        v->rw_mapping || v->memfd)
      continue;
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
  if(last) {
    linux_mlock_clear(mm);
    release_all_vmas(p);
  }
}
int
linux_mmap_clear(struct proc *p,int writeback)
{
  int own=vm_begin(p),result=flush_and_lock(p,0,SIGTRAMP,writeback);
  if(result) {vm_end(p,own);return result;}
  detach_all_vmas(p);
  mm_pt_unlock(p->mm);
  linux_mlock_clear(p->mm);
  release_all_vmas(p);vm_end(p,own);return 0;
}
// Shrink removes even private COW pages past the new EOF. Hole punching
// removes only leaves still backed by the retired file page.
void
linux_mmap_invalidate_memfd(struct mm_context *mm, struct linux_memfd *object,
                             uint64 first, uint64 end, const char *page)
{
  mm_pt_lock(mm);
  struct tlb_gather retired;
  tlb_gather_begin(&retired, mm->root);
  for (uint i = 0; i < mm->vma.count; ++i) {
    struct linux_vma *v = linux_vma_at(&mm->vma, i);
    if (!v->memfd || v->memfd->object != object || v->detached)
      continue;
    uint64 from = v->offset > first ? v->offset : first;
    uint64 to = v->offset + v->end - v->start;
    if (to > end) to = end;
    for (uint64 off = from; off < to; off += PGSIZE) {
      uint64 va = v->start + off - v->offset;
      pte_t *pte = walk(mm->root, va, 0);
      if (!pte || !(*pte & PTE_V)) continue;
      uint64 pa = PTE2PA(*pte);
      if (page && (uint64)page != pa_to_kva(pa)) continue;
      *pte = 0;
      tlb_gather_add(&retired, va, pa, 1);
      --mm->published_resident_pages;
    }
  }
  tlb_gather_finish(&retired);
  mm_pt_unlock(mm);
}

static int
fork_memfd_page(struct mm_context *src, struct mm_context *dst,
                struct linux_vma *v, uint64 va)
{
  // The child is not runnable. Once its token is registered, holding both
  // PT locks closes the window between the object check and publishing its
  // inherited leaf. Invalidation never holds more than one PT lock.
  mm_pt_lock(dst);
  mm_pt_lock(src);
  pte_t *pte = walk(src->root, va, 0);
  int result = 0;
  if (pte && (*pte & PTE_V)) {
    uint64 offset = v->offset + va - v->start;
    char *page = (void *)pa_to_kva(PTE2PA(*pte));
    if (linux_memfd_fork_copy(v->memfd->object, offset, page)) {
      page_get(page);
      int cow = pte_can_write(*pte);
      if (cow && !pte_is_cow(*pte)) {
        *pte = pte_as_cow(*pte);
        tlb_flush_mm_users_locked(src, va, PGSIZE);
      }
      uint flags = PTE_FLAGS(*pte);
      if (mappages(dst->root, va, PGSIZE, (uint64)page, flags)) {
        kfree(page);
        result = -12;
      } else {
        if (cow) {
          pte_t *copy = walk(dst->root, va, 0);
          *copy = pte_as_cow(*copy);
        }
        ++dst->published_resident_pages;
      }
    }
  }
  mm_pt_unlock(src);
  mm_pt_unlock(dst);
  return result;
}

// The child is not runnable, but earlier memfd registrations can already
// invalidate its mappings. Use the same lock order as fork_memfd_page.
// Each group stays in one leaf table and takes at most 32 references.
// The child VMA end always describes the installed prefix for rollback.
static int
fork_readonly_run(struct mm_context *src, struct mm_context *dst,
                  struct linux_vma *child, uint64 end)
{
  uint64 va = child->end;
  uint64 limit = va + (32 - (va / PGSIZE) % 32) * PGSIZE;
  if (limit > end) limit = end;
  int result = 0;
  mm_pt_lock(dst);
  mm_pt_lock(src);
  pte_t *from = walk(src->root, va, 0);
  if (from && (*from & PTE_V) && !pte_can_write(*from)) {
    pte_t *to = walk(dst->root, va, 1);
    if (!to) {
      result = -12;
    } else {
      for (; va < limit; va += PGSIZE, from++, to++) {
        pte_t entry = *from;
        if (!(entry & PTE_V) || pte_can_write(entry)) break;
        if (*to) panic("private file child remap");
        page_get((void *)pa_to_kva(PTE2PA(entry)));
        *to = pte_leaf(PTE2PA(entry), PTE_FLAGS(entry));
      }
      child->end = va;
      result = 1;
    }
  }
  mm_pt_unlock(src);
  mm_pt_unlock(dst);
  return result;
}

int
linux_mmap_fork(struct proc *src,struct proc *dst)
{
  int own=vm_begin(src),result=-1;
  struct linux_vma_table table;
  if(linux_vma_table_alloc(&table,src->mm->vma.count))goto fail;
  linux_vma_table_free(&dst->mm->vma);dst->mm->vma=table;
  for(uint i=0;i<src->mm->vma.count;i++) {
    struct linux_vma *v=linux_vma_at(&src->mm->vma,i);
    if(!v->end || (v->fork_flags & VMA_SKIP_CHILD))continue;
    struct linux_vma copy = *v;
    if (v->memfd) {
      if (memfd_vma_open(&copy, copy.file, dst->mm)) goto fail;
      filedup(copy.file);
    } else
      hold_vma(&copy);
    mm_pt_lock(dst->mm);
    struct linux_vma *child=linux_vma_at(&dst->mm->vma,dst->mm->vma.count++);
    *child = copy;
    mm_pt_unlock(dst->mm);
    if (v->memfd) {
      // Inherited shared and clean private pages can fault from the live
      // object. Only already-private data needs a child leaf.
      if (memfd_private(v)) {
        for (uint64 va = v->start; va < v->end; va += PGSIZE)
          if (fork_memfd_page(src->mm, dst->mm, v, va)) goto fail;
      }
      continue;
    }
    if (v->fork_flags & VMA_WIPE_CHILD) {
      // Keep the interval and fork policy, but let the child's first access
      // fault in anonymous zero pages instead of copying parent leaves.
      child->discarded=1;
      continue;
    }
    child->end=child->start;
    if(p3_shared(v))dst->mm->used_p3_shared=1;
    // A private file page with no write permission can keep its current
    // frame. A later writable mprotect uses the frame count to install COW.
    int inherit = v->file && private_mapping(v) && !(v->prot & 2) &&
                  __atomic_load_n(&src->mm->live, __ATOMIC_ACQUIRE) == 1;
    while (child->end < v->end) {
      if (inherit) {
        int copied = fork_readonly_run(src->mm, dst->mm, child, v->end);
        if (copied < 0) goto fail;
        if (copied) continue;
      }
      uint64 va = child->end;
      mm_pt_lock(src->mm);
      pte_t *pte=walk(src->mm->root,va,0);
      int present=pte && (*pte&PTE_V);
      if (!present && boot_info.cpu_count == 1 && (!pte || !*pte) &&
          anonymous_discarded(v)) {
        // A missing leaf array is empty through its boundary. In a
        // populated array, bound the scan and stop at any nonzero PTE.
        uint count = leaf_span_pages(va, v->end);
        if (pte) {
          uint run = 1;
          while (run < count && run < 64 && pte[run] == 0) ++run;
          count = run;
        }
        mm_pt_unlock(src->mm);
        child->end += count * PGSIZE;
        continue;
      }
      uint flags=present?PTE_FLAGS(*pte):0;
      char *page = 0;
      mm_pt_unlock(src->mm);
      if(!present) {
        if(!file_eof_page(v,va) && !anonymous_discarded(v) && !p3_shared(v))
          panic("mmap fork missing page");
        child->end+=PGSIZE;continue;
      }
      int share=v->shm || (v->file && v->flags==LINUX_MAP_SHARED);
      if(v->shm)page=linux_shm_page(v->shm,v->offset+va-v->start);
      else if(share) {
        int error=-12;
        page=file_shared_get(v,v->offset+va-v->start,0,&error);
      } else {
        page=kalloc();
        if(page) {
          mm_pt_lock(src->mm);pte=walk(src->mm->root,va,0);
          memmove(page,(void *)pa_to_kva(PTE2PA(*pte)),PGSIZE);
          mm_pt_unlock(src->mm);
        }
      }
      if(!page)goto fail;
      mm_pt_lock(dst->mm);
      int installed = !mappages(dst->mm->root,va,PGSIZE,(uint64)page,flags);
      mm_pt_unlock(dst->mm);
      if(!installed) {
        if(share && !v->shm)file_shared_put(v,v->offset+va-v->start);
        else if(!share)kfree(page);
        goto fail;
      }
      child->end+=PGSIZE;
    }
  }
  if (src->mm->sysv_vmas)
    dst->mm->sysv_vmas = linux_shm_vmas(0, &dst->mm->vma, 0, 0, 0, proc_tgid(src));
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
  pages += __atomic_load_n(&ro_shared.pages, __ATOMIC_ACQUIRE);
  return pages + ext4_rw_shared_pages();
}


uint64
linux_shm_map(struct proc *p, struct linux_shm_attachment *shm,
              uint64 address, uint64 size, uint prot, int remap)
{
  uint64 flags = LINUX_MAP_SHARED | LINUX_MAP_ANONYMOUS;
  if (address) flags |= remap ? LINUX_MAP_FIXED : LINUX_MAP_FIXED_NOREPLACE;
  int own = vm_begin(p);
  uint64 result = mmap_locked(p, address, size, prot, flags, 0, 0, shm);
  vm_end(p, own);
  // Linux shmat reports occupied user ranges as EINVAL.
  return result == (uint64)-17 ? -22 : result;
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
  commit_vmas(p, &next, 0, 0, 0, 0);
  mm_pt_unlock(p->mm);
  for (uint i = 0; i < old.count; i++) {
    v = linux_vma_at(&old, i);
    if (v->shm == target)
      linux_mlock_remove(p->mm, v->start, v->end);
  }
  put_vmas(&old);linux_vma_table_free(&old);linux_vma_table_free(&next);
  vm_end(p,own);return 0;
}
