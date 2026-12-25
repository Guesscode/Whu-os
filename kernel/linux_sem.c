// Linux SysV semaphore arrays and atomic multi-operation waits.
#include "types.h"
#include "param.h"
#include "arch.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "linux_signal.h"
#include "linux_sem.h"
#include "boot/boot.h"

#define SEM_SLOTS 128
#define SEM_MAX_PER_SET 256
#define SEM_MAX_OPS 500
#define SEM_VALUE_MAX 32767
#define IPC_ID_BITS 15
#define IPC_ID_MASK ((1U << IPC_ID_BITS) - 1)
#define IPC_CREAT 01000
#define IPC_EXCL 02000
#define IPC_NOWAIT 04000
#define IPC_64 0x100
#define SEM_UNDO 0x1000

enum { IPC_RMID, IPC_SET, IPC_STAT, IPC_INFO, GETPID = 11, GETVAL, GETALL,
       GETNCNT, GETZCNT, SETVAL, SETALL, SEM_STAT, SEM_INFO, SEM_STAT_ANY };
enum { SEM_READ = 4, SEM_ALTER = 2 };

struct sem_perm64 {
  int key;
  uint uid, gid, cuid, cgid, mode;
  ushort sequence, padding;
  uint reserved;
  uint64 unused[2];
};
struct sem_credentials {
  uint euid, egid, fsgid;
  const struct linux_groups *groups;
  uint64 caps;
};
struct sem_set64 {
  struct sem_perm64 perm;
  long operation, changed;
  uint64 count, unused[2];
};
struct sem_info64 {
  int map, mni, mns, mnu, msl, opm, ume, usz, vmx, aem;
};
struct sem_cell {
  ushort value, waits_negative, waits_zero;
  int pid;
};
struct sem_set {
  int id;
  struct sem_undo_entry *undo;
  struct sem_set64 status;
  struct sem_cell cells[SEM_MAX_PER_SET];
};
struct sem_op {
  ushort index;
  short change, flags;
};
struct sem_work {
  struct sem_op ops[SEM_MAX_OPS];
  ushort values[SEM_MAX_PER_SET];
  short adjustment[SEM_MAX_PER_SET];
};

// Entries link into both the shared CLONE_SYSVSEM context and the target set.
// The semaphore table lock protects references, lists and adjustments.
struct linux_sem_undo {
  int refs;
  struct sem_undo_entry *entries;
};
struct sem_undo_entry {
  struct sem_set *set;
  struct sem_undo_entry *owner_next, **owner_link;
  struct sem_undo_entry *set_next, **set_link;
  short adjustment[SEM_MAX_PER_SET];
};
_Static_assert(sizeof(struct sem_perm64) == 48 && sizeof(struct sem_set64) == 88,
               "Linux LP64 semid64_ds ABI");
_Static_assert(sizeof(struct sem_op) == 6 && sizeof(struct sem_info64) == 40,
               "Linux sembuf and seminfo ABI");
_Static_assert(sizeof(struct sem_work) <= PGSIZE && sizeof(struct sem_set) <= PGSIZE,
               "semaphore set and operation buffers each fit one page");
_Static_assert(sizeof(struct sem_undo_entry) <= PGSIZE, "semaphore undo entry fits one page");

static struct {
  // The table lock serializes permission checks with object and mode updates.
  struct spinlock lock;
  struct sem_set *slots[SEM_SLOTS];
  uint sequence[SEM_SLOTS];
  int highest, used, semaphores;
} table;

void
linux_sem_init(void)
{
  initlock(&table.lock, "SysV semaphores");
  table.highest = -1;
}

void
linux_sem_limits(uint limits[4])
{
  limits[0] = SEM_MAX_PER_SET;
  limits[1] = SEM_SLOTS * SEM_MAX_PER_SET;
  limits[2] = SEM_MAX_OPS;
  limits[3] = SEM_SLOTS;
}

