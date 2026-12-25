#include "types.h"
#include "param.h"
#include "arch.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "boot/boot.h"
#include "memlayout.h"
#include "page.h"
#include "linux_aio.h"

extern pagetable_t kernel_pagetable;

#if defined(__loongarch__)
// Only used on UP with IRQs masked. The final put disconnects this
// borrowed root before any part of its page table can be reclaimed.
static struct mm_context *la_resident_mm;
static void la_release_placement(struct mm_context *mm);
#endif

void aspace_init(struct mm_context *mm,pagetable_t root)
{
  struct linux_vma_table table=mm->vma;
  memset(mm,0,sizeof(*mm));mm->vma=table;
  mm->dumpable=1;
  mm->ref=mm->live=1;mm->root=root;mm->generation=1;
  initlock(&mm->pt_lock,"user page table");
  initlock(&mm->vm_guard,"VM transaction");
}
struct mm_context *mm_alloc(void)
{
  struct mm_context *mm=(void *)kalloc();
  if(!mm)return 0;
  memset(mm,0,sizeof(*mm));
  if(linux_vma_table_alloc(&mm->vma,0)) {kfree(mm);return 0;}
  aspace_init(mm,0);return mm;
}
void mm_pt_lock(struct mm_context *mm) { acquire(&mm->pt_lock); }
void mm_pt_unlock(struct mm_context *mm) { release(&mm->pt_lock); }
int mm_pt_holding(struct mm_context *mm)
{
  push_off();int held=holding(&mm->pt_lock);pop_off();return held;
}
int mm_vm_holding(struct mm_context *mm)
{
  return __atomic_load_n(&mm->vm_owner,__ATOMIC_ACQUIRE)==proc_task_cookie(myproc());
}
void mm_vm_lock(struct mm_context *mm)
{
  if(mm_vm_holding(mm))panic("recursive VM transaction");
  acquire(&mm->vm_guard);
  while(mm->vm_busy) {
    sleep_prepare(&mm->vm_busy);
    mm->vm_waiters++;
    release(&mm->vm_guard);
    sleep();
    acquire(&mm->vm_guard);
    mm->vm_waiters--;
  }
  mm->vm_busy=1;
  __atomic_store_n(&mm->vm_owner,proc_task_cookie(myproc()),__ATOMIC_RELEASE);
  release(&mm->vm_guard);
}
void mm_vm_unlock(struct mm_context *mm)
{
  if(!mm_vm_holding(mm) || mm->user_gate)panic("VM transaction release");
  acquire(&mm->vm_guard);
  __atomic_store_n(&mm->vm_owner,0,__ATOMIC_RELEASE);mm->vm_busy=0;
  // Registration and this check share vm_guard, including before sleep().
  if (mm->vm_waiters) wakeup(&mm->vm_busy);
  release(&mm->vm_guard);
}
// Only user execution is paused. Kernel copies may hold inode/pipe locks and
// must remain able to finish; copy_seq makes their writes visible to commit.
void mm_user_pause(struct mm_context *mm)
{
  if(!mm_vm_holding(mm))panic("pause without VM transaction");
  mm_pt_lock(mm);mm->user_gate++;
  uint64 targets=__atomic_load_n(&mm->user_active,__ATOMIC_ACQUIRE);
  mm_pt_unlock(mm);
  for(uint i=0;i<boot_info.cpu_count;i++)
    if(targets&(1UL<<i))arch_cpu_kick(i);
  while(__atomic_load_n(&mm->user_active,__ATOMIC_ACQUIRE))arch_tlb_poll();
}
void mm_user_resume(struct mm_context *mm)
{
  if(!mm_vm_holding(mm))panic("resume without VM transaction");
  mm_pt_lock(mm);
  if(!mm->user_gate)panic("user gate underflow");
  int wake = !--mm->user_gate && mm->user_waiters;
  mm_pt_unlock(mm);
  if (wake) wakeup(&mm->user_gate); // Never PT -> task lock.
}
// Combine ownership and user admission only when IRQ exclusion protects
// both on a single CPU. No lock is held across the VM operation itself.
// The ordinary paths retain all waiter registration and wakeup ordering.
void
mm_vm_lock_paused(struct mm_context *mm)
{
  if (boot_info.cpu_count == 1) {
    int enabled = arch_irq_save();
    if (!mm->vm_busy && !mm->user_gate && !mm->user_active) {
      mm->vm_busy = 1;
      mm->user_gate = 1;
      __atomic_store_n(&mm->vm_owner, myproc()->task_cookie, __ATOMIC_RELEASE);
      if (enabled) intr_on();
      return;
    }
    if (enabled) intr_on();
  }
  mm_vm_lock(mm);
  mm_user_pause(mm);
}

