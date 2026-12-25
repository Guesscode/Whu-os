#ifndef WHU_LINUX_EPOLL_H
#define WHU_LINUX_EPOLL_H

#include "types.h"

struct linux_epoll;

void linux_epoll_init(void);
void linux_epoll_close(struct linux_epoll *);
int linux_epoll_poll(struct linux_epoll *);
uint64 sys_linux_epoll_create1(void);
uint64 sys_linux_epoll_ctl(void);
uint64 sys_linux_epoll_pwait(void);
uint64 sys_linux_epoll_pwait2(void);

#endif