int
linux_sem_proc_info(uint slot, struct linux_sem_proc_info *out)
{
  if (slot >= SEM_SLOTS) return 0;
  acquire(&table.lock);
  const struct sem_set *set = table.slots[slot];
  if (set) {
    const struct sem_perm64 *perm = &set->status.perm;
    *out = (struct linux_sem_proc_info){
      .key = perm->key, .id = set->id, .mode = perm->mode,
      .uid = perm->uid, .gid = perm->gid, .cuid = perm->cuid, .cgid = perm->cgid,
      .count = set->status.count, .operation = set->status.operation, .changed = set->status.changed,
    };
  }
  release(&table.lock);
  return set != 0;
}

static long
wall_seconds(void)
{
  uint64 ns;
  return boot_realtime_ns(&ns) < 0 ? 0 : ns / 1000000000UL;
}

static struct sem_set *
lookup_locked(int id, int by_index)
{
  uint index = (uint)id & IPC_ID_MASK;
  if (id < 0 || index >= SEM_SLOTS) return 0;
  struct sem_set *set = table.slots[index];
  if (!set || (!by_index && set->id != id)) return 0;
  return set;
}

static void *
channel_for(int id)
{
  // A slot's wait channel lives across set deletion and memory reuse.
  return &table.slots[(uint)id & IPC_ID_MASK];
}

static struct linux_sem_undo *
undo_context_locked(struct proc *p)
{
  if (!p->sem_undo) {
    struct linux_sem_undo *owner = (void *)kalloc();
    if (!owner) return 0;
    *owner = (struct linux_sem_undo){.refs = 1};
    p->sem_undo = owner;
  }
  return p->sem_undo;
}

static struct sem_undo_entry *
undo_lookup_locked(struct linux_sem_undo *owner, const struct sem_set *set)
{
  for (struct sem_undo_entry *entry = owner->entries; entry; entry = entry->owner_next)
    if (entry->set == set) return entry;
  return 0;
}

static struct sem_undo_entry *
undo_insert_locked(struct linux_sem_undo *owner, struct sem_set *set)
{
  struct sem_undo_entry *entry = (void *)kalloc();
  if (!entry) return 0;
  entry->set = set;
  entry->owner_next = owner->entries;
  entry->owner_link = &owner->entries;
  if (entry->owner_next) entry->owner_next->owner_link = &entry->owner_next;
  owner->entries = entry;
  entry->set_next = set->undo;
  entry->set_link = &set->undo;
  if (entry->set_next) entry->set_next->set_link = &entry->set_next;
  set->undo = entry;
  return entry;
}

static void
undo_remove_locked(struct sem_undo_entry *entry)
{
  *entry->owner_link = entry->owner_next;
  if (entry->owner_next) entry->owner_next->owner_link = entry->owner_link;
  *entry->set_link = entry->set_next;
  if (entry->set_next) entry->set_next->set_link = entry->set_link;
  kfree(entry);
}

int
linux_sem_clone(struct proc *parent, struct proc *child)
{
  acquire(&table.lock);
  struct linux_sem_undo *owner = undo_context_locked(parent);
  if (owner) {
    owner->refs++;
    child->sem_undo = owner;
  }
  release(&table.lock);
  return owner ? 0 : -12;
}

void
linux_sem_exit(struct proc *p)
{
  struct linux_sem_undo *owner = p->sem_undo;
  if (!owner) return;
  acquire(&table.lock);
  p->sem_undo = 0;
  if (--owner->refs == 0) {
    int pid = proc_tgid(p);
    while (owner->entries) {
      struct sem_undo_entry *entry = owner->entries;
      struct sem_set *set = entry->set;
      for (uint i = 0; i < set->status.count; i++) {
        if (!entry->adjustment[i]) continue;
        struct sem_cell *cell = &set->cells[i];
        int value = cell->value + entry->adjustment[i];
        cell->value = value < 0 ? 0 : value > SEM_VALUE_MAX ? SEM_VALUE_MAX : value;
        cell->pid = pid;
      }
      set->status.operation = wall_seconds();
      wakeup(channel_for(set->id));
      undo_remove_locked(entry);
    }
    kfree(owner);
  }
  release(&table.lock);
}

