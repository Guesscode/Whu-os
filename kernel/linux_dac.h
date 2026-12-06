#ifndef WHU_LINUX_DAC_H
#define WHU_LINUX_DAC_H

#include "linux_gids.h"
#include "linux_cred.h"
#include "fcntl.h"

enum {
  LINUX_DAC_EXEC = 1, LINUX_DAC_WRITE = 2, LINUX_DAC_READ = 4,
};

struct linux_dac_cred {
  uint uid, gid;
  const struct linux_groups *groups;
  uint64 caps;
};

struct proc;
struct file;
struct linux_dac_cred linux_fs_dac_cred(const struct proc *);

static inline const struct linux_dac_cred *
linux_dac_search_cred(const struct linux_dac_cred *cred)
{
  return (cred->caps & (LINUX_CAP_DAC_OVERRIDE | LINUX_CAP_DAC_READ_SEARCH)) ? 0 : cred;
}

static inline struct linux_dac_cred
linux_dac_for_access(struct linux_dac_cred fs, uint ruid, uint rgid,
                     uint64 permitted_caps, int use_fs)
{
  if (use_fs) return fs;
  fs.uid = ruid;
  fs.gid = rgid;
  // The supported namespace uses normal Linux setuid capability fixups.
  fs.caps = ruid == 0 ? permitted_caps : 0;
  return fs;
}

// POSIX mode-bit permissions in the single supported user namespace.
static inline int
linux_dac_group(const struct linux_dac_cred *cred, uint gid)
{
  return cred->gid == gid || linux_groups_contains(cred->groups, gid);
}

static inline int
linux_dac_owner(const struct linux_dac_cred *cred, uint uid)
{
  return cred->uid == uid || (cred->caps & LINUX_CAP_FOWNER);
}

static inline int
linux_dac_permission(const struct linux_dac_cred *cred, uint uid, uint gid,
                     uint mode, uint requested)
{
  uint granted = mode;
  if (cred->uid == uid) {
    granted >>= 6;
  } else if ((requested & (mode ^ (mode >> 3))) &&
             linux_dac_group(cred, gid)) {
    granted >>= 3;
  }
  if (!(requested & ~granted)) return 0;

  int directory = (mode & 0170000U) == 0040000U;
  if ((cred->caps & LINUX_CAP_DAC_READ_SEARCH) &&
      (directory ? !(requested & LINUX_DAC_WRITE) : requested == LINUX_DAC_READ))
    return 0;
  if ((cred->caps & LINUX_CAP_DAC_OVERRIDE) &&
      (directory || !(requested & LINUX_DAC_EXEC) || (mode & 0111U)))
    return 0;
  return -13;
}

static inline uint
linux_dac_open_mask(uint flags)
{
  if (flags & LINUX_O_PATH) return 0;
  uint mode = flags & 3;
  return (mode != O_WRONLY ? LINUX_DAC_READ : 0) |
         ((mode != O_RDONLY || (flags & LINUX_O_TRUNC)) ? LINUX_DAC_WRITE : 0);
}

static inline int
linux_dac_open(const struct linux_dac_cred *cred, uint uid, uint gid, uint mode, uint flags)
{
  int rc = linux_dac_permission(cred, uid, gid, mode, linux_dac_open_mask(flags));
  if (rc) return rc;
  if ((flags & LINUX_O_NOATIME) && !linux_dac_owner(cred, uid)) return -1;
  return 0;
}

static inline int
linux_dac_exec_permission(const struct linux_dac_cred *cred, uint uid, uint gid, uint mode)
{
  if ((mode & 0170000U) != 0100000U) return -13;
  return linux_dac_permission(cred, uid, gid, mode, LINUX_DAC_EXEC);
}

static inline int
linux_dac_chmod(const struct linux_dac_cred *cred, uint uid, uint gid, int *mode)
{
  if (!linux_dac_owner(cred, uid)) return -1;
  if ((*mode & 02000) && !(cred->caps & LINUX_CAP_FSETID) && !linux_dac_group(cred, gid))
    *mode &= ~02000;
  return 0;
}

static inline int
linux_dac_chown(const struct linux_dac_cred *cred, uint old_uid, uint old_gid, uint uid, uint gid)
{
  if ((uid == (uint)-1 && gid == (uint)-1) || (cred->caps & LINUX_CAP_CHOWN))
    return 0;
  if (cred->uid != old_uid || (uid != (uint)-1 && uid != old_uid))
    return -1;
  if (gid != (uint)-1 && gid != old_gid && !linux_dac_group(cred, gid))
    return -1;
  return 0;
}

static inline int
linux_dac_set_times(const struct linux_dac_cred *cred, uint uid, uint gid, uint mode, int now)
{
  if (linux_dac_owner(cred, uid)) return 0;
  if (!now) return -1;
  return linux_dac_permission(cred, uid, gid, mode, LINUX_DAC_WRITE);
}

static inline int
linux_dac_user_xattr(const struct linux_dac_cred *cred, uint uid, uint gid, uint mode, uint access)
{
  uint type = mode & 0170000;
  if (type != 0100000 && type != 0040000)
    return access == LINUX_DAC_WRITE ? -1 : -61;
  if (type == 0040000 && (mode & 01000) && access == LINUX_DAC_WRITE &&
      !linux_dac_owner(cred, uid))
    return -1;
  return linux_dac_permission(cred, uid, gid, mode, access);
}

static inline int
linux_dac_sticky(const struct linux_dac_cred *cred, uint dir_mode, uint dir_uid, uint victim_uid)
{
  if ((dir_mode & 01000) && cred->uid != dir_uid && cred->uid != victim_uid &&
      !(cred->caps & LINUX_CAP_FOWNER))
    return -1;
  return 0;
}

int linux_resolve_at_dac(int, const char *, char *, int, uint, const struct linux_dac_cred *);
int linux_resolve_from_fd_dac(struct file *, const char *, char *, int, const struct linux_dac_cred *);
int linux_search_directory(const char *, const struct linux_dac_cred *);
int linux_check_create_parent(const char *, const struct linux_dac_cred *);

#endif
