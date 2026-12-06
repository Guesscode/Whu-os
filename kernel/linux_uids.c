#include "linux_cred.h"

#define UID_UNCHANGED ((uint)-1)

_Static_assert(sizeof(uint) == 4, "Linux uid_t ABI");

static int
matches_triplet(const struct linux_uids *ids, uint value)
{
  return value == ids->real || value == ids->effective || value == ids->saved;
}

int
linux_uids_setuid(struct linux_uids *ids, uint uid, int capable)
{
  if (uid == UID_UNCHANGED) return -22;
  if (capable) {
    ids->real = ids->saved = uid;
  } else if (uid != ids->real && uid != ids->saved) {
    return -1;
  }
  ids->effective = ids->filesystem = uid;
  return 0;
}

int
linux_uids_setreuid(struct linux_uids *ids, uint real, uint effective, int capable)
{
  if (!capable &&
      ((real != UID_UNCHANGED && real != ids->real && real != ids->effective) ||
       (effective != UID_UNCHANGED && !matches_triplet(ids, effective))))
    return -1;

  uint previous_real = ids->real;
  if (real != UID_UNCHANGED) ids->real = real;
  if (effective != UID_UNCHANGED) ids->effective = effective;
  if (real != UID_UNCHANGED || (effective != UID_UNCHANGED && effective != previous_real))
    ids->saved = ids->effective;
  ids->filesystem = ids->effective;
  return 0;
}

int
linux_uids_setresuid(struct linux_uids *ids, uint real, uint effective, uint saved, int capable)
{
  if ((real == UID_UNCHANGED || real == ids->real) &&
      (effective == UID_UNCHANGED || (effective == ids->effective && effective == ids->filesystem)) &&
      (saved == UID_UNCHANGED || saved == ids->saved))
    return 0;

  if (!capable &&
      ((real != UID_UNCHANGED && !matches_triplet(ids, real)) ||
       (effective != UID_UNCHANGED && !matches_triplet(ids, effective)) ||
       (saved != UID_UNCHANGED && !matches_triplet(ids, saved))))
    return -1;

  if (real != UID_UNCHANGED) ids->real = real;
  if (effective != UID_UNCHANGED) ids->effective = effective;
  if (saved != UID_UNCHANGED) ids->saved = saved;
  ids->filesystem = ids->effective;
  return 0;
}

uint
linux_uids_setfsuid(struct linux_uids *ids, uint uid, int capable)
{
  uint previous = ids->filesystem;
  if (uid != UID_UNCHANGED && (capable || matches_triplet(ids, uid)))
    ids->filesystem = uid;
  return previous;
}

void
linux_caps_fix_uid(struct linux_caps *caps, const struct linux_uids *old,
                   const struct linux_uids *next, int fsuid_only)
{
  if (fsuid_only) {
    if (!old->filesystem && next->filesystem) caps->effective &= ~LINUX_CAP_FILE_MASK;
    if (old->filesystem && !next->filesystem) caps->effective |= caps->permitted & LINUX_CAP_FILE_MASK;
    return;
  }
  if ((!old->real || !old->effective || !old->saved) &&
      next->real && next->effective && next->saved) {
    caps->permitted = 0;
    caps->effective = 0;
  }
  if (!old->effective && next->effective) caps->effective = 0;
  if (old->effective && !next->effective) caps->effective = caps->permitted;
}

void
linux_uids_exec(struct linux_uids *ids, struct linux_caps *caps)
{
  ids->saved = ids->filesystem = ids->effective;
  // Ordinary images grant no file capabilities. Filter the supported root
  // exec transition through its bounding and inheritable masks.
  if (ids->real && ids->effective) caps->permitted = 0;
  else caps->permitted &= caps->bounding | caps->inheritable;
  caps->effective = ids->effective ? 0 : caps->permitted;
}