static struct sem_credentials
sem_task_credentials(const struct proc *p)
{
  return (struct sem_credentials){
    .euid = p->uids.effective, .egid = p->gids.effective, .fsgid = p->gids.filesystem,
    .groups = p->supplementary_groups, .caps = p->caps.effective,
  };
}

static int
sem_owned_by(const struct sem_perm64 *perm, const struct sem_credentials *cred)
{
  return cred->euid == perm->uid || cred->euid == perm->cuid;
}

static int
sem_access(const struct sem_perm64 *perm, const struct sem_credentials *cred, uint requested)
{
  if (cred->caps & LINUX_CAP_IPC_OWNER) return 0;
  uint mode = perm->mode;
  if (sem_owned_by(perm, cred)) {
    mode >>= 6;
  } else if (cred->fsgid == perm->gid || cred->fsgid == perm->cgid ||
             linux_groups_contains(cred->groups, perm->gid) ||
             linux_groups_contains(cred->groups, perm->cgid)) {
    mode >>= 3;
  }
  // A requested bit in any semget mode class expresses the same access.
  requested |= (requested >> 3) | (requested >> 6);
  return requested & ~mode & 07U ? -13 : 0;
}

static int
key_lookup_locked(int key, int count, int flags, const struct sem_credentials *cred)
{
  if (!key) return -1;
  for (int i = 0; i <= table.highest; i++) {
    struct sem_set *set = table.slots[i];
    if (!set || set->status.perm.key != key) continue;
    if ((flags & (IPC_CREAT | IPC_EXCL)) == (IPC_CREAT | IPC_EXCL)) return -17;
    if ((uint)count > set->status.count) return -22;
    int error = sem_access(&set->status.perm, cred, flags & 0777U);
    return error ? error : set->id;
  }
  return flags & IPC_CREAT ? -1 : -2;
}

uint64
sys_linux_semget(void)
{
  int key, count, flags;
  argint(0, &key);
  argint(1, &count);
  argint(2, &flags);
  if (count < 0 || count > SEM_MAX_PER_SET) return -22;
  struct sem_credentials cred = sem_task_credentials(myproc());
  acquire(&table.lock);
  int result = key_lookup_locked(key, count, flags, &cred);
  release(&table.lock);
  if (result != -1) return result;
  if (!count) return -22;
  struct sem_set *new = (void *)kalloc();
  if (new) memset(new, 0, sizeof(*new));

  acquire(&table.lock);
  result = key_lookup_locked(key, count, flags, &cred);
  if (result == -1 && !new) result = -12;
  if (result == -1) {
    result = -28;
    for (uint i = 0; i < SEM_SLOTS; i++) {
      if (table.slots[i] || table.sequence[i] > 0xffffU) continue;
      uint generation = table.sequence[i]++;
      result = new->id = (generation << IPC_ID_BITS) | i;
      new->status.perm.key = key;
      new->status.perm.uid = new->status.perm.cuid = cred.euid;
      new->status.perm.gid = new->status.perm.cgid = cred.egid;
      new->status.perm.mode = flags & 0777;
      new->status.perm.sequence = generation;
      new->status.changed = wall_seconds();
      new->status.count = count;
      table.slots[i] = new;
      table.used++;
      table.semaphores += count;
      if ((int)i > table.highest) table.highest = i;
      new = 0;
      break;
    }
  }
  release(&table.lock);
  if (new) kfree(new);
  return result;
}

static int
user_copy(uint64 address, void *buffer, uint size, int to_user)
{
  if (address > MAXVA - size) return -14;
  struct proc *p = myproc();
  linux_mmap_prepare_user(p, address, size, to_user ? 2 : 1);
  int error = to_user ? copyout(p->mm->root, p->mm->sz, address, buffer, size) :
                        copyin(p->mm->root, p->mm->sz, buffer, address, size);
  return error < 0 ? -14 : 0;
}

