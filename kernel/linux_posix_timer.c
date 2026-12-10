#include "types.h"
#include "param.h"
#include "arch.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "boot/boot.h"
#include "linux_posix_timer.h"

#define POSIX_TIMER_CAPACITY 32
#define NSEC_PER_SEC 1000000000UL
#define KTIME_MAX_NS 0x7fffffffffffffffUL

enum { CLOCK_REALTIME, CLOCK_MONOTONIC, CLOCK_PROCESS_CPU, CLOCK_THREAD_CPU,
       CLOCK_MONOTONIC_RAW, CLOCK_REALTIME_COARSE, CLOCK_MONOTONIC_COARSE,
       CLOCK_BOOTTIME, CLOCK_REALTIME_ALARM, CLOCK_BOOTTIME_ALARM,
       CLOCK_TAI = 11 };
enum { SIGEV_SIGNAL, SIGEV_NONE, SIGEV_THREAD, SIGEV_THREAD_ID = 4 };
enum { TIMER_ABSTIME = 1 };
enum { TIMER_FREE, TIMER_RESERVED, TIMER_LIVE };

struct timer_timespec { long sec, nsec; };
struct timer_setting { struct timer_timespec interval, value; };
struct timer_event { uint64 value; int signo, notify; char rest[48]; };
_Static_assert(sizeof(struct timer_setting) == 32, "Linux itimerspec64");
_Static_assert(sizeof(struct timer_event) == 64, "Linux sigevent");

struct linux_posix_timer {
  struct task_group *group;
  struct linux_posix_timer *wall_next;
  struct proc *thread; // Cleared before its task slot can be reused.
  uint64 value, deadline, interval, wake_tick;
  uint64 generation, sequence, last_sequence;
  int id, clock, signo, state, overrun;
};

struct linux_posix_timers {
  struct linux_posix_timer slots[POSIX_TIMER_CAPACITY];
  uint used;
};
_Static_assert(sizeof(struct linux_posix_timers) <= PGSIZE, "POSIX timers fit one page");

// Timer state and queue links use wait_lock. On the interrupt fast path only
// the earliest wall deadline and the active CPU flag are read locklessly.
static struct linux_posix_timer *wall_timers;
static uint64 wall_deadline, next_generation;

static int
cpu_clock(int clock)
{
  return clock == CLOCK_PROCESS_CPU || clock == CLOCK_THREAD_CPU;
}

static uint64
add_ticks(uint64 a, uint64 b)
{
  return b > ~0UL - a ? ~0UL : a + b;
}

static struct linux_posix_timer *
find_timer(struct task_group *g, int id, int state)
{
  if (id < 0 || !g->posix_timers) return 0;
  for (uint i = 0; i < POSIX_TIMER_CAPACITY; i++) {
    struct linux_posix_timer *timer = &g->posix_timers->slots[i];
    if (timer->state == state && timer->id == id) return timer;
  }
  return 0;
}

static void
publish_wall_deadline(void)
{
  __atomic_store_n(&wall_deadline, wall_timers ? wall_timers->wake_tick : 0, __ATOMIC_RELEASE);
}

uint64
linux_posix_timer_next_deadline(void)
{
  return __atomic_load_n(&wall_deadline, __ATOMIC_ACQUIRE);
}

static void
wall_remove(struct linux_posix_timer *timer)
{
  if (!timer->wake_tick) return;
  struct linux_posix_timer **link = &wall_timers;
  while (*link && *link != timer) link = &(*link)->wall_next;
  if (!*link) panic("missing POSIX timer");
  *link = timer->wall_next;
  timer->wall_next = 0;
  timer->wake_tick = 0;
  publish_wall_deadline();
}

static void
wall_insert(struct linux_posix_timer *timer, uint64 wake)
{
  struct linux_posix_timer **link = &wall_timers;
  while (*link && (*link)->wake_tick <= wake) link = &(*link)->wall_next;
  timer->wall_next = *link;
  *link = timer;
  timer->wake_tick = wake;
  publish_wall_deadline();
}

