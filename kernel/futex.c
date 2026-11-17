#include "types.h"
#include "param.h"
#include "arch.h"
#include "memlayout.h"
#include "spinlock.h"
#include "fs.h"
#include "proc.h"
#include "mm.h"
#include "defs.h"
#include "boot/boot.h"

#define FUTEX_WAIT 0
#define FUTEX_WAKE 1
#define FUTEX_WAIT_BITSET 9
#define FUTEX_WAKE_BITSET 10
#define FUTEX_PRIVATE_FLAG 128
#define FUTEX_CLOCK_REALTIME 256
#define FUTEX_CMD_MASK 0x7f
#define FUTEX_BITSET_MATCH_ANY 0xffffffffU
#define FUTEX_WAIT_PENDING 0x7fffffff

struct futex_timespec {
  long sec, nsec;
};

struct futex_key {
  struct mm_context *mm;
  uint64 word;
};

struct futex_waiter {
  struct futex_waiter *next;
  struct proc *proc;
  struct futex_key key;
  uint bitset;
  int queued, result;
  int timed, realtime;
  uint64 deadline;
};

static struct spinlock futex_lock;
static struct futex_waiter *waiters;

static uint64
timespec_ns(const struct futex_timespec *ts)
{
  if ((uint64)ts->sec > (~0UL - (uint64)ts->nsec) / 1000000000UL)
    return ~0UL;
  return (uint64)ts->sec * 1000000000UL + ts->nsec;
}

static int
waiter_expired(struct futex_waiter *waiter, uint64 now, uint64 realtime_ns,
               int realtime_valid)
{
  if (!waiter->timed) return 0;
  if (waiter->realtime)
    return realtime_valid && realtime_ns >= waiter->deadline;
  return now >= waiter->deadline;
}

void
futex_init(void)
{
  initlock(&futex_lock, "futex");
  waiters = 0;
}

// Resolve a futex key while the caller's address space is active. Private
// futexes are keyed by (mm, virtual word); shared futexes use the mapped page
// identity and in-page offset so aliases of the same page rendezvous.
static int
futex_key(struct mm_context *mm, uint64 address, int private,
          struct futex_key *key, volatile uint32 **word)
{
  if ((address & 3) || address >= MAXVA) return -14;
  pte_t *pte = walk(mm->root, address, 0);
  if (!pte || !(*pte & PTE_V) || !pte_is_leaf(*pte) ||
      !pte_is_user(*pte) || !(*pte & PTE_R) || (*pte & PTE_NONE))
    return -14;
  uint64 offset = address & (PGSIZE - 1);
  if (offset > PGSIZE - sizeof(uint32)) return -14;
  uint64 kva = pa_to_kva(PTE2PA(*pte)) + offset;
  key->mm = private ? mm : 0;
  key->word = private ? address : PTE2PA(*pte) + offset;
  *word = (volatile uint32 *)kva;
  return 0;
}

static int
key_equal(struct futex_key a, struct futex_key b)
{
  return a.mm == b.mm && a.word == b.word;
}

static int
futex_wait(struct proc *p, uint64 address, uint expected, int private,
           uint bitset, int timed, int realtime, uint64 deadline)
{
  struct futex_waiter waiter = {
    .proc = p, .bitset = bitset, .result = FUTEX_WAIT_PENDING,
    .timed = timed, .realtime = realtime, .deadline = deadline
  };
  volatile uint32 *word;
  int error = futex_key(p->mm, address, private, &waiter.key, &word);
  if (error < 0) return error;

  acquire(&futex_lock);
  if (__atomic_load_n(word, __ATOMIC_ACQUIRE) != expected) {
    release(&futex_lock);
    return -11; // EAGAIN: the value changed before the wait was enrolled.
  }
  uint64 now = r_time(), realtime_ns = 0;
  int realtime_valid = !realtime || boot_realtime_ns(&realtime_ns) == 0;
  if (waiter_expired(&waiter, now, realtime_ns, realtime_valid)) {
    release(&futex_lock);
    return -110;
  }
  waiter.queued = 1;
  waiter.next = waiters;
  waiters = &waiter;
  error = sleep_prepare_interruptible(&waiter);
  if (error < 0) {
    waiters = waiter.next;
    waiter.queued = 0;
    release(&futex_lock);
    return error == -4 ? -4 : -LINUX_ERESTARTSYS;
  }
  release(&futex_lock);

  if (timed) boot_clock_rearm();

  sleep();

  acquire(&futex_lock);
  if (waiter.queued) {
    struct futex_waiter **link = &waiters;
    while (*link && *link != &waiter) link = &(*link)->next;
    if (*link) *link = waiter.next;
    waiter.queued = 0;
  }
  int result = waiter.result;
  release(&futex_lock);
  if (result != FUTEX_WAIT_PENDING) return result;
  return -LINUX_ERESTARTSYS;
}

