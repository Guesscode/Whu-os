// Mutual exclusion spin locks.

#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "arch.h"
#include "proc.h"
#include "defs.h"
#include "boot/boot.h"

// Save the outer IRQ state and keep the owner pointer for the lock operation.
static inline struct cpu *
push_off_single(void)
{
  struct cpu *c = &cpus[0];
  // At nonzero nesting the only hart cannot be interrupted. At zero an
  // interrupt before arch_irq_save must restore the interrupted context.
  if (c->noff == 0)
    c->intena = arch_irq_save();
  c->noff++;
  return c;
}

static inline struct cpu *
push_off_multi(void)
{
  int enabled = arch_irq_save();
  struct cpu *c = mycpu();
  if (c->noff == 0)
    c->intena = enabled;
  c->noff++;
  return c;
}

static inline void
pop_off_cpu(struct cpu *c)
{
  if (intr_get())
    panic("pop_off - interruptible");
  if (c->noff < 1)
    panic("pop_off");
  c->noff--;
  if (c->noff == 0 && c->intena)
    intr_on();
}

void
initlock(struct spinlock *lk, char *name)
{
  lk->name = name;
  lk->locked = 0;
  lk->cpu = 0;
}

// Acquire the lock.
// Loops (spins) until the lock is acquired.
void
acquire(struct spinlock *lk)
{
  if (boot_info.cpu_count == 1) {
    struct cpu *c = push_off_single();
    // IRQ masking excludes every other execution context on this hart.
    // Preserve the acquire fence without an atomic read/modify/write.
    if (__atomic_load_n(&lk->locked, __ATOMIC_RELAXED))
      panic("acquire");
    __atomic_store_n(&lk->locked, 1, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    lk->cpu = c;
    return;
  }
  struct cpu *c = push_off_multi();
  if (lk->locked && lk->cpu == c)
    panic("acquire");

  // On RISC-V, __atomic_exchange_n turns into an atomic swap:
  //   a5 = 1
  //   s1 = &lk->locked
  //   amoswap.w.aq a5, a5, (s1)
  //
  // Passing __ATOMIC_ACQUIRE to __atomic_exchange_n tells
  // the C compiler and the processor to not move loads or stores
  // past this point, to ensure that the critical section's memory
  // references happen strictly after the lock is acquired.
  while (__atomic_exchange_n(&lk->locked, 1, __ATOMIC_ACQUIRE) != 0)
    arch_tlb_poll();

  // Record info about lock acquisition for holding() and debugging.
  lk->cpu = c;
}

// Exchange locks on the only hart without changing IRQ nesting. No
// interrupt can observe the gap. Keep both fences and ownership checks.
void
handoff_lock_up(struct spinlock *from, struct spinlock *to)
{
  struct cpu *c = &cpus[0];
  if (boot_info.cpu_count != 1 || intr_get() || c->noff != 1 ||
      !from->locked || from->cpu != c || to->locked)
    panic("handoff_lock_up");
  from->cpu = 0;
  __atomic_thread_fence(__ATOMIC_RELEASE);
  __atomic_store_n(&from->locked, 0, __ATOMIC_RELAXED);
  __atomic_store_n(&to->locked, 1, __ATOMIC_RELAXED);
  __atomic_thread_fence(__ATOMIC_ACQUIRE);
  to->cpu = c;
}

// Release the lock.
void
release(struct spinlock *lk)
{
  struct cpu *c = boot_info.cpu_count == 1 ? &cpus[0] : mycpu();
  if (!lk->locked || lk->cpu != c)
    panic("release");

  lk->cpu = 0;

  // Release the lock, equivalent to lk->locked = 0.
  //
  // This code doesn't use a C assignment, since the C standard
  // implies that an assignment might be implemented with
  // multiple store instructions.
  //
  // On RISC-V, __atomic_store_n turns into a single atomic store:
  //   s1 = &lk->locked
  //   fence rw,w
  //   sw zero,0(s1)
  //
  // The __ATOMIC_RELEASE argument to __atomic_store_n tells the
  // the C compiler and the CPU to not move loads or stores past
  // this point, to ensure that all the stores in the critical
  // section are visible to other CPUs before the lock is released,
  // and that loads in the critical section occur strictly before
  // the lock is released.
  //
  // On RISC-V, this generates a fence instruction before the store:
  //   fence rw,w
  if (boot_info.cpu_count == 1) {
    // Some targets lower a release store to an atomic swap. On one hart a
    // release fence and an aligned store provide the same publication order.
    __atomic_thread_fence(__ATOMIC_RELEASE);
    __atomic_store_n(&lk->locked, 0, __ATOMIC_RELAXED);
  } else {
    __atomic_store_n(&lk->locked, 0, __ATOMIC_RELEASE);
  }

  pop_off_cpu(c);
}

// Check whether this cpu is holding the lock.
// Interrupts must be off.
int
holding(struct spinlock *lk)
{
  int r;
  r = (lk->locked && lk->cpu == mycpu());
  return r;
}

// push_off/pop_off are like intr_off()/intr_on() except that they are matched:
// it takes two pop_off()s to undo two push_off()s.  Also, if interrupts
// are initially off, then push_off, pop_off leaves them off.

void
push_off(void)
{
  if (boot_info.cpu_count == 1) push_off_single();
  else push_off_multi();
}

void
pop_off(void)
{
  pop_off_cpu(mycpu());
}