static void
publish_cpu_active(struct task_group *g)
{
  uint active = 0;
  if (g->posix_timers) {
    for (uint i = 0; i < POSIX_TIMER_CAPACITY; i++) {
      struct linux_posix_timer *timer = &g->posix_timers->slots[i];
      if (timer->state == TIMER_LIVE && timer->deadline && timer->signo && cpu_clock(timer->clock)) {
        active = 1;
        break;
      }
    }
  }
  __atomic_store_n(&g->posix_cpu_active, active, __ATOMIC_RELEASE);
}

static uint64
cpu_ticks(struct linux_cpu_usage usage)
{
  uint64 count = add_ticks(usage.user, usage.system), interval = clock_tick_interval();
  return count > ~0UL / interval ? ~0UL : count * interval;
}

static uint64
thread_now(struct proc *thread)
{
  struct linux_cpu_usage usage = {
    __atomic_load_n(&thread->user_ticks, __ATOMIC_RELAXED),
    __atomic_load_n(&thread->system_ticks, __ATOMIC_RELAXED),
  };
  return cpu_ticks(usage);
}

static uint64
group_now(struct task_group *group)
{
  struct linux_cpu_usage usage;
  proc_group_cpu_ticks_locked(group, &usage);
  return cpu_ticks(usage);
}

static uint64
timer_now(struct linux_posix_timer *timer)
{
  if (timer->clock == CLOCK_THREAD_CPU)
    return timer->thread ? thread_now(timer->thread) : 0;
  if (timer->clock == CLOCK_PROCESS_CPU) return group_now(timer->group);
  return r_time();
}

static uint64
advance_timer(struct linux_posix_timer *timer, uint64 now)
{
  if (timer->interval) {
    uint64 late = now - timer->deadline;
    timer->deadline = add_ticks(now, timer->interval - late % timer->interval);
    if (timer->deadline <= now) timer->deadline = 0;
    return late / timer->interval;
  }
  timer->deadline = 0;
  return 0;
}

static int
timer_expire_locked(struct linux_posix_timer *timer, uint64 now)
{
  uint64 overrun = advance_timer(timer, now);
  struct linux_signal_info info = {
    .code = LINUX_SI_TIMER, .sender = timer->id, .address = timer->value,
    .utime = timer->generation, .stime = ++timer->sequence,
    .status = overrun > 0x7fffffffU ? 0x7fffffffU : overrun,
  };
  int queued, sig = timer->signo;
  int kick = proc_group_timer_event_locked(timer->group, sig, info, &queued);
  // SIGKILL can cancel the group and free this timer during notification.
  if (sig != LINUX_SIGKILL && timer->deadline && !cpu_clock(timer->clock)) {
    // A blocked or ignored high-frequency signal must not keep the CPU in
    // its timer interrupt. Preserve the phase and catch up on dequeue.
    uint64 earliest = queued == 1 ? now : add_ticks(now, clock_tick_interval());
    wall_insert(timer, timer->deadline > earliest ? timer->deadline : earliest);
  }
  return kick;
}

void
linux_posix_timer_clock_tick(uint64 now)
{
  uint64 next = linux_posix_timer_next_deadline();
  if (!next || next > now) return;
  int wake = 0;
  proc_signal_lock();
  while (wall_timers && wall_timers->wake_tick <= now) {
    struct linux_posix_timer *timer = wall_timers;
    wall_remove(timer);
    wake |= timer_expire_locked(timer, now);
  }
  proc_signal_unlock();
  if (wake) proc_group_kick();
}