void
futex_clock_tick(uint64 now)
{
  uint64 realtime_ns = 0;
  int realtime_valid = boot_realtime_ns(&realtime_ns) == 0;
  acquire(&futex_lock);
  struct futex_waiter **link = &waiters;
  while (*link) {
    struct futex_waiter *waiter = *link;
    if (!waiter_expired(waiter, now, realtime_ns, realtime_valid)) {
      link = &waiter->next;
      continue;
    }
    *link = waiter->next;
    waiter->queued = 0;
    waiter->result = -110;
    wakeup(waiter);
  }
  release(&futex_lock);
}

uint64
futex_next_deadline(void)
{
  uint64 now = r_time(), realtime_ns = 0, earliest = 0;
  int realtime_valid = boot_realtime_ns(&realtime_ns) == 0;
  acquire(&futex_lock);
  for (struct futex_waiter *waiter = waiters; waiter; waiter = waiter->next) {
    if (!waiter->timed) continue;
    uint64 candidate;
    if (waiter->realtime) {
      if (!realtime_valid) continue;
      uint64 delta = waiter->deadline > realtime_ns ?
                     waiter->deadline - realtime_ns : 0;
      uint64 ticks = clock_ns_to_ticks(delta);
      candidate = ticks > ~0UL - now ? ~0UL : now + ticks;
    } else candidate = waiter->deadline;
    if (!earliest || candidate < earliest) earliest = candidate;
  }
  release(&futex_lock);
  return earliest;
}

static int
futex_wake(struct mm_context *mm, uint64 address, uint count, int private,
           uint bitset)
{
  futex_clock_tick(r_time());
  struct futex_key key;
  volatile uint32 *word;
  int error = futex_key(mm, address, private, &key, &word);
  if (error < 0) return error;
  (void)word;

  uint woke = 0;
  acquire(&futex_lock);
  struct futex_waiter **link = &waiters;
  while (*link && woke < count) {
    struct futex_waiter *waiter = *link;
    if (!key_equal(waiter->key, key) || !(waiter->bitset & bitset)) {
      link = &waiter->next;
      continue;
    }
    *link = waiter->next;
    waiter->queued = 0;
    waiter->result = 0;
    wakeup(waiter);
    woke++;
  }
  release(&futex_lock);
  return woke;
}

int
linux_futex_wake_address(struct mm_context *mm, uint64 address, uint count)
{
  return futex_wake(mm, address, count, 0, FUTEX_BITSET_MATCH_ANY);
}

uint64
sys_linux_futex(void)
{
  struct proc *p = myproc();
  uint64 address, operation, value, timeout, address2, value3;
  argaddr(0, &address); argaddr(1, &operation); argaddr(2, &value);
  argaddr(3, &timeout); argaddr(4, &address2); argaddr(5, &value3);
  (void)address2; (void)value3;
  uint64 flags = operation & ~FUTEX_CMD_MASK;
  int command = operation & FUTEX_CMD_MASK;
  uint64 allowed = FUTEX_PRIVATE_FLAG;
  if (command == FUTEX_WAIT_BITSET) allowed |= FUTEX_CLOCK_REALTIME;
  if (flags & ~allowed) return -22;
  int private = (flags & FUTEX_PRIVATE_FLAG) != 0;
  if (command == FUTEX_WAIT || command == FUTEX_WAIT_BITSET) {
    uint bitset = command == FUTEX_WAIT_BITSET ? value3 : FUTEX_BITSET_MATCH_ANY;
    if (!bitset) return -22;
    int timed = timeout != 0;
    int realtime = command == FUTEX_WAIT_BITSET &&
                   (flags & FUTEX_CLOCK_REALTIME) != 0;
    uint64 deadline = 0;
    if (timed) {
      struct futex_timespec ts;
      if (copyin(p->mm->root, p->mm->sz, (char *)&ts, timeout, sizeof(ts)) < 0)
        return -14;
      if (ts.sec < 0 || ts.nsec < 0 || ts.nsec >= 1000000000L) return -22;
      uint64 ns = timespec_ns(&ts);
      if (realtime) {
        deadline = ns;
        uint64 now_realtime;
        int error = boot_realtime_ns(&now_realtime);
        if (error < 0) return error;
      } else if (command == FUTEX_WAIT_BITSET) {
        deadline = clock_ns_to_ticks(ns);
      } else {
        uint64 delta = clock_ns_to_ticks(ns), now = r_time();
        deadline = delta > ~0UL - now ? ~0UL : now + delta;
      }
    } else if (realtime) {
      uint64 now_realtime;
      int error = boot_realtime_ns(&now_realtime);
      if (error < 0) return error;
    }
    return futex_wait(p, address, value, private, bitset,
                      timed, realtime, deadline);
  }
  if (command == FUTEX_WAKE)
    return futex_wake(p->mm, address, value, private, FUTEX_BITSET_MATCH_ANY);
  if (command == FUTEX_WAKE_BITSET) {
    if (!value3) return -22;
    return futex_wake(p->mm, address, value, private, value3);
  }
  return -38;
}
