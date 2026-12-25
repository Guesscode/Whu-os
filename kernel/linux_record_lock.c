// POSIX/OFD byte-range locks and whole-file flock locks.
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
#include "linux_signal.h"

enum { RDLCK, WRLCK, UNLCK };
#define OFFSET_MAX 0x7fffffffffffffffUL

struct linux_flock {
  short type, whence;
  long start, len;
  int pid;
};
_Static_assert(sizeof(struct linux_flock) == 32, "LP64 flock");

struct record {
  struct files_context *owner;
  struct file *ofd;
  uint64 inode, first, last;
  int backend, pid, type, flock;
};

struct record_waiter {
  struct record request;
  struct record_waiter *next;
  int queued;
};

static struct {
  struct spinlock lock;
  int count;
  struct record entries[NFILE];
  struct record_waiter *waiters;
} records;

void
record_lock_init(void)
{
  initlock(&records.lock, "record locks");
}

// Open descriptors pin native inodes, the sole x0 volume and their writable ext4
// volume. The identity survives independent opens, hard links and renames.
static uint64
inode_key(const struct file *f)
{
  switch (f->type) {
  case FD_INODE:   return (uint64)f->ip;
  case FD_EXT4:    return f->ext4_inode.number;
  case FD_EXT4_RW: return ((uint64)ext4_rw_file_dev(f) << 32) | f->rw_stat.ino;
  default:         return 0;
  }
}

static int
same_inode(const struct record *a, const struct record *b)
{
  return a->flock == b->flock && a->backend == b->backend && a->inode == b->inode;
}

static int
same_owner_inode(const struct record *a, const struct record *b)
{
  return a->owner == b->owner && a->ofd == b->ofd && same_inode(a, b);
}

static int
overlap(const struct record *a, const struct record *b)
{
  return a->first <= b->last && b->first <= a->last;
}

static void
remove_record(int i)
{
  struct record *r = &records.entries[i];
  if (r->ofd) r->ofd->ofd_record_count--;
  else r->owner->record_count--;
  *r = records.entries[--records.count];
}

static void
add_record(struct record r)
{
  if (r.ofd) r.ofd->ofd_record_count++;
  else r.owner->record_count++;
  records.entries[records.count++] = r;
}

// POSIX owners serialize with descriptor removal under their table lock.
// Removing any descriptor on an inode releases this owner's POSIX records.
int
record_close(struct files_context *owner, struct file *f)
{
  if (f->path_only || !owner->record_count) return 0;
  struct record key = {.owner = owner, .backend = f->type, .inode = inode_key(f)};
  if (!key.inode) return 0;
  acquire(&records.lock);
  int before = records.count;
  for (int i = records.count - 1; i >= 0; i--)
    if (same_owner_inode(&records.entries[i], &key)) remove_record(i);
  int removed = records.count != before;
  release(&records.lock);
  return removed;
}

int
record_release(struct files_context *owner)
{
  if (!owner->record_count) return 0;
  acquire(&records.lock);
  for (int i = records.count - 1; i >= 0; i--)
    if (records.entries[i].owner == owner) remove_record(i);
  release(&records.lock);
  return 1;
}

// Final fileclose owns this OFD exclusively under ftable.lock. Erase its
// records before the slot can be reused. The caller wakes outside ftable.
int
record_ofd_close(struct file *file)
{
  if (!file->ofd_record_count) return 0;
  acquire(&records.lock);
  for (int i = records.count - 1; i >= 0; i--)
    if (records.entries[i].ofd == file) remove_record(i);
  release(&records.lock);
  return 1;
}

void
record_wake(void)
{
  wakeup(&records);
}

// Thread-group exec may have prepared a private fd table while siblings still
// shared the original one. After they retire, retain locks for surviving fds.
void
record_exec(struct files_context *old, struct files_context *copy)
{
  if (!old->record_count) return;
  acquire(&records.lock);
  for (int i = 0; i < records.count; i++) {
    struct record *r = &records.entries[i];
    if (r->owner != old) continue;
    for (int fd = 0; fd < NOFILE; fd++) {
      struct file *f = copy->ofile[fd];
      if (f && (int)f->type == r->backend && inode_key(f) == r->inode) {
        r->owner = copy;
        old->record_count--;
        copy->record_count++;
        break;
      }
    }
  }
  release(&records.lock);
}

static struct record *
find_conflict(const struct record *q)
{
  struct record *first = 0;
  for (int i = 0; i < records.count; i++) {
    struct record *r = &records.entries[i];
    if (same_inode(r, q) && (r->owner != q->owner || r->ofd != q->ofd) && overlap(r, q) &&
        (q->type == WRLCK || r->type == WRLCK) && (!first || r->first < first->first))
      first = r;
  }
  return first;
}