void
linux_posix_timer_cpu_tick(struct proc *p)
{
  struct task_group *g = p->group;
  if (!__atomic_load_n(&g->posix_cpu_active, __ATOMIC_ACQUIRE)) return;
  int wake = 0, sampled_group = 0;
  uint64 process_time = 0, thread_time = thread_now(p);
  proc_signal_lock();
  for (uint i = 0; g->posix_timers && i < POSIX_TIMER_CAPACITY; i++) {
    struct linux_posix_timer *timer = &g->posix_timers->slots[i];
    if (timer->state != TIMER_LIVE || !timer->deadline || !timer->signo ||
        !cpu_clock(timer->clock) || (timer->clock == CLOCK_THREAD_CPU && timer->thread != p))
      continue;
    if (timer->clock == CLOCK_PROCESS_CPU && !sampled_group) {
      process_time = group_now(g);
      sampled_group = 1;
    }
    uint64 now = timer->clock == CLOCK_PROCESS_CPU ? process_time : thread_time;
    if (timer->deadline <= now) wake |= timer_expire_locked(timer, now);
  }
  publish_cpu_active(g);
  proc_signal_unlock();
  if (wake) proc_group_kick();
}

void
linux_posix_timer_thread_exit_locked(struct proc *p)
{
  struct task_group *g = p->group;
  if (!g->posix_timers) return;
  for (uint i = 0; i < POSIX_TIMER_CAPACITY; i++) {
    struct linux_posix_timer *timer = &g->posix_timers->slots[i];
    if (timer->thread == p) {
      timer->thread = 0;
      timer->deadline = timer->interval = 0;
    }
  }
  publish_cpu_active(g);
}

void
linux_posix_timer_cancel_locked(struct task_group *g)
{
  if (!g->posix_timers) return;
  uint signals = 0;
  for (uint i = 0; i < POSIX_TIMER_CAPACITY; i++) {
    struct linux_posix_timer *timer = &g->posix_timers->slots[i];
    wall_remove(timer);
    if (timer->signo) signals++;
  }
  linux_signal_timer_slots_release_locked(g, signals);
  kfree(g->posix_timers);
  g->posix_timers = 0;
  publish_cpu_active(g);
}

static void
delete_timer_locked(struct linux_posix_timer *timer)
{
  struct task_group *g = timer->group;
  wall_remove(timer);
  if (timer->signo) linux_signal_timer_slots_release_locked(g, 1);
  memset(timer, 0, sizeof(*timer));
  if (!--g->posix_timers->used) {
    kfree(g->posix_timers);
    g->posix_timers = 0;
  }
  publish_cpu_active(g);
}

void
linux_posix_timer_dequeued(struct task_group *g, struct linux_signal_info *info)
{
  if (info->code != LINUX_SI_TIMER) return;
  int rearm = 0;
  proc_signal_lock();
  struct linux_posix_timer *timer = find_timer(g, info->sender, TIMER_LIVE);
  if (timer && timer->generation == info->utime && timer->last_sequence < info->stime) {
    if (!cpu_clock(timer->clock) && timer->interval && timer->deadline &&
        timer->sequence == info->stime) {
      uint64 now = r_time();
      if (timer->deadline <= now) {
        uint64 missed = advance_timer(timer, now);
        uint64 room = 0x7fffffffU - info->status;
        info->status += missed >= room ? room : missed + 1;
      }
      wall_remove(timer);
      if (timer->deadline) {
        wall_insert(timer, timer->deadline);
        rearm = 1;
      }
    }
    timer->last_sequence = info->stime;
    timer->overrun = info->status;
  }
  proc_signal_unlock();
  if (rearm) boot_clock_rearm();
}

static int
copy_value(struct proc *p, uint64 addr, void *value, uint size)
{
  if (!addr || addr >= TF_BANK_BASE || size > TF_BANK_BASE - addr ||
      copyout(p->mm->root, p->mm->sz, addr, value, size))
    return -14;
  return 0;
}

static int
read_value(struct proc *p, uint64 addr, void *value, uint size)
{
  if (!addr || addr >= TF_BANK_BASE || size > TF_BANK_BASE - addr ||
      copyin(p->mm->root, p->mm->sz, value, addr, size))
    return -14;
  return 0;
}

