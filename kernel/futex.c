#include "types.h"
#include "param.h"
#include "arch.h"
#include "memlayout.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "fs.h"
#include "file.h"
#include "proc.h"
#include "mm.h"
#include "page.h"
#include "defs.h"
#include "syscall.h"
#include "boot/boot.h"
#include "futex.h"
#include "linux_signal.h"

#define FUTEX_WAIT 0
#define FUTEX_WAKE 1
#define FUTEX_REQUEUE 3
#define FUTEX_CMP_REQUEUE 4
#define FUTEX_WAIT_BITSET 9
#define FUTEX_WAKE_BITSET 10
#define FUTEX_PRIVATE_FLAG 128U
#define FUTEX_CLOCK_REALTIME 256U
#define FUTEX_CMD_MASK 0x7fU
#define FUTEX_BITSET_MATCH_ANY 0xffffffffU
#define FUTEX_WAIT_PENDING 0x7fffffff

struct futex_timespec { long sec, nsec; };
enum futex_key_kind {
  FUTEX_PRIVATE_MM, FUTEX_SHARED_MM, FUTEX_SHARED_INODE, FUTEX_SHARED_PAGE
};
struct futex_key {
  void *owner;
  uint64 word;
  enum futex_key_kind kind;
};

// One page at most per blocked task. The queue entry survives an internal
// exec/STOP quiescence, including a wake with an unchanged user word. A stack
// entry removed before the checkpoint would lose that event on exec ABORT.
struct futex_waiter {
  struct futex_waiter *next;
  struct proc *proc;
  struct futex_key key;
  struct file *file_pin;
  struct mm_context *mm_pin;
  void *page_pin;
  uint64 address, deadline;
  uint operation, expected, bitset;
  int queued, enrolled, result, timed, realtime;
};
_Static_assert(sizeof(struct futex_waiter) <= PGSIZE, "futex waiter fits one page");

static struct spinlock futex_lock;
static struct futex_waiter *waiters;

static uint64 timespec_ns(struct futex_timespec *ts)
{
  if ((uint64)ts->sec > (~0UL - (uint64)ts->nsec) / 1000000000UL)
    return ~0UL;
  return (uint64)ts->sec * 1000000000UL + ts->nsec;
}

void futex_init(void)
{
  initlock(&futex_lock, "futex");
  waiters = 0;
}

static int address_error(uint64 address)
{
  if (address & 3) return -22;
  return address > MAXVA - sizeof(uint32) ? -14 : 0;
}

// Published VMA/PTE changes use the PT lock. No returned user pointer may
// escape that lock. Private WAKE needs only access_ok, not a resident PTE.
// A WAIT pins the key's backing outside PT while holding its VM transaction;
// WAKE selects existing pinned entries before dropping PT and needs no pin.
static int key_locked(struct mm_context *mm, uint64 address, int private,
                      int read_word, struct futex_key *key,
                      struct file **file, uint32 **word)
{
  if (!mm_pt_holding(mm)) panic("futex key without PT lock");
  int error = address_error(address);
  if (error) return error;
  *file = 0;
  *word = 0;
  *key = (struct futex_key){mm, address,
                          private ? FUTEX_PRIVATE_MM : FUTEX_SHARED_MM};
  if (private && !read_word) return 0;

  pte_t *pte = walk(mm->root, address, 0);
  if (!pte || !(*pte & PTE_V) || !pte_is_leaf(*pte) ||
      !pte_is_user(*pte) || !(*pte & PTE_R) || (*pte & PTE_NONE))
    return -14;
  uint64 page = pa_to_kva(PTE2PA(*pte));
  uint64 offset = address % PGSIZE;
  *word = (uint32 *)(page + offset);
  if (private) return 0;
  // The published intervals are sorted and non-overlapping. A
  // thread-exit TID clear must also resolve a possible shared key,
  // even if the table contains many unrelated private thread stacks.
  uint lo = 0, hi = mm->vma.count;
  while (lo < hi) {
    uint mid = lo + (hi - lo) / 2;
    struct linux_vma *v = linux_vma_at(&mm->vma, mid);
    if (address < v->start) {
      hi = mid;
      continue;
    }
    if (address >= v->end) {
      lo = mid + 1;
      continue;
    }
    if (v->shm) {
      // Shared anonymous mmap and SysV aliases retain the same backing page
      // across fork, attachment addresses and VMA splits.
      *key = (struct futex_key){(void *)page, offset, FUTEX_SHARED_PAGE};
      break;
    }
    if (!v->file || v->flags != LINUX_MAP_SHARED) break;
    if (v->file->type != FD_INODE) return -95;
    *key = (struct futex_key){v->file->ip,
                             v->offset + address - v->start,
                             FUTEX_SHARED_INODE};
    *file = v->file;
    break;
  }
  // Anonymous non-private keys require logical write permission. A
  // read-only native SHARED alias can still use the common inode key.
  if (key->kind == FUTEX_SHARED_MM && !pte_can_write(*pte)) return -14;
  return 0;
}

