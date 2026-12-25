#ifndef WHU_LINUX_TIMERFD_H
#define WHU_LINUX_TIMERFD_H

#include "types.h"

struct file;
struct file_iovec;
struct linux_timerfd;

void linux_timerfd_init(void);
void linux_timerfd_close(struct linux_timerfd *);
int linux_timerfd_poll(struct linux_timerfd *);
long linux_timerfd_read(struct file *, struct file_iovec **, int, int);
uint64 linux_timerfd_next_deadline(void);
void linux_timerfd_clock_tick(uint64);

uint64 sys_linux_timerfd_create(void);
uint64 sys_linux_timerfd_settime(void);
uint64 sys_linux_timerfd_gettime(void);

#endif