// With records.lock held, follow a bounded chain of process-owned waits.
// OFD locks do not participate in POSIX deadlock detection.
static int
record_deadlock(const struct record *request)
{
  struct record *blocker = find_conflict(request);
  for (int depth = 0; blocker && blocker->owner && depth < 10; depth++) {
    if (blocker->owner == request->owner) return 1;
    struct files_context *owner = blocker->owner;
    blocker = 0;
    for (struct record_waiter *waiter = records.waiters; waiter; waiter = waiter->next) {
      if (waiter->request.owner != owner) continue;
      blocker = find_conflict(&waiter->request);
      if (blocker) break;
    }
  }
  return 0;
}

static void
record_unqueue(struct record_waiter *waiter)
{
  if (!waiter->queued) return;
  struct record_waiter **link = &records.waiters;
  while (*link != waiter) link = &(*link)->next;
  *link = waiter->next;
  waiter->queued = 0;
}

static int
set_record(struct record q, int *released)
{
  if (q.type != UNLCK && find_conflict(&q)) return -11;

  // Existing ranges for an owner/inode never overlap, and adjacent ranges
  // with equal type are always merged. All neighbours touched by the new
  // interval therefore touch the original interval directly.
  for (int i = 0; i < records.count; i++) {
    struct record *r = &records.entries[i];
    if (!same_owner_inode(r, &q) || r->type != q.type ||
        q.first > r->last + 1 || r->first > q.last + 1)
      continue;
    if (r->first <= q.first && q.last <= r->last) return 0;
    if (r->first < q.first) q.first = r->first;
    if (r->last > q.last) q.last = r->last;
  }

  // Guarantee capacity before changing any held lock. Only a strict interior
  // cut creates two fragments; fully covered entries can be reused first.
  int count = records.count + (q.type != UNLCK);
  for (int i = 0; i < records.count; i++) {
    struct record *r = &records.entries[i];
    if (!same_owner_inode(r, &q) || !overlap(r, &q)) continue;
    count += (r->first < q.first) + (r->last > q.last) - 1;
  }
  if (count > NFILE) return -37; // ENOLCK
  for (int i = records.count - 1; i >= 0; i--) {
    struct record *r = &records.entries[i];
    if (same_owner_inode(r, &q) && r->first >= q.first && r->last <= q.last) {
      remove_record(i);
      *released = 1;
    }
  }
  for (int i = 0; i < records.count; i++) {
    struct record *r = &records.entries[i];
    if (!same_owner_inode(r, &q) || !overlap(r, &q)) continue;
    *released = 1;
    if (r->first < q.first) {
      if (r->last > q.last) {
        struct record right = *r;
        right.first = q.last + 1;
        add_record(right);
      }
      r->last = q.first - 1;
    } else r->first = q.last + 1;
  }
  if (q.type != UNLCK) add_record(q);
  return 0;
}

// Linux drops the previous flock on an OFD before checking a conversion
// against other owners. The caller announces any release, including on EAGAIN.
static int
set_flock(struct record q, int *released)
{
  for (int i = 0; i < records.count; i++) {
    struct record *r = &records.entries[i];
    if (!same_owner_inode(r, &q)) continue;
    if (r->type == q.type) return 0;
    remove_record(i);
    *released = 1;
    break;
  }
  if (q.type == UNLCK) return 0;
  if (find_conflict(&q)) return -11;
  if (records.count == NFILE) return -37;
  add_record(q);
  return 0;
}

static int
record_request(int fd, struct file *f, struct record q, int get, struct linux_flock *fl,
               struct record_waiter *waiter)
{
  // A POSIX record belongs to the descriptor table. An OFD record belongs
  // to the pinned file even if another thread removes this descriptor slot.
  if (q.owner) {
    acquire(&q.owner->lock);
    if (q.owner->ofile[fd] != f) {
      release(&q.owner->lock);
      return -9;
    }
  }
  acquire(&records.lock);
  int rc = 0, released = 0;
  if (get) {
    struct record *r = find_conflict(&q);
    if (r) {
      fl->type = r->type;
      fl->whence = 0;
      fl->start = r->first;
      fl->len = r->last == OFFSET_MAX ? 0 : r->last - r->first + 1;
      fl->pid = r->pid;
    } else fl->type = UNLCK;
  } else if (q.flock) rc = set_flock(q, &released);
  else rc = set_record(q, &released);
  if (waiter) {
    if (rc == -11 && record_deadlock(&q)) rc = -35;
    if (rc != -11) record_unqueue(waiter);
    else if (!waiter->queued) {
      waiter->next = records.waiters;
      records.waiters = waiter;
      waiter->queued = 1;
    }
  }
  release(&records.lock);
  if (q.owner) release(&q.owner->lock);
  if (released) record_wake();
  return rc;
}