static int same_key(struct futex_key a, struct futex_key b)
{
  return a.kind == b.kind && a.owner == b.owner && a.word == b.word;
}

static void *pin_key(struct futex_key key, struct file *file)
{
  if (key.kind == FUTEX_SHARED_INODE) return filedup(file);
  if (key.kind == FUTEX_SHARED_PAGE) page_get(key.owner);
  else mm_get(key.owner);
  return key.owner;
}

static void drop_pin(enum futex_key_kind kind, void *pin)
{
  if (!pin) return;
  if (kind == FUTEX_SHARED_INODE) fileclose(pin);
  else if (kind == FUTEX_SHARED_PAGE) kfree(pin);
  else mm_put(pin);
}

static void set_waiter_pin(struct futex_waiter *waiter, void *pin)
{
  enum futex_key_kind kind = waiter->key.kind;
  waiter->file_pin = kind == FUTEX_SHARED_INODE ? pin : 0;
  waiter->page_pin = kind == FUTEX_SHARED_PAGE ? pin : 0;
  waiter->mm_pin = kind == FUTEX_PRIVATE_MM || kind == FUTEX_SHARED_MM ? pin : 0;
}

static void *waiter_pin(struct futex_waiter *waiter)
{
  if (waiter->key.kind == FUTEX_SHARED_INODE) return waiter->file_pin;
  if (waiter->key.kind == FUTEX_SHARED_PAGE) return waiter->page_pin;
  return waiter->mm_pin;
}

static void unlink_waiter(struct futex_waiter *waiter)
{
  if (!waiter->queued) return;
  struct futex_waiter **link = &waiters;
  while (*link && *link != waiter) link = &(*link)->next;
  if (*link != waiter) panic("missing queued futex waiter");
  *link = waiter->next;
  waiter->next = 0;
  waiter->queued = 0;
}

void futex_wait_reset(struct proc *p)
{
  struct futex_waiter *waiter = p->wait_restart.buffer;
  if (!waiter) return;
  if (p->wait_restart.nr != LINUX_SYS_futex || waiter->proc != p)
    panic("futex reset owner");
  push_off();
  int task_locked = holding(&p->lock);
  pop_off();
  if (task_locked || (p->mm && mm_pt_holding(p->mm)))
    panic("futex reset under task/PT lock");
  acquire(&futex_lock);
  unlink_waiter(waiter);
  release(&futex_lock);
  void *pin = waiter_pin(waiter);
  set_waiter_pin(waiter, 0);
  drop_pin(waiter->key.kind, pin);
}

static int expired(struct futex_waiter *waiter, uint64 now,
                   uint64 realtime_ns, int realtime_valid)
{
  if (!waiter->timed) return 0;
  if (waiter->realtime)
    return realtime_valid && realtime_ns >= waiter->deadline;
  return now >= waiter->deadline;
}

void futex_clock_tick(uint64 now)
{
  if (boot_info.cpu_count == 1 && !intr_get() && !waiters) return;
  uint64 realtime_ns = 0;
  int valid = boot_realtime_ns(&realtime_ns) == 0;
  acquire(&futex_lock);
  struct futex_waiter **link = &waiters;
  while (*link) {
    struct futex_waiter *waiter = *link;
    if (!expired(waiter, now, realtime_ns, valid)) {
      link = &waiter->next;
      continue;
    }
    *link = waiter->next;
    waiter->next = 0;
    waiter->queued = 0;
    waiter->result = -110;
    // An internally parked peer has a different channel. Keep its result;
    // the group's ABORT/COMMIT will release that checkpoint separately.
    proc_wake_on(waiter->proc, waiter);
  }
  release(&futex_lock);
}

