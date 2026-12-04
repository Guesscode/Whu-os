#include "types.h"
#include "arch.h"
#include "defs.h"
#include "param.h"
#include "fs.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "file.h"
#include "proc.h"
#include "fcntl.h"
#include "linux_eventfd.h"
#include "linux_poll.h"

#define LINUX_EFD_SEMAPHORE 1
#define EVENTFD_MAX (~0UL - 1)

struct linux_eventfd {
  struct spinlock lock;
  uint64 counter;
  unsigned semaphore;
  unsigned waiters;
};

uint64
sys_linux_eventfd2(void)
{
  int initial, flags;
  argint(0, &initial);
  argint(1, &flags);
  if (flags & ~(LINUX_O_NONBLOCK | LINUX_O_CLOEXEC | LINUX_EFD_SEMAPHORE)) return -22;

  struct linux_eventfd *event = (void *)kalloc();
  if (!event) return -12;
  struct file *file = filealloc();
  if (!file) {
    kfree((char *)event);
    return -23;
  }
  *event = (struct linux_eventfd){.counter = (uint)initial, .semaphore = flags & LINUX_EFD_SEMAPHORE};
  initlock(&event->lock, "eventfd");
  file->type = FD_EVENTFD;
  file->eventfd = event;
  file->readable = file->writable = 1;
  file->status_flags = O_RDWR | (flags & LINUX_O_NONBLOCK);
  int fd = fdalloc_from(file, 0, !!(flags & LINUX_O_CLOEXEC));
  if (fd >= 0) return fd;
  fileclose(file);
  return -24;
}

void
linux_eventfd_close(struct linux_eventfd *event)
{
  // Readers and writers pin the open file while they wait on this object.
  kfree((char *)event);
}

int
linux_eventfd_poll(struct linux_eventfd *event)
{
  acquire(&event->lock);
  uint64 counter = event->counter;
  release(&event->lock);
  return (counter ? LINUX_POLLIN : 0) | (counter < EVENTFD_MAX ? LINUX_POLLOUT : 0);
}

static int
eventfd_wait(struct linux_eventfd *event, int nonblock)
{
  if (nonblock) return -11;
  if (sleep_prepare_interruptible(event) < 0) return -LINUX_ERESTARTSYS;
  event->waiters++;
  release(&event->lock);
  sleep();
  acquire(&event->lock);
  event->waiters--;
  return 0;
}

static long
take_event_count(struct linux_eventfd *event, uint64 *value, int nonblock)
{
  acquire(&event->lock);
  while (!event->counter) {
    int error = eventfd_wait(event, nonblock);
    if (error) { release(&event->lock); return error; }
  }
  *value = event->semaphore ? 1 : event->counter;
  event->counter -= *value;
  if (event->waiters) wakeup(event);
  release(&event->lock);
  return 0;
}

static long
eventfd_write(struct linux_eventfd *event, uint64 address, uint64 size, int nonblock)
{
  uint64 value;
  struct proc *p = myproc();
  if (size != sizeof(value)) return -22;
  if (copyin(p->mm->root, p->mm->sz, (char *)&value, address, sizeof(value)) < 0) return -14;
  if (value > EVENTFD_MAX) return -22;

  acquire(&event->lock);
  while (value > EVENTFD_MAX - event->counter) {
    int error = eventfd_wait(event, nonblock);
    if (error) { release(&event->lock); return error; }
  }
  event->counter += value;
  if (event->waiters) wakeup(event);
  release(&event->lock);
  return sizeof(value);
}

long
linux_eventfd_vector(struct file *file, struct file_iovec **pages, int count, int total, int writing)
{
  struct linux_eventfd *event = file->eventfd;
  int nonblock = !!(filegetflags(file) & LINUX_O_NONBLOCK);
  if (writing) {
    long done = 0;
    for (int i = 0; i < count && done < total; i++) {
      const struct file_iovec *v = file_iov_at(pages, i);
      uint64 size = v->len < (uint64)(total - done) ? v->len : (uint64)(total - done);
      if (!size) continue;
      long result = eventfd_write(event, v->base, size, nonblock);
      if (result < 0) return done ? done : result;
      done += result;
    }
    return done;
  }

  uint64 value;
  if (total < (int)sizeof(value)) return -22;
  long result = take_event_count(event, &value, nonblock);
  if (result < 0) return result;
  // A data fault is reported after consuming the counter, including readv.
  struct proc *p = myproc();
  uint64 done = 0;
  for (int i = 0; i < count && done < sizeof(value); i++) {
    const struct file_iovec *v = file_iov_at(pages, i);
    uint64 bytes = sizeof(value) - done;
    if (v->len < bytes) bytes = v->len;
    if (copyout(p->mm->root, p->mm->sz, v->base, (char *)&value + done, bytes) < 0) return -14;
    done += bytes;
  }
  return sizeof(value);
}
