#include "types.h"
#include "arch.h"
#include "memlayout.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "fs.h"
#include "file.h"
#include "proc.h"
#include "defs.h"
#include "fcntl.h"
#include "linux_dac.h"
#include "linux_mqueue.h"
#include "linux_poll.h"
#include "linux_signal.h"
#include "boot/boot.h"

enum {
  MQ_O_CREAT = 0x40,
  MQ_O_EXCL = 0x80,
  MQ_NAME_MAX = 255,
  MQ_DEFAULT_COUNT = 10,
  MQ_DEFAULT_SIZE = 8192,
  MQ_MAX_COUNT = 128,
  MQ_MAX_SIZE = 16384,
  MQ_PRIORITIES = 32768,
};

struct mq_attr64 {
  long flags, maxmsg, msgsize, curmsgs;
  long reserved[4];
};

struct mq_timespec { long sec, nsec; };

struct mq_message {
  struct mq_message *next;
  uint size, priority;
  char *pages[(MQ_MAX_SIZE + PGSIZE - 1) / PGSIZE];
};

struct linux_mqueue {
  struct mq_message *first;
  uint files, uid, gid, mode, count, maxmsg, msgsize;
  uint sleepers;
  // An unlinked queue can remain alive through open OFDs.
  char name[MQ_NAME_MAX + 1];
};

static struct {
  struct spinlock lock;
  struct linux_mqueue slots[LINUX_MQ_SLOTS];
  uint used, limit;
} queues;

void
linux_mqueue_init(void)
{
  initlock(&queues.lock, "POSIX message queues");
  queues.limit = LINUX_MQ_SLOTS;
}

uint
linux_mqueue_limit(void)
{
  acquire(&queues.lock);
  uint limit = queues.limit;
  release(&queues.lock);
  return limit;
}

int
linux_mqueue_set_limit(uint limit)
{
  if (limit > LINUX_MQ_SLOTS) return -22;
  acquire(&queues.lock);
  queues.limit = limit;
  release(&queues.lock);
  return 0;
}

static struct linux_mqueue *
lookup_queue(const char *name)
{
  for (struct linux_mqueue *q = queues.slots; q < queues.slots + LINUX_MQ_SLOTS; q++)
    if (q->name[0] && !strncmp(name, q->name, sizeof(q->name))) return q;
  return 0;
}

static int
queue_name(char name[MQ_NAME_MAX + 1])
{
  uint64 address;
  argaddr(0, &address);
  struct proc *p = myproc();
  for (uint i = 0; i <= MQ_NAME_MAX; i++) {
    char c;
    if (address >= MAXVA - i ||
        copyin(p->mm->root, p->mm->sz, &c, address + i, 1)) return -14;
    if (!c) {
      name[i] = 0;
      return i ? 0 : -22;
    }
    if (c == '/') return -13;
    name[i] = c;
  }
  return -36;
}

static void
free_message(struct mq_message *message)
{
  if (!message) return;
  for (uint i = 0; i < sizeof(message->pages) / sizeof(message->pages[0]); i++)
    if (message->pages[i]) kfree(message->pages[i]);
  kfree(message);
}

static void
free_messages(struct mq_message *message)
{
  while (message) {
    struct mq_message *next = message->next;
    free_message(message);
    message = next;
  }
}

static struct mq_message *
discard_unlinked(struct linux_mqueue *queue)
{
  if (queue->files || queue->name[0]) return 0;
  struct mq_message *messages = queue->first;
  *queue = (struct linux_mqueue){0};
  queues.used--;
  return messages;
}

void
linux_mqueue_close(struct linux_mqueue *queue)
{
  if (!queue) return;
  acquire(&queues.lock);
  if (!queue->files) panic("unreferenced POSIX message queue");
  queue->files--;
  struct mq_message *messages = discard_unlinked(queue);
  release(&queues.lock);
  free_messages(messages);
}

int
linux_mqueue_poll(struct linux_mqueue *queue)
{
  acquire(&queues.lock);
  int events = (queue->count ? LINUX_POLLIN | LINUX_POLLRDNORM : 0) |
               (queue->count < queue->maxmsg ? LINUX_POLLOUT | LINUX_POLLWRNORM : 0);
  release(&queues.lock);
  return events;
}

