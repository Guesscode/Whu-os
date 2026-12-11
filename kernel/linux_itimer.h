#ifndef WHU_LINUX_ITIMER_H
#define WHU_LINUX_ITIMER_H

#include "types.h"

struct task_group;

// Lifecycle and dequeue hooks run under the process relationship lock.
void linux_itimer_cancel_locked(struct task_group *);
int linux_itimer_alarm_dequeued_locked(struct task_group *);
uint64 linux_itimer_next_deadline(void);
void linux_itimer_clock_tick(uint64);
void linux_itimer_publish_cpu_locked(struct task_group *);
void linux_itimer_cpu_tick(struct task_group *, int, uint64);
uint64 sys_linux_getitimer(void);
uint64 sys_linux_setitimer(void);

#endif
