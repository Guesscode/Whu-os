// Linux SysV message queues. IDs include a generation so that a removal
// never sends an existing waiter to a new queue occupying the same slot.
#include "types.h"
#include "param.h"
#include "arch.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "linux_signal.h"
#include "linux_msg.h"
#include "linux_ipc_ids.h"
#include "boot/boot.h"

#define IPC_PRIVATE 0
#define IPC_CREAT 01000
#define IPC_EXCL 02000
#define IPC_NOWAIT 04000
#define IPC_64 0x100
#define MSG_NOERROR 010000
#define MSG_EXCEPT 020000
#define MSG_COPY 040000
#define MSG_READ 0400
#define MSG_WRITE 0200
#define MSG_SIZE_MAX 8192
#define MSG_QUEUE_DEFAULT 16384
#define MSG_INLINE (PGSIZE - 64)
#define MSG_PAGES ((MSG_SIZE_MAX - MSG_INLINE + PGSIZE - 1) / PGSIZE)

enum { IPC_RMID, IPC_SET, IPC_STAT, IPC_INFO, MSG_STAT = 11, MSG_INFO, MSG_STAT_ANY };

struct ipc_perm64 {
  int key;
  uint uid, gid, cuid, cgid, mode;
  ushort sequence, padding;
  uint reserved;
  uint64 unused[2];
};

struct msg_queue64 {
  struct ipc_perm64 perm;
  long sent, received, changed;
  uint64 bytes, count, limit;
  int sender, receiver;
  uint64 unused[2];
};

struct msg_info64 {
  int pool, map, max, mnb, mni, ssz, tql;
  ushort seg;
};

struct message {
  struct message *next;
  long type;
  uint size, refs;
  char *more[MSG_PAGES];
  char bytes[MSG_INLINE];
};

struct msg_queue {
  int id, active;
  uint64 cookie;
  struct msg_queue64 status;
  struct message *first, *last;
};

_Static_assert(sizeof(struct ipc_perm64) == 48, "Linux ipc64_perm ABI");
_Static_assert(__builtin_offsetof(struct msg_queue64, sent) == 48 &&
               __builtin_offsetof(struct msg_queue64, limit) == 88 &&
               sizeof(struct msg_queue64) == 120, "Linux msqid64_ds ABI");
_Static_assert(sizeof(struct msg_info64) == 32, "Linux msginfo ABI");
_Static_assert(sizeof(struct message) <= PGSIZE, "message header and contents fit one page");

static struct {
  struct spinlock lock;
  struct msg_queue slots[LINUX_MSG_SLOTS];
  struct linux_ipc_ids ids;
  int highest, used;
  uint limit;
  uint64 bytes, count, cookie;
} queues;

void
linux_msg_init(void)
{
  initlock(&queues.lock, "SysV messages");
  queues.highest = -1;
  queues.ids.next = -1;
  queues.limit = LINUX_MSG_SLOTS;
}

int
linux_msg_next_id(void)
{
  acquire(&queues.lock);
  int value = queues.ids.next;
  release(&queues.lock);
  return value;
}

void
linux_msg_set_next_id(int value)
{
  acquire(&queues.lock);
  queues.ids.next = value;
  release(&queues.lock);
}

uint
linux_msg_queue_limit(void)
{
  acquire(&queues.lock);
  uint limit = queues.limit;
  release(&queues.lock);
  return limit;
}

int
linux_msg_set_queue_limit(uint limit)
{
  if (limit > LINUX_MSG_SLOTS) return -22;
  acquire(&queues.lock);
  queues.limit = limit;
  release(&queues.lock);
  return 0;
}

int
linux_msg_proc_info(uint slot, struct linux_msg_proc_info *out)
{
  if (slot >= LINUX_MSG_SLOTS) return 0;
  acquire(&queues.lock);
  const struct msg_queue *q = &queues.slots[slot];
  int active = q->active;
  if (active) {
    const struct msg_queue64 *s = &q->status;
    *out = (struct linux_msg_proc_info){
      .key = s->perm.key, .id = q->id, .mode = s->perm.mode,
      .uid = s->perm.uid, .gid = s->perm.gid, .cuid = s->perm.cuid, .cgid = s->perm.cgid,
      .sender = s->sender, .receiver = s->receiver, .bytes = s->bytes, .count = s->count,
      .sent = s->sent, .received = s->received, .changed = s->changed,
    };
  }
  release(&queues.lock);
  return active;
}

