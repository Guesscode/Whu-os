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
#include "linux_inotify.h"
#include "linux_poll.h"

#define IN_WATCH_LIMIT 96
#define IN_EVENTS 0xfffU
#define IN_NAME_SIZE ((MAXPATH + 15) & ~15U)

struct inotify_event {
  int wd;
  uint mask, cookie, len;
  char name[IN_NAME_SIZE];
};

#define IN_HEADER_SIZE __builtin_offsetof(struct inotify_event, name)
#define IN_BLOCK_ENTRIES ((PGSIZE - 16) / sizeof(struct inotify_event))

struct inotify_block {
  struct inotify_block *next;
  uint first, end;
  struct inotify_event entries[IN_BLOCK_ENTRIES];
};

struct inotify_watch {
  uint64 mount;
  uint ino, mask, device;
  int wd;
};

struct linux_inotify {
  struct linux_inotify *next;
  struct inotify_block *head, *tail;
  uint records, bytes, waiters, next_wd, overflow, records_before_overflow;
  struct inotify_watch watches[IN_WATCH_LIMIT];
};

_Static_assert(IN_HEADER_SIZE == 16, "inotify wire header");
_Static_assert(sizeof(struct inotify_block) <= PGSIZE, "inotify queue block");
_Static_assert(sizeof(struct linux_inotify) <= PGSIZE, "inotify instance");

static struct spinlock inotify_lock;
static struct linux_inotify *instances;
static uint watch_count;
static uint next_cookie;

void
linux_inotify_init(void)
{
  initlock(&inotify_lock, "inotify");
}

uint64
sys_linux_inotify_init1(void)
{
  int flags;
  argint(0, &flags);
  if (flags & ~(LINUX_O_NONBLOCK | LINUX_O_CLOEXEC)) return -22;
  struct linux_inotify *queue = kalloc();
  if (!queue) return -12;
  struct file *f = filealloc();
  if (!f) {
    kfree(queue);
    return -23;
  }
  memset(queue, 0, sizeof(*queue));
  f->type = FD_INOTIFY;
  f->inotify = queue;
  f->readable = 1;
  f->status_flags = flags & LINUX_O_NONBLOCK;
  acquire(&inotify_lock);
  queue->next = instances;
  instances = queue;
  release(&inotify_lock);
  int fd = fdalloc_from(f, 0, !!(flags & LINUX_O_CLOEXEC));
  if (fd >= 0) return fd;
  fileclose(f);
  return -24;
}

int
linux_inotify_active(void)
{
  return __atomic_load_n(&watch_count, __ATOMIC_ACQUIRE) != 0;
}

uint
linux_inotify_cookie(void)
{
  uint cookie = __atomic_add_fetch(&next_cookie, 1, __ATOMIC_RELAXED);
  if (!cookie) cookie = __atomic_add_fetch(&next_cookie, 1, __ATOMIC_RELAXED);
  return cookie;
}

static void
queue_event(struct linux_inotify *q, int wd, uint mask, uint cookie, const char *name)
{
  if (q->records + q->overflow >= LINUX_INOTIFY_MAX_QUEUED_EVENTS) goto overflow;
  struct inotify_block *tail = q->tail;
  uint len = name ? (strlen(name) + IN_HEADER_SIZE) & ~(IN_HEADER_SIZE - 1) : 0;
  if (tail && mask != LINUX_IN_IGNORED &&
      (!q->overflow || q->records_before_overflow < q->records)) {
    const struct inotify_event *last = &tail->entries[tail->end - 1];
    if (last->wd == wd && last->mask == mask && last->cookie == cookie &&
        last->len == len && (!len || !strncmp(last->name, name, len))) return;
  }
  if (!tail || tail->end == IN_BLOCK_ENTRIES) {
    struct inotify_block *block = kalloc();
    if (!block) goto overflow;
    block->first = block->end = 0;
    block->next = 0;
    if (tail) tail->next = block;
    else q->head = block;
    q->tail = tail = block;
  }
  struct inotify_event *event = &tail->entries[tail->end++];
  event->wd = wd;
  event->mask = mask;
  event->cookie = cookie;
  event->len = len;
  if (len) {
    memset(event->name, 0, len);
    safestrcpy(event->name, name, len);
  }
  q->records++;
  q->bytes += IN_HEADER_SIZE + len;
  if (q->waiters) wakeup(q);
  return;

overflow:
  // A virtual record survives allocation failure. Keep its queue position
  // while readers free capacity and producers enqueue subsequent events.
  if (q->overflow) return;
  q->overflow = 1;
  q->records_before_overflow = q->records;
  q->bytes += IN_HEADER_SIZE;
  if (q->waiters) wakeup(q);
}

