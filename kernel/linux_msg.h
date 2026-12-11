#ifndef WHU_LINUX_MSG_H
#define WHU_LINUX_MSG_H

#include "types.h"

#define LINUX_MSG_SLOTS 128

struct linux_msg_proc_info {
  int key, id;
  uint mode, uid, gid, cuid, cgid;
  uint sender, receiver;
  uint64 bytes, count, sent, received, changed;
};

uint linux_msg_queue_limit(void);
int linux_msg_set_queue_limit(uint);
int linux_msg_next_id(void);
void linux_msg_set_next_id(int);
int linux_msg_proc_info(uint slot, struct linux_msg_proc_info *);

#endif
