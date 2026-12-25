#ifndef WHU_LINUX_CRED_H
#define WHU_LINUX_CRED_H

#include "linux_uids.h"

#define LINUX_CAP_CHOWN           (1UL << 0)
#define LINUX_CAP_DAC_OVERRIDE    (1UL << 1)
#define LINUX_CAP_DAC_READ_SEARCH (1UL << 2)
#define LINUX_CAP_FOWNER          (1UL << 3)
#define LINUX_CAP_FSETID          (1UL << 4)
#define LINUX_CAP_KILL            (1UL << 5)
#define LINUX_CAP_SETGID          (1UL << 6)
#define LINUX_CAP_SETUID          (1UL << 7)
#define LINUX_CAP_SETPCAP         (1UL << 8)
#define LINUX_CAP_NET_BIND_SERVICE (1UL << 10)
#define LINUX_CAP_NET_RAW         (1UL << 13)
#define LINUX_CAP_IPC_LOCK        (1UL << 14)
#define LINUX_CAP_IPC_OWNER       (1UL << 15)
#define LINUX_CAP_SYS_PTRACE      (1UL << 19)
#define LINUX_CAP_SYS_ADMIN       (1UL << 21)
#define LINUX_CAP_SYS_NICE        (1UL << 23)
#define LINUX_CAP_SYS_RESOURCE    (1UL << 24)
#define LINUX_CAP_SYS_TIME        (1UL << 25)
#define LINUX_CAP_MKNOD           (1UL << 27)
#define LINUX_CAP_SYSLOG          (1UL << 34)
#define LINUX_CAP_LAST            40
#define LINUX_CAP_VALID_MASK      ((1UL << (LINUX_CAP_LAST + 1)) - 1)

#define LINUX_CAP_FILE_MASK (LINUX_CAP_CHOWN | LINUX_CAP_DAC_OVERRIDE | \
  LINUX_CAP_DAC_READ_SEARCH | LINUX_CAP_FOWNER | LINUX_CAP_FSETID | LINUX_CAP_MKNOD)
#define LINUX_CAP_INITIAL (LINUX_CAP_FILE_MASK | LINUX_CAP_KILL | LINUX_CAP_SETGID | \
  LINUX_CAP_SETUID | LINUX_CAP_SETPCAP | LINUX_CAP_NET_BIND_SERVICE | LINUX_CAP_NET_RAW | \
  LINUX_CAP_IPC_LOCK | LINUX_CAP_IPC_OWNER | \
  LINUX_CAP_SYS_PTRACE | LINUX_CAP_SYSLOG | \
  LINUX_CAP_SYS_ADMIN | LINUX_CAP_SYS_NICE | LINUX_CAP_SYS_RESOURCE | LINUX_CAP_SYS_TIME)

struct linux_caps {
  uint64 effective, permitted, inheritable, bounding;
};

// Normal Linux UID fixups in the initial user namespace. This guest has no
// securebits, keep-caps or ambient capability ABI.
void linux_caps_fix_uid(struct linux_caps *, const struct linux_uids *,
                        const struct linux_uids *, int fsuid_only);
void linux_uids_exec(struct linux_uids *, struct linux_caps *);

#endif
