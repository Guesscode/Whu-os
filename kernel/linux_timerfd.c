#include "types.h"
#include "arch.h"
#include "param.h"
#include "memlayout.h"
#include "fs.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "file.h"
#include "proc.h"
#include "defs.h"
#include "fcntl.h"
#include "boot/boot.h"
#include "linux_mmap.h"
#include "linux_poll.h"
#include "linux_signal.h"
#include "linux_timerfd.h"

#define NS_PER_SECOND 1000000000UL
#define KTIME_MAX_NS 0x7fffffffffffffffUL
#define TFD_TIMER_ABSTIME 1
#define TFD_TIMER_CANCEL_ON_SET 2

enum { TIMERFD_REALTIME = 0, TIMERFD_MONOTONIC = 1, TIMERFD_BOOTTIME = 7 };

struct timerfd_time {
  long sec, nsec;
};

struct timerfd_spec {
  struct timerfd_time interval, value;
};

_Static_assert(sizeof(struct timerfd_spec) == 32, "LP64 timerfd itimerspec");

struct linux_timerfd {
  struct linux_timerfd *next;
  uint64 deadline, interval, wake_tick;
  int clock, wall_deadline;
};

static struct spinlock timerfd_lock;
static struct linux_timerfd *timers;
static uint64 next_wake_tick;

void
linux_timerfd_init(void)
{
  initlock(&timerfd_lock, "timerfd");
}

uint64
linux_timerfd_next_deadline(void)
{
  return __atomic_load_n(&next_wake_tick, __ATOMIC_ACQUIRE);
}

static void
publish_deadline_locked(void)
{
  __atomic_store_n(&next_wake_tick, timers ? timers->wake_tick : 0,
                   __ATOMIC_RELEASE);
}

static void
unqueue_locked(struct linux_timerfd *timer)
{
  if (!timer->wake_tick) return;
  struct linux_timerfd **link = &timers;
  while (*link && *link != timer)
    link = &(*link)->next;
  if (!*link) panic("timerfd queue");
  *link = timer->next;
  timer->next = 0;
  timer->wake_tick = 0;
  publish_deadline_locked();
}

static uint64
saturating_sum(uint64 base, uint64 delta, uint64 limit)
{
  return base >= limit || delta > limit - base ? limit : base + delta;
}

static void
queue_locked(struct linux_timerfd *timer, uint64 now)
{
  struct linux_timerfd **link = &timers;
  uint64 ticks = clock_ns_to_ticks(timer->deadline - now);
  timer->wake_tick = saturating_sum(r_time(), ticks, ~0UL);
  while (*link && (*link)->wake_tick <= timer->wake_tick)
    link = &(*link)->next;
  timer->next = *link;
  *link = timer;
  publish_deadline_locked();
}

void
linux_timerfd_clock_tick(uint64 now)
{
  uint64 first = linux_timerfd_next_deadline();
  if (!first || first > now) return;

  int expired = 0;
  acquire(&timerfd_lock);
  while (timers && timers->wake_tick <= now) {
    struct linux_timerfd *timer = timers;
    unqueue_locked(timer);
    // A periodic timer stays off the hardware queue until a reader takes
    // the expirations. A short interval cannot create an interrupt storm.
    wakeup(timer);
    expired = 1;
  }
  release(&timerfd_lock);
  // The existing poll/select wait channel is shared with periodic ticks.
  if (expired) wakeup(&ticks);
}

void
linux_timerfd_close(struct linux_timerfd *timer)
{
  acquire(&timerfd_lock);
  unqueue_locked(timer);
  release(&timerfd_lock);
  kfree((char *)timer);
}

static int
valid_time(struct timerfd_time time)
{
  return time.sec >= 0 && time.nsec >= 0 && (uint64)time.nsec < NS_PER_SECOND;
}

static uint64
time_ns(struct timerfd_time time)
{
  uint64 frac = time.nsec;
  if ((uint64)time.sec > (KTIME_MAX_NS - frac) / NS_PER_SECOND) return KTIME_MAX_NS;
  return (uint64)time.sec * NS_PER_SECOND + frac;
}