uint64 futex_next_deadline(void)
{
  if (boot_info.cpu_count == 1 && !intr_get() && !waiters) return 0;
  uint64 now = r_time(), realtime_ns = 0, earliest = 0;
  int valid = boot_realtime_ns(&realtime_ns) == 0;
  acquire(&futex_lock);
  for (struct futex_waiter *waiter = waiters; waiter; waiter = waiter->next) {
    if (!waiter->timed) continue;
    uint64 candidate = waiter->deadline;
    if (waiter->realtime) {
      if (!valid) continue;
      uint64 delta = waiter->deadline > realtime_ns ?
                     waiter->deadline - realtime_ns : 0;
      uint64 ticks = clock_ns_to_ticks(delta);
      candidate = ticks > ~0UL - now ? ~0UL : now + ticks;
    }
    if (!earliest || candidate < earliest) earliest = candidate;
  }
  release(&futex_lock);
  return earliest;
}

// Select with futex_lock and (for non-private keys) PT held. Queue entries
// cannot be freed until futex_lock is released. Wake only after releasing PT.
static int select_wake(struct futex_key key, int count, uint bitset,
                       struct futex_waiter **ready)
{
  int woke = 0;
  struct futex_waiter **link = &waiters;
  while (*link) {
    struct futex_waiter *waiter = *link;
    if (!same_key(waiter->key, key) || !(waiter->bitset & bitset)) {
      link = &waiter->next;
      continue;
    }
    *link = waiter->next;
    waiter->queued = 0;
    waiter->result = 0;
    waiter->next = *ready;
    *ready = waiter;
    // Linux tests the count after selecting a match. Zero/negative int val
    // therefore select at most one existing waiter; an empty queue returns 0.
    if (++woke >= count) break;
  }
  return woke;
}

static void wake_selected(struct futex_waiter *ready)
{
  while (ready) {
    struct futex_waiter *next = ready->next;
    ready->next = 0;
    // A waiter is a task-owned channel. futex_lock excludes reset
    // and reuse until this exact-channel check has completed.
    proc_wake_on(ready->proc, ready);
    ready = next;
  }
}

static int futex_wake(struct mm_context *mm, uint64 address, int count,
                      int private, uint bitset)
{
  int error = address_error(address);
  if (error) return error;
  // Non-private keys need a real backing identity. Materialize a legitimate
  // anonymous discard hole without holding futex/VM locks; recheck under PT.
  if (!private) {
    uint32 ignored;
    if (copyin(mm->root, mm->sz, (char *)&ignored, address, sizeof(ignored)))
      return -14;
  }
  struct futex_waiter *ready = 0;
  struct futex_key key;
  struct file *file;
  uint32 *word;
  acquire(&futex_lock);
  mm_pt_lock(mm);
  error = key_locked(mm, address, private, 0, &key, &file, &word);
  int woke = error ? error : select_wake(key, count, bitset, &ready);
  mm_pt_unlock(mm);
  wake_selected(ready);
  release(&futex_lock);
  return woke;
}

// The caller's VM transaction keeps the VMA's backing alive while target
// pins are obtained outside the PT/futex locks.
static int requeue_key(struct mm_context *mm, uint64 address, int private,
                       struct futex_key *key, struct file **file)
{
  int error = address_error(address);
  if (error) return error;
  if (!private) {
    uint32 ignored;
    if (copyin(mm->root, mm->sz, (char *)&ignored, address, sizeof(ignored)))
      return -14;
  }
  uint32 *word;
  mm_pt_lock(mm);
  error = key_locked(mm, address, private, 0, key, file, &word);
  mm_pt_unlock(mm);
  return error;
}

