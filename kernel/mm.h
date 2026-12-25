#ifndef WHU_MM_H
#define WHU_MM_H
#include "linux_mmap.h"
struct proc;
struct trapframe;
struct linux_mlock_chunk;
// Root, accounting, brk and VMA ownership move together with the mm.
struct mm_context {
  int ref;
  int live;
  pagetable_t root;
  // PT lock is innermost: never acquire task/relationship/FS locks under it.
  struct spinlock pt_lock;
  // Sleepable VM transaction lock, implemented with a separate wait guard.
  struct spinlock vm_guard;
  int vm_busy;
  uint vm_waiters; // Prepared and sleeping VM waiters, guarded by vm_guard.
  uint64 vm_owner;
  uint user_gate; // Nested pauses by the VM transaction owner.
  uint user_waiters; // Closed-gate waiters, guarded by pt_lock.
  uint64 active, user_active, generation, copy_seq;
  // Shared published process-info snapshot, protected by pt_lock.
  uint64 published_vm_bytes,published_resident_pages;
  uint64 sz, linux_brk_min, linux_brk;
  uint64 linux_stack_min; // First Linux stack page above the guard, or zero.
  uint used_p3_shared; // Sticky for this mm. Ordinary user I/O skips file preparation.
  uint dumpable; // Shared policy observed by task inspection.
  int sysv_vmas; // The published table owns SysV attachment accounting.
  uint membarrier_registrations; // Expedited registration is shared by this address space.
  struct linux_mlock_chunk *mlock; // VM transaction owns locked virtual pages.
  uint64 locked_pages; // Process snapshots read the VM transaction's count atomically.
  struct linux_vma_table vma;
  uint aio_used; // Set when an AIO context is attached.
#if defined(__loongarch__)
  uint64 la_asid_token; // UP allocation epoch and hardware tag, assigned at dispatch.
#endif
};
_Static_assert(sizeof(struct mm_context) <= PGSIZE, "mm context fits one page");
#if defined(__loongarch__)
// Called for the installed mm, with interrupts disabled. A token of zero
// selects the original fixed tag on SMP or hardware with a different width.
static inline uint64 mm_user_asid(const struct mm_context *mm)
{
  return mm->la_asid_token ? mm->la_asid_token & LA_ASID_MASK : LA_USER_ASID;
}
#endif
struct tlb_gather {
  pagetable_t root;
  uint64 first,end;
  void *retired[32];
  uint count;
};
struct mm_context *mm_alloc(void);
void mm_publish_vm(struct mm_context *,int linux_abi);
void mm_pt_lock(struct mm_context *);
void mm_pt_unlock(struct mm_context *);
int mm_pt_holding(struct mm_context *);
void mm_vm_lock(struct mm_context *);
void mm_vm_lock_paused(struct mm_context *);
void mm_vm_resume_unlock(struct mm_context *);
void mm_vm_unlock(struct mm_context *);
int mm_vm_holding(struct mm_context *);
void mm_user_pause(struct mm_context *);
void mm_user_resume(struct mm_context *);
// Called with interrupts disabled and returns with them disabled.
void mm_user_enter(struct mm_context *);
void mm_user_leave(struct mm_context *);
int mm_trapframe_map(struct mm_context *, uint64, struct trapframe *);
void mm_trapframe_unmap(struct mm_context *, uint64);
void aspace_init(struct mm_context *,pagetable_t);
void mm_get(struct mm_context *);
void mm_put(struct mm_context *);
void mm_live_get(struct mm_context *);
int mm_live_put(struct mm_context *);
static inline uint mm_dumpable(const struct mm_context *mm)
{ return __atomic_load_n(&mm->dumpable, __ATOMIC_ACQUIRE); }
static inline void mm_set_dumpable(struct mm_context *mm, uint value)
{ __atomic_store_n(&mm->dumpable, value, __ATOMIC_RELEASE); }
static inline uint64 mm_cow_start(struct mm_context *mm)
{
  // Only the standard Linux ELF path installs linux_stack_min. Its LOAD
  // pages are private ordinary leaves below the stack and brk.
  return mm->linux_stack_min ? 0 : mm->linux_brk_min;
}
static inline int mm_has_cow_page(struct mm_context *mm, uint64 va)
{ return va>=mm_cow_start(mm) && va<mm->linux_brk; }
static inline int mm_has_stack_page(struct mm_context *mm, uint64 va)
{ return mm->linux_stack_min && va >= mm->linux_stack_min && va < mm->linux_brk_min; }
// An invalid leaf can store stack permissions. PTE_NONE distinguishes a
// reservation with PROT_NONE from an absent leaf and from the valid guard.
static inline int pte_is_stack_reservation(pte_t pte)
{ return (pte & (PTE_V | PTE_NONE)) == PTE_NONE; }
void aspace_enter(struct mm_context *,struct proc *);
void aspace_leave(struct mm_context *);
void tlb_flush_mm_range(struct mm_context *,uint64,uint64);
void tlb_flush_mm_users_locked(struct mm_context *,uint64,uint64);
void tlb_gather_begin(struct tlb_gather *,pagetable_t);
void tlb_gather_add(struct tlb_gather *,uint64,uint64,int);
void tlb_gather_finish(struct tlb_gather *);
uint64 vm_next_user_range(struct mm_context *, uint64 *, uint64, uint *);
#endif
