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
  ilock(v->file->ip);
  v->file->ip->mmap_refs++;
  iunlock(v->file->ip);
}

static void
drop_file(struct linux_vma *v)
{
  if (!v->file) return;
  ilock(v->file->ip);
  if (!v->file->ip->mmap_refs) panic("mmap inode reference");
  v->file->ip->mmap_refs--;
  iunlock(v->file->ip);
  fileclose(v->file);
}

// Flush before removing any PTE. An I/O failure leaves all VMA/PTEs intact.
// A read-only mapping cannot dirty pages; writable peers flush their own refs.
static int
flush_range(struct linux_vma *v, uint64 start, uint64 end)
{
  if (!v->file || v->flags != LINUX_MAP_SHARED || !(v->prot & 2)) return 0;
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
remove_pages(struct proc *p, struct linux_vma *v, uint64 lo, uint64 hi)
{
  int shared_file = v->file && v->flags == LINUX_MAP_SHARED;
  uvmunmap(p->pagetable, lo, (hi - lo) / PGSIZE, !shared_file);
  // uvmunmap has completed TLB invalidation; the last reference may now free.
  if (shared_file) {
    ilock(v->file->ip);
    for (uint64 a = lo; a < hi; a += PGSIZE)
      shared_put(v->file->ip, v->offset + a - v->start);
    iunlock(v->file->ip);
  }
}

uint64
linux_mmap_base(struct proc *p)
{
  return PGROUNDUP(p->linux_brk_min + LINUX_BRK_LIMIT);
}

static int
free_slot(struct proc *p)
{
  for (int i = 0; i < LINUX_VMAS; i++)
    if (!p->vma[i].end) return i;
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
      struct linux_vma *v = &p->vma[i];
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
    struct linux_vma *a = &p->vma[i];
    if (!a->end || a->file) continue;
    for (int j = 0; j < LINUX_VMAS; j++) {
      struct linux_vma *b = &p->vma[j];
      if (i != j && b->end && !b->file && a->end == b->start &&
          a->prot == b->prot && a->flags == b->flags) {
        a->end = b->end;
        memset(b, 0, sizeof(*b));
        j = -1;
      }
    }
  }
}

