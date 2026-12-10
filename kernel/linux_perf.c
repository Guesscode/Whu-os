// Counting-only per-task software clocks. A descriptor continues to refer to
// the original task after dup/fork, and keeps its final value after task exit.
#include "types.h"
#include "param.h"
#include "arch.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "proc.h"
#include "fs.h"
#include "file.h"
#include "defs.h"
#include "fcntl.h"
#include "linux_perf.h"
#include "linux_poll.h"
#include "boot/boot.h"

enum {
  PERF_SOFTWARE = 1, CLOCK_CPU = 0, CLOCK_TASK = 1,
  ENABLED_TIME = 1, RUNNING_TIME = 2, EVENT_ID = 4, LOST_SAMPLES = 16,
  ATTR_DISABLED = 1, ATTR_EXCLUDE_USER = 1 << 4, ATTR_EXCLUDE_KERNEL = 1 << 5,
  ATTR_EXCLUDE_HV = 1 << 6, ATTR_EXCLUDE_IDLE = 1 << 7,
  PERF_CLOEXEC = 8, IOC_ENABLE = 0x2400, IOC_DISABLE = 0x2401, IOC_RESET = 0x2403,
  IOC_ID = 0x80082407,
};

// The initial 64-byte ABI is sufficient for counting these events. Later
// compatible attr sizes are accepted when all extension bytes are zero.
struct perf_attr {
  uint type, size;
  uint64 config, period, sample_type, read_format, flags;
  uint wakeup, breakpoint;
  uint64 config1;
};
_Static_assert(sizeof(struct perf_attr) == 64, "perf_event_attr initial ABI");

struct linux_perf_event {
  struct proc *target; // Permanent task slot. Its lock protects even detached counters.
  struct linux_perf_event *next;
  uint64 id, format, start, elapsed, reset;
  int enabled, detached;
};
static uint64 next_event_id;

static uint64
task_clock(struct proc *p)
{
  return p->perf_runtime + (p->perf_start ? r_time() - p->perf_start : 0);
}

static uint64
event_clock(struct linux_perf_event *event)
{
  return event->elapsed + (event->enabled ? task_clock(event->target) - event->start : 0);
}

static int
read_attr(struct proc *p, uint64 address, struct perf_attr *attr)
{
  struct { uint type, size; } head;
  if (copyin(p->mm->root, p->mm->sz, (char *)&head, address, sizeof(head)) < 0) return -14;
  uint size = head.size ? head.size : sizeof(*attr);
  if (size < sizeof(*attr) || size > PGSIZE) goto bad_size;
  if (copyin(p->mm->root, p->mm->sz, (char *)attr, address, sizeof(*attr)) < 0) return -14;
  for (uint offset = sizeof(*attr); offset < size;) {
    char tail[32];
    uint bytes = size - offset < sizeof(tail) ? size - offset : sizeof(tail);
    if (copyin(p->mm->root, p->mm->sz, tail, address + offset, bytes) < 0) return -14;
    for (uint i = 0; i < bytes; i++) if (tail[i]) goto bad_size;
    offset += bytes;
  }
  return 0;
bad_size:
  size = sizeof(*attr);
  if (copyout(p->mm->root, p->mm->sz, address + sizeof(uint), (char *)&size, sizeof(size)) < 0)
    return -14;
  return -7;
}

uint64
sys_linux_perf_event_open(void)
{
  uint64 address, flags;
  int tid, cpu, groupfd;
  argaddr(0, &address); argint(1, &tid); argint(2, &cpu);
  argint(3, &groupfd); argaddr(4, &flags);
  if (flags & ~PERF_CLOEXEC) return -22;
  struct proc *p = myproc();
  struct perf_attr attr;
  int error = read_attr(p, address, &attr);
  if (error) return error;
  if (tid < -1 || cpu < -1 || (tid == -1 && cpu == -1) || groupfd < -1) return -22;
  if (cpu != -1 || tid == -1) return -95;
  if (groupfd >= 0) {
    struct file *group = proc_fdget(p, groupfd);
    if (!group) return -9;
    error = group->type == FD_PERF ? -95 : -9;
    fileclose(group);
    return error;
  }
  if (attr.type != PERF_SOFTWARE || (attr.config != CLOCK_CPU && attr.config != CLOCK_TASK)) return -2;
  // Privilege exclusions filter overflow samples in the Linux software-clock
  // PMU. Counting-only software clocks accumulate scheduled time in all modes.
  const uint64 supported_flags = ATTR_DISABLED | ATTR_EXCLUDE_USER | ATTR_EXCLUDE_KERNEL |
                                 ATTR_EXCLUDE_HV | ATTR_EXCLUDE_IDLE;
  if (attr.period || attr.sample_type || attr.wakeup || attr.breakpoint || attr.config1 ||
      (attr.flags & ~supported_flags) ||
      (attr.read_format & ~(uint64)(ENABLED_TIME | RUNNING_TIME | EVENT_ID | LOST_SAMPLES)))
    return -95;

  struct linux_perf_event *event = (void *)kalloc();
  if (!event) return -12;
  struct file *file = filealloc();
  if (!file) { kfree(event); return -23; }
  // Attaching, context switching and the task's terminal snapshot all use
  // target.lock. A reused PID can never change an existing event's owner.
  struct proc *target = proc_perf_target(tid, &error);
  if (!target) { kfree(event); fileclose(file); return error; }
  if (!target->perf_events) {
    target->perf_runtime = 0;
    target->perf_start = target->state == RUNNING ? r_time() : 0;
  }
  *event = (struct linux_perf_event){.target = target, .next = target->perf_events,
    .id = __atomic_add_fetch(&next_event_id, 1, __ATOMIC_RELAXED),
    .format = attr.read_format, .enabled = !(attr.flags & ATTR_DISABLED), .start = task_clock(target)};
  target->perf_events = event;
  release(&target->lock);
  file->type = FD_PERF;
  file->perf = event;
  file->readable = file->writable = 1;
  file->status_flags = O_RDWR;
  int fd = fdalloc_from(file, 0, !!(flags & PERF_CLOEXEC));
  if (fd >= 0) return fd;
  fileclose(file);
  return -24;
}