static long
wall_seconds(void)
{
  uint64 ns;
  return boot_realtime_ns(&ns) < 0 ? 0 : (long)(ns / 1000000000UL);
}

static struct msg_queue *
find_queue(int id, int by_index)
{
  int slot = linux_ipc_id_slot(&queues.ids, id);
  if (slot < 0) return 0;
  struct msg_queue *q = &queues.slots[slot];
  return q->active && (by_index || q->id == id) ? q : 0;
}

static int
msg_owner(const struct ipc_perm64 *perm, const struct proc *p)
{
  return p->uids.effective == perm->uid || p->uids.effective == perm->cuid;
}

static int
msg_permitted(const struct ipc_perm64 *perm, const struct proc *p, uint flags)
{
  uint requested = ((flags >> 6) | (flags >> 3) | flags) & 7;
  uint granted = perm->mode;
  if (msg_owner(perm, p))
    granted >>= 6;
  else if (p->gids.filesystem == perm->gid || p->gids.filesystem == perm->cgid ||
           linux_groups_contains(p->supplementary_groups, perm->gid) ||
           linux_groups_contains(p->supplementary_groups, perm->cgid))
    granted >>= 3;
  return !(requested & ~granted) || (p->caps.effective & LINUX_CAP_IPC_OWNER);
}

static void
message_put(struct message *msg)
{
  if (__atomic_fetch_sub(&msg->refs, 1, __ATOMIC_ACQ_REL) != 1) return;
  for (uint i = 0; i < MSG_PAGES; i++)
    if (msg->more[i]) kfree(msg->more[i]);
  kfree(msg);
}

static int
user_range(uint64 addr, uint64 length)
{
  return addr < MAXVA && length <= MAXVA - addr;
}

// Keep user access and allocation outside the queue lock. Message payloads
// are immutable when published. A receiver owns or pins the selected item.
static int
message_copy(struct proc *p, struct message *m, uint64 addr, uint size, int to_user)
{
  uint copied = 0;
  for (int page = -1; copied < size; page++) {
    char *data = page < 0 ? m->bytes : m->more[page];
    uint length = page < 0 ? MSG_INLINE : PGSIZE;
    if (length > size - copied) length = size - copied;
    int error = to_user ? copyout(p->mm->root, p->mm->sz, addr + copied, data, length) :
                          copyin(p->mm->root, p->mm->sz, data, addr + copied, length);
    if (error < 0) return -14;
    copied += length;
  }
  return 0;
}

static int
message_load(struct proc *p, uint64 addr, uint size, long type, struct message **result)
{
  if (size && !user_range(addr, size)) return -14;
  if (size) linux_mmap_prepare_user(p, addr, size, 1);

  struct message *m = (void *)kalloc();
  if (!m) return -12;
  m->next = 0;
  m->type = type;
  m->size = size;
  m->refs = 1;
  memset(m->more, 0, sizeof(m->more));
  int error = -12;
  for (uint i = 0; size > MSG_INLINE + i * PGSIZE; i++) {
    m->more[i] = kalloc();
    if (!m->more[i]) goto fail;
  }
  error = message_copy(p, m, addr, size, 0);
  if (!error) {
    *result = m;
    return 0;
  }
fail:
  message_put(m);
  return error;
}

static long
message_store(struct proc *p, struct message *m, uint64 addr, uint size)
{
  uint length = size + sizeof(m->type);
  if (!user_range(addr, length)) return -14;
  linux_mmap_prepare_user(p, addr, length, 2);
  if (copyout(p->mm->root, p->mm->sz, addr, (char *)&m->type, sizeof(m->type)) < 0)
    return -14;
  int error = message_copy(p, m, addr + sizeof(m->type), size, 1);
  return error ? error : (long)size;
}

static int
message_wait(struct msg_queue *q)
{
  int error = sleep_prepare_interruptible(q);
  if (error) return error;
  release(&queues.lock);
  sleep();
  acquire(&queues.lock);
  return 0;
}