uint64
linux_mmap(struct proc *p, uint64 hint, uint64 len, uint64 prot,
           uint64 flags, uint64 fd, uint64 off)
{
  if (!len || len > LINUX_MAP_LIMIT || (prot & ~7UL) || off % PGSIZE)
    return -22;
  int anonymous = flags & LINUX_MAP_ANONYMOUS;
  if ((flags != (LINUX_MAP_PRIVATE | LINUX_MAP_ANONYMOUS) &&
       flags != LINUX_MAP_PRIVATE && flags != LINUX_MAP_SHARED) ||
      (anonymous && (fd != ~0UL || off))) return -22;
  if (!(prot & 1)) return -95;
  // A non-fixed hint may be ignored; never overwrite an existing mapping.
  (void)hint;
  int slot = free_slot(p);
  uint64 size = PGROUNDUP(len), base = find_hole(p, size);
  if (slot < 0 || !base) return -12;
  struct linux_vma v = {base, base, off, 0, prot, flags};
  if (!anonymous) {
    if (fd >= NOFILE || !p->ofile[fd]) return -9;
    struct file *f = p->ofile[fd];
    if (f->type == FD_FAT || f->type == FD_PROC) return -95;
    if (f->type != FD_INODE) return -19;
    if (!f->readable || (flags == LINUX_MAP_SHARED && (prot & 2) && !f->writable))
      return -13;
    ilock(f->ip);
    if (f->ip->type != T_FILE) { iunlock(f->ip); return -19; }
    // No SIGBUS support yet: reject mappings beyond the last file page.
    if (off >= f->ip->size || size > PGROUNDUP((uint64)f->ip->size) - off) {
      iunlock(f->ip); return -22;
    }
    v.file = filedup(f);
    f->ip->mmap_refs++;
    iunlock(f->ip);
  }
  int perm = PTE_R | PTE_U | ((prot & 2) ? PTE_W : 0) | ((prot & 4) ? PTE_X : 0);
  for (uint64 a = base; a < base + size; a += PGSIZE) {
    char *page;
    if (v.file && flags == LINUX_MAP_SHARED) {
      ilock(v.file->ip);
      page = shared_get(v.file->ip, off + a - base);
      iunlock(v.file->ip);
    } else {
      page = kalloc();
      if (page) {
        memset(page, 0, PGSIZE);
        if (v.file) {
          ilock(v.file->ip);
          uint foff = off + a - base, n = v.file->ip->size - foff;
          if (n > PGSIZE) n = PGSIZE;
          int rc = readi(v.file->ip, 0, (uint64)page, foff, n);
          iunlock(v.file->ip);
          if (rc != n) { kfree(page); page = 0; }
        }
      }
    }
    if (!page) goto fail;
    if (mappages(p->pagetable, a, PGSIZE, (uint64)page, perm)) {
      if (v.file && flags == LINUX_MAP_SHARED) {
        ilock(v.file->ip); shared_put(v.file->ip, off + a - base); iunlock(v.file->ip);
      } else kfree(page);
      goto fail;
    }
    v.end += PGSIZE;
  }
  p->vma[slot] = v;
  if (p->sz < base + size) p->sz = base + size;
  merge_anonymous(p);
  if (prot & 4) arch_icache_sync();
  return base;
fail:
  remove_pages(p, &v, v.start, v.end);
  drop_file(&v);
  return -12;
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
    struct linux_vma *v = &p->vma[i];
    if (v->end && v->start < start && v->end > end && free_slot(p) < 0)
      return -12;
  }
  for (int i = 0; i < LINUX_VMAS; i++) {
    struct linux_vma *v = &p->vma[i];
    if (!v->end || v->start >= end || v->end <= start) continue;
    if (flush_range(v, v->start > start ? v->start : start,
                       v->end < end ? v->end : end)) return -5;
  }
  for (int i = 0; i < LINUX_VMAS; i++) {
    struct linux_vma *v = &p->vma[i];
    if (!v->end || v->start >= end || v->end <= start) continue;
    uint64 lo = v->start > start ? v->start : start;
    uint64 hi = v->end < end ? v->end : end;
    remove_pages(p, v, lo, hi);
    if (lo == v->start && hi == v->end) { drop_file(v); memset(v, 0, sizeof(*v)); }
    else if (lo == v->start) { v->offset += hi - v->start; v->start = hi; }
    else if (hi == v->end) v->end = lo;
    else {
      struct linux_vma *tail = &p->vma[free_slot(p)];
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
  // Keeping R avoids unsupported PROT_NONE and execute-only copyin semantics.
  if (!(prot & 1)) return -95;
  if (!len) return 0;
  uint64 end = start + PGROUNDUP(len);
  if (end > SIGTRAMP) return -22;

  // This mm has no CLONE_VM peer. Its PTEs and VMAs stay stable over the
  // preflight and any sleeping file operations; do not hold a spinlock here.
  int executable = 0;
  for (uint64 a = start; a < end; a += PGSIZE) {
    pte_t *pte = walk(p->pagetable, a, 0);
    if (!pte || !(*pte & PTE_V) || !pte_is_leaf(*pte) || !pte_is_user(*pte))
      return -12;
    if ((prot & 4) && !(*pte & PTE_X)) executable = 1;
  }
  int slots = 0, needed = 0;
  for (int i = 0; i < LINUX_VMAS; i++) {
    struct linux_vma *v = &p->vma[i];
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
    struct linux_vma *v = &p->vma[i];
    if (!v->end || v->start >= end || v->end <= start || !(v->prot & 2) ||
        (prot & 2)) continue;
    if (flush_range(v, v->start > start ? v->start : start,
                       v->end < end ? v->end : end)) return -5;
  }

  // No fallible operation remains. Each additional file fragment owns a file
  // reference; splitting does not add or remove physical-page references.
  for (int i = 0; i < LINUX_VMAS; i++) {
    struct linux_vma *v = &p->vma[i];
    if (!v->end || v->start >= end || v->end <= start || v->prot == prot)
      continue;
    struct linux_vma old = *v;
    uint64 lo = old.start > start ? old.start : start;
    uint64 hi = old.end < end ? old.end : end;
    if (old.start < lo) {
      struct linux_vma head = old;
      head.end = lo;
      hold_file(&head);
      p->vma[free_slot(p)] = head;
    }
    if (old.end > hi) {
      struct linux_vma tail = old;
      tail.start = hi;
      tail.offset += hi - old.start;
      hold_file(&tail);
      p->vma[free_slot(p)] = tail;
    }
    v->offset += lo - old.start;
    v->start = lo;
    v->end = hi;
    v->prot = prot;
  }
  merge_anonymous(p);

  int perm = PTE_R | ((prot & 2) ? PTE_W : 0) | ((prot & 4) ? PTE_X : 0);
  for (uint64 a = start; a < end; a += PGSIZE) {
    pte_t *pte = walk(p->pagetable, a, 0);
    *pte = pte_reprotect(*pte, perm);
  }
  // Publish a new generation so a later migration also discards old permissions.
  tlb_flush_mm_range(&p->mm, start, end - start);
  if (executable) arch_icache_sync();
  return 0;
}

int
linux_mmap_clear(struct proc *p, int writeback)
{
  if (writeback)
    for (int i = 0; i < LINUX_VMAS; i++) {
      struct linux_vma *v = &p->vma[i];
      if (v->end && flush_range(v, v->start, v->end)) return -5;
    }
  for (int i = 0; i < LINUX_VMAS; i++) {
    struct linux_vma *v = &p->vma[i];
    if (!v->end) continue;
    remove_pages(p, v, v->start, v->end);
    drop_file(v);
    memset(v, 0, sizeof(*v));
  }
  return 0;
}

int
linux_mmap_fork(struct proc *src, struct proc *dst)
{
  for (int i = 0; i < LINUX_VMAS; i++) {
    struct linux_vma *v = &src->vma[i], *child = &dst->vma[i];
    if (!v->end) continue;
    *child = *v;
    hold_file(child);
    child->end = child->start;
    for (uint64 va = v->start; va < v->end; va += PGSIZE) {
      pte_t *pte = walk(src->pagetable, va, 0);
      int share = v->file && v->flags == LINUX_MAP_SHARED;
      char *page;
      if (share) {
        ilock(v->file->ip);
        page = shared_get(v->file->ip, v->offset + va - v->start);
        iunlock(v->file->ip);
      } else page = kalloc();
      if (!page) goto fail;
      if (!share) memmove(page, (void *)pa_to_kva(PTE2PA(*pte)), PGSIZE);
      if (mappages(dst->pagetable, va, PGSIZE, (uint64)page, PTE_FLAGS(*pte))) {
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
