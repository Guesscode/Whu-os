#ifndef WHU_LINUX_MQUEUE_H
#define WHU_LINUX_MQUEUE_H

#include "types.h"

#define LINUX_MQ_SLOTS 256U
struct linux_mqueue;

void linux_mqueue_init(void);
void linux_mqueue_close(struct linux_mqueue *);
int linux_mqueue_poll(struct linux_mqueue *);
uint linux_mqueue_limit(void);
int linux_mqueue_set_limit(uint);

uint64 sys_linux_mq_open(void);
uint64 sys_linux_mq_unlink(void);
uint64 sys_linux_mq_timedsend(void);
uint64 sys_linux_mq_timedreceive(void);
uint64 sys_linux_mq_getsetattr(void);

#endif