uint64
sys_linux_mq_open(void)
{
  int flags, mode;
  uint64 attrs;
  argint(1, &flags);
  argint(2, &mode);
  argaddr(3, &attrs);
  struct proc *p = myproc();
  struct mq_attr64 attr = {.maxmsg = MQ_DEFAULT_COUNT, .msgsize = MQ_DEFAULT_SIZE};
  if (attrs && copyin(p->mm->root, p->mm->sz, (char *)&attr, attrs, sizeof(attr))) return -14;
  char name[MQ_NAME_MAX + 1];
  int error = queue_name(name);
  if (error) return error;
  if ((flags & 3) == 3) return -22;

  struct file *file = filealloc();
  if (!file) return -23;
  struct linux_dac_cred cred = linux_fs_dac_cred(p);
  acquire(&p->fs->lock);
  uint mask = p->fs->umask;
  release(&p->fs->lock);
  acquire(&queues.lock);
  struct linux_mqueue *queue = lookup_queue(name);
  int created = 0;
  if (queue) {
    if ((flags & (MQ_O_CREAT | MQ_O_EXCL)) == (MQ_O_CREAT | MQ_O_EXCL))
      error = -17;
    else
      error = linux_dac_permission(&cred, queue->uid, queue->gid, queue->mode,
                                   linux_dac_open_mask(flags & 3));
  } else if (!(flags & MQ_O_CREAT)) {
    error = -2;
  } else if (attr.maxmsg < 1 || attr.maxmsg > MQ_MAX_COUNT ||
             attr.msgsize < 1 || attr.msgsize > MQ_MAX_SIZE ||
             (!(cred.caps & LINUX_CAP_SYS_RESOURCE) &&
              (attr.maxmsg > MQ_DEFAULT_COUNT || attr.msgsize > MQ_DEFAULT_SIZE))) {
    error = -22;
  } else if (queues.used == LINUX_MQ_SLOTS ||
             (queues.used >= queues.limit && !(cred.caps & LINUX_CAP_SYS_RESOURCE))) {
    error = -28;
  } else {
    for (queue = queues.slots; queue->files || queue->name[0]; queue++) {}
    created = 1;
    queues.used++;
    safestrcpy(queue->name, name, sizeof(queue->name));
    queue->uid = cred.uid;
    queue->gid = cred.gid;
    queue->mode = mode & ~mask & 0777;
    queue->maxmsg = attr.maxmsg;
    queue->msgsize = attr.msgsize;
  }

  if (!error) {
    queue->files++;
    file->type = FD_MQUEUE;
    file->mqueue = queue;
    file->readable = (flags & 3) != O_WRONLY;
    file->writable = (flags & 3) != O_RDONLY;
    file->status_flags = flags & (3 | LINUX_O_NONBLOCK);
    error = fdalloc_from(file, 0, 1);
    if (error < 0) {
      if (created) queue->name[0] = 0;
      error = -24;
    }
  }
  release(&queues.lock);
  if (error < 0) fileclose(file);
  return error;
}

uint64
sys_linux_mq_unlink(void)
{
  char name[MQ_NAME_MAX + 1];
  int error = queue_name(name);
  if (error) return error;
  struct linux_dac_cred cred = linux_fs_dac_cred(myproc());
  struct mq_message *messages = 0;
  acquire(&queues.lock);
  struct linux_mqueue *queue = lookup_queue(name);
  if (!queue) error = -2;
  else if (!linux_dac_owner(&cred, queue->uid)) error = -13;
  else {
    queue->name[0] = 0;
    messages = discard_unlinked(queue);
  }
  release(&queues.lock);
  free_messages(messages);
  return error;
}

static int
mq_wait(struct file *file, int timed, uint64 expiration)
{
  if (filegetflags(file) & LINUX_O_NONBLOCK) return -11;
  struct linux_mqueue *queue = file->mqueue;
  uint64 deadline = 0;
  if (timed) {
    uint64 realtime;
    int error = boot_realtime_ns(&realtime);
    if (error) return error;
    if (realtime >= expiration) return -110;
    uint64 ticks = clock_ns_to_ticks(expiration - realtime), now = r_time();
    deadline = ticks > ~0UL - now ? ~0UL : now + ticks;
  }
  struct clock_waiter clock;
  int error = timed ? boot_clock_wait_prepare(&clock, deadline, queue) :
                      sleep_prepare_interruptible(queue);
  if (error) return error > 0 ? -110 : error == -4 ? -LINUX_ERESTARTSYS : error;
  queue->sleepers++;
  release(&queues.lock);
  if (timed) boot_clock_rearm();
  sleep();
  if (timed) boot_clock_wait_cancel(&clock);
  acquire(&queues.lock);
  queue->sleepers--;
  return 0;
}