void
mm_vm_resume_unlock(struct mm_context *mm)
{
  if (boot_info.cpu_count == 1) {
    int enabled = arch_irq_save();
    if (mm->user_gate == 1 && !mm->user_waiters && !mm->vm_waiters &&
        mm_vm_holding(mm)) {
      mm->user_gate = 0;
      __atomic_store_n(&mm->vm_owner, 0, __ATOMIC_RELEASE);
      mm->vm_busy = 0;
      if (enabled) intr_on();
      return;
    }
    if (enabled) intr_on();
  }
  mm_user_resume(mm);
  mm_vm_unlock(mm);
}

void mm_user_leave(struct mm_context *mm)
{
  if (boot_info.cpu_count == 1) {
    __atomic_store_n(&mm->user_active, 0, __ATOMIC_RELEASE);
    return;
  }
  __atomic_fetch_and(&mm->user_active,~(1UL<<cpuid()),__ATOMIC_RELEASE);
}
void mm_user_enter(struct mm_context *mm)
{
  // IRQs are disabled. A sole CPU can observe the gate and publish admission
  // without a competing VM transaction. A closed gate still registers a waiter.
  if (boot_info.cpu_count == 1 && !mm->user_gate) {
    __atomic_store_n(&mm->user_active, 1, __ATOMIC_RELEASE);
    return;
  }
  // Publishing the active bit under the PT lock serializes admission with
  // mm_user_pause. Only a closed gate needs a waiter registration.
  mm_pt_lock(mm);
  if (!mm->user_gate) {
    __atomic_fetch_or(&mm->user_active, 1UL << cpuid(), __ATOMIC_RELEASE);
    mm_pt_unlock(mm);
    return;
  }
  mm_pt_unlock(mm);
  struct proc *p=myproc();
  for(;;) {
    intr_off();
    // Register before the condition check; wakeup can clear a prepared chan
    // before sleep(), so opening the gate cannot be lost between the two.
    sleep_prepare(&mm->user_gate);
    mm_pt_lock(mm);
    int open=!mm->user_gate;
    if (open)
      __atomic_fetch_or(&mm->user_active, 1UL<<cpuid(), __ATOMIC_RELEASE);
    else
      mm->user_waiters++;
    mm_pt_unlock(mm);
    if(open) {
      acquire(&p->lock);
      if(p->chan==&mm->user_gate)p->chan=0;
      release(&p->lock);
      intr_off();return;
    }
    sleep();
    mm_pt_lock(mm);
    mm->user_waiters--;
    mm_pt_unlock(mm);
    proc_user_checkpoint();
  }
}
void mm_get(struct mm_context *mm)
{ __atomic_add_fetch(&mm->ref,1,__ATOMIC_RELAXED); }
void mm_put(struct mm_context *mm)
{
  int previous=__atomic_fetch_sub(&mm->ref,1,__ATOMIC_ACQ_REL);
  if(previous<=0)panic("mm reference underflow");
  if(previous!=1)return;
  if(mm->live || mm->active || mm->user_active || mm->vm_busy ||
     mm->vm_waiters || mm->user_gate || mm->user_waiters)
    panic("free active mm");
  for(int i=0;i<mm->vma.count;i++)
    if(linux_vma_at(&mm->vma,i)->end || linux_vma_at(&mm->vma,i)->file ||
       linux_vma_at(&mm->vma,i)->shm || linux_vma_at(&mm->vma,i)->rw_mapping)panic("free mapped mm");
#if defined(__riscv)
  // A UP scheduler may still be using the shared kernel half of this
  // root. Disconnect it before reclaiming any page-table pages.
  if (boot_info.cpu_count == 1 && mm->root) {
    push_off();
    if (r_satp() == MAKE_SATP(mm->root))
      arch_vm_activate(kernel_pagetable);
    pop_off();
  }
#else
  if (boot_info.cpu_count == 1) {
    push_off();
    la_release_placement(mm);
    if (la_resident_mm == mm) {
      la_set_user_root(kva_to_pa((uint64)kernel_pagetable), 0);
      la_resident_mm = 0;
    }
    pop_off();
  }
#endif
  if(mm->root)uvmfree_final(mm->root,mm->sz);
  linux_mlock_clear(mm);
  linux_vma_table_free(&mm->vma);
  kfree(mm);
}
void mm_live_get(struct mm_context *mm)
{ __atomic_add_fetch(&mm->live,1,__ATOMIC_RELAXED); }
int mm_live_put(struct mm_context *mm)
{
  int previous=__atomic_fetch_sub(&mm->live,1,__ATOMIC_ACQ_REL);
  if(previous<=0)panic("mm live underflow");
  if(previous==1 && __atomic_load_n(&mm->aio_used,__ATOMIC_ACQUIRE))
    linux_aio_release_mm(mm);
  return previous==1;
}
#if defined(__loongarch__)
// The sole CPU allocates under IRQ exclusion. Epoch zero marks unassigned
// contexts. Tag zero is reserved for the kernel root.
static uint64 la_asid_cursor = LA_ASID_MASK + 1;