static struct timerfd_time
ns_time(uint64 ns)
{
  return (struct timerfd_time){ns / NS_PER_SECOND, ns % NS_PER_SECOND};
}

static int
timer_now(int wall, uint64 *now)
{
  if (wall) return boot_realtime_ns(now);
  *now = clock_ticks_to_ns(r_time());
  return 0;
}

static uint64
remaining_locked(const struct linux_timerfd *timer, uint64 now)
{
  if (!timer->deadline) return 0;
  if (timer->deadline > now) return timer->deadline - now;
  if (!timer->interval) return 0;
  return timer->interval - (now - timer->deadline) % timer->interval;
}

static int
snapshot_locked(const struct linux_timerfd *timer, struct timerfd_spec *value)
{
  uint64 now = 0;
  int error = timer->deadline ? timer_now(timer->wall_deadline, &now) : 0;
  if (error) return error;
  value->interval = ns_time(timer->interval);
  value->value = ns_time(remaining_locked(timer, now));
  return 0;
}

int
linux_timerfd_poll(struct linux_timerfd *timer)
{
  uint64 now;
  acquire(&timerfd_lock);
  int ready = timer->deadline && !timer_now(timer->wall_deadline, &now) &&
              timer->deadline <= now;
  release(&timerfd_lock);
  return ready ? LINUX_POLLIN : 0;
}

static int
take_expirations(struct linux_timerfd *timer, int nonblock, uint64 *count)
{
  uint64 now = 0;
  acquire(&timerfd_lock);
  for (;;) {
    if (timer->deadline) {
      int error = timer_now(timer->wall_deadline, &now);
      if (error) { release(&timerfd_lock); return error; }
      if (timer->deadline <= now) break;
    }
    if (nonblock) { release(&timerfd_lock); return -11; }

    int error = sleep_prepare_interruptible(timer);
    release(&timerfd_lock);
    if (error) return error == -4 ? -LINUX_ERESTARTSYS : error;
    sleep();
    acquire(&timerfd_lock);
  }

  unqueue_locked(timer);
  int rearm = 0;
  *count = 1;
  if (timer->interval) {
    uint64 remaining = remaining_locked(timer, now);
    *count += (now - timer->deadline) / timer->interval;
    timer->deadline = saturating_sum(now, remaining, KTIME_MAX_NS);
    if (timer->deadline > now) {
      queue_locked(timer, now);
      rearm = 1;
    } else timer->deadline = 0;
  } else timer->deadline = 0;
  release(&timerfd_lock);
  if (rearm) boot_clock_rearm();
  return 0;
}

long
linux_timerfd_read(struct file *file, struct file_iovec **pages, int count, int total)
{
  uint64 expirations;
  if (total < (int)sizeof(expirations)) return -22;
  int rc = take_expirations(file->timerfd, filegetflags(file) & LINUX_O_NONBLOCK,
                            &expirations);
  if (rc) return rc;

  // Like Linux, a fault during the read consumes the expiration count.
  struct proc *p = myproc();
  uint done = 0;
  for (int i = 0; i < count && done < sizeof(expirations); i++) {
    const struct file_iovec *v = file_iov_at(pages, i);
    for (uint64 off = 0; off < v->len && done < sizeof(expirations);) {
      uint64 address = v->base + off;
      if (address < v->base || address >= TF_BANK_BASE) return done ? (long)done : -14;
      uint64 bytes = sizeof(expirations) - done;
      if (bytes > v->len - off) bytes = v->len - off;
      uint64 page = PGSIZE - address % PGSIZE;
      if (bytes > page) bytes = page;
      if (copyout(p->mm->root, p->mm->sz, address, (char *)&expirations + done, bytes))
        return done ? (long)done : -14;
      done += bytes;
      off += bytes;
    }
  }
  return done;
}