static int
copy_message(struct proc *p, struct mq_message *message, uint64 address, int sending)
{
  if (message->size && address > MAXVA - message->size) return -14;
  for (uint offset = 0; offset < message->size; offset += PGSIZE) {
    uint bytes = message->size - offset;
    if (bytes > PGSIZE) bytes = PGSIZE;
    uint i = offset / PGSIZE;
    if (sending) {
      message->pages[i] = kalloc();
      if (!message->pages[i]) return -12;
      if (copyin(p->mm->root, p->mm->sz, message->pages[i], address + offset, bytes)) return -14;
    } else if (copyout(p->mm->root, p->mm->sz, address + offset, message->pages[i], bytes)) {
      return -14;
    }
  }
  return 0;
}

static long
mq_transfer(struct file *file, uint64 address, uint64 length, uint64 priority,
            int timed, uint64 expiration, int sending)
{
  struct proc *p = myproc();
  struct linux_mqueue *queue = file->mqueue;
  struct mq_message *message = 0;
  if (sending ? length > queue->msgsize : length < queue->msgsize) return -90;
  if (sending) {
    message = kalloc();
    if (!message) return -12;
    *message = (struct mq_message){.size = length, .priority = priority};
    int error = copy_message(p, message, address, 1);
    if (error) {
      free_message(message);
      return error;
    }
  }

  long result = 0;
  acquire(&queues.lock);
  while (sending ? queue->count == queue->maxmsg : !queue->count) {
    result = mq_wait(file, timed, expiration);
    if (result) break;
  }
  if (!result) {
    if (sending) {
      struct mq_message **at = &queue->first;
      // Descending priority, FIFO within each priority.
      while (*at && (*at)->priority >= message->priority) at = &(*at)->next;
      message->next = *at;
      *at = message;
      message = 0;
      queue->count++;
    } else {
      message = queue->first;
      queue->first = message->next;
      queue->count--;
    }
    if (queue->sleepers) wakeup(queue);
  }
  release(&queues.lock);
  if (!result) {
    linux_poll_notify();
    if (!sending) {
      result = copy_message(p, message, address, 0);
      if (!result && priority &&
          copyout(p->mm->root, p->mm->sz, priority, (char *)&message->priority, sizeof(uint)))
        result = -14;
      if (!result) result = message->size;
    }
  }
  free_message(message);
  return result;
}

static uint64
mq_timed(int sending)
{
  int fd;
  uint64 address, length, priority, timeout;
  argint(0, &fd);
  argaddr(1, &address);
  argaddr(2, &length);
  argaddr(3, &priority);
  argaddr(4, &timeout);
  struct proc *p = myproc();
  uint64 expiration = 0;
  if (timeout) {
    struct mq_timespec ts;
    if (copyin(p->mm->root, p->mm->sz, (char *)&ts, timeout, sizeof(ts))) return -14;
    if (ts.sec < 0 || ts.nsec < 0 || ts.nsec >= 1000000000L) return -22;
    expiration = (uint64)ts.sec > (~0UL - ts.nsec) / 1000000000UL ? ~0UL :
                 (uint64)ts.sec * 1000000000UL + ts.nsec;
  }
  if (sending && (uint)priority >= MQ_PRIORITIES) return -22;

  struct file *file = proc_fdget(p, fd);
  if (!file) return -9;
  long result = -9;
  if (file->type == FD_MQUEUE && (sending ? file->writable : file->readable))
    result = mq_transfer(file, address, length, priority, timeout != 0, expiration, sending);
  fileclose(file);
  return result;
}

uint64 sys_linux_mq_timedsend(void) { return mq_timed(1); }
uint64 sys_linux_mq_timedreceive(void) { return mq_timed(0); }

uint64
sys_linux_mq_getsetattr(void)
{
  int fd;
  uint64 input, output;
  argint(0, &fd);
  argaddr(1, &input);
  argaddr(2, &output);
  struct proc *p = myproc();
  struct mq_attr64 attr;
  if (input) {
    if (copyin(p->mm->root, p->mm->sz, (char *)&attr, input, sizeof(attr))) return -14;
    if (attr.flags & ~((long)LINUX_O_NONBLOCK)) return -22;
  }
  struct file *file = proc_fdget(p, fd);
  if (!file) return -9;
  int error = -9;
  if (file->type == FD_MQUEUE) {
    acquire(&queues.lock);
    struct linux_mqueue *queue = file->mqueue;
    struct mq_attr64 previous = {
      .flags = filegetflags(file) & LINUX_O_NONBLOCK,
      .maxmsg = queue->maxmsg,
      .msgsize = queue->msgsize,
      .curmsgs = queue->count,
    };
    error = input ? filesetflags(file, attr.flags, 0) : 0;
    release(&queues.lock);
    if (!error && output && copyout(p->mm->root, p->mm->sz, output,
                                   (char *)&previous, sizeof(previous))) error = -14;
  }
  fileclose(file);
  return error;
}
