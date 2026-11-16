#ifndef WHU_MM_H
#define WHU_MM_H
#include "linux_mmap.h"
struct proc;
// ASID=0; root, accounting, brk and VMA ownership move together with the mm.
struct mm_context {
  int ref;
  int live;
  pagetable_t root;
  uint64 active, next_ticket, serving_ticket, generation, seen[NCPU];
  uint64 sz, linux_brk_min, linux_brk;
  struct linux_vma vma[LINUX_VMAS];
};
_Static_assert(sizeof(struct mm_context) <= PGSIZE, "mm context fits one page");
struct tlb_gather {
  pagetable_t root;
  uint64 first,end;
  void *retired[32];
  uint count;
};
void aspace_init(struct mm_context *,pagetable_t);
void mm_get(struct mm_context *);
void mm_put(struct mm_context *);
void mm_live_get(struct mm_context *);
int mm_live_put(struct mm_context *);
void aspace_wait_turn(struct mm_context *);
void aspace_cancel_turn(struct mm_context *);
void aspace_enter_reserved(struct mm_context *,struct proc *);
void aspace_enter(struct mm_context *,struct proc *);
void aspace_leave(struct mm_context *);
void tlb_flush_mm_range(struct mm_context *,uint64,uint64);
void tlb_gather_begin(struct tlb_gather *,pagetable_t);
void tlb_gather_add(struct tlb_gather *,uint64,uint64,int);
void tlb_gather_finish(struct tlb_gather *);
#endif
