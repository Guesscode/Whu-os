#ifndef WHU_LINUX_UIDS_H
#define WHU_LINUX_UIDS_H

#include "types.h"

struct linux_uids {
  uint real, effective, saved, filesystem;
};

// The caller passes its pre-transition CAP_SETUID decision. These operations
// only prepare ID values; credential publication owns permission changes.
int linux_uids_setuid(struct linux_uids *, uint, int);
int linux_uids_setreuid(struct linux_uids *, uint, uint, int);
int linux_uids_setresuid(struct linux_uids *, uint, uint, uint, int);
uint linux_uids_setfsuid(struct linux_uids *, uint, int);

#endif
