#ifndef WHU_FUTEX_H
#define WHU_FUTEX_H

#include "types.h"
struct mm_context;
struct proc;

void futex_init(void);
void futex_clock_tick(uint64);
uint64 futex_next_deadline(void);
uint64 sys_linux_futex(void);

// Called before the old live-mm attachment is released, with no task/PT lock.
// Does not acquire the sleepable VM transaction: exec waits for peer teardown
// while holding that transaction. Invalid clear registrations remain harmless.
int linux_futex_clear_tid(struct mm_context *, uint64);
void linux_robust_exit(struct proc *, int owner_tid);

// For wait_restart.nr == 98 only. Detach the persistent waiter and drop its
// key references outside task/relationship/PT locks. The common wait reset
// then clears wait_restart and frees its buffer, exactly as for poll input.
void futex_wait_reset(struct proc *);

#endif
