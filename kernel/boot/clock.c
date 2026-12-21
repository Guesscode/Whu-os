#include "kernel/arch.h"
#include "kernel/param.h"
#include "kernel/spinlock.h"
#include "kernel/proc.h"
#include "kernel/defs.h"
#include "kernel/futex.h"
#include "kernel/linux_itimer.h"
#include "kernel/linux_posix_timer.h"
#include "kernel/linux_timerfd.h"
#include "kernel/linux_poll.h"
#include "boot.h"
#include "kernel/linux_system.h"
struct spinlock tickslock;
uint ticks;
static uint64 deadlines[NCPU];
// The periodic deadline is distinct from the one actually programmed.
// Only the local CPU, with interrupts masked, updates its timer slot.
static uint64 programmed[NCPU];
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
  linux_poll_init();
}

int
boot_clock_wait_prepare(struct clock_waiter *waiter, uint64 deadline, void *channel)
{
  *waiter = (struct clock_waiter){.task = myproc(), .channel = channel, .deadline = deadline};
  acquire(&clock_wait_lock);
  if (r_time() >= deadline) {
    release(&clock_wait_lock);
    return 1;
  }
  int error=sleep_prepare_interruptible(channel);
  if (error) {
    release(&clock_wait_lock);
    return error;
  }
  struct clock_waiter **link=&clock_waiters;
  while (*link && (*link)->deadline <= deadline)
    link=&(*link)->next;
  waiter->next=*link;
  *link=waiter;
  publish_clock_waiters();
  release(&clock_wait_lock);

  return 0;
}

void
boot_clock_wait_cancel(struct clock_waiter *waiter)
{
  // A signal or internal checkpoint may wake this task before its deadline.
  acquire(&clock_wait_lock);
  struct clock_waiter **link=&clock_waiters;
  while (*link && *link != waiter)
    link=&(*link)->next;
  if (*link) {
    *link=waiter->next;
    publish_clock_waiters();
  }
  release(&clock_wait_lock);
}

int
boot_clock_sleep_until(uint64 deadline)
{
  struct clock_waiter waiter;
  int error = boot_clock_wait_prepare(&waiter, deadline, &waiter);
  if (error) return error < 0 ? error : 0;
  // A timer already due or armed for an earlier source will process
  // the ordered sleep queue. Never postpone it for a later sleeper.
  push_off();
  if (boot_info.cpu_count != 1 || deadline < programmed[cpuid()])
    boot_clock_rearm();
  pop_off();
  sleep();
  boot_clock_wait_cancel(&waiter);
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
    proc_wake_on(expired->task, expired->channel);
  }
  publish_clock_waiters();
  release(&clock_wait_lock);
}

// The sole CPU may inspect the queue with local IRQs masked. Only the
// idle scheduler may retry an imminent timeout. A running task polls
// once and leaves a pending accounting tick for the interrupt handler.
int
boot_clock_poll_rt(int idle)
{
  struct clock_waiter *w = clock_waiters;
  if (!w || (!w->next && !w->task->fifo_priority))
    return 0;
  uint64 now = r_time();
  // A normal timeout may precede an RT waiter. Bound the IRQ-off
  // lookahead by time and by work, leaving longer lists to the timer.
  uint64 ahead = idle ? clock_ns_to_ticks(1000000) : 0;
  for (uint i = 0; i < 16 && w; i++, w = w->next) {
    if (w->deadline > now && w->deadline - now > ahead)
      return 0;
    if (!w->task->fifo_priority)
      continue;
    // An imminent timeout only keeps an idle CPU awake. Leave an
    // accounting tick to the IRQ handler before reprogramming the timer.
    if (clock_waiters->deadline > now || now >= deadlines[cpuid()])
      return idle;
    // Wake the complete due prefix in the original deadline order.
    expire_clock_waiters(now);
    boot_clock_rearm();
    return 1;
  }
  return 0;
}

void boot_clock_init(void)
{
  uint slot = cpuid();
  deadlines[slot] = r_time() + clock_tick_interval();
  programmed[slot] = deadlines[slot];
  arch_timer_set_deadline(programmed[slot]);
}
uint64 timer_next_deadline(void) { return deadlines[cpuid()]; }
// Called with local IRQs masked immediately before idle. Shorten only
// the programmed wakeup. Periodic ticks and user deadlines stay intact.
void boot_clock_idle_io(void)
{
  uint slot = cpuid();
  uint64 next = r_time() + clock_frequency() / 10000;
  if (next < programmed[slot]) {
    programmed[slot] = next;
    arch_timer_set_deadline(next);
  }
}

void boot_clock_rearm(void)
{
  push_off(); // Keep the CPU-local timer/periodic slot stable against migration.
  uint slot=cpuid();
  uint64 next=deadlines[slot],futex=futex_next_deadline(),now=r_time();
  if(futex && futex<next)next=futex;
  uint64 alarm=linux_itimer_next_deadline();
  if(alarm && alarm<next)next=alarm;
  uint64 posix=linux_posix_timer_next_deadline();
  if(posix && posix<next)next=posix;
  uint64 timerfd=linux_timerfd_next_deadline();
  if(timerfd && timerfd<next)next=timerfd;
  uint64 sleep=__atomic_load_n(&clock_wait_earliest,__ATOMIC_ACQUIRE);
  if(sleep && sleep<next)next=sleep;
  if(next<=now)next=now+4;
  programmed[slot] = next;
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
    if (p) {
      if (user) p->user_ticks += elapsed;
      else p->system_ticks += elapsed;
      linux_itimer_cpu_tick(p->group, user, elapsed * interval);
      linux_posix_timer_cpu_tick(p);
    }
    if(slot==boot_hartid){
      acquire(&tickslock);ticks+=elapsed;linux_load_tick(ticks);wakeup(&ticks);release(&tickslock);
      linux_poll_notify();
    }
    // Accounting and broadcasts may have crossed a high-resolution deadline.
    now = r_time();
  }
  expire_clock_waiters(now);
  futex_clock_tick(now);
  linux_itimer_clock_tick(now);
  linux_posix_timer_clock_tick(now);
  linux_timerfd_clock_tick(now);
  boot_clock_rearm();
}