static int
sem_info_copy(uint64 address, int cmd)
{
  struct sem_info64 info = {
    .map = SEM_MAX_PER_SET, .mni = SEM_SLOTS, .mns = SEM_SLOTS * SEM_MAX_PER_SET,
    .mnu = SEM_SLOTS * SEM_MAX_PER_SET, .msl = SEM_MAX_PER_SET, .opm = SEM_MAX_OPS,
    .ume = SEM_MAX_OPS, .usz = 20, .vmx = SEM_VALUE_MAX, .aem = SEM_VALUE_MAX,
  };
  acquire(&table.lock);
  if (cmd == SEM_INFO) {
    info.usz = table.used;
    info.aem = table.semaphores;
  }
  int index = table.highest < 0 ? 0 : table.highest;
  release(&table.lock);
  int error = user_copy(address, &info, sizeof(info), 1);
  return error ? error : index;
}

static long
sem_set_all(int id, uint64 address, uint count)
{
  ushort values[SEM_MAX_PER_SET];
  int error = user_copy(address, values, count * sizeof(values[0]), 0);
  if (error) return error;
  for (uint i = 0; i < count; i++)
    if (values[i] > SEM_VALUE_MAX) return -34;

  // SETALL already passed admission. After copyin, match the full ID so
  // neither a removed set nor a later occupant of its slot can be updated.
  acquire(&table.lock);
  struct sem_set *set = lookup_locked(id, 0);
  if (!set) {
    release(&table.lock);
    return -43;
  }
  int pid = proc_tgid(myproc());
  for (uint i = 0; i < count; i++) {
    set->cells[i].value = values[i];
    set->cells[i].pid = pid;
  }
  for (struct sem_undo_entry *entry = set->undo; entry; entry = entry->set_next)
    memset(entry->adjustment, 0, count * sizeof(entry->adjustment[0]));
  set->status.changed = wall_seconds();
  wakeup(channel_for(id));
  release(&table.lock);
  return 0;
}

static int
sem_control_permission(const struct sem_perm64 *perm, const struct sem_credentials *cred, int cmd)
{
  switch (cmd) {
  case IPC_RMID:
  case IPC_SET:
    return sem_owned_by(perm, cred) || (cred->caps & LINUX_CAP_SYS_ADMIN) ? 0 : -1;
  case SEM_STAT_ANY:
    return 0;
  case IPC_STAT:
  case SEM_STAT:
  case GETPID:
  case GETVAL:
  case GETALL:
  case GETNCNT:
  case GETZCNT:
    return sem_access(perm, cred, SEM_READ);
  case SETALL:
  case SETVAL:
    return sem_access(perm, cred, SEM_ALTER);
  default:
    return -22;
  }
}

