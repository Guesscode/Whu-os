#include "types.h"
#include "param.h"
#include "arch.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "linux_mmap.h"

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
    if (base >= TRAPFRAME || length > TRAPFRAME - base) return 0;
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
  if (flags != (LINUX_MAP_PRIVATE | LINUX_MAP_ANONYMOUS) ||
      fd != ~0UL || off) return -22;
  if (!(prot & 1)) return -95;
  // A non-fixed hint may be ignored; never overwrite an existing mapping.
  (void)hint;
  int slot = free_slot(p);
  uint64 size = PGROUNDUP(len), base = find_hole(p, size);
  if (slot < 0 || !base) return -12;
  int perm = ((prot & 2) ? PTE_W : 0) | ((prot & 4) ? PTE_X : 0);
  if (!uvmalloc(p->pagetable, base, base + size, perm)) return -12;
  p->vma[slot] = (struct linux_vma){base, base + size, 0, 0, prot, flags};
  if (p->sz < base + size) p->sz = base + size;
  merge_anonymous(p);
  if (prot & 4) arch_icache_sync();
  return base;
}

int
linux_munmap(struct proc *p, uint64 start, uint64 len)
{
  if (!len || start % PGSIZE || start >= TRAPFRAME ||
      len > TRAPFRAME - start) return -22;
  uint64 end = start + PGROUNDUP(len);
  if (end > TRAPFRAME || start < linux_mmap_base(p)) return -22;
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
    uint64 lo = v->start > start ? v->start : start;
    uint64 hi = v->end < end ? v->end : end;
    uvmunmap(p->pagetable, lo, (hi - lo) / PGSIZE, 1);
    if (lo == v->start && hi == v->end) memset(v, 0, sizeof(*v));
    else if (lo == v->start) { v->offset += hi - v->start; v->start = hi; }
    else if (hi == v->end) v->end = lo;
    else {
      struct linux_vma *tail = &p->vma[free_slot(p)];
      *tail = *v;
      tail->offset += hi - v->start;
      tail->start = hi;
      v->end = lo;
    }
  }
  return 0;
}

int
linux_mmap_clear(struct proc *p, int writeback)
{
  (void)writeback;
  for (int i = 0; i < LINUX_VMAS; i++) {
    struct linux_vma *v = &p->vma[i];
    if (!v->end) continue;
    uvmunmap(p->pagetable, v->start, (v->end - v->start) / PGSIZE, 1);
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
    child->end = child->start;
    for (uint64 va = v->start; va < v->end; va += PGSIZE) {
      pte_t *pte = walk(src->pagetable, va, 0);
      char *page = kalloc();
      if (!page) goto fail;
      memmove(page, (void *)pa_to_kva(PTE2PA(*pte)), PGSIZE);
      if (mappages(dst->pagetable, va, PGSIZE, (uint64)page, PTE_FLAGS(*pte))) {
        kfree(page);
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