uint64
sys_linux_timerfd_create(void)
{
  int clock, flags;
  argint(0, &clock);
  argint(1, &flags);
  if (flags & ~(LINUX_O_CLOEXEC | LINUX_O_NONBLOCK)) return -22;
  if (clock != TIMERFD_REALTIME && clock != TIMERFD_MONOTONIC &&
      clock != TIMERFD_BOOTTIME) return -22;

  struct linux_timerfd *timer = (void *)kalloc();
  if (!timer) return -12;
  struct file *file = filealloc();
  if (!file) { kfree((char *)timer); return -23; }
  *timer = (struct linux_timerfd){.clock = clock};
  file->type = FD_TIMERFD;
  file->readable = file->writable = 1;
  file->status_flags = O_RDWR | (flags & LINUX_O_NONBLOCK);
  file->timerfd = timer;
  int fd = fdalloc_from(file, 0, !!(flags & LINUX_O_CLOEXEC));
  if (fd >= 0) return fd;
  fileclose(file);
  return -24;
}

static int
copy_spec_out(struct proc *p, uint64 addr, struct timerfd_spec *value)
{
  if (addr >= TF_BANK_BASE || sizeof(*value) > TF_BANK_BASE - addr) return -14;
  linux_mmap_prepare_user(p, addr, sizeof(*value), 2);
  return copyout(p->mm->root, p->mm->sz, addr, (char *)value, sizeof(*value)) ? -14 : 0;
}

uint64
sys_linux_timerfd_settime(void)
{
  int fd, flags;
  uint64 new_addr, old_addr;
  struct timerfd_spec request, previous;
  struct proc *p = myproc();
  argint(0, &fd);
  argint(1, &flags);
  argaddr(2, &new_addr);
  argaddr(3, &old_addr);

  if (new_addr >= TF_BANK_BASE || sizeof(request) > TF_BANK_BASE - new_addr) return -14;
  linux_mmap_prepare_user(p, new_addr, sizeof(request), 1);
  if (copyin(p->mm->root, p->mm->sz, (char *)&request, new_addr, sizeof(request))) return -14;
  if ((flags & ~(TFD_TIMER_ABSTIME | TFD_TIMER_CANCEL_ON_SET)) ||
      !valid_time(request.value) || !valid_time(request.interval)) return -22;

  struct file *file = proc_fdget(p, fd);
  if (!file) return -9;
  if (file->type != FD_TIMERFD) { fileclose(file); return -22; }
  struct linux_timerfd *timer = file->timerfd;
  uint64 value = time_ns(request.value), now = 0;
  int absolute = flags & TFD_TIMER_ABSTIME;
  int wall = absolute && timer->clock == TIMERFD_REALTIME;
  // The wall clock in this kernel has a fixed boot-time offset. With no
  // clock adjustment path there is no CANCEL_ON_SET event to report.
  acquire(&timerfd_lock);
  int error = value ? timer_now(wall, &now) : 0;
  if (!error && old_addr) error = snapshot_locked(timer, &previous);
  int ready = 0;
  if (!error) {
    unqueue_locked(timer);
    timer->wall_deadline = wall;
    timer->interval = time_ns(request.interval);
    timer->deadline = !value || absolute ? value : saturating_sum(now, value, KTIME_MAX_NS);
    if (timer->deadline > now) queue_locked(timer, now);
    else if (timer->deadline) {
      wakeup(timer);
      ready = 1;
    }
  }
  release(&timerfd_lock);
  if (ready) wakeup(&ticks);
  if (!error) boot_clock_rearm();
  fileclose(file);

  // The new timer is visible even if reporting the old spec returns EFAULT.
  return !error && old_addr ? copy_spec_out(p, old_addr, &previous) : error;
}

uint64
sys_linux_timerfd_gettime(void)
{
  int fd;
  uint64 addr;
  argint(0, &fd);
  argaddr(1, &addr);
  struct proc *p = myproc();
  struct file *file = proc_fdget(p, fd);
  if (!file) return -9;
  if (file->type != FD_TIMERFD) { fileclose(file); return -22; }

  struct timerfd_spec value;
  acquire(&timerfd_lock);
  int error = snapshot_locked(file->timerfd, &value);
  release(&timerfd_lock);
  fileclose(file);
  return error ? error : copy_spec_out(p, addr, &value);
}