uint64
sys_linux_msgget(void)
{
  int key, flags;
  argint(0, &key);
  argint(1, &flags);
  struct proc *p = myproc();
  acquire(&queues.lock);
  if (key != IPC_PRIVATE) {
    for (int i = 0; i <= queues.highest; i++) {
      struct msg_queue *q = &queues.slots[i];
      if (q->active && q->status.perm.key == key) {
        int id = q->id;
        if ((flags & (IPC_CREAT | IPC_EXCL)) == (IPC_CREAT | IPC_EXCL))
          id = -17;
        else if (!msg_permitted(&q->status.perm, p, flags))
          id = -13;
        release(&queues.lock);
        return id;
      }
    }
    if (!(flags & IPC_CREAT)) {
      release(&queues.lock);
      return -2;
    }
  }
  // Lowering the ceiling leaves existing IDs and lookups intact.
  if ((uint)queues.used >= queues.limit) {
    release(&queues.lock);
    return -28;
  }
  for (uint i = 0; i < LINUX_MSG_SLOTS; i++) {
    struct msg_queue *q = &queues.slots[i];
    if (q->active) continue;
    int id = linux_ipc_id_claim(&queues.ids, i);
    if (id < 0) break;
    memset(q, 0, sizeof(*q));
    q->active = 1;
    q->id = id;
    q->cookie = ++queues.cookie;
    q->status.perm.key = key;
    q->status.perm.uid = q->status.perm.cuid = p->uids.effective;
    q->status.perm.gid = q->status.perm.cgid = p->gids.effective;
    q->status.perm.mode = flags & 0777;
    q->status.perm.sequence = (uint)id >> IPC_INDEX_BITS;
    q->status.changed = wall_seconds();
    q->status.limit = MSG_QUEUE_DEFAULT;
    queues.used++;
    if ((int)i > queues.highest) queues.highest = i;
    release(&queues.lock);
    return id;
  }
  release(&queues.lock);
  return -28;
}

static int
msg_info_copy(struct proc *p, uint64 addr, int command)
{
  struct msg_info64 d;
  memset(&d, 0, sizeof(d));
  d.max = MSG_SIZE_MAX;
  d.mnb = MSG_QUEUE_DEFAULT;
  d.ssz = 16;
  d.seg = 0xffff;
  acquire(&queues.lock);
  d.mni = queues.limit;
  int highest = 0;
  for (int i = 0; i <= queues.highest; i++) {
    const struct msg_queue *q = &queues.slots[i];
    int index = (uint)q->id & IPC_INDEX_MASK;
    if (q->active && index > highest) highest = index;
  }
  if (command == MSG_INFO) {
    d.pool = queues.used;
    d.map = queues.count > 0x7fffffffUL ? 0x7fffffff : queues.count;
    d.tql = queues.bytes > 0x7fffffffUL ? 0x7fffffff : queues.bytes;
  } else {
    d.pool = LINUX_MSG_SLOTS * (MSG_QUEUE_DEFAULT / 1024);
    d.map = MSG_QUEUE_DEFAULT;
    d.tql = MSG_QUEUE_DEFAULT;
  }
  release(&queues.lock);
  linux_mmap_prepare_user(p, addr, sizeof(d), 2);
  return copyout(p->mm->root, p->mm->sz, addr, (char *)&d, sizeof(d)) < 0 ? -14 : highest;
}

static struct message *
remove_queue(struct msg_queue *q)
{
  struct message *first = q->first;
  q->first = q->last = 0;
  linux_ipc_id_release(&queues.ids, q->id);
  q->active = 0;
  queues.used--;
  queues.bytes -= q->status.bytes;
  queues.count -= q->status.count;
  while (queues.highest >= 0 && !queues.slots[queues.highest].active) queues.highest--;
  wakeup(q);
  return first;
}

