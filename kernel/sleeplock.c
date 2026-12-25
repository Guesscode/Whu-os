// Sleeping locks

#include "types.h"
#include "arch.h"
#include "defs.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"
#include "sleeplock.h"
#include "boot/boot.h"

_Static_assert(NPROC <= 65535, "one sleeping registration per task");

void
initsleeplock(struct sleeplock *lk, char *name)
{
  initlock(&lk->lk, "sleep lock");
  lk->name = name;
  lk->locked = 0;
  lk->waiters = 0;
  lk->wake_pending = 0;
  lk->owner_cookie = 0;
}

// Only the current task can touch the guard while IRQs are masked on
// UP. Never sleep or call the scheduler in these short sections. Keep
// registration, wakeup and all SMP operations under the regular guard.
static inline int
try_sleep_up(struct sleeplock *lk)
{
  if (boot_info.cpu_count != 1) return 0;
  int enabled = arch_irq_save();
  int available = !lk->locked && cpus[0].proc;
  if (available) {
    struct proc *p = cpus[0].proc;
    lk->locked = 1;
    lk->owner_cookie = p->task_cookie;
    p->sleep_locks++;
  }
  if (enabled) intr_on();
  return available;
}

void
acquiresleep(struct sleeplock *lk)
{
  if (try_sleep_up(lk)) return;
  acquire(&lk->lk);
  while (lk->locked) {
    sleep_prepare(lk);
    lk->waiters++;
    lk->wake_pending = 1;
    release(&lk->lk);
    sleep();
    acquire(&lk->lk);
    if (!--lk->waiters) lk->wake_pending = 0;
  }
  lk->locked = 1;
  struct proc *p = myproc();
  lk->owner_cookie = proc_task_cookie(p);
  if (p) p->sleep_locks++;
  release(&lk->lk);
}

// Only user-facing waits opt in. Filesystem/log/device internal locks keep
// using acquiresleep(), so signals cannot interrupt kernel invariants.
int
acquiresleep_interruptible(struct sleeplock *lk)
{
  if (try_sleep_up(lk)) return 0;
  acquire(&lk->lk);
  while (lk->locked) {
    if (sleep_prepare_interruptible(lk) < 0) {
      release(&lk->lk);
      return -1;
    }
    lk->waiters++;
    lk->wake_pending = 1;
    release(&lk->lk);
    sleep();
    acquire(&lk->lk);
    if (!--lk->waiters) lk->wake_pending = 0;
  }
  lk->locked = 1;
  struct proc *p = myproc();
  lk->owner_cookie = proc_task_cookie(p);
  if (p) p->sleep_locks++;
  release(&lk->lk);
  return 0;
}

void
releasesleep(struct sleeplock *lk)
{
  if (boot_info.cpu_count == 1) {
    int enabled = arch_irq_save();
    if (!lk->wake_pending) {
      struct proc *owner = cpus[0].proc;
      if (!owner || !owner->sleep_locks || lk->owner_cookie != owner->task_cookie)
        panic("sleep lock owner");
      owner->sleep_locks--;
      lk->locked = 0;
      lk->owner_cookie = 0;
      if (enabled) intr_on();
      return;
    }
    if (enabled) intr_on();
  }
  acquire(&lk->lk);
  struct proc *p = myproc();
  if (p) {
    if (!p->sleep_locks || lk->owner_cookie != proc_task_cookie(p))
      panic("sleep lock owner");
    p->sleep_locks--;
  }
  lk->locked = 0;
  lk->owner_cookie = 0;
  // A broadcast clears every matching channel, even for waiters that
  // have not switched yet. They remain counted until they run. Only a
  // fresh prepare under this guard can require another broadcast.
  if (lk->wake_pending) {
    lk->wake_pending = 0;
    wakeup(lk);
  }
  release(&lk->lk);
}

int
holdingsleep(struct sleeplock *lk)
{
  int r;

  acquire(&lk->lk);
  r = lk->locked && (lk->owner_cookie == proc_task_cookie(myproc()));
  release(&lk->lk);
  return r;
}