static void
remove_watch(struct linux_inotify *q, struct inotify_watch *watch)
{
  queue_event(q, watch->wd, LINUX_IN_IGNORED, 0, 0);
  watch->wd = 0;
  __atomic_sub_fetch(&watch_count, 1, __ATOMIC_RELEASE);
}

static int
next_watch_id(struct linux_inotify *q)
{
  for (;;) {
    q->next_wd = q->next_wd == 0x7fffffffU ? 1 : q->next_wd + 1;
    int taken = 0;
    for (uint i = 0; i < IN_WATCH_LIMIT; i++)
      if (q->watches[i].wd == (int)q->next_wd) taken = 1;
    if (!taken) return q->next_wd;
  }
}

int
linux_inotify_watch(struct linux_inotify *q, uint64 mount, uint ino, uint device, uint mask)
{
  uint events = mask & (IN_EVENTS | LINUX_IN_ONESHOT | LINUX_IN_EXCL_UNLINK);
  acquire(&inotify_lock);
  struct inotify_watch *free = 0;
  for (uint i = 0; i < IN_WATCH_LIMIT; i++) {
    struct inotify_watch *watch = &q->watches[i];
    if (!watch->wd) {
      if (!free) free = watch;
      continue;
    }
    if (watch->mount != mount || watch->ino != ino) continue;
    int wd = watch->wd;
    if (mask & LINUX_IN_MASK_CREATE) wd = -17;
    else watch->mask = events | (mask & LINUX_IN_MASK_ADD ? watch->mask : 0);
    release(&inotify_lock);
    return wd;
  }
  int wd = -28;
  if (free) {
    wd = next_watch_id(q);
    *free = (struct inotify_watch){
      .mount = mount, .ino = ino, .mask = events, .device = device, .wd = wd,
    };
    __atomic_add_fetch(&watch_count, 1, __ATOMIC_RELEASE);
  }
  release(&inotify_lock);
  return wd;
}

uint
linux_inotify_snapshot(struct linux_inotify *queue, struct linux_inotify_watch_info *output)
{
  _Static_assert(IN_WATCH_LIMIT * sizeof(*output) <= PGSIZE, "watch snapshot fits one page");
  uint count = 0;
  acquire(&inotify_lock);
  for (uint i = 0; i < IN_WATCH_LIMIT; i++) {
    const struct inotify_watch *watch = &queue->watches[i];
    if (watch->wd)
      output[count++] = (struct linux_inotify_watch_info){
        .wd = watch->wd, .inode = watch->ino, .device = watch->device, .mask = watch->mask,
      };
  }
  release(&inotify_lock);
  return count;
}

uint64
sys_linux_inotify_rm_watch(void)
{
  int fd, wd;
  argint(0, &fd);
  argint(1, &wd);
  struct file *f = proc_fdget(myproc(), fd);
  if (!f) return -9;
  int rc = -22;
  if (f->type == FD_INOTIFY && wd > 0) {
    struct linux_inotify *q = f->inotify;
    acquire(&inotify_lock);
    for (uint i = 0; i < IN_WATCH_LIMIT; i++) {
      if (q->watches[i].wd != wd) continue;
      remove_watch(q, &q->watches[i]);
      rc = 0;
      break;
    }
    release(&inotify_lock);
  }
  fileclose(f);
  return rc;
}

static void
inotify_event(uint64 mount, uint ino, uint mask, uint cookie, const char *name, int unlinked)
{
  if (!ino || !linux_inotify_active()) return;
  if (name && strlen(name) >= IN_NAME_SIZE) return;
  acquire(&inotify_lock);
  for (struct linux_inotify *q = instances; q; q = q->next)
    for (uint i = 0; i < IN_WATCH_LIMIT; i++) {
      struct inotify_watch *watch = &q->watches[i];
      if (!watch->wd || watch->mount != mount || watch->ino != ino ||
          !(watch->mask & mask & IN_EVENTS) ||
          (unlinked && (watch->mask & LINUX_IN_EXCL_UNLINK))) continue;
      queue_event(q, watch->wd, mask, cookie, name);
      if (watch->mask & LINUX_IN_ONESHOT) remove_watch(q, watch);
    }
  release(&inotify_lock);
}