uint64
sys_linux_msgctl(void)
{
  int id, command;
  uint64 addr;
  argint(0, &id);
  argint(1, &command);
  argaddr(2, &addr);
  command &= ~IPC_64;
  if (id < 0 || command < 0) return -22;
  struct proc *p = myproc();
  if (command == IPC_INFO || command == MSG_INFO) {
    if (!user_range(addr, sizeof(struct msg_info64))) return -14;
    return msg_info_copy(p, addr, command);
  }
  int by_index = command == MSG_STAT || command == MSG_STAT_ANY;
  if (!by_index && command != IPC_STAT && command != IPC_SET && command != IPC_RMID)
    return -22;

  struct msg_queue64 status;
  if (command == IPC_SET) {
    if (!user_range(addr, sizeof(status))) return -14;
    linux_mmap_prepare_user(p, addr, sizeof(status), 1);
    if (copyin(p->mm->root, p->mm->sz, (char *)&status, addr, sizeof(status)) < 0)
      return -14;
  }

  acquire(&queues.lock);
  struct msg_queue *q = find_queue(id, by_index);
  if (!q) {
    release(&queues.lock);
    return -22;
  }
  if ((command == IPC_SET || command == IPC_RMID) &&
      !msg_owner(&q->status.perm, p) && !(p->caps.effective & LINUX_CAP_SYS_ADMIN)) {
    release(&queues.lock);
    return -1;
  }
  if (command == IPC_RMID) {
    struct message *msg = remove_queue(q);
    release(&queues.lock);
    while (msg) {
      struct message *next = msg->next;
      message_put(msg);
      msg = next;
    }
    return 0;
  }
  if (command == IPC_SET) {
    if (status.limit > MSG_QUEUE_DEFAULT && !(p->caps.effective & LINUX_CAP_SYS_RESOURCE)) {
      release(&queues.lock);
      return -1;
    }
    if (status.perm.uid == ~0U || status.perm.gid == ~0U) {
      release(&queues.lock);
      return -22;
    }
    q->status.perm.uid = status.perm.uid;
    q->status.perm.gid = status.perm.gid;
    q->status.perm.mode = status.perm.mode & 0777;
    q->status.limit = status.limit;
    q->status.changed = wall_seconds();
    wakeup(q);
    release(&queues.lock);
    return 0;
  }
  if (command != MSG_STAT_ANY && !msg_permitted(&q->status.perm, p, MSG_READ)) {
    release(&queues.lock);
    return -13;
  }
  status = q->status;
  int result = by_index ? q->id : 0;
  release(&queues.lock);
  if (!user_range(addr, sizeof(status))) return -14;
  linux_mmap_prepare_user(p, addr, sizeof(status), 2);
  return copyout(p->mm->root, p->mm->sz, addr, (char *)&status, sizeof(status)) < 0 ? -14 : result;
}

static int
message_fits(const struct msg_queue *q, uint size)
{
  // Bound message count as well as data bytes so zero-length sends cannot
  // bypass the queue limit. Subtract after checking for a reduced limit.
  return q->status.count < q->status.limit && q->status.bytes <= q->status.limit &&
         size <= q->status.limit - q->status.bytes;
}

uint64
sys_linux_msgsnd(void)
{
  int id, flags;
  uint64 addr, size;
  argint(0, &id);
  argaddr(1, &addr);
  argaddr(2, &size);
  argint(3, &flags);
  struct proc *p = myproc();
  long type;
  if (!user_range(addr, sizeof(type))) return -14;
  linux_mmap_prepare_user(p, addr, sizeof(type), 1);
  if (copyin(p->mm->root, p->mm->sz, (char *)&type, addr, sizeof(type)) < 0)
    return -14;
  if (id < 0 || size > MSG_SIZE_MAX || type < 1) return -22;
  struct message *msg;
  int error = message_load(p, addr + sizeof(type), size, type, &msg);
  if (error) return error;

  uint64 waiting_on = 0;
  acquire(&queues.lock);
  for (;;) {
    struct msg_queue *q = find_queue(id, 0);
    if (!q || (waiting_on && waiting_on != q->cookie)) {
      error = waiting_on ? -43 : -22;
      break;
    }
    if (waiting_on && (error = linux_signal_wait_interrupt(p))) break;
    if (!msg_permitted(&q->status.perm, p, MSG_WRITE)) { error = -13; break; }
    if (message_fits(q, msg->size)) {
      if (q->last) q->last->next = msg;
      else q->first = msg;
      q->last = msg;
      q->status.bytes += msg->size;
      q->status.count++;
      q->status.sender = proc_tgid(p);
      q->status.sent = wall_seconds();
      queues.bytes += msg->size;
      queues.count++;
      wakeup(q);
      release(&queues.lock);
      return 0;
    }
    if (flags & IPC_NOWAIT) { error = -11; break; }
    waiting_on = q->cookie;
    if ((error = message_wait(q))) break;
  }
  release(&queues.lock);
  message_put(msg);
  return error;
}