static int futex_requeue_common(struct mm_context *mm, uint64 source, uint64 target,
                                int nr_wake, int nr_requeue, int private,
                                const uint32 *compare)
{
  // Unlike WAKE, zero selects no waiter. Counts precede address validation;
  // a3 is an integer here, never a pointer to a timeout.
  if (nr_wake < 0 || nr_requeue < 0) return -22;
  struct futex_key from, to;
  struct file *source_file, *target_file;
  mm_vm_lock(mm);
  int error = requeue_key(mm, source, private, &from, &source_file);
  if (!error) error = requeue_key(mm, target, private, &to, &target_file);
  if (!error && compare && private) {
    uint32 ignored;
    if (copyin(mm->root, mm->sz, (char *)&ignored, source, sizeof(ignored)))
      error = -14;
  }
  if (error) {
    mm_vm_unlock(mm);
    return error;
  }

  int different = !same_key(from, to);
  int credits = different ? (nr_requeue < NPROC ? nr_requeue : NPROC) : 0;
  // All old pins share the source key kind. Keep references, rather than
  // waiter pointers, since another CPU may retire a node once unlocked.
  _Static_assert(NPROC * sizeof(void *) <= PGSIZE, "retired futex pins fit one page");
  void **retired = credits ? kalloc() : 0;
  void *target_pin = 0;
  if (retired)
    for (int i = 0; i < credits; i++) target_pin = pin_key(to, target_file);
  int retired_count = 0, woke = 0, moved = 0;
  struct futex_waiter *ready = 0;
  struct file *ignored_file;
  uint32 *source_word, *ignored_word;
  struct futex_key actual_from, actual_to;
  acquire(&futex_lock);
  mm_pt_lock(mm);
  error = key_locked(mm, source, private, compare != 0, &actual_from,
                     &ignored_file, &source_word);
  if (!error) error = key_locked(mm, target, private, 0, &actual_to,
                                 &ignored_file, &ignored_word);
  if (!error && (!same_key(from, actual_from) || !same_key(to, actual_to)))
    panic("futex requeue VM key changed");
  if (!error && compare && __atomic_load_n(source_word, __ATOMIC_ACQUIRE) != *compare)
    error = -11;
  if (!error && credits && !retired) error = -12;
  if (!error) {
    struct futex_waiter **link = &waiters;
    while (*link && (woke < nr_wake || moved < nr_requeue)) {
      struct futex_waiter *waiter = *link;
      if (!same_key(waiter->key, from)) {
        link = &waiter->next;
        continue;
      }
      if (woke < nr_wake) {
        *link = waiter->next;
        waiter->queued = 0;
        waiter->result = 0;
        waiter->next = ready;
        ready = waiter;
        woke++;
        continue;
      }
      if (different) {
        if (!credits || retired_count == NPROC) panic("futex requeue pins");
        retired[retired_count++] = waiter_pin(waiter);
        waiter->key = to;
        set_waiter_pin(waiter, target_pin);
        credits--;
      }
      // Original WAIT arguments, channel, mask and deadline survive migration,
      // including an exec/STOP checkpoint. It is not a completed/restarted WAIT.
      moved++;
      link = &waiter->next;
    }
  }
  mm_pt_unlock(mm);
  wake_selected(ready);
  release(&futex_lock);
  mm_vm_unlock(mm);
  if (retired) {
    for (int i = 0; i < retired_count; i++) drop_pin(from.kind, retired[i]);
    for (int i = 0; i < credits; i++) drop_pin(to.kind, target_pin);
    kfree(retired);
  }
  return error ? error : woke + moved;
}

static int futex_requeue(struct mm_context *mm, uint64 source, uint64 target,
                         int nr_wake, int nr_requeue, int private)
{
  return futex_requeue_common(mm, source, target, nr_wake, nr_requeue, private, 0);
}

int linux_futex_clear_tid(struct mm_context *mm, uint64 address)
{
  uint zero = 0, ignored;
  // Preserve the existing attempted four-byte clear for an invalid/misaligned
  // registration; it is not a valid futex key and must never prevent teardown.
  if (address & 3)
    return copyout(mm->root, mm->sz, address, (char *)&zero, sizeof(zero)) ? -14 : 0;
  if (address_error(address)) return -14;
  if (copyin(mm->root, mm->sz, (char *)&ignored, address, sizeof(ignored)))
    return -14;

  struct futex_waiter *ready = 0;
  struct futex_key key;
  struct file *file;
  uint32 *word;
  acquire(&futex_lock);
  mm_pt_lock(mm);
  int error = key_locked(mm, address, 0, 1, &key, &file, &word);
  pte_t *pte = error ? 0 : walk(mm->root, address, 0);
  if (!error) {
    uint64 page=vm_write_page_locked(mm,address,pte);
    if(!page)error=-14;
    else {
      word=(void *)(page+address%PGSIZE);
      __atomic_store_n(word, 0, __ATOMIC_RELEASE);
      mm->copy_seq++;
      select_wake(key, 1, FUTEX_BITSET_MATCH_ANY, &ready);
    }
  }
  mm_pt_unlock(mm);
  wake_selected(ready);
  release(&futex_lock);
  return error;
}

