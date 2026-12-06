#ifndef WHU_LINUX_POSIX_TIMER_H
#define WHU_LINUX_POSIX_TIMER_H

#include "types.h"

struct proc;
struct task_group;
struct linux_signal_info;

uint64 linux_posix_timer_next_deadline(void);
void linux_posix_timer_clock_tick(uint64);
void linux_posix_timer_cpu_tick(struct proc *);
void linux_posix_timer_thread_exit_locked(struct proc *);
void linux_posix_timer_cancel_locked(struct task_group *);
void linux_posix_timer_dequeued(struct task_group *, struct linux_signal_info *);

uint64 sys_linux_timer_create(void);
uint64 sys_linux_timer_gettime(void);
uint64 sys_linux_timer_getoverrun(void);
uint64 sys_linux_timer_settime(void);
uint64 sys_linux_timer_delete(void);

#endif