void
linux_inotify_event(uint64 mount, uint ino, uint mask, uint cookie, const char *name)
{
  inotify_event(mount, ino, mask, cookie, name, 0);
}

void
linux_inotify_unlinked_event(uint64 mount, uint ino, uint mask, const char *name)
{
  inotify_event(mount, ino, mask, 0, name, 1);
}

void
linux_inotify_forget(uint64 mount, uint ino, uint event)
{
  if (!linux_inotify_active()) return;
  acquire(&inotify_lock);
  for (struct linux_inotify *q = instances; q; q = q->next)
    for (uint i = 0; i < IN_WATCH_LIMIT; i++) {
      struct inotify_watch *watch = &q->watches[i];
      if (!watch->wd || watch->mount != mount || (ino && watch->ino != ino)) continue;
      if (event == LINUX_IN_UNMOUNT || (watch->mask & event))
        queue_event(q, watch->wd, event, 0, 0);
      remove_watch(q, watch);
    }
  release(&inotify_lock);
}

void
linux_inotify_close(struct linux_inotify *q)
{
  acquire(&inotify_lock);
  struct linux_inotify **link = &instances;
  while (*link != q) link = &(*link)->next;
  *link = q->next;
  for (uint i = 0; i < IN_WATCH_LIMIT; i++)
    if (q->watches[i].wd) __atomic_sub_fetch(&watch_count, 1, __ATOMIC_RELEASE);
  release(&inotify_lock);
  while (q->head) {
    struct inotify_block *block = q->head;
    q->head = block->next;
    kfree(block);
  }
  kfree(q);
}

int
linux_inotify_unread(struct linux_inotify *q)
{
  acquire(&inotify_lock);
  int bytes = q->bytes;
  release(&inotify_lock);
  return bytes;
}

int
linux_inotify_poll(struct linux_inotify *q)
{
  return linux_inotify_unread(q) ? LINUX_POLLIN | LINUX_POLLRDNORM : 0;
}

static int
dequeue_event(struct linux_inotify *q, struct inotify_event *event, int remaining,
              int nonblock, int started)
{
  acquire(&inotify_lock);
  while (!q->bytes) {
    if (started || nonblock) {
      release(&inotify_lock);
      return started ? 0 : -11;
    }
    if (sleep_prepare_interruptible(q) < 0) {
      release(&inotify_lock);
      return -LINUX_ERESTARTSYS;
    }
    q->waiters++;
    release(&inotify_lock);
    sleep();
    acquire(&inotify_lock);
    q->waiters--;
  }
  struct inotify_block *head = q->head;
  const struct inotify_event overflow = {.wd = -1, .mask = LINUX_IN_Q_OVERFLOW};
  int first_is_overflow = q->overflow && !q->records_before_overflow;
  const struct inotify_event *first = first_is_overflow ? &overflow : &head->entries[head->first];
  int bytes = IN_HEADER_SIZE + first->len;
  if (remaining < bytes) {
    release(&inotify_lock);
    return -22;
  }
  memmove(event, first, bytes);
  q->bytes -= bytes;
  if (first_is_overflow) {
    q->overflow = 0;
  } else {
    q->records--;
    if (q->records_before_overflow) q->records_before_overflow--;
    if (++head->first == head->end) {
      q->head = head->next;
      if (!q->head) q->tail = 0;
      kfree(head);
    }
  }
  release(&inotify_lock);
  return bytes;
}

long
linux_inotify_read(struct file *f, uint64 address, int total)
{
  struct proc *p = myproc();
  int done = 0;
  int nonblock = !!(filegetflags(f) & LINUX_O_NONBLOCK);
  if (address > ~0UL - (uint)total) return -14;
  do {
    struct inotify_event event;
    int bytes = dequeue_event(f->inotify, &event, total - done, nonblock, done);
    if (bytes <= 0) return done ? done : bytes;
    if (copyout(p->mm->root, p->mm->sz, address + done, (char *)&event, bytes) < 0)
      return -14;
    done += bytes;
  } while (done < total);
  return done;
}