static struct message *
message_select(struct msg_queue *q, long type, int flags, struct message **previous)
{
  struct message *best = 0;
  struct message *prev = 0;
  if (flags & MSG_COPY) {
    if (type < 0) return 0;
    // MSG_COPY addresses a zero-based queue ordinal and never removes it.
    struct message *m = q->first;
    for (; m && type > 0; type--) m = m->next;
    return m;
  }
  const long max_type = 0x7fffffffffffffffL;
  long limit = type < 0 ? (type == -max_type - 1 ? max_type : -type) : 0;
  for (struct message *m = q->first; m; prev = m, m = m->next) {
    if (type < 0) {
      if (m->type > limit || (best && best->type <= m->type)) continue;
      best = m;
      *previous = prev;
      if (m->type == 1) break;
    } else if (!type || ((m->type == type) != !!(flags & MSG_EXCEPT))) {
      *previous = prev;
      return m;
    }
  }
  return best;
}

static int
check_copy_buffer(struct proc *p, uint64 addr, uint64 length)
{
  // Linux prepares a copy buffer by reading the supplied user range before
  // queue lookup. Keep that fault ordering while pinning the real message.
  if (length > MSG_SIZE_MAX) length = MSG_SIZE_MAX;
  if (!length) return 0;
  if (!user_range(addr, length)) return -14;
  linux_mmap_prepare_user(p, addr, length, 1);
  char *scratch = kalloc();
  if (!scratch) return -12;
  int error = 0;
  for (uint64 done = 0; done < length; done += PGSIZE) {
    uint chunk = length - done < PGSIZE ? length - done : PGSIZE;
    if (copyin(p->mm->root, p->mm->sz, scratch, addr + done, chunk) < 0) {
      error = -14;
      break;
    }
  }
  kfree(scratch);
  return error;
}

uint64
sys_linux_msgrcv(void)
{
  int id, flags;
  uint64 addr, limit, requested;
  argint(0, &id);
  argaddr(1, &addr);
  argaddr(2, &limit);
  argaddr(3, &requested);
  argint(4, &flags);
  int copying = flags & MSG_COPY;
  if (id < 0 || (long)limit < 0 || (copying && (!(flags & IPC_NOWAIT) || (flags & MSG_EXCEPT))))
    return -22;

  struct proc *p = myproc();
  uint64 waiting_on = 0;
  int error;
  if (copying && (error = check_copy_buffer(p, addr, limit))) return error;
  acquire(&queues.lock);
  for (;;) {
    struct msg_queue *q = find_queue(id, 0);
    if (!q || (waiting_on && waiting_on != q->cookie)) {
      error = waiting_on ? -43 : -22;
      break;
    }
    if (waiting_on && (error = linux_signal_wait_interrupt(p))) break;
    if (!msg_permitted(&q->status.perm, p, MSG_READ)) { error = -13; break; }
    struct message *prev = 0;
    struct message *m = message_select(q, (long)requested, flags, &prev);
    if (m) {
      if (m->size > limit) {
        if (!(flags & MSG_NOERROR)) { error = -7; break; }
        if (copying) { error = -22; break; }
      }
      uint size = m->size > limit ? limit : m->size;
      if (copying) {
        __atomic_fetch_add(&m->refs, 1, __ATOMIC_RELAXED);
      } else {
        if (prev) prev->next = m->next;
        else q->first = m->next;
        if (q->last == m) q->last = prev;
        q->status.bytes -= m->size;
        q->status.count--;
        q->status.receiver = proc_tgid(p);
        q->status.received = wall_seconds();
        queues.bytes -= m->size;
        queues.count--;
        wakeup(q);
      }
      release(&queues.lock);
      long result = message_store(p, m, addr, size);
      message_put(m);
      return result;
    }
    if (flags & IPC_NOWAIT) { error = -42; break; }
    waiting_on = q->cookie;
    if ((error = message_wait(q))) break;
  }
  release(&queues.lock);
  return error;
}