static int
record_wait(struct proc *p, int fd, struct file *f, struct record q,
            struct record_waiter *waiter)
{
  int rc = -11;
  while (rc == -11) {
    // Register before rechecking. A release between the recheck and sleep
    // clears the channel, and one before the recheck is visible in records.
    rc = sleep_prepare_interruptible(&records);
    if (rc) break;
    rc = record_request(fd, f, q, 0, 0, waiter);
    if (rc != -11) {
      proc_wake_on(p, &records);
      break;
    }
    sleep();
    rc = linux_signal_wait_interrupt(p);
    if (rc) break;
    rc = record_request(fd, f, q, 0, 0, waiter);
  }
  return rc;
}

int
record_fcntl(struct proc *p, int fd, struct file *f, int cmd, uint64 addr)
{
  struct linux_flock fl;
  linux_mmap_prepare_user(p, addr, sizeof(fl), 1);
  if (copyin(p->mm->root, p->mm->sz, (char *)&fl, addr, sizeof(fl)) < 0) return -14;
  int ofd = cmd >= LINUX_F_OFD_GETLK;
  int get = cmd == LINUX_F_GETLK || cmd == LINUX_F_OFD_GETLK;
  if (fl.type != RDLCK && fl.type != WRLCK && (get || fl.type != UNLCK)) return -22;
  if (fl.whence < 0 || fl.whence > 2 || (ofd && fl.pid)) return -22;
  struct record q = {.owner = ofd ? 0 : p->files, .ofd = ofd ? f : 0,
                     .backend = f->type, .inode = inode_key(f), .type = fl.type,
                     .pid = ofd ? -1 : proc_tgid(p)};
  if (!q.inode) return -95;
  long start = fileoffset(f, fl.start, fl.whence, 0);
  if (start < 0) return start;
  q.first = start;
  if (fl.len == 0) q.last = OFFSET_MAX;
  else if (fl.len > 0) {
    if ((uint64)(fl.len - 1) > OFFSET_MAX - q.first) return -75;
    q.last = q.first + (fl.len - 1);
  } else {
    if (-(uint64)fl.len > q.first) return -22;
    q.last = q.first - 1;
    q.first -= -(uint64)fl.len;
  }
  if (!get && ((fl.type == RDLCK && !f->readable) || (fl.type == WRLCK && !f->writable)))
    return -9;
  struct record_waiter blocked = {.request = q};
  struct record_waiter *waiter = cmd == LINUX_F_SETLKW ? &blocked : 0;
  int rc = record_request(fd, f, q, get, &fl, waiter);
  if (rc == -11 && (waiter || cmd == LINUX_F_OFD_SETLKW))
    rc = record_wait(p, fd, f, q, waiter);
  if (blocked.queued) {
    acquire(&records.lock);
    record_unqueue(&blocked);
    release(&records.lock);
  }
  if (rc == -4) return -LINUX_ERESTARTSYS;
  if (get && !rc) {
    linux_mmap_prepare_user(p, addr, sizeof(fl), 2);
    if (copyout(p->mm->root, p->mm->sz, addr, (char *)&fl, sizeof(fl)) < 0) return -14;
  }
  return rc;
}

static uint64
flock_inode_key(const struct file *f)
{
  switch (f->type) {
  case FD_DEVICE:
    return f->rw_mount ? ((uint64)ext4_rw_file_dev(f) << 32) | f->rw_stat.ino :
                         (uint64)f->ip;
  case FD_PIPE:   return (uint64)f->pipe;
  case FD_SOCKET: return (uint64)f->socket;
  default:        return inode_key(f);
  }
}

uint64
sys_linux_flock(void)
{
  enum { LOCK_SH = 1, LOCK_EX = 2, LOCK_NB = 4, LOCK_UN = 8, LOCK_MAND = 32 };
  int fd, cmd, type;
  argint(0, &fd);
  argint(1, &cmd);
  // Linux ignores the retired mandatory-flock mode.
  if (cmd & LOCK_MAND) return 0;
  switch (cmd & ~LOCK_NB) {
  case LOCK_SH: type = RDLCK; break;
  case LOCK_EX: type = WRLCK; break;
  case LOCK_UN: type = UNLCK; break;
  default: return -22;
  }

  struct proc *p = myproc();
  struct file *f = proc_fdget(p, fd);
  if (!f) return -9;
  struct record q = {.ofd = f, .backend = f->type, .inode = flock_inode_key(f),
                     .type = type, .flock = 1, .last = OFFSET_MAX};
  int rc = -95;
  if (type != UNLCK && !f->readable && !f->writable) rc = -9;
  else if (q.inode) {
    rc = record_request(fd, f, q, 0, 0, 0);
    if (rc == -11 && !(cmd & LOCK_NB)) rc = record_wait(p, fd, f, q, 0);
  }
  fileclose(f);
  return rc == -4 ? -LINUX_ERESTARTSYS : rc;
}