// UP only. These are replacement hints, independent of tag allocation.
// Seven STLB ways protect recurrent address spaces, four more use 16
// MTLB pairs apiece. Overflow shares way 7. Zero means no reservation.
enum { LA_DEDICATED = 7, LA_SLOTS = LA_DEDICATED + 4 };
static int la_placement;
static struct {
  uint tick, scan, used, outgoing, count;
  uint seen[LA_SLOTS + 1];
  ushort owner[LA_SLOTS + 1];
  uchar cursor[LA_SLOTS + 1], slot[LA_ASID_MASK + 1];
} la_pool;

static inline uint64
la_hint(void)
{
  uint64 value;
  asm volatile("csrrd %0, 0x32" : "=r"(value));
  return value;
}

static inline void
la_set_hint(uint64 value)
{
  asm volatile("csrwr %0, 0x32" : "+r"(value) :: "memory");
}

static void
la_free_slot(uint s)
{
  la_pool.used &= ~(1U << s);
  la_pool.count--;
  la_pool.slot[la_pool.owner[s]] = 0;
  la_pool.owner[s] = la_pool.cursor[s] = 0;
}

static void
la_release_placement(struct mm_context *mm)
{
  if (!la_placement || ((mm->la_asid_token ^ la_asid_cursor) & ~LA_ASID_MASK))
    return;
  uint s = la_pool.slot[mm_user_asid(mm)];
  if (s) la_free_slot(s);
  if (la_resident_mm == mm) {
    la_pool.outgoing = 0;
    la_set_hint(0);
  }
}

