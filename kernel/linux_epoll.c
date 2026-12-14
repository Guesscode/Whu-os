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
#include "linux_epoll.h"

enum { EP_CTL_ADD = 1, EP_CTL_DEL = 2, EP_CTL_MOD = 3, EP_WATCH_LIMIT = 64,
       EP_NEST_LIMIT = 5, EP_CYCLE = EP_NEST_LIMIT * 2 + 1 };
#define EP_EDGE (1U << 31)
#define EP_ONESHOT (1U << 30)
#define EP_EXCLUSIVE (1U << 28)
#define NS_PER_SECOND 1000000000UL

struct epoll_event {
  uint events;
  uint padding;
  uint64 data;
};

_Static_assert(sizeof(struct epoll_event) == 16 &&
               __builtin_offsetof(struct epoll_event, data) == 8, "RV/LA epoll_event ABI");

struct epoll_watch {
  struct file *file;
  struct linux_epoll *nested;
  uint64 generation, data, delivered;
  int fd;
  uint mask;
  int enabled;
};

struct linux_epoll {
  struct linux_epoll *next;
  uint64 walk;
  uint cursor, result, limit;
  struct epoll_watch watches[EP_WATCH_LIMIT];
};

_Static_assert(sizeof(struct linux_epoll) <= PGSIZE, "epoll fits in one page");

// This lock protects registrations and the lifetime of child links. Polling
// walks at most five nested epolls, with one scan per object per snapshot.
static struct spinlock graph_lock;
static struct linux_epoll *graph;
static uint64 graph_walk;

struct epoll_time {
  long sec, nsec;
};

void
linux_epoll_init(void)
{
  initlock(&graph_lock, "epoll graph");
}

static int
can_watch(const struct file *target)
{
  return target->type == FD_PIPE || target->type == FD_SOCKET ||
         target->type == FD_TIMERFD || target->type == FD_EVENTFD ||
         target->type == FD_PIDFD || target->type == FD_EPOLL ||
         target->type == FD_INOTIFY || target->type == FD_SIGNALFD || target->type == FD_PERF;
}

static uint
graph_height_locked(struct linux_epoll *ep, uint64 walk)
{
  if (ep->walk == walk) return ep->result ? ep->result : EP_CYCLE;
  ep->walk = walk;
  ep->result = 0;
  uint height = 1;
  for (uint i = 0; i < EP_WATCH_LIMIT; i++) {
    struct epoll_watch *watch = &ep->watches[i];
    if (!watch->file || !watch->nested) continue;
    if (file_generation(watch->file) != watch->generation) {
      watch->file = 0;
      continue;
    }
    uint child = graph_height_locked(watch->nested, walk);
    if (child == EP_CYCLE) {
      height = EP_CYCLE;
      break;
    }
    if (height <= child) height = child + 1;
  }
  ep->result = height;
  return height;
}

static int
validate_graph_locked(void)
{
  uint64 walk = ++graph_walk;
  int error = 0;
  for (struct linux_epoll *ep = graph; ep; ep = ep->next) {
    uint height = graph_height_locked(ep, walk);
    if (height == EP_CYCLE) return -40;
    if (height > EP_NEST_LIMIT) error = -22;
  }
  return error;
}

static int
update_watch(struct linux_epoll *ep, struct file *target, int fd, int op,
             const struct epoll_event *event)
{
  if (op != EP_CTL_DEL &&
      ((event->events & EP_EXCLUSIVE) || ((event->events & EP_EDGE) && target->type != FD_PIPE)))
    return -95;

  acquire(&graph_lock);
  struct epoll_watch *match = 0, *hole = 0;
  for (int i = 0; i < EP_WATCH_LIMIT; i++) {
    struct epoll_watch *watch = &ep->watches[i];
    if (watch->file && file_generation(watch->file) != watch->generation)
      watch->file = 0;
    if (!watch->file) {
      if (!hole) hole = watch;
    } else if (watch->file == target && watch->fd == fd)
      match = watch;
  }
  int error = 0;
  if (op == EP_CTL_ADD) {
    if (match) error = -17;
    else if (!hole) error = -28;
    else match = hole;
  } else if (!match) error = -2;
  if (!error) {
    if (op == EP_CTL_DEL) match->file = 0;
    else {
      *match = (struct epoll_watch){
        .file = target, .fd = fd, .generation = target->generation,
        .nested = target->type == FD_EPOLL ? target->epoll : 0,
        .mask = event->events, .data = event->data, .enabled = 1,
        .delivered = ~0UL,
      };
      uint end = (uint)(match - ep->watches) + 1;
      if (end > ep->limit) ep->limit = end;
      if (op == EP_CTL_ADD && match->nested) {
        error = validate_graph_locked();
        if (error) match->file = 0;
      }
    }
  }
  release(&graph_lock);
  return error;
}

static uint poll_locked(struct linux_epoll *, uint64);

