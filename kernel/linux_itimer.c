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

void
linux_itimer_cancel_locked(struct task_group *g)
{
  disarm_locked(g);
  g->alarm_deadline = g->alarm_interval = 0;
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
    wake |= proc_group_alarm_locked(g);
  }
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

uint64
sys_linux_setitimer(void)
{
  int which;
  uint64 addr, oldaddr;
  argint(0, &which);
  argaddr(1, &addr);
  argaddr(2, &oldaddr);
  if (which) return which == 1 || which == 2 ? -95 : -22;
  struct proc *p = myproc();
  struct itimerval64 value = {0}, old;
  if (addr && (addr >= TF_BANK_BASE || sizeof(value) > TF_BANK_BASE - addr ||
               copyin(p->mm->root, p->mm->sz, (char *)&value, addr, sizeof(value))))
    return -14;
  if (!valid_time(value.value) || !valid_time(value.interval)) return -22;
  uint64 delay = duration_ticks(value.value);
  uint64 interval = delay ? duration_ticks(value.interval) : 0;

  proc_signal_lock();
  struct task_group *g = p->group;
  if (g->exit_kind || g->phase == GROUP_EXITING) {
    proc_signal_unlock();
    return -4;
  }
  uint64 now = r_time();
  old.interval = timeval_from_ticks(g->alarm_interval);
  old.value = (struct itimer_timeval){0, 0};
  if (g->alarm_armed) {
    if (g->alarm_deadline > now)
      old.value = timeval_from_ticks(g->alarm_deadline - now);
    if (!old.value.sec && !old.value.usec) old.value.usec = 1;
  }
  linux_itimer_cancel_locked(g);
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
  if (oldaddr && (oldaddr >= TF_BANK_BASE || sizeof(old) > TF_BANK_BASE - oldaddr ||
                  copyout(p->mm->root, p->mm->sz, oldaddr, (char *)&old, sizeof(old))))
    return -14;
  return 0;
}