#define ROBUST_WAITERS 0x80000000U
#define ROBUST_OWNER_DIED 0x40000000U
#define ROBUST_TID_MASK 0x3fffffffU
#define ROBUST_LIST_LIMIT 2048

struct robust_head { uint64 next; long offset; uint64 pending; };
_Static_assert(sizeof(struct robust_head) == 24, "Linux LP64 robust head");

// No VM transaction: a group exec can hold it while waiting for this task's
// exit. The PT lock stabilizes the backing; CAS also serializes with userspace
// stores on another CPU. Non-PI robust locks use the ordinary SHARED key.
static int robust_death(struct proc *p, int owner_tid, uint64 node, long offset, int pending)
{
  uint64 address = node + (uint64)offset;
  if ((offset < 0 && address > node) || (offset >= 0 && address < node) ||
      address_error(address)) return -14;
  uint32 ignored;
  if (copyin(p->mm->root, p->mm->sz, (char *)&ignored, address, sizeof(ignored)))
    return -14;
  struct futex_waiter *ready = 0;
  struct futex_key key;
  struct file *file;
  uint32 *word;
  acquire(&futex_lock);
  mm_pt_lock(p->mm);
  int error = key_locked(p->mm, address, 0, 1, &key, &file, &word);
  pte_t *pte = error ? 0 : walk(p->mm->root, address, 0);
  if (!error && (!pte || !pte_can_write(*pte))) error = -14;
  if (!error) {
    uint32 value = __atomic_load_n(word, __ATOMIC_ACQUIRE);
    for (int retry = 0; retry < 128; retry++) {
      // A pending unlock may have cleared the owner before waking its waiter.
      if (pending && !(value & ROBUST_TID_MASK)) {
        select_wake(key, 1, FUTEX_BITSET_MATCH_ANY, &ready);
        break;
      }
      if ((value & ROBUST_TID_MASK) != (uint)owner_tid) break;
      if(pte_is_cow(*pte)) {
        uint64 page=vm_write_page_locked(p->mm,address,pte);
        if(!page) {error=-14;break;}
        word=(void *)(page+address%PGSIZE);
      }
      uint32 dead = (value & ROBUST_WAITERS) | ROBUST_OWNER_DIED;
      if (__atomic_compare_exchange_n(word, &value, dead, 0,
                                      __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        p->mm->copy_seq++;
        if (value & ROBUST_WAITERS)
          select_wake(key, 1, FUTEX_BITSET_MATCH_ANY, &ready);
        break;
      }
    }
  }
  mm_pt_unlock(p->mm);
  wake_selected(ready);
  release(&futex_lock);
  return error;
}

void linux_robust_exit(struct proc *p, int owner_tid)
{
  acquire(&p->lock);
  uint64 headaddr = p->robust_head;
  p->robust_head = 0;
  release(&p->lock);
  struct robust_head head;
  if (!headaddr || copyin(p->mm->root, p->mm->sz, (char *)&head,
                          headaddr, sizeof(head))) return;
  uint64 entry = head.next;
  for (int count = 0; (entry & ~1UL) != headaddr && count < ROBUST_LIST_LIMIT;
       count++) {
    uint64 node = entry & ~1UL, next;
    if (!node || copyin(p->mm->root, p->mm->sz, (char *)&next, node, sizeof(next)))
      break;
    // Low bit marks PI entries. PI operations are unsupported and must never
    // be interpreted as ordinary locks or make an exit fail.
    if (!(entry & 1) && node != (head.pending & ~1UL) &&
        robust_death(p, owner_tid, node, head.offset, 0)) break;
    entry = next;
  }
  if (head.pending && !(head.pending & 1))
    (void)robust_death(p, owner_tid, head.pending, head.offset, 1);
}

static int interrupt_result(struct futex_waiter *waiter, int error)
{
  if (error == -LINUX_EQUIESCE) return error;
  // Restarting a relative timed WAIT in user mode would extend its deadline.
  // This slice returns EINTR for timed waits; restart_block is not provided.
  return waiter->timed ? -4 : -LINUX_ERESTARTSYS;
}

// Do not allocate a retained wait page for an already mismatching word or an
// expired timeout. The final compare in enroll still closes the allocation
// gap with WAKE; only that final compare and queue publication are atomic.
static int initial_value(struct proc *p, uint64 address, uint operation,
                         uint expected)
{
  uint32 ignored;
  if (copyin(p->mm->root, p->mm->sz, (char *)&ignored, address, sizeof(ignored)))
    return -14;
  struct futex_key key;
  struct file *file;
  uint32 *word;
  mm_pt_lock(p->mm);
  int error = key_locked(p->mm, address, operation & FUTEX_PRIVATE_FLAG,
                         1, &key, &file, &word);
  if (!error && __atomic_load_n(word, __ATOMIC_ACQUIRE) != expected) error = -11;
  mm_pt_unlock(p->mm);
  return error;
}

// The only VM transaction is the initial key pin + compare/enqueue. Never
// acquire it on internal resume or when waking/exiting an exec peer.
static int enroll(struct proc *p, struct futex_waiter *waiter)
{
  struct mm_context *mm = p->mm;
  int error;
  mm_vm_lock(mm);
  uint32 ignored;
  if (copyin(mm->root, mm->sz, (char *)&ignored, waiter->address, sizeof(ignored))) {
    mm_vm_unlock(mm);
    return -14;
  }
  struct file *file;
  uint32 *word;
  mm_pt_lock(mm);
  error = key_locked(mm, waiter->address, waiter->operation & FUTEX_PRIVATE_FLAG,
                     1, &waiter->key, &file, &word);
  mm_pt_unlock(mm);
  if (error) {
    mm_vm_unlock(mm);
    return error;
  }
  set_waiter_pin(waiter, pin_key(waiter->key, file));

  acquire(&futex_lock);
  mm_pt_lock(mm);
  struct futex_key actual;
  error = key_locked(mm, waiter->address, waiter->operation & FUTEX_PRIVATE_FLAG,
                     1, &actual, &file, &word);
  if (!error && !same_key(actual, waiter->key)) panic("futex VM key changed");
  if (!error && __atomic_load_n(word, __ATOMIC_ACQUIRE) != waiter->expected)
    error = -11;
  mm_pt_unlock(mm);
  if (!error) {
    uint64 realtime_ns = 0;
    int valid = !waiter->realtime || boot_realtime_ns(&realtime_ns) == 0;
    if (expired(waiter, r_time(), realtime_ns, valid)) error = -110;
  }
  if (!error) {
    waiter->enrolled = waiter->queued = 1;
    waiter->next = waiters;
    waiters = waiter;
  }
  release(&futex_lock);
  mm_vm_unlock(mm);
  return error;
}

static int wait_for_result(struct proc *p, struct futex_waiter *waiter)
{
  if (!waiter->enrolled) {
    int error = enroll(p, waiter);
    if (error) return error;
  }
  for (;;) {
    acquire(&futex_lock);
    if (waiter->result != FUTEX_WAIT_PENDING) {
      int result = waiter->result;
      release(&futex_lock);
      return result;
    }
    if (!waiter->queued) panic("unregistered futex resume");
    int error = sleep_prepare_interruptible(waiter);
    release(&futex_lock);
    // Enrolled-but-parked waits remain timed, even if no CPU sleeps on this
    // channel until exec ABORT. Their result is retained in the heap entry.
    if (waiter->timed) boot_clock_rearm();
    if (error == -LINUX_EQUIESCE) return error;
    if (error) {
      // The initial target of SIGSTOP has a pending default signal before
      // group stop publishes exec_interrupt. Stop without delivering a user
      // handler or dropping the original queue entry/deadline.
      if (linux_signal_futex_stop(p)) continue;
      acquire(&futex_lock);
      if (waiter->result != FUTEX_WAIT_PENDING) {
        int result = waiter->result;
        release(&futex_lock);
        return result;
      }
      unlink_waiter(waiter);
      release(&futex_lock);
      return interrupt_result(waiter, error);
    }
    sleep();
  }
}

uint64 sys_linux_futex(void)
{
  struct proc *p = myproc();
  uint64 address, operation_arg, value, timeout, address2, value3;
  argaddr(0, &address); argaddr(1, &operation_arg); argaddr(2, &value);
  argaddr(3, &timeout); argaddr(4, &address2); argaddr(5, &value3);
  uint operation = (uint)operation_arg;
  uint flags = operation & ~FUTEX_CMD_MASK;
  uint command = operation & FUTEX_CMD_MASK;
  uint allowed = FUTEX_PRIVATE_FLAG;
  if (command == FUTEX_WAIT_BITSET) allowed |= FUTEX_CLOCK_REALTIME;
  if ((command == FUTEX_REQUEUE || command == FUTEX_CMP_REQUEUE) &&
      (flags & FUTEX_CLOCK_REALTIME) &&
      !(flags & ~(FUTEX_PRIVATE_FLAG | FUTEX_CLOCK_REALTIME))) return -38;
  if (flags & ~allowed) return -22;
  int private = !!(flags & FUTEX_PRIVATE_FLAG);
  if (command == FUTEX_REQUEUE)
    return futex_requeue(p->mm, address, address2, (int)(uint)value,
                         (int)(uint)timeout, private);
  if (command == FUTEX_CMP_REQUEUE) {
    uint32 compare = (uint32)value3;
    return futex_requeue_common(p->mm, address, address2, (int)(uint)value,
                                (int)(uint)timeout, private, &compare);
  }
  if (command == FUTEX_WAKE || command == FUTEX_WAKE_BITSET) {
    uint bitset = command == FUTEX_WAKE_BITSET ? (uint)value3 : FUTEX_BITSET_MATCH_ANY;
    if (!bitset) return -22;
    int woke=futex_wake(p->mm,address,(int)(uint)value,private,bitset);
    // WAKE has released every kernel lock. Under near-full task-table pressure,
    // let a real awakened waiter run before this caller reacquires its user
    // lock. Otherwise short exiting threads can all queue behind a creator.
    // The hint changes scheduling only; it never changes WAKE's actual count.
    if(woke>0 && proc_slots_pressure())yield();
    return woke;
  }
  if (command != FUTEX_WAIT && command != FUTEX_WAIT_BITSET) return -38;
  uint bitset = command == FUTEX_WAIT_BITSET ? (uint)value3 : FUTEX_BITSET_MATCH_ANY;
  if (!bitset) return -22;
  int error = address_error(address);
  if (error) return error;
  struct linux_wait_restart *saved = &p->wait_restart;
  if (saved->active && saved->nr != LINUX_SYS_futex) panic("futex restart owner");
  struct futex_waiter *waiter = saved->buffer;
  if (!saved->active) {
    struct futex_timespec ts = {0, 0};
    int timed = timeout != 0;
    int realtime = command == FUTEX_WAIT_BITSET && (flags & FUTEX_CLOCK_REALTIME);
    uint64 start = r_time(), deadline = 0;
    if (timed) {
      if (copyin(p->mm->root, p->mm->sz, (char *)&ts, timeout, sizeof(ts))) return -14;
      if (ts.sec < 0 || ts.nsec < 0 || ts.nsec >= 1000000000L) return -22;
      uint64 ns = timespec_ns(&ts);
      if (realtime) {
        uint64 now;
        error = boot_realtime_ns(&now);
        if (error) return error;
        deadline = ns;
      } else if (command == FUTEX_WAIT_BITSET) deadline = clock_ns_to_ticks(ns);
      else {
        uint64 ticks = clock_ns_to_ticks(ns);
        deadline = ticks > ~0UL - start ? ~0UL : start + ticks;
      }
    }
    error = initial_value(p, address, operation, (uint)value);
    if (error) return error;
    struct futex_waiter timing = {.timed = timed, .realtime = realtime,
                                  .deadline = deadline};
    uint64 realtime_ns = 0;
    int valid = !realtime || boot_realtime_ns(&realtime_ns) == 0;
    if (expired(&timing, r_time(), realtime_ns, valid)) return -110;
    waiter = (struct futex_waiter *)kalloc();
    if (!waiter) return -12;
    memset(waiter, 0, sizeof(*waiter));
    waiter->proc = p;
    waiter->address = address;
    waiter->operation = operation;
    waiter->expected = (uint)value;
    waiter->bitset = bitset;
    waiter->result = FUTEX_WAIT_PENDING;
    waiter->timed = timed;
    waiter->realtime = realtime;
    waiter->deadline = deadline;
    saved->active = 1;
    saved->nr = LINUX_SYS_futex;
    saved->timed = timed;
    saved->start = start;
    saved->wanted = deadline;
    saved->sec = ts.sec;
    saved->nsec = ts.nsec;
    saved->buffer = waiter;
  } else if (!waiter || waiter->proc != p || waiter->address != address ||
             waiter->operation != operation || waiter->expected != (uint)value ||
             waiter->bitset != bitset) panic("futex resume arguments changed");
  return wait_for_result(p, waiter);
}