static uint
watch_ready(struct epoll_watch *watch, uint64 *sequence, uint64 walk)
{
  if (!watch->file || !watch->enabled) return 0;
  if (watch->nested) {
    if (file_generation(watch->file) != watch->generation) {
      watch->file = 0;
      return 0;
    }
    // The graph lock keeps a closing child alive without taking an extra
    // file reference whose final release would reenter the same lock.
    return poll_locked(watch->nested, walk) & watch->mask;
  }
  struct file *target = filedup_live(watch->file, watch->generation);
  if (!target) {
    watch->file = 0;
    return 0;
  }
  uint ready;
  if (watch->mask & EP_EDGE)
    ready = pipepoll_sequence(target, sequence);
  else ready = filepoll(target);
  // Other registered backends can do their final put under the graph lock.
  fileclose(target);
  ready &= watch->mask | LINUX_POLLERR | LINUX_POLLHUP;
  return (watch->mask & EP_EDGE) && watch->delivered == *sequence ? 0 : ready;
}

static uint
poll_locked(struct linux_epoll *ep, uint64 walk)
{
  if (ep->walk == walk) return ep->result;
  ep->walk = walk;
  ep->result = 0;
  for (uint i = 0; i < EP_WATCH_LIMIT; i++) {
    uint64 sequence = 0;
    if (watch_ready(&ep->watches[i], &sequence, walk)) {
      ep->result = LINUX_POLLIN | LINUX_POLLRDNORM;
      break;
    }
  }
  return ep->result;
}

int
linux_epoll_poll(struct linux_epoll *ep)
{
  acquire(&graph_lock);
  int events = poll_locked(ep, ++graph_walk);
  release(&graph_lock);
  return events;
}

void
linux_epoll_close(struct linux_epoll *ep)
{
  acquire(&graph_lock);
  struct linux_epoll **link = &graph;
  while (*link && *link != ep) link = &(*link)->next;
  if (!*link) panic("epoll graph close");
  *link = ep->next;
  for (struct linux_epoll *other = graph; other; other = other->next)
    for (uint i = 0; i < EP_WATCH_LIMIT; i++)
      if (other->watches[i].nested == ep) {
        other->watches[i].nested = 0;
        other->watches[i].file = 0;
      }
  release(&graph_lock);
  kfree((char *)ep);
}

static int
deliver_events(struct proc *p, struct linux_epoll *ep, uint64 address, int maxevents)
{
  int done = 0;
  acquire(&graph_lock);
  uint64 walk = ++graph_walk;
  uint first = ep->cursor;
  // Unused tail slots never contain registrations. Keep the original
  // rotation order even after a registration extends this prefix.
  for (uint i = 0; i < ep->limit && done < maxevents; i++) {
    uint index = first + i;
    if (index >= ep->limit) index -= ep->limit;
    struct epoll_watch *watch = &ep->watches[index];
    uint64 sequence = 0;
    uint ready = watch_ready(watch, &sequence, walk);
    if (!ready) continue;
    struct epoll_event event = {.events = ready, .data = watch->data};
    if (copyout(p->mm->root, p->mm->sz, address + (uint64)done * sizeof(event),
                (char *)&event, sizeof(event))) {
      if (!done) done = -14;
      break;
    }
    if (watch->mask & EP_EDGE) watch->delivered = sequence;
    if (watch->mask & EP_ONESHOT) watch->enabled = 0;
    ep->cursor = (index + 1) % EP_WATCH_LIMIT;
    done++;
  }
  release(&graph_lock);
  return done;
}

uint64
sys_linux_epoll_create1(void)
{
  int flags;
  argint(0, &flags);
  if (flags & ~LINUX_O_CLOEXEC) return -22;

  struct linux_epoll *ep = (void *)kalloc();
  if (!ep) return -12;
  memset(ep, 0, sizeof(*ep));
  struct file *file = filealloc();
  if (!file) {
    kfree((char *)ep);
    return -23;
  }
  file->type = FD_EPOLL;
  file->readable = file->writable = 1;
  file->epoll = ep;
  file->status_flags = O_RDWR;
  acquire(&graph_lock);
  ep->next = graph;
  graph = ep;
  release(&graph_lock);
  int fd = fdalloc_from(file, 0, !!(flags & LINUX_O_CLOEXEC));
  if (fd >= 0) return fd;
  fileclose(file);
  return -24;
}

