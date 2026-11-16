#include "types.h"
#include "param.h"
#include "arch.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "linux_mmap.h"
#include "sleeplock.h"
#include "fs.h"
#include "file.h"
#include "stat.h"

#define SHARED_PAGES 128
#ifdef XV6_MMAP_FAULT_COUNT
// Private integration builds may fail a bounded number of shared-file flushes
// to verify rollback and reuse. This behavior does not exist in product builds.
#ifdef XV6_MMAP_FAULT_REPEAT
static int shared_flush_attempt;
#else
static int shared_flush_failures_left = XV6_MMAP_FAULT_COUNT;
#endif
static int
inject_shared_flush_failure(void)
{
#ifdef XV6_MMAP_FAULT_REPEAT
  // Pair one injected exec failure with one successful cleanup writeback.
  return (__atomic_fetch_add(&shared_flush_attempt, 1, __ATOMIC_ACQ_REL) & 1) == 0;
#else
  int remaining = __atomic_load_n(&shared_flush_failures_left, __ATOMIC_ACQUIRE);
  while (remaining > 0) {
    if (__atomic_compare_exchange_n(&shared_flush_failures_left, &remaining,
                                    remaining - 1, 0, __ATOMIC_ACQ_REL,
                                    __ATOMIC_ACQUIRE))
      return 1;
  }
  return 0;
#endif
}
#endif
static struct {
  struct spinlock lock; // index/slot reservation only; never held over I/O
  struct shared_page {
    struct inode *ip;
    uint offset, refs;
    char *data;
  } page[SHARED_PAGES];
} shared;

