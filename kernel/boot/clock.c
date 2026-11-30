#include "kernel/arch.h"
#include "kernel/param.h"
#include "kernel/spinlock.h"
#include "kernel/proc.h"
#include "kernel/defs.h"
#include "kernel/futex.h"
#include "kernel/linux_itimer.h"
#include "boot.h"
#include "kernel/linux_system.h"
struct spinlock tickslock;
uint ticks;
static uint64 deadlines[NCPU];
// Each waiter owns its syscall stack entry until it wakes and unlinks.
struct clock_waiter {
  struct clock_waiter *next;
  struct proc *task;
  uint64 deadline;
};
static struct spinlock clock_wait_lock;
static struct clock_waiter *clock_waiters;
static uint64 clock_wait_earliest;

static void
publish_clock_waiters(void)
{
  uint64 next=clock_waiters ? clock_waiters->deadline : 0;
  __atomic_store_n(&clock_wait_earliest,next,__ATOMIC_RELEASE);
}

void
trapinit(void)
{
  initlock(&tickslock,"time");
  initlock(&clock_wait_lock,"clock wait");
}

int
boot_clock_sleep_until(uint64 deadline)
{
  struct clock_waiter waiter={.task=myproc(),.deadline=deadline};
  acquire(&clock_wait_lock);
  if (r_time() >= deadline) {
    release(&clock_wait_lock);
    return 0;
  }
  int error=sleep_prepare_interruptible(&waiter);
  if (error) {
    release(&clock_wait_lock);
    return error;
  }
  struct clock_waiter **link=&clock_waiters;
  while (*link && (*link)->deadline <= deadline)
    link=&(*link)->next;
  waiter.next=*link;
  *link=&waiter;
  publish_clock_waiters();
  release(&clock_wait_lock);

  boot_clock_rearm();
  sleep();

  // A signal or internal checkpoint may wake this task before its deadline.
  acquire(&clock_wait_lock);
  link=&clock_waiters;
  while (*link && *link != &waiter)
    link=&(*link)->next;
  if (*link) {
    *link=waiter.next;
    publish_clock_waiters();
  }
  release(&clock_wait_lock);
  return 0;
}

static void
expire_clock_waiters(uint64 now)
{
  uint64 deadline=__atomic_load_n(&clock_wait_earliest,__ATOMIC_ACQUIRE);
  if (!deadline || deadline > now)
    return;
  acquire(&clock_wait_lock);
  while (clock_waiters && clock_waiters->deadline <= now) {
    struct clock_waiter *expired=clock_waiters;
    clock_waiters=expired->next;
    proc_wake_on(expired->task,expired);
  }
  publish_clock_waiters();
  release(&clock_wait_lock);
}
void boot_clock_init(void)
{
  deadlines[cpuid()]=r_time()+clock_tick_interval();
  arch_timer_set_deadline(deadlines[cpuid()]);
}
uint64 timer_next_deadline(void) { return deadlines[cpuid()]; }
void boot_clock_rearm(void)
{
  push_off(); // Keep the CPU-local timer/periodic slot stable against migration.
  uint slot=cpuid();
  uint64 next=deadlines[slot],futex=futex_next_deadline(),now=r_time();
  if(futex && futex<next)next=futex;
  uint64 alarm=linux_itimer_next_deadline();
  if(alarm && alarm<next)next=alarm;
  uint64 sleep=__atomic_load_n(&clock_wait_earliest,__ATOMIC_ACQUIRE);
  if(sleep && sleep<next)next=sleep;
  if(next<=now)next=now+4;
  arch_timer_set_deadline(next);
  pop_off();
}
void boot_clock_tick(int user)
{
  uint slot=cpuid();uint64 now=r_time(),interval=clock_tick_interval();
  uint64 elapsed=now>=deadlines[slot]?(now-deadlines[slot])/interval+1:0;
  if(elapsed) {
    deadlines[slot]+=elapsed*interval;
    struct proc *p=myproc();
    if(p){if(user)p->user_ticks+=elapsed;else p->system_ticks+=elapsed;}
    if(slot==boot_hartid){acquire(&tickslock);ticks+=elapsed;linux_load_tick(ticks);wakeup(&ticks);release(&tickslock);}
  }
  expire_clock_waiters(now);
  futex_clock_tick(now);
  linux_itimer_clock_tick(now);
  boot_clock_rearm();
}