uint64
sys_linux_epoll_ctl(void)
{
  int epfd, op, fd;
  uint64 addr;
  struct proc *p = myproc();
  struct epoll_event event;
  argint(0, &epfd);
  argint(1, &op);
  argint(2, &fd);
  argaddr(3, &addr);
  if (op == EP_CTL_ADD || op == EP_CTL_MOD) {
    if (addr >= TF_BANK_BASE || sizeof(event) > TF_BANK_BASE - addr) return -14;
    linux_mmap_prepare_user(p, addr, sizeof(event), 1);
    if (copyin(p->mm->root, p->mm->sz, (char *)&event, addr, sizeof(event))) return -14;
  }

  struct file *ep = proc_fdget(p, epfd), *target = proc_fdget(p, fd);
  int result;
  if (!ep || !target) result = -9;
  else if (ep->type != FD_EPOLL || ep == target) result = -22;
  else if (!can_watch(target)) result = -1;
  else if (op != EP_CTL_ADD && op != EP_CTL_DEL && op != EP_CTL_MOD) result = -22;
  else result = update_watch(ep->epoll, target, fd, op, &event);
  if (ep) fileclose(ep);
  if (target) fileclose(target);
  return result;
}

static uint64
wait_limit(struct linux_wait_restart *saved)
{
  uint64 hz = clock_frequency(), ticks = clock_ns_to_ticks(saved->nsec);
  uint64 left = ~0UL - saved->start;
  if (ticks > left || (uint64)saved->sec > (left - ticks) / hz) return ~0UL;
  return saved->start + saved->sec * hz + ticks;
}

static long
wait_for_events(int precise)
{
  int epfd, maxevents;
  uint64 addr, timeout_arg, mask, mask_size;
  argint(0, &epfd);
  argaddr(1, &addr);
  argint(2, &maxevents);
  argaddr(3, &timeout_arg);
  argaddr(4, &mask);
  argaddr(5, &mask_size);
  struct epoll_time time = {0};
  struct proc *p = myproc();
  struct linux_wait_restart *saved = &p->wait_restart;
  if (saved->active && saved->nr != (int)p->trapframe->a7)
    panic("epoll restart owner");
  if (!saved->active) {
    int timed = precise ? timeout_arg != 0 : (int)timeout_arg >= 0;
    if (precise && timed) {
      if (timeout_arg >= TF_BANK_BASE || sizeof(time) > TF_BANK_BASE - timeout_arg) return -14;
      linux_mmap_prepare_user(p, timeout_arg, sizeof(time), 1);
      if (copyin(p->mm->root, p->mm->sz, (char *)&time, timeout_arg, sizeof(time))) return -14;
      if (time.sec < 0 || time.nsec < 0 || (uint64)time.nsec >= NS_PER_SECOND) return -22;
    } else if (timed) {
      int millis = (int)timeout_arg;
      time.sec = millis / 1000;
      time.nsec = (millis % 1000) * 1000000L;
    }
    if (mask) linux_mmap_prepare_user(p, mask, sizeof(uint64), 1);
    int error = linux_signal_mask_begin(p, mask, mask_size);
    if (error) return error;
    saved->active = 1;
    saved->nr = p->trapframe->a7;
    saved->start = timed && (time.sec || time.nsec) ? r_time() : 0;
    saved->sec = time.sec;
    saved->nsec = time.nsec;
    saved->timed = timed;
    saved->mask_installed = mask != 0;
  }

  int result;
  struct file *file = 0;
  if (maxevents <= 0 || maxevents > 0x7fffffff / (int)sizeof(struct epoll_event)) {
    result = -22;
    goto out;
  }
  uint64 bytes = (uint64)maxevents * sizeof(struct epoll_event);
  if (addr >= TF_BANK_BASE || bytes > TF_BANK_BASE - addr) {
    result = -14;
    goto out;
  }
  file = proc_fdget(p, epfd);
  if (!file) { result = -9; goto out; }
  if (file->type != FD_EPOLL) { result = -22; goto out; }

  if (bytes > EP_WATCH_LIMIT * sizeof(struct epoll_event))
    bytes = EP_WATCH_LIMIT * sizeof(struct epoll_event);
  if (saved->timed && !saved->sec && !saved->nsec) {
    // Nonblocking queries still deliver ready events, including edge/oneshot.
    linux_mmap_prepare_user(p, addr, bytes, 2);
    result = deliver_events(p, file->epoll, addr, maxevents);
    goto out;
  }
  uint64 end = saved->timed ? wait_limit(saved) : 0;
  for (;;) {
    struct poll_generation before = linux_poll_sample(p);
    linux_mmap_prepare_user(p, addr, bytes, 2);
    result = deliver_events(p, file->epoll, addr, maxevents);
    if (result) break;
    uint64 now = r_time();
    if (saved->timed && now >= end) break;
    result = linux_signal_wait_interrupt(p);
    if (result) break;
    result = linux_poll_wait(p, before, end);
    if (result) break;
  }
out:
  if (file) fileclose(file);
  if (result != -LINUX_EQUIESCE && saved->mask_installed)
    linux_signal_mask_end(p, result == -4);
  return result;
}

uint64
sys_linux_epoll_pwait(void)
{
  return wait_for_events(0);
}

uint64
sys_linux_epoll_pwait2(void)
{
  return wait_for_events(1);
}