void
linux_mmap_init(void)
{
  initlock(&shared.lock, "mmap index");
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
shared_get(struct inode *ip, uint off)
{
  struct shared_page *s = cached(ip, off);
  if (s) {
    if (!s->data || !s->refs) panic("mmap shared reservation");
    s->refs++;
    return s->data;
  }
  acquire(&shared.lock);
  for (int i = 0; i < SHARED_PAGES; i++)
    if (!shared.page[i].ip) {
      s = &shared.page[i];
      *s = (struct shared_page){ip, off, 1, 0};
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

static void
hold_file(struct linux_vma *v)
{
  if (!v->file) return;
  filedup(v->file);
  if (v->file->type == FD_INODE) {
    ilock(v->file->ip);
    v->file->ip->mmap_refs++;
    iunlock(v->file->ip);
  }
}

static void
drop_file(struct linux_vma *v)
{
  if (!v->file) return;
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
  if (!v->file || v->flags != LINUX_MAP_SHARED || !(v->prot & 2)) return 0;
#ifdef XV6_MMAP_FAULT_COUNT
  if (inject_shared_flush_failure())
    return -5;
#endif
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
  int shared_file = v->file && v->flags == LINUX_MAP_SHARED;
  uvmunmap(root, lo, (hi - lo) / PGSIZE, !shared_file);
  // uvmunmap has completed TLB invalidation; the last reference may now free.
  if (shared_file) {
    ilock(v->file->ip);
    for (uint64 a = lo; a < hi; a += PGSIZE)
      shared_put(v->file->ip, v->offset + a - v->start);
    iunlock(v->file->ip);
  }
}

static struct linux_vma *
find_vma(struct proc *p, uint64 va)
{
  for (int i = 0; i < LINUX_VMAS; i++)
    if (p->mm->vma[i].end && va >= p->mm->vma[i].start && va < p->mm->vma[i].end)
      return &p->mm->vma[i];
  return 0;
}

// Implement the observable MADV_DONTNEED contract for private anonymous
// mappings. This VM currently populates mappings eagerly, so retain each PTE
// but discard its contents; future reads observe zero-filled anonymous memory.
int
linux_madvise(struct proc *p, uint64 addr, uint64 len, int advice)
{
  if (advice != 4 || !len || addr >= SIGTRAMP || len > SIGTRAMP - addr)
    return -22;
  uint64 lo = PGROUNDDOWN(addr), end = PGROUNDUP(addr + len);
  if (end < addr || end > SIGTRAMP) return -22;
  for (uint64 va = lo; va < end; va += PGSIZE) {
    struct linux_vma *v = find_vma(p, va);
    if (!v || v->flags != (LINUX_MAP_PRIVATE | LINUX_MAP_ANONYMOUS))
      return -12;
    pte_t *pte = walk(p->mm->root, va, 0);
    if (!pte || !(*pte & PTE_V) || !(*pte & PTE_U) || !pte_is_leaf(*pte))
      return -12;
  }
  for (uint64 va = lo; va < end; va += PGSIZE) {
    pte_t *pte = walk(p->mm->root, va, 0);
    memset((void *)pa_to_kva(PTE2PA(*pte)), 0, PGSIZE);
  }
  return 0;
}

// ext4 is immutable in this kernel. Whole pages after its EOF are a virtual
// mapping without a resident page; the partial final page is zero-filled.
static int
file_eof_page(struct linux_vma *v, uint64 va)
{
  return v && v->file && v->file->type == FD_EXT4 &&
    v->offset + va - v->start >= PGROUNDUP(v->file->ext4_inode.size);
}

int
linux_mmap_fault_signal(struct proc *p, uint64 va, uint access)
{
  struct linux_vma *v = find_vma(p, va);
  if (!v) return 0;
  if (!(v->prot & access)) return 11; // SEGV_ACCERR precedes an EOF fault.
  return file_eof_page(v, PGROUNDDOWN(va)) ? 7 : 11;
}

uint64
linux_mmap_hole_pages(struct proc *p)
{
  uint64 pages = 0;
  for (int i = 0; i < LINUX_VMAS; i++) {
    struct linux_vma *v = &p->mm->vma[i];
    if (!v->end || !v->file || v->file->type != FD_EXT4) continue;
    uint64 last = PGROUNDUP(v->file->ext4_inode.size), length = v->end - v->start;
    uint64 backed = v->offset < last ? last - v->offset : 0;
    if (backed < length) pages += (length - backed) / PGSIZE;
  }
  return pages;
}

uint64
linux_mmap_base(struct proc *p)
{
  return PGROUNDUP(p->mm->linux_brk_min + LINUX_BRK_LIMIT);
}

static int
free_slot(struct proc *p)
{
  for (int i = 0; i < LINUX_VMAS; i++)
    if (!p->mm->vma[i].end) return i;
  return -1;
}

// First fit in the mmap arena. The ELF/stack and brk reservation stay below it.
static uint64
find_hole(struct proc *p, uint64 length)
{
  uint64 base = linux_mmap_base(p);
  for (;;) {
    if (base >= SIGTRAMP || length > SIGTRAMP - base) return 0;
    uint64 next = base;
    for (int i = 0; i < LINUX_VMAS; i++) {
      struct linux_vma *v = &p->mm->vma[i];
      if (v->end && base < v->end && base + length > v->start && next < v->end)
        next = v->end;
    }
    if (next == base) return base;
    base = next;
  }
}

static void
merge_anonymous(struct proc *p)
{
  for (int i = 0; i < LINUX_VMAS; i++) {
    struct linux_vma *a = &p->mm->vma[i];
    if (!a->end || a->file) continue;
    for (int j = 0; j < LINUX_VMAS; j++) {
      struct linux_vma *b = &p->mm->vma[j];
      if (i != j && b->end && !b->file && a->end == b->start &&
          a->prot == b->prot && a->flags == b->flags) {
        a->end = b->end;
        memset(b, 0, sizeof(*b));
        j = -1;
      }
    }
  }
}

static int
append_vma(struct linux_vma *next, int *count, struct linux_vma v)
{
  if (*count == LINUX_VMAS) return -12;
  next[(*count)++] = v;
  return 0;
}

// Build the final interval table before touching old mappings. Entries borrow
// their references until commit, so a capacity failure changes no ownership.
static int
replacement_vmas(struct proc *p, struct linux_vma *next, struct linux_vma *new)
{
  int count = 0;
  memset(next, 0, LINUX_VMAS * sizeof(*next));
  for (int i = 0; i < LINUX_VMAS; i++) {
    struct linux_vma old = p->mm->vma[i];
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
  char *scratch = 0;
  int result = -12;
  if (f && f->type == FD_EXT4 && !(scratch = kalloc())) return -12;
  int perm = PTE_R | ((v->prot & 2) ? PTE_W : 0) | ((v->prot & 4) ? PTE_X : 0);
  perm |= v->prot ? PTE_U : PTE_NONE;
  for (uint64 a = v->start; a < v->end; a += PGSIZE) {
    uint64 off = v->offset + a - v->start;
    if (file_eof_page(v, a)) {
      *prepared = a + PGSIZE;
      continue;
    }
    char *page;
    if (f && v->flags == LINUX_MAP_SHARED) {
      ilock(f->ip);
      page = shared_get(f->ip, off);
      iunlock(f->ip);
    } else {
      page = kalloc();
      if (page) {
        memset(page, 0, PGSIZE);
        if (f) {
          uint n, actual = 0;
          int rc;
          if (f->type == FD_EXT4) {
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
        ilock(f->ip); shared_put(f->ip, off); iunlock(f->ip);
      } else kfree(page);
      goto done;
    }
    *prepared = a + PGSIZE;
  }
  result = 0;
done:
  if (scratch) kfree(scratch);
  return result;
}

uint64
linux_mmap(struct proc *p, uint64 hint, uint64 len, uint64 prot,
           uint64 flags, uint64 fd, uint64 off)
{
  if (!len || len > LINUX_MAP_LIMIT || (prot & ~7UL) || off % PGSIZE ||
      off > ~0UL - PGROUNDUP(len))
    return -22;
  if (prot && !(prot & 1)) return -95;
  if (flags & ~(LINUX_MAP_PRIVATE | LINUX_MAP_SHARED | LINUX_MAP_ANONYMOUS |
                LINUX_MAP_FIXED | LINUX_MAP_DENYWRITE)) return -22;
  uint type = flags & (LINUX_MAP_PRIVATE | LINUX_MAP_SHARED);
  int anonymous = flags & LINUX_MAP_ANONYMOUS;
  int fixed = flags & LINUX_MAP_FIXED;
  if ((type != LINUX_MAP_PRIVATE && type != LINUX_MAP_SHARED) ||
      (anonymous && type != LINUX_MAP_PRIVATE) ||
      (anonymous && (fd != ~0UL || off))) return -22;
  uint64 size = PGROUNDUP(len), base;
  if (fixed) {
    if (hint % PGSIZE || hint < linux_mmap_base(p) || hint >= SIGTRAMP ||
        size > SIGTRAMP - hint) return -22;
    base = hint;
  } else {
    // Linux permits ignoring a non-fixed hint.
    base = find_hole(p, size);
    if (!base) return -12;
  }
  // FIXED/DENYWRITE are request controls, not persistent sharing semantics.
  struct linux_vma v = {base, base + size, off, 0, prot,
                        type | (anonymous ? LINUX_MAP_ANONYMOUS : 0)};
  struct linux_vma next[LINUX_VMAS];
  int result = replacement_vmas(p, next, &v);
  if (result) return result;
  if (!anonymous) {
    struct file *f = fd < NOFILE ? proc_fdget(p, (int)fd) : 0;
    if (!f) return -9;
    int error = 0;
    if (f->type == FD_FAT || f->type == FD_PROC) error = -95;
    else if (f->type != FD_INODE && f->type != FD_EXT4) error = -19;
    else if (!f->readable || (type == LINUX_MAP_SHARED && (prot & 2) && !f->writable))
      error = -13;
    if (error) { fileclose(f); return error; }
    if (f->type == FD_EXT4) {
      if ((f->ext4_inode.mode & 0170000) != 0100000) error = -19;
      else if (type != LINUX_MAP_PRIVATE) error = -95;
      if (error) { fileclose(f); return error; }
      v.file = f; // The descriptor reference becomes the VMA's reference.
    } else {
      ilock(f->ip);
      if (f->ip->type != T_FILE) error = -19;
      // Native writable files retain the existing no-mapped-truncation model.
      else if (off >= f->ip->size || size > PGROUNDUP((uint64)f->ip->size) - off)
        error = -22;
      if (!error) f->ip->mmap_refs++;
      iunlock(f->ip);
      if (error) { fileclose(f); return error; }
      v.file = f;
    }
  }
  // Staging owns every new physical/shared-page reference until commit. No old
  // PTE is removed on file I/O, physical allocation or interval-table failure.
  pagetable_t staged = uvmcreate();
  uint64 prepared = base;
  if (!staged) { drop_file(&v); return -12; }
  result = populate(staged, &v, &prepared);
  if (result) goto fail;
  for (uint64 a = base; a < v.end; a += PGSIZE) {
    pte_t *src = walk(staged, a, 0);
    if (src && (*src & PTE_V) && !walk(p->mm->root, a, 1)) {
      result = -12; goto fail;
    }
  }
  for (int i = 0; i < LINUX_VMAS; i++) {
    struct linux_vma *old = &p->mm->vma[i];
    if (!old->end || old->start >= v.end || old->end <= base) continue;
    if (flush_range(old, old->start > base ? old->start : base,
                         old->end < v.end ? old->end : v.end)) {
      result = -5; goto fail;
    }
  }

  // All fallible work is finished. Acquire final fragment references, revoke
  // old PTEs and finish TLB invalidation before dropping old page references.
  // The unshared mm has no user peer while file operations sleep.
  if (replacement_vmas(p, next, &v)) panic("mmap changed interval table");
  for (int i = 0; i < LINUX_VMAS; i++) if (next[i].end) hold_file(&next[i]);
  for (int i = 0; i < LINUX_VMAS; i++) {
    struct linux_vma *old = &p->mm->vma[i];
    if (!old->end) continue;
    if (old->start < v.end && old->end > base)
      remove_pages(p->mm->root, old, old->start > base ? old->start : base,
                                    old->end < v.end ? old->end : v.end);
    drop_file(old);
  }
  for (uint64 a = base; a < v.end; a += PGSIZE) {
    pte_t *src = walk(staged, a, 0);
    if (src && (*src & PTE_V)) {
      pte_t *dst = walk(p->mm->root, a, 0);
      *dst = *src;
      *src = 0;
    }
  }
  memmove(p->mm->vma, next, sizeof(next));
  uvmfree(staged, 0);
  drop_file(&v);
  if (p->mm->sz < base + size) p->mm->sz = base + size;
  merge_anonymous(p);
  // Also flush cached invalid translations for newly installed/EOF pages.
  tlb_flush_mm_range(p->mm, base, size);
  if (prot & 4) arch_icache_sync();
  return base;
fail:
  remove_pages(staged, &v, base, prepared);
  uvmfree(staged, 0);
  uvmprune(p->mm->root);
  drop_file(&v);
  return result;
}

int
linux_munmap(struct proc *p, uint64 start, uint64 len)
{
  if (!len || start % PGSIZE || start >= SIGTRAMP ||
      len > SIGTRAMP - start) return -22;
  uint64 end = start + PGROUNDUP(len);
  if (end > SIGTRAMP || start < linux_mmap_base(p)) return -22;
  // At most one interval can straddle both boundaries. Reserve its extra slot
  // before any PTE is changed, so an exhausted table leaves the mapping intact.
  for (int i = 0; i < LINUX_VMAS; i++) {
    struct linux_vma *v = &p->mm->vma[i];
    if (v->end && v->start < start && v->end > end && free_slot(p) < 0)
      return -12;
  }
  for (int i = 0; i < LINUX_VMAS; i++) {
    struct linux_vma *v = &p->mm->vma[i];
    if (!v->end || v->start >= end || v->end <= start) continue;
    if (flush_range(v, v->start > start ? v->start : start,
                       v->end < end ? v->end : end)) return -5;
  }
  for (int i = 0; i < LINUX_VMAS; i++) {
    struct linux_vma *v = &p->mm->vma[i];
    if (!v->end || v->start >= end || v->end <= start) continue;
    uint64 lo = v->start > start ? v->start : start;
    uint64 hi = v->end < end ? v->end : end;
    remove_pages(p->mm->root, v, lo, hi);
    if (lo == v->start && hi == v->end) { drop_file(v); memset(v, 0, sizeof(*v)); }
    else if (lo == v->start) { v->offset += hi - v->start; v->start = hi; }
    else if (hi == v->end) v->end = lo;
    else {
      struct linux_vma *tail = &p->mm->vma[free_slot(p)];
      *tail = *v;
      hold_file(tail);
      tail->offset += hi - v->start;
      tail->start = hi;
      v->end = lo;
    }
  }
  return 0;
}

int
linux_mprotect(struct proc *p, uint64 start, uint64 len, uint64 prot)
{
  if (start % PGSIZE || start >= SIGTRAMP || (prot & ~7UL) ||
      len > SIGTRAMP - start) return -22;
  // The current subset supports NONE or combinations containing READ.
  if (prot && !(prot & 1)) return -95;
  if (!len) return 0;
  uint64 end = start + PGROUNDUP(len);
  if (end > SIGTRAMP) return -22;

  // This mm has no CLONE_VM peer. Its PTEs and VMAs stay stable over the
  // preflight and any sleeping file operations; do not hold a spinlock here.
  int executable = 0;
  for (uint64 a = start; a < end; a += PGSIZE) {
    pte_t *pte = walk(p->mm->root, a, 0);
    if (!pte || !(*pte & PTE_V)) {
      if (!file_eof_page(find_vma(p, a), a)) return -12;
      continue;
    }
    if (!pte_is_leaf(*pte) || (!pte_is_user(*pte) && !(*pte & PTE_NONE)))
      return -12; // An ordinary stack guard has no restorable NONE marker.
    if ((prot & 4) && !(*pte & PTE_X)) executable = 1;
  }
  int slots = 0, needed = 0;
  for (int i = 0; i < LINUX_VMAS; i++) {
    struct linux_vma *v = &p->mm->vma[i];
    if (!v->end) { slots++; continue; }
    if (v->start >= end || v->end <= start) continue;
    if (v->file && v->flags == LINUX_MAP_SHARED && (prot & 2) &&
        !v->file->writable) return -13;
    if (v->prot != prot)
      needed += (v->start < start) + (v->end > end);
  }
  if (needed > slots) return -12;

  // flush_range tests the old WRITE permission. Complete every potentially
  // failing writeback before changing any PTE, VMA or mapping reference.
  for (int i = 0; i < LINUX_VMAS; i++) {
    struct linux_vma *v = &p->mm->vma[i];
    if (!v->end || v->start >= end || v->end <= start || !(v->prot & 2) ||
        (prot & 2)) continue;
    if (flush_range(v, v->start > start ? v->start : start,
                       v->end < end ? v->end : end)) return -5;
  }

  // No fallible operation remains. Each additional file fragment owns a file
  // reference; splitting does not add or remove physical-page references.
  for (int i = 0; i < LINUX_VMAS; i++) {
    struct linux_vma *v = &p->mm->vma[i];
    if (!v->end || v->start >= end || v->end <= start || v->prot == prot)
      continue;
    struct linux_vma old = *v;
    uint64 lo = old.start > start ? old.start : start;
    uint64 hi = old.end < end ? old.end : end;
    if (old.start < lo) {
      struct linux_vma head = old;
      head.end = lo;
      hold_file(&head);
      p->mm->vma[free_slot(p)] = head;
    }
    if (old.end > hi) {
      struct linux_vma tail = old;
      tail.start = hi;
      tail.offset += hi - old.start;
      hold_file(&tail);
      p->mm->vma[free_slot(p)] = tail;
    }
    v->offset += lo - old.start;
    v->start = lo;
    v->end = hi;
    v->prot = prot;
  }
  merge_anonymous(p);

  int perm = ((prot & 1) ? PTE_R : 0) | ((prot & 2) ? PTE_W : 0) |
    ((prot & 4) ? PTE_X : 0);
  for (uint64 a = start; a < end; a += PGSIZE) {
    pte_t *pte = walk(p->mm->root, a, 0);
    if (pte && (*pte & PTE_V)) *pte = pte_reprotect(*pte, perm);
  }
  // Publish a new generation so a later migration also discards old permissions.
  tlb_flush_mm_range(p->mm, start, end - start);
  if (executable) arch_icache_sync();
  return 0;
}

int
linux_mmap_writeback(struct proc *p)
{
  for (int i = 0; i < LINUX_VMAS; i++) {
    struct linux_vma *v = &p->mm->vma[i];
    if (v->end && flush_range(v, v->start, v->end)) return -5;
  }
  return 0;
}

int
linux_mmap_clear(struct proc *p, int writeback)
{
  if (writeback && linux_mmap_writeback(p) < 0) return -5;
  for (int i = 0; i < LINUX_VMAS; i++) {
    struct linux_vma *v = &p->mm->vma[i];
    if (!v->end) continue;
    remove_pages(p->mm->root, v, v->start, v->end);
    drop_file(v);
    memset(v, 0, sizeof(*v));
  }
  return 0;
}

int
linux_mmap_fork(struct proc *src, struct proc *dst)
{
  for (int i = 0; i < LINUX_VMAS; i++) {
    struct linux_vma *v = &src->mm->vma[i], *child = &dst->mm->vma[i];
    if (!v->end) continue;
    *child = *v;
    hold_file(child);
    child->end = child->start;
    for (uint64 va = v->start; va < v->end; va += PGSIZE) {
      pte_t *pte = walk(src->mm->root, va, 0);
      if (!pte || !(*pte & PTE_V)) {
        if (!file_eof_page(v, va)) panic("mmap fork missing page");
        child->end += PGSIZE;
        continue;
      }
      int share = v->file && v->flags == LINUX_MAP_SHARED;
      char *page;
      if (share) {
        ilock(v->file->ip);
        page = shared_get(v->file->ip, v->offset + va - v->start);
        iunlock(v->file->ip);
      } else page = kalloc();
      if (!page) goto fail;
      if (!share) memmove(page, (void *)pa_to_kva(PTE2PA(*pte)), PGSIZE);
      if (mappages(dst->mm->root, va, PGSIZE, (uint64)page, PTE_FLAGS(*pte))) {
        if (share) {
          ilock(v->file->ip);
          shared_put(v->file->ip, v->offset + va - v->start);
          iunlock(v->file->ip);
        } else kfree(page);
        goto fail;
      }
      child->end += PGSIZE;
    }
  }
  return 0;
fail:
  linux_mmap_clear(dst, 0);
  return -1;
}

uint linux_cached_pages(void)
{
  uint pages = 0;
  acquire(&shared.lock);
  for (uint i = 0; i < SHARED_PAGES; i++) if (shared.page[i].data) pages++;
  release(&shared.lock);
  return pages;
}