static void
la_select_placement(uint asid)
{
  // One age check per root change. A blocked owner cannot pin a slot
  // forever. Unsigned distances also work across the 32-bit tick wrap.
  uint prev = la_pool.outgoing;
  if (prev > LA_DEDICATED) la_pool.cursor[prev] = la_hint() & 15;
  uint now = ++la_pool.tick;
  uint check = la_pool.scan == LA_SLOTS ? 1 : la_pool.scan + 1;
  la_pool.scan = check;
  if (la_pool.owner[check] && now - la_pool.seen[check] > 128)
    la_free_slot(check);

  uint s = la_pool.slot[asid];
  uint available = ((2U << LA_SLOTS) - 2) & ~la_pool.used;
  if (!s && available) {
    s = __builtin_ctz(available);
    la_pool.used |= 1U << s;
    la_pool.count++;
    la_pool.owner[s] = asid;
    la_pool.slot[asid] = s;
  }
  if (s) la_pool.seen[s] = now;
  // Preserve associativity when the active roots fit the eight ways.
  if (la_pool.count <= LA_DEDICATED + 1) {
    if (prev) la_set_hint(0);
    la_pool.outgoing = 0;
    return;
  }
  // SAVE2[39:8] is a TLBIDX template, bit 63 selects MTLB, and the
  // low byte is a finite refill budget. Long streams revert to tlbfill.
  uint64 hint = (12UL << 32) | 64;
  if (s > LA_DEDICATED) {
    uint base = 2048 + (s - LA_DEDICATED - 1) * 16;
    hint |= (1UL << 63) | (base << 8) | la_pool.cursor[s];
  } else {
    hint |= (s ? s - 1 : 7) << 16;
  }
  la_pool.outgoing = s ? s : 1; // overflow also has a live STLB hint
  la_set_hint(hint);
}

static int
la_up_asids(void)
{
  static int supported = -1;
  if (supported < 0) {
    supported = ((la_asid() >> 16) & 0xff) == LA_ASID_BITS;
    uint64 config;
    asm volatile("csrrd %0, 0x21" : "=r"(config));
    la_placement = supported && (config & 15) >= 3 && la_hint() == (1UL << 8);
  }
  return supported;
}

static uint64
la_assign_asid(struct mm_context *mm)
{
  if ((mm->la_asid_token ^ la_asid_cursor) & ~LA_ASID_MASK) {
    if ((la_asid_cursor & LA_ASID_MASK) == LA_ASID_MASK) {
      if (la_asid_cursor == ~0UL) panic("LoongArch ASID epoch exhausted");
      // A freed mm's tag stays reserved until this full local flush.
      arch_tlb_flush_local_all();
      if (la_placement) {
        memset(&la_pool, 0, sizeof(la_pool));
        la_set_hint(0);
      }
      la_asid_cursor++;
    }
    mm->la_asid_token = ++la_asid_cursor;
  }
  return mm_user_asid(mm);
}
#endif

