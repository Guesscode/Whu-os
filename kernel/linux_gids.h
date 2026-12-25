#ifndef WHU_LINUX_GIDS_H
#define WHU_LINUX_GIDS_H

#include "types.h"

struct linux_gids {
  uint real, effective, saved, filesystem;
};

struct linux_groups;
struct linux_groups *linux_groups_get(struct linux_groups *);
void linux_groups_put(struct linux_groups *);
int linux_groups_contains(const struct linux_groups *, uint gid);

#endif
