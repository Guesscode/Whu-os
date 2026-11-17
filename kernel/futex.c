#include "types.h"
#include "param.h"
#include "arch.h"
#include "memlayout.h"
#include "spinlock.h"
#include "fs.h"
#include "proc.h"
#include "mm.h"
#include "defs.h"

#define FUTEX_WAIT 0
#define FUTEX_WAKE 1
#define FUTEX_WAIT_BITSET 9
#define FUTEX_WAKE_BITSET 10
#define FUTEX_PRIVATE_FLAG 128
#define FUTEX_CLOCK_REALTIME 256
#define FUTEX_CMD_MASK 0x7f
#define FUTEX_BITSET_MATCH_ANY 0xffffffffU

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
};

static struct spinlock futex_lock;
static struct futex_waiter *waiters;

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
           uint bitset)
{
  struct futex_waiter waiter = { .proc = p, .bitset = bitset, .result = -1 };
  volatile uint32 *word;
  int error = futex_key(p->mm, address, private, &waiter.key, &word);
  if (error < 0) return error;

  acquire(&futex_lock);
  if (__atomic_load_n(word, __ATOMIC_ACQUIRE) != expected) {
    release(&futex_lock);
    return -11; // EAGAIN: the value changed before the wait was enrolled.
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
  if (result >= 0) return result;
  return -LINUX_ERESTARTSYS;
}

static int
futex_wake(struct mm_context *mm, uint64 address, uint count, int private,
           uint bitset)
{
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
    if (timeout) return -38; // Timed waits need the futex clock/deadline path.
    uint bitset = command == FUTEX_WAIT_BITSET ? value3 : FUTEX_BITSET_MATCH_ANY;
    if (!bitset) return -22;
    return futex_wait(p, address, value, private, bitset);
  }
  if (command == FUTEX_WAKE)
    return futex_wake(p->mm, address, value, private, FUTEX_BITSET_MATCH_ANY);
  if (command == FUTEX_WAKE_BITSET) {
    if (!value3) return -22;
    return futex_wake(p->mm, address, value, private, value3);
  }
  return -38;
}