void aspace_enter(struct mm_context *mm,struct proc *p)
{
  (void)p;
  uint64 bit=1UL<<cpuid();
  if(__atomic_fetch_or(&mm->active,bit,__ATOMIC_ACQ_REL)&bit)
    panic("duplicate mm CPU entry");
#if defined(__riscv)
  // The UP scheduler borrows the previous root until dispatch or final
  // put. Only a different root needs installation. prepare_return still
  // checks the user generation before each admission.
  if (boot_info.cpu_count != 1 || r_satp() != MAKE_SATP(mm->root))
    arch_vm_activate(mm->root);
#else
  uint64 root = kva_to_pa((uint64)mm->root);
  // PGDH keeps supervisor stacks mapped throughout the paired CSR writes.
  if (boot_info.cpu_count == 1 && la_up_asids()) {
    if (la_resident_mm != mm) {
      uint64 asid = la_assign_asid(mm);
      if (la_placement) la_select_placement(asid);
      la_set_user_root(root, asid);
      la_resident_mm = mm;
    }
  } else {
    la_set_pgdl(root);
    la_set_asid(LA_USER_ASID);
    arch_tlb_flush_local_all();
  }
#endif
}
void aspace_leave(struct mm_context *mm)
{
  uint64 bit=1UL<<cpuid();
#if defined(__riscv)
  // On UP, active tracks dispatch, not the root borrowed by the
  // scheduler. Every root shares the immutable kernel half. The next
  // aspace_enter still installs and flushes the incoming root.
  if (boot_info.cpu_count != 1)
    arch_vm_activate(kernel_pagetable);
#else
  // Kernel stacks use PGDH and kernel data use the direct map. Keep
  // the single-CPU root until another dispatch or its last reference.
  if (boot_info.cpu_count != 1 || !la_up_asids()) {
    la_set_pgdl(kva_to_pa((uint64)kernel_pagetable));
    la_set_asid(0);
  }
#endif
  if(!(__atomic_fetch_and(&mm->active,~bit,__ATOMIC_RELEASE)&bit))
    panic("mm leave without entry");
}
int mm_trapframe_map(struct mm_context *mm,uint64 va,struct trapframe *tf)
{
  if(va<TF_BANK_BASE || va>=TRAMPOLINE || va%PGSIZE)return -1;
#if defined(__loongarch__)
  (void)mm;
  (void)tf;
  return 0;
#else
  if (boot_info.cpu_count == 1) return 0;
  mm_pt_lock(mm);
  pte_t *pte=walk(mm->root,va,1);
  int result=-1;
  if(pte && !(*pte&PTE_V)) {
    *pte=pte_leaf(kva_to_pa((uint64)tf),PTE_R|PTE_W);
    tlb_flush_mm_range(mm,va,PGSIZE);result=0;
  }
  mm_pt_unlock(mm);return result;
#endif
}
void mm_trapframe_unmap(struct mm_context *mm,uint64 va)
{
  if(va<TF_BANK_BASE || va>=TRAMPOLINE || va%PGSIZE)panic("trapframe slot");
#if defined(__loongarch__)
  (void)mm;
#else
  if (boot_info.cpu_count == 1) return;
  if(!mm->root)return; // allocproc may fail before publishing a page-table root.
  mm_pt_lock(mm);
  pte_t *pte=walk(mm->root,va,0);
  if(pte && (*pte&PTE_V)) { *pte=0;tlb_flush_mm_range(mm,va,PGSIZE); }
  mm_pt_unlock(mm);
#endif
}
void tlb_flush_mm_range(struct mm_context *mm,uint64 va,uint64 size)
{
  __atomic_add_fetch(&mm->generation,1,__ATOMIC_RELEASE);
  arch_tlb_flush(mm->root,va,size);
}
void tlb_flush_mm_users_locked(struct mm_context *mm,uint64 va,uint64 size)
{
  if(!mm_pt_holding(mm))panic("user TLB flush without PT lock");
  // No new CPU can enter userspace through this mm while PT is held.
  // A returning CPU checks the generation after admission.
  uint64 targets=__atomic_load_n(&mm->user_active,__ATOMIC_ACQUIRE);
  __atomic_add_fetch(&mm->generation,1,__ATOMIC_RELEASE);
  if(targets)arch_tlb_flush_mask(targets,va,size);
}
void tlb_gather_begin(struct tlb_gather *g,pagetable_t root)
{ memset(g,0,sizeof(*g));g->root=root;g->first=~0UL; }
void tlb_gather_finish(struct tlb_gather *g)
{
  if(g->first==~0UL)return;
  struct proc *p=myproc();
  if(p && p->mm->root==g->root)tlb_flush_mm_range(p->mm,g->first,g->end-g->first);
  else arch_tlb_flush(g->root,g->first,g->end-g->first);
  // 所有相关 CPU 确认后才能归还页面。
  if (g->count > 1 && boot_info.cpu_count == 1 && !intr_get())
    page_put_batch(g->retired, g->count);
  else
    for (uint i = 0; i < g->count; i++) kfree(g->retired[i]);
  g->count=0;g->first=~0UL;g->end=0;
}
void tlb_gather_add(struct tlb_gather *g,uint64 va,uint64 pa,int retire)
{
  if(g->count==32)tlb_gather_finish(g);
  if(va<g->first)g->first=va;
  if(va+PGSIZE>g->end)g->end=va+PGSIZE;
  if(retire)g->retired[g->count++]=(void *)pa_to_kva(pa);
}