uint64
sys_linux_semctl(void)
{
  int id, num, cmd;
  uint64 argument;
  argint(0, &id);
  argint(1, &num);
  argint(2, &cmd);
  argaddr(3, &argument);
  cmd &= ~IPC_64;
  if (id < 0 || cmd < 0) return -22;
  if (cmd == IPC_INFO || cmd == SEM_INFO) return sem_info_copy(argument, cmd);
  if (cmd == SETVAL && (uint)argument > SEM_VALUE_MAX) return -34;
  struct sem_set64 status;
  if (cmd == IPC_SET) {
    int error = user_copy(argument, &status, sizeof(status), 0);
    if (error) return error;
  }

  struct sem_credentials cred = sem_task_credentials(myproc());
  acquire(&table.lock);
  int by_index = cmd == SEM_STAT || cmd == SEM_STAT_ANY;
  struct sem_set *set = lookup_locked(id, by_index);
  if (!set) { release(&table.lock); return -22; }
  uint count = set->status.count;
  if (cmd == SETVAL && (uint)num >= count) { release(&table.lock); return -22; }
  int permission = sem_control_permission(&set->status.perm, &cred, cmd);
  if (permission) { release(&table.lock); return permission; }
  if (cmd == IPC_STAT || by_index) {
    status = set->status;
    int result = by_index ? set->id : 0;
    release(&table.lock);
    int error = user_copy(argument, &status, sizeof(status), 1);
    return error ? error : result;
  }
  if (cmd == IPC_RMID) {
    while (set->undo) undo_remove_locked(set->undo);
    table.slots[(uint)id & IPC_ID_MASK] = 0;
    table.used--;
    table.semaphores -= count;
    while (table.highest >= 0 && !table.slots[table.highest]) table.highest--;
    wakeup(channel_for(id));
    release(&table.lock);
    kfree(set);
    return 0;
  }
  if (cmd == IPC_SET) {
    if (status.perm.uid == ~0U || status.perm.gid == ~0U) {
      release(&table.lock);
      return -22;
    }
    set->status.perm.mode = (set->status.perm.mode & ~0777U) | (status.perm.mode & 0777U);
    set->status.perm.uid = status.perm.uid;
    set->status.perm.gid = status.perm.gid;
    set->status.changed = wall_seconds();
    release(&table.lock);
    return 0;
  }
  if (cmd == SETALL) {
    release(&table.lock);
    return sem_set_all(id, argument, count);
  }
  if (cmd == GETALL) {
    ushort values[SEM_MAX_PER_SET];
    for (uint i = 0; i < count; i++) values[i] = set->cells[i].value;
    release(&table.lock);
    return user_copy(argument, values, count * sizeof(values[0]), 1);
  }
  if ((uint)num >= count) { release(&table.lock); return -22; }
  struct sem_cell *cell = &set->cells[num];
  int result;
  switch (cmd) {
  case GETPID: result = cell->pid; break;
  case GETVAL: result = cell->value; break;
  case GETNCNT: result = cell->waits_negative; break;
  case GETZCNT: result = cell->waits_zero; break;
  case SETVAL:
    cell->value = (uint)argument;
    cell->pid = proc_tgid(myproc());
    for (struct sem_undo_entry *entry = set->undo; entry; entry = entry->set_next)
      entry->adjustment[num] = 0;
    set->status.changed = wall_seconds();
    wakeup(channel_for(id));
    result = 0;
    break;
  default: result = -22; break;
  }
  release(&table.lock);
  return result;
}

// Use a temporary set of values to handle repeated indices and guarantee
// that a vector is committed in full or has no effect.
static int
try_operations(struct sem_set *set, struct sem_work *work, uint count, uint *blocked)
{
  for (uint i = 0; i < set->status.count; i++) work->values[i] = set->cells[i].value;
  for (uint i = 0; i < count; i++) {
    struct sem_op *op = &work->ops[i];
    int current = work->values[op->index];
    int next = current + op->change;
    if (next > SEM_VALUE_MAX) return -34;
    if ((!op->change && current) || next < 0) {
      *blocked = i;
      return (op->flags & IPC_NOWAIT) ? -11 : 1;
    }
    if (op->flags & SEM_UNDO) {
      int adj = work->adjustment[op->index] - op->change;
      if (adj < -SEM_VALUE_MAX - 1 || adj > SEM_VALUE_MAX) return -34;
      work->adjustment[op->index] = adj;
    }
    work->values[op->index] = next;
  }
  return 0;
}

static int
make_deadline(uint64 address, uint64 *deadline)
{
  struct { long sec, nsec; } interval;
  int error = user_copy(address, &interval, sizeof(interval), 0);
  if (error) return error;
  if (interval.sec < 0 || interval.nsec < 0 || interval.nsec >= 1000000000L) return -22;
  uint64 now = r_time(), hz = clock_frequency();
  uint64 tail = (interval.nsec * hz + 999999999UL) / 1000000000UL;
  if (tail > ~0UL - now || (uint64)interval.sec > (~0UL - now - tail) / hz)
    *deadline = ~0UL;
  else
    *deadline = now + interval.sec * hz + tail;
  return 0;
}

