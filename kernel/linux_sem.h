#ifndef WHU_LINUX_SEM_H
#define WHU_LINUX_SEM_H

#include "types.h"

struct linux_sem_proc_info {
  int key, id;
  uint mode, uid, gid, cuid, cgid;
  uint64 count, operation, changed;
};

void linux_sem_limits(uint limits[4]);
int linux_sem_proc_info(uint slot, struct linux_sem_proc_info *out);

#endif