int
linux_perf_detach_locked(struct proc *p)
{
  if (!p->perf_events) return 0;
  uint64 final = task_clock(p);
  while (p->perf_events) {
    struct linux_perf_event *event = p->perf_events;
    p->perf_events = event->next;
    event->next = 0;
    if (event->enabled) event->elapsed += final - event->start;
    event->enabled = 0;
    event->detached = 1;
  }
  p->perf_start = p->perf_runtime = 0;
  return 1;
}

void
linux_perf_close(struct linux_perf_event *event)
{
  struct proc *p = event->target;
  acquire(&p->lock);
  if (!event->detached) {
    struct linux_perf_event **link = &p->perf_events;
    while (*link != event) link = &(*link)->next;
    *link = event->next;
    if (!p->perf_events) p->perf_start = p->perf_runtime = 0;
  }
  release(&p->lock);
  kfree(event);
}

int
linux_perf_poll(struct linux_perf_event *event)
{
  acquire(&event->target->lock);
  int ready = event->detached ? LINUX_POLLHUP : 0;
  release(&event->target->lock);
  return ready;
}

int
linux_perf_ioctl(struct linux_perf_event *event, uint request, uint64 arg)
{
  if (request == IOC_ID) {
    struct proc *p = myproc();
    return copyout(p->mm->root, p->mm->sz, arg, (char *)&event->id, sizeof(event->id)) < 0 ? -14 : 0;
  }
  if (request != IOC_ENABLE && request != IOC_DISABLE && request != IOC_RESET) return -25;
  if (arg & ~1UL) return -22;
  acquire(&event->target->lock);
  if (request == IOC_RESET) {
    event->reset = event_clock(event);
  } else if (request == IOC_DISABLE && event->enabled) {
    event->elapsed = event_clock(event);
    event->enabled = 0;
  } else if (request == IOC_ENABLE && !event->enabled && !event->detached) {
    event->start = task_clock(event->target);
    event->enabled = 1;
  }
  release(&event->target->lock);
  return 0;
}

// perf's Linux file operations use read(), so readv performs one record
// read per vector and stops at the first short result.
static int
read_record(struct linux_perf_event *event, uint64 address, uint64 bytes)
{
  uint64 words[5];
  acquire(&event->target->lock);
  uint64 elapsed = event_clock(event);
  int n = 0;
  words[n++] = clock_ticks_to_ns(elapsed - event->reset);
  uint64 ns = clock_ticks_to_ns(elapsed);
  if (event->format & ENABLED_TIME) words[n++] = ns;
  if (event->format & RUNNING_TIME) words[n++] = ns;
  if (event->format & EVENT_ID) words[n++] = event->id;
  if (event->format & LOST_SAMPLES) words[n++] = 0;
  release(&event->target->lock);
  uint size = n * sizeof(*words);
  if (bytes < size) return -28;
  struct proc *p = myproc();
  if (copyout(p->mm->root, p->mm->sz, address, (char *)words, size) < 0) return -14;
  return size;
}

long
linux_perf_read(struct linux_perf_event *event, struct file_iovec **pages, int count, int bytes)
{
  int done = 0;
  for (int i = 0; i < count && done < bytes; i++) {
    const struct file_iovec *v = file_iov_at(pages, i);
    if (!v->len) continue;
    uint64 length = v->len < (uint64)(bytes - done) ? v->len : (uint64)(bytes - done);
    int result = read_record(event, v->base, length);
    if (result < 0) return done ? done : result;
    done += result;
    if ((uint64)result < length) break;
  }
  return done;
}
