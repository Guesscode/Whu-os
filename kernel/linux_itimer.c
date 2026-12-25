#include "types.h"
#include "param.h"
#include "arch.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "boot/boot.h"
#include "linux_itimer.h"

#define KTIME_MAX_NS 0x7fffffffffffffffUL

enum { ITIMER_REAL, ITIMER_VIRTUAL, ITIMER_PROF };
enum { ACTIVE_VIRTUAL = 1, ACTIVE_PROF = 2, ACTIVE_CPU_LIMIT = 4 };

struct itimer_timeval { long sec, usec; };
struct itimerval64 {
  struct itimer_timeval interval, value;
};
_Static_assert(sizeof(struct itimerval64) == 32, "LP64 itimerval");

// wait_lock protects the list and each group's timer. Only the earliest
// deadline is published atomically for the common timer interrupt fast path.
static struct task_group *alarms;
static uint64 next_deadline;

static void
publish_deadline_locked(void)
{
  __atomic_store_n(&next_deadline, alarms ? alarms->alarm_deadline : 0,
                   __ATOMIC_RELEASE);
}

uint64
linux_itimer_next_deadline(void)
{
  return __atomic_load_n(&next_deadline, __ATOMIC_ACQUIRE);
}

static void
arm_locked(struct task_group *g, uint64 deadline)
{
  struct task_group **link = &alarms;
  while (*link && (*link)->alarm_deadline <= deadline)
    link = &(*link)->alarm_next;
  g->alarm_deadline = deadline;
  g->alarm_next = *link;
  *link = g;
  g->alarm_armed = 1;
  publish_deadline_locked();
}

static void
disarm_locked(struct task_group *g)
{
  if (!g->alarm_armed) return;
  struct task_group **link = &alarms;
  while (*link && *link != g)
    link = &(*link)->alarm_next;
  if (!*link) panic("missing interval timer");
  *link = g->alarm_next;
  g->alarm_next = 0;
  g->alarm_armed = 0;
  publish_deadline_locked();
}

static void
cancel_real_locked(struct task_group *g)
{
  disarm_locked(g);
  g->alarm_deadline = g->alarm_interval = 0;
}

void
linux_itimer_cancel_locked(struct task_group *g)
{
  cancel_real_locked(g);
  memset(g->cpu_itimer, 0, sizeof(g->cpu_itimer));
  __atomic_store_n(&g->cpu_itimer_active, 0, __ATOMIC_RELEASE);
}

// Preserve the phase, skipping periods that elapsed while SIGALRM was pending.
int
linux_itimer_alarm_dequeued_locked(struct task_group *g)
{
  if (g->alarm_armed || !g->alarm_interval) return 0;
  uint64 now = r_time();
  uint64 limit = clock_ns_to_ticks(KTIME_MAX_NS);
  if (now >= limit) return 0;
  uint64 delta = g->alarm_interval - (now - g->alarm_deadline) % g->alarm_interval;
  arm_locked(g, now + (delta > limit - now ? limit - now : delta));
  return 1;
}

void
linux_itimer_clock_tick(uint64 now)
{
  uint64 next = linux_itimer_next_deadline();
  if (!next || next > now) return;
  int wake = 0;
  proc_signal_lock();
  while (alarms && alarms->alarm_deadline <= now) {
    struct task_group *g = alarms;
    disarm_locked(g);
    wake |= proc_group_timer_locked(g, LINUX_SIGALRM);
  }
  proc_signal_unlock();
  if (wake) proc_group_kick();
}

void
linux_itimer_publish_cpu_locked(struct task_group *g)
{
  uint active = 0;
  if (!g->exit_kind) {
    if (g->cpu_itimer[0].remaining) active |= ACTIVE_VIRTUAL;
    if (g->cpu_itimer[1].remaining) active |= ACTIVE_PROF;
    if (g->limits.cpu.current != ~0UL) active |= ACTIVE_CPU_LIMIT;
  }
  __atomic_store_n(&g->cpu_itimer_active, active, __ATOMIC_RELEASE);
}

static int
check_cpu_limit_locked(struct task_group *g)
{
  if (g->exit_kind || g->limits.cpu.current == ~0UL) return 0;
  struct linux_cpu_usage usage;
  proc_group_cpu_ticks_locked(g, &usage);
  uint64 ticks_per_second = clock_frequency() / clock_tick_interval();
  uint64 seconds = (usage.user + usage.system) / ticks_per_second;
  if (seconds >= g->limits.cpu.maximum) {
    struct linux_signal_info info = {.code = LINUX_SI_KERNEL};
    int queued;
    return proc_group_timer_event_locked(g, LINUX_SIGKILL, info, &queued);
  }
  if (seconds < g->limits.cpu.current) return 0;
  // Notify once per additional CPU second while the soft limit can advance.
  g->limits.cpu.current++;
  return proc_group_timer_locked(g, LINUX_SIGXCPU);
}