static long
sem_operations(int id, uint64 address, uint count, uint64 timeout)
{
  uint64 deadline = 0;
  if (timeout) {
    int error = make_deadline(timeout, &deadline);
    if (error) return error;
  }
  if (id < 0 || !count) return -22;
  if (count > SEM_MAX_OPS) return -7;
  struct sem_work *work = (void *)kalloc();
  if (!work) return -12;
  int error = user_copy(address, work->ops, count * sizeof(work->ops[0]), 0);
  if (error) { kfree(work); return error; }

  struct proc *p = myproc();
  struct sem_credentials cred = sem_task_credentials(p);
  acquire(&table.lock);
  struct sem_set *set = lookup_locked(id, 0);
  if (!set) { error = -22; goto out; }
  int undo = 0, alter = 0;
  for (uint i = 0; i < count; i++) {
    if (work->ops[i].index >= set->status.count) { error = -27; goto out; }
    undo |= work->ops[i].flags & SEM_UNDO;
    alter |= work->ops[i].change != 0;
  }
  error = sem_access(&set->status.perm, &cred, alter ? SEM_ALTER : SEM_READ);
  if (error) goto out;
  struct linux_sem_undo *owner = undo ? undo_context_locked(p) : 0;
  if (undo && !owner) { error = -12; goto out; }
  struct sem_undo_entry *entry = 0;
  void *channel = channel_for(id);
  for (;;) {
    uint blocked;
    if (owner) {
      entry = undo_lookup_locked(owner, set);
      if (entry) memmove(work->adjustment, entry->adjustment, sizeof(work->adjustment));
      else memset(work->adjustment, 0, sizeof(work->adjustment));
    }
    error = try_operations(set, work, count, &blocked);
    if (error <= 0) break;
    struct clock_waiter clock;
    uint index = work->ops[blocked].index;
    int negative = work->ops[blocked].change < 0;
    error = timeout ? boot_clock_wait_prepare(&clock, deadline, channel) :
                      sleep_prepare_interruptible(channel);
    if (error) {
      if (error > 0) error = -11;
      break;
    }
    if (negative) set->cells[index].waits_negative++;
    else set->cells[index].waits_zero++;
    release(&table.lock);
    if (timeout) boot_clock_rearm();
    sleep();
    if (timeout) boot_clock_wait_cancel(&clock);
    acquire(&table.lock);
    // Match Linux's admitted pending operations: IPC_SET affects fresh
    // calls, while a retry retains its grant only for this same full ID.
    set = lookup_locked(id, 0);
    if (!set) { error = -43; break; }
    if (negative) set->cells[index].waits_negative--;
    else set->cells[index].waits_zero--;
    if ((error = linux_signal_wait_interrupt(p))) break;
    if (timeout && r_time() >= deadline) { error = -11; break; }
  }
  if (!error && owner) {
    if (!entry) entry = undo_insert_locked(owner, set);
    if (!entry) { error = -12; goto out; }
    memmove(entry->adjustment, work->adjustment, sizeof(entry->adjustment));
  }
  if (!error) {
    int pid = proc_tgid(p);
    for (uint i = 0; i < count; i++) {
      uint index = work->ops[i].index;
      set->cells[index].value = work->values[index];
      set->cells[index].pid = pid;
    }
    set->status.operation = wall_seconds();
    wakeup(channel);
  }
out:
  release(&table.lock);
  kfree(work);
  return error;
}

uint64
sys_linux_semop(void)
{
  int id, count;
  uint64 address;
  argint(0, &id);
  argaddr(1, &address);
  argint(2, &count);
  return sem_operations(id, address, count, 0);
}

uint64
sys_linux_semtimedop(void)
{
  int id, count;
  uint64 address, timeout;
  argint(0, &id);
  argaddr(1, &address);
  argint(2, &count);
  argaddr(3, &timeout);
  return sem_operations(id, address, count, timeout);
}