uint64
sys_linux_timer_create(void)
{
  int clock;
  uint64 event_addr, id_addr;
  argint(0, &clock);
  argaddr(1, &event_addr);
  argaddr(2, &id_addr);
  switch (clock) {
  case CLOCK_REALTIME: case CLOCK_MONOTONIC: case CLOCK_BOOTTIME:
  case CLOCK_PROCESS_CPU: case CLOCK_THREAD_CPU:
    break;
  case CLOCK_TAI: {
    uint64 now;
    int error = boot_tai_ns(&now);
    if (error) return error;
    break;
  }
  case CLOCK_MONOTONIC_RAW: case CLOCK_REALTIME_COARSE: case CLOCK_MONOTONIC_COARSE:
  case CLOCK_REALTIME_ALARM: case CLOCK_BOOTTIME_ALARM:
    return -95;
  default:
    return -22;
  }
  struct proc *p = myproc();
  struct timer_event event = {.notify = SIGEV_SIGNAL, .signo = LINUX_SIGALRM};
  if (event_addr && read_value(p, event_addr, &event, sizeof(event))) return -14;
  if (event.notify == SIGEV_THREAD || event.notify == SIGEV_THREAD_ID) return -95;
  if (event.notify != SIGEV_NONE &&
      (event.notify != SIGEV_SIGNAL || event.signo < 1 || event.signo > LINUX_NSIG))
    return -22;
  struct task_group *g = p->group;
  proc_signal_lock();
  if (g->phase != GROUP_RUNNING || g->exit_kind) {
    proc_signal_unlock();
    return -4;
  }
  if (g->posix_timer_nextid > 0x7fffffffU ||
      (g->posix_timers && g->posix_timers->used == POSIX_TIMER_CAPACITY)) {
    proc_signal_unlock();
    return -11;
  }
  int sends_signal = event.notify != SIGEV_NONE;
  if (sends_signal && linux_signal_timer_slot_reserve_locked(g)) {
    proc_signal_unlock();
    return -11;
  }
  if (!g->posix_timers) {
    g->posix_timers = kalloc();
    if (!g->posix_timers) {
      if (sends_signal) linux_signal_timer_slots_release_locked(g, 1);
      proc_signal_unlock();
      return -11;
    }
    memset(g->posix_timers, 0, sizeof(*g->posix_timers));
  }
  struct linux_posix_timer *timer = g->posix_timers->slots;
  while (timer->state != TIMER_FREE) timer++;
  int id = g->posix_timer_nextid++;
  *timer = (struct linux_posix_timer) {
    .group = g, .thread = clock == CLOCK_THREAD_CPU ? p : 0,
    .id = id, .clock = clock, .state = TIMER_RESERVED,
    .signo = sends_signal ? event.signo : 0,
    .value = event_addr ? event.value : (uint)id,
  };
  g->posix_timers->used++;
  proc_signal_unlock();
  int error = copy_value(p, id_addr, &id, sizeof(id));
  proc_signal_lock();
  timer = find_timer(g, id, TIMER_RESERVED);
  if (!timer) error = -4;
  else if (error || g->phase != GROUP_RUNNING || g->exit_kind) {
    delete_timer_locked(timer);
    if (!error) error = -4;
  } else {
    timer->state = TIMER_LIVE;
  }
  proc_signal_unlock();
  return error;
}

static int
valid_time(struct timer_timespec t)
{
  return t.sec >= 0 && t.nsec >= 0 && t.nsec < NSEC_PER_SEC;
}

static uint64
time_ns(struct timer_timespec t)
{
  uint64 fraction = t.nsec;
  return (uint64)t.sec > (KTIME_MAX_NS - fraction) / NSEC_PER_SEC ?
         KTIME_MAX_NS : (uint64)t.sec * NSEC_PER_SEC + fraction;
}

static struct timer_timespec
ns_time(uint64 ns)
{
  return (struct timer_timespec){ns / NSEC_PER_SEC, ns % NSEC_PER_SEC};
}

static struct timer_setting
timer_snapshot(struct linux_posix_timer *timer, uint64 now)
{
  if (cpu_clock(timer->clock) && !timer->deadline) return (struct timer_setting){0};
  struct timer_setting out = { .interval = ns_time(clock_ticks_to_ns(timer->interval)) };
  if (!timer->deadline) return out;
  if (timer->deadline > now)
    out.value = ns_time(clock_ticks_to_ns(timer->deadline - now));
  else if (timer->interval)
    out.value = ns_time(clock_ticks_to_ns(timer->interval - (now - timer->deadline) % timer->interval));
  else if (timer->signo)
    out.value.nsec = 1;
  return out;
}

