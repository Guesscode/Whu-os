// Nonblocking POSIX advisory byte-range locks on native and ext4 inodes.
#include "types.h"
#include "arch.h"
#include "defs.h"
#include "param.h"
#include "fs.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "file.h"
#include "proc.h"

enum { RDLCK, WRLCK, UNLCK };
enum { GETLK = 5, SETLK = 6 };
#define OFFSET_MAX 0x7fffffffffffffffUL

struct linux_flock {
  short type, whence;
  long start, len;
  int pid;
};
_Static_assert(sizeof(struct linux_flock) == 32, "LP64 flock");

struct record {
  struct files_context *owner;
  uint64 inode, first, last;
  int backend, pid, type;
};
static struct {
  struct spinlock lock;
  int count;
  struct record entries[NFILE];
} records;

void
record_lock_init(void)
{
  initlock(&records.lock, "record locks");
}

// Open descriptors pin native inodes, the sole x0 volume and the mounted p3
// volume. The identity survives independent opens, hard links and renames.
static uint64
inode_key(const struct file *f)
{
  switch (f->type) {
  case FD_INODE:   return (uint64)f->ip;
  case FD_EXT4:    return f->ext4_inode.number;
  case FD_EXT4_RW: return f->rw_stat.ino;
  default:         return 0;
  }
}

static int
same_inode(const struct record *a, const struct record *b)
{
  return a->backend == b->backend && a->inode == b->inode;
}

static int
same_owner_inode(const struct record *a, const struct record *b)
{
  return a->owner == b->owner && same_inode(a, b);
}

static int
overlap(const struct record *a, const struct record *b)
{
  return a->first <= b->last && b->first <= a->last;
}

static void
remove_record(int i)
{
  records.entries[i].owner->record_count--;
  records.entries[i] = records.entries[--records.count];
}

static void
add_record(struct record r)
{
  r.owner->record_count++;
  records.entries[records.count++] = r;
}

// All entry points take the descriptor table lock before records.lock.
// A descriptor close drops all process locks on this inode, including locks
// acquired via a different open file description.
void
record_close(struct files_context *owner, struct file *f)
{
  if (!owner->record_count) return;
  struct record key = {.owner = owner, .backend = f->type, .inode = inode_key(f)};
  if (!key.inode) return;
  acquire(&records.lock);
  for (int i = records.count - 1; i >= 0; i--)
    if (same_owner_inode(&records.entries[i], &key)) remove_record(i);
  release(&records.lock);
}

void
record_release(struct files_context *owner)
{
  if (!owner->record_count) return;
  acquire(&records.lock);
  for (int i = records.count - 1; i >= 0; i--)
    if (records.entries[i].owner == owner) remove_record(i);
  release(&records.lock);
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
    if (r->owner != q->owner && same_inode(r, q) && overlap(r, q) &&
        (q->type == WRLCK || r->type == WRLCK) && (!first || r->first < first->first))
      first = r;
  }
  return first;
}

static int
set_record(struct record q)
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
    if (same_owner_inode(r, &q) && r->first >= q.first && r->last <= q.last)
      remove_record(i);
  }
  for (int i = 0; i < records.count; i++) {
    struct record *r = &records.entries[i];
    if (!same_owner_inode(r, &q) || !overlap(r, &q)) continue;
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

int
record_fcntl(struct proc *p, int fd, struct file *f, int cmd, uint64 addr)
{
  struct linux_flock fl;
  if (copyin(p->mm->root, p->mm->sz, (char *)&fl, addr, sizeof(fl)) < 0) return -14;
  if (fl.type != RDLCK && fl.type != WRLCK && !(cmd == SETLK && fl.type == UNLCK))
    return -22;
  struct record q = {.owner = p->files, .backend = f->type, .inode = inode_key(f),
                     .type = fl.type, .pid = proc_tgid(p)};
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
  if (cmd == SETLK && ((fl.type == RDLCK && !f->readable) ||
                      (fl.type == WRLCK && !f->writable)))
    return -9;
  acquire(&p->files->lock);
  if (p->files->ofile[fd] != f) {
    release(&p->files->lock);
    return -9;
  }
  acquire(&records.lock);
  int rc = 0;
  if (cmd == GETLK) {
    struct record *r = find_conflict(&q);
    if (r) {
      fl.type = r->type;
      fl.whence = 0;
      fl.start = r->first;
      fl.len = r->last == OFFSET_MAX ? 0 : r->last - r->first + 1;
      fl.pid = r->pid;
    } else fl.type = UNLCK;
  } else rc = set_record(q);
  release(&records.lock);
  release(&p->files->lock);
  if (cmd == GETLK && copyout(p->mm->root, p->mm->sz, addr, (char *)&fl, sizeof(fl)) < 0)
    return -14;
  return rc;
}
