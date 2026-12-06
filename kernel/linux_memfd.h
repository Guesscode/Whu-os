#ifndef WHU_LINUX_MEMFD_H
#define WHU_LINUX_MEMFD_H

#include "types.h"

#define LINUX_MEMFD_NAME_MAX 249U
#define LINUX_MFD_CLOEXEC 0x0001U
#define LINUX_MFD_ALLOW_SEALING 0x0002U

#define LINUX_F_SEAL_SEAL 0x0001U
#define LINUX_F_SEAL_SHRINK 0x0002U
#define LINUX_F_SEAL_GROW 0x0004U
#define LINUX_F_SEAL_WRITE 0x0008U

struct file_iovec;
struct linux_memfd;
struct mm_context;

// All surviving fragments in one mm share a mapping registration.
struct linux_memfd_mapping {
  struct linux_memfd_mapping *next;
  struct linux_memfd *object;
  struct mm_context *mm;
  uint64 invalidated;
  uint refs;
  int may_write;
};

struct linux_memfd_info {
  uint64 ino, size, blocks;
  uint64 atime_ns, mtime_ns, ctime_ns;
  uint uid, gid, mode;
};

// The entry point validates flags and the NUL-terminated user name first.
struct linux_memfd *linux_memfd_create(const char *name, uint flags, uint uid, uint gid);
void linux_memfd_get(struct linux_memfd *);
void linux_memfd_put(struct linux_memfd *);
int linux_memfd_readlink(const struct linux_memfd *, char *, uint);
void linux_memfd_stat(struct linux_memfd *, struct linux_memfd_info *);
int linux_memfd_truncate(struct linux_memfd *, uint64 size);
int linux_memfd_fallocate(struct linux_memfd *, int mode, uint64 offset, uint64 length);
int linux_memfd_get_seals(struct linux_memfd *);
int linux_memfd_add_seals(struct linux_memfd *, uint seals, int writable);

// A mapping token holds the lease from staging through final PTE removal.
int linux_memfd_map_open(struct linux_memfd *, struct linux_memfd_mapping *,
                         struct mm_context *, int shared, int fd_writable, int prot_write);
void linux_memfd_map_close(struct linux_memfd_mapping *);
int linux_memfd_fork_copy(struct linux_memfd *, uint64 offset, const char *page);
// The caller owns the returned page reference. An offset at EOF returns NULL.
int linux_memfd_map_page(struct linux_memfd *, uint64 offset, char **page);
int linux_memfd_map_eof(struct linux_memfd *, uint64 offset);

// The caller pins the object and serializes the open file description's
// position. The whole vector shares one append decision and writer lock.
// Return the updated position through next_offset on positive progress.
long linux_memfd_io(struct linux_memfd *, struct file_iovec **, int count, int total,
                    int writing, uint64 offset, uint flags, uint64 *next_offset);

#endif