uint64
sys_linux_timer_gettime(void)
{
  int id;
  uint64 addr;
  argint(0, &id);
  argaddr(1, &addr);
  struct proc *p = myproc();
  proc_signal_lock();
  struct linux_posix_timer *timer = find_timer(p->group, id, TIMER_LIVE);
  if (!timer) {
    proc_signal_unlock();
    return -22;
  }
  struct timer_setting value = timer_snapshot(timer, timer_now(timer));
  proc_signal_unlock();
  return copy_value(p, addr, &value, sizeof(value));
}

uint64
sys_linux_timer_getoverrun(void)
{
  int id;
  argint(0, &id);
  proc_signal_lock();
  struct linux_posix_timer *timer = find_timer(myproc()->group, id, TIMER_LIVE);
  int result = timer ? timer->overrun : -22;
  proc_signal_unlock();
  return result;
}

uint64
sys_linux_timer_settime(void)
{
  int id, flags;
  uint64 addr, old_addr;
  argint(0, &id);
  argint(1, &flags);
  argaddr(2, &addr);
  argaddr(3, &old_addr);
  if (!addr) return -22;
  struct proc *p = myproc();
  struct timer_setting value;
  if (read_value(p, addr, &value, sizeof(value))) return -14;
  if (!valid_time(value.value) || !valid_time(value.interval)) return -22;
  uint64 expiry_ns = time_ns(value.value), interval_ns = time_ns(value.interval);
  proc_signal_lock();
  struct linux_posix_timer *timer = find_timer(p->group, id, TIMER_LIVE);
  if (!timer) {
    proc_signal_unlock();
    return -22;
  }
  if (timer->clock == CLOCK_THREAD_CPU && !timer->thread) {
    proc_signal_unlock();
    return -3;
  }
  uint64 now = timer_now(timer), deadline = 0;
  if (expiry_ns) {
    if (!(flags & TIMER_ABSTIME)) {
      deadline = add_ticks(now, clock_ns_to_ticks(expiry_ns));
    } else if (timer->clock == CLOCK_REALTIME || timer->clock == CLOCK_TAI) {
      uint64 realtime;
      int error = timer->clock == CLOCK_TAI ? boot_tai_ns(&realtime) : boot_realtime_ns(&realtime);
      if (error) {
        proc_signal_unlock();
        return error;
      }
      deadline = add_ticks(now, expiry_ns > realtime ? clock_ns_to_ticks(expiry_ns - realtime) : 0);
    } else {
      deadline = clock_ns_to_ticks(expiry_ns);
    }
    if (!deadline) deadline = 1; // Zero is reserved for a disarmed timer.
  }
  struct timer_setting old = timer_snapshot(timer, now);
  wall_remove(timer);
  timer->deadline = deadline;
  timer->interval = deadline ? clock_ns_to_ticks(interval_ns) : 0;
  timer->generation = ++next_generation;
  timer->sequence = timer->last_sequence = 0;
  timer->overrun = 0;
  struct task_group *g = p->group;
  int armed_wall = deadline && timer->signo && !cpu_clock(timer->clock), wake = 0;
  if (deadline && timer->signo && deadline <= now)
    wake = timer_expire_locked(timer, now);
  else if (armed_wall)
    wall_insert(timer, timer->deadline);
  publish_cpu_active(g);
  proc_signal_unlock();
  if (armed_wall) boot_clock_rearm();
  if (wake) proc_group_kick();
  return old_addr ? copy_value(p, old_addr, &old, sizeof(old)) : 0;
}

uint64
sys_linux_timer_delete(void)
{
  int id;
  argint(0, &id);
  proc_signal_lock();
  struct linux_posix_timer *timer = find_timer(myproc()->group, id, TIMER_LIVE);
  if (!timer) {
    proc_signal_unlock();
    return -22;
  }
  delete_timer_locked(timer);
  proc_signal_unlock();
  return 0;
}