void
linux_itimer_cpu_tick(struct task_group *g, int user, uint64 elapsed)
{
  uint eligible = ACTIVE_PROF | ACTIVE_CPU_LIMIT;
  if (user) eligible |= ACTIVE_VIRTUAL;
  if (!(__atomic_load_n(&g->cpu_itimer_active, __ATOMIC_ACQUIRE) & eligible))
    return;

  int wake = 0;
  proc_signal_lock();
  for (int index = user ? 0 : 1; index < 2; index++) {
    struct linux_cpu_itimer *timer = &g->cpu_itimer[index];
    if (!timer->remaining) continue;
    uint64 skipped = elapsed < timer->initial_charge_skip ? elapsed : timer->initial_charge_skip;
    timer->initial_charge_skip -= skipped;
    uint64 charged = elapsed - skipped;
    if (charged < timer->remaining) {
      timer->remaining -= charged;
      continue;
    }
    // Standard signals coalesce; skip completed periods while preserving phase.
    uint64 late = charged - timer->remaining;
    timer->remaining = timer->interval ? timer->interval - late % timer->interval : 0;
    wake |= proc_group_timer_locked(g, index == 0 ? LINUX_SIGVTALRM : LINUX_SIGPROF);
  }
  wake |= check_cpu_limit_locked(g);
  linux_itimer_publish_cpu_locked(g);
  proc_signal_unlock();
  if (wake) proc_group_kick();
}

static int
valid_time(struct itimer_timeval tv)
{
  return tv.sec >= 0 && tv.usec >= 0 && tv.usec < 1000000;
}

static uint64
duration_ticks(struct itimer_timeval tv)
{
  uint64 usec = (uint64)tv.usec * 1000;
  uint64 ns = (uint64)tv.sec > (KTIME_MAX_NS - usec) / 1000000000UL
            ? KTIME_MAX_NS : (uint64)tv.sec * 1000000000UL + usec;
  return clock_ns_to_ticks(ns);
}

static struct itimer_timeval
timeval_from_ticks(uint64 ticks)
{
  uint64 ns = clock_ticks_to_ns(ticks);
  if (ns > KTIME_MAX_NS) ns = KTIME_MAX_NS;
  return (struct itimer_timeval){ns / 1000000000UL, ns % 1000000000UL / 1000};
}

static struct itimerval64
snapshot_real_locked(struct task_group *g, uint64 now)
{
  struct itimerval64 value = { .interval = timeval_from_ticks(g->alarm_interval) };
  if (g->alarm_armed) {
    if (g->alarm_deadline > now)
      value.value = timeval_from_ticks(g->alarm_deadline - now);
    if (!value.value.sec && !value.value.usec) value.value.usec = 1;
  }
  return value;
}

static struct itimerval64
snapshot_cpu_locked(struct task_group *g, int which)
{
  struct linux_cpu_itimer *timer = &g->cpu_itimer[which - ITIMER_VIRTUAL];
  return (struct itimerval64) {
    .interval = timeval_from_ticks(timer->interval),
    .value = timeval_from_ticks(timer->remaining),
  };
}

static int
copy_value(struct proc *p, uint64 addr, struct itimerval64 *value)
{
  if (addr >= TF_BANK_BASE || sizeof(*value) > TF_BANK_BASE - addr ||
      copyout(p->mm->root, p->mm->sz, addr, (char *)value, sizeof(*value)))
    return -14;
  return 0;
}

uint64
sys_linux_getitimer(void)
{
  int which;
  uint64 addr;
  argint(0, &which);
  argaddr(1, &addr);
  if (which < ITIMER_REAL || which > ITIMER_PROF) return -22;

  struct proc *p = myproc();
  proc_signal_lock();
  struct itimerval64 value = which == ITIMER_REAL ? snapshot_real_locked(p->group, r_time()) :
                                                    snapshot_cpu_locked(p->group, which);
  proc_signal_unlock();
  return copy_value(p, addr, &value);
}

uint64
sys_linux_setitimer(void)
{
  int which;
  uint64 addr, oldaddr;
  argint(0, &which);
  argaddr(1, &addr);
  argaddr(2, &oldaddr);
  if (which < ITIMER_REAL || which > ITIMER_PROF) return -22;
  struct proc *p = myproc();
  struct itimerval64 value = {0}, old;
  if (addr && (addr >= TF_BANK_BASE || sizeof(value) > TF_BANK_BASE - addr ||
               copyin(p->mm->root, p->mm->sz, (char *)&value, addr, sizeof(value))))
    return -14;
  if (!valid_time(value.value) || !valid_time(value.interval)) return -22;
  uint64 delay = duration_ticks(value.value);
  uint64 interval = duration_ticks(value.interval);

  proc_signal_lock();
  struct task_group *g = p->group;
  if (g->exit_kind || g->phase == GROUP_EXITING) {
    proc_signal_unlock();
    return -4;
  }
  if (which != ITIMER_REAL) {
    old = snapshot_cpu_locked(g, which);
    uint64 tick = clock_tick_interval(), limit = clock_ns_to_ticks(KTIME_MAX_NS);
    // The first CPU accounting bucket may include time before arming.
    // Keep that allowance in the charge path so snapshots report the delay.
    uint64 skip = delay ? (tick < limit - delay ? tick : limit - delay) : 0;
    g->cpu_itimer[which - ITIMER_VIRTUAL] = (struct linux_cpu_itimer){
      .remaining = delay, .interval = interval, .initial_charge_skip = skip,
    };
    linux_itimer_publish_cpu_locked(g);
    proc_signal_unlock();
    return oldaddr ? copy_value(p, oldaddr, &old) : 0;
  }
  uint64 now = r_time();
  old = snapshot_real_locked(g, now);
  cancel_real_locked(g);
  if (delay) {
    uint64 limit = clock_ns_to_ticks(KTIME_MAX_NS);
    g->alarm_interval = interval;
    uint64 deadline = now >= limit ? now
                      : now + (delay > limit - now ? limit - now : delay);
    arm_locked(g, deadline);
  }
  proc_signal_unlock();
  if (delay) boot_clock_rearm();

  // Like Linux, the change takes effect before copying the old value out.
  return oldaddr ? copy_value(p, oldaddr, &old) : 0;
}
