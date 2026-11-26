// Sleeping locks

#include "types.h"
#include "arch.h"
#include "defs.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"
#include "sleeplock.h"

void
initsleeplock(struct sleeplock *lk, char *name)
{
  initlock(&lk->lk, "sleep lock");
  lk->name = name;
  lk->locked = 0;
  lk->waiters = 0;
  lk->owner_cookie = 0;
}

void
acquiresleep(struct sleeplock *lk)
{
  acquire(&lk->lk);
  while (lk->locked) {
    sleep_prepare(lk);
    lk->waiters++;
    release(&lk->lk);
    sleep();
    acquire(&lk->lk);
    lk->waiters--;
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
  acquire(&lk->lk);
  while (lk->locked) {
    if (sleep_prepare_interruptible(lk) < 0) {
      release(&lk->lk);
      return -1;
    }
    lk->waiters++;
    release(&lk->lk);
    sleep();
    acquire(&lk->lk);
    lk->waiters--;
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
  acquire(&lk->lk);
  struct proc *p = myproc();
  if (p) {
    if (!p->sleep_locks || lk->owner_cookie != proc_task_cookie(p))
      panic("sleep lock owner");
    p->sleep_locks--;
  }
  lk->locked = 0;
  lk->owner_cookie = 0;
  // Registration and this test use the same guard. A prepared waiter counts
  // until it returns from sleep and reacquires the guard, even if a wakeup or
  // signal made it runnable before sleep(). No waiter can register after the
  // zero test and then sleep on a lock it observed still held.
  if (lk->waiters) wakeup(lk);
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
