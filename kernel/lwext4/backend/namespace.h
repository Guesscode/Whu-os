#ifndef WHU_LWEXT4_NAMESPACE_H
#define WHU_LWEXT4_NAMESPACE_H

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
#include "volume.h"

struct whu_lwext4_dirent {
  uint32_t inode;
  uint8_t type;
  uint8_t name_length;
  char name[256];
};
struct whu_lwext4_dir;

/* Namespace changes already made, even if final orphan cleanup returns an error. */
struct whu_lwext4_rename_result {
  int moved;
  uint32_t removed_dir;
  uint32_t replaced_open_inode;
};

#define WHU_LWEXT4_RENAME_NOREPLACE 1U

/* Validates that path stays below the mounted root and within lwext4's
 * supported component length (254 bytes in the pinned path walker). */
int whu_lwext4_path_validate(const struct whu_lwext4_volume *volume,
                             const char *path);

#define WHU_LWEXT4_STAT_INO   (1U << 0)
#define WHU_LWEXT4_STAT_SIZE  (1U << 1)
#define WHU_LWEXT4_STAT_MODE  (1U << 2)
#define WHU_LWEXT4_STAT_UID   (1U << 3)
#define WHU_LWEXT4_STAT_GID   (1U << 4)
#define WHU_LWEXT4_STAT_ATIME (1U << 5)
#define WHU_LWEXT4_STAT_MTIME (1U << 6)
#define WHU_LWEXT4_STAT_CTIME (1U << 7)
#define WHU_LWEXT4_STAT_NLINK (1U << 8)
#define WHU_LWEXT4_STAT_BLOCKS (1U << 9)

/* Backend metadata only; this is not the Linux userspace stat ABI. */
struct whu_lwext4_stat {
  uint64_t inode;
  uint64_t size;
  uint64_t blocks;
  uint32_t mode, uid, gid;
  uint32_t nlink, flags;
  int64_t atime, mtime, ctime;
  uint32_t atime_nsec, mtime_nsec, ctime_nsec;
  uint32_t valid;
  uint32_t rdev; /* Linux on-disk device number, zero for other inode types. */
};

struct whu_lwext4_statfs {
  /* Counts use ext4 filesystem blocks; block_size is bytes per block. */
  uint64_t blocks, blocks_free;
  /* Inodes are individual entries; these are not byte counts. */
  uint32_t files, files_free, block_size;
};

int whu_lwext4_change_user_xattr(struct whu_lwext4_volume *, uint32_t, const char *,
                                 const void *, size_t, int flags, int remove, uint64_t now_ns);
int whu_lwext4_unlink(struct whu_lwext4_volume *volume, const char *path);
int whu_lwext4_unlink_regular(struct whu_lwext4_volume *volume, const char *path,
                             uint32_t inode, int *open_handles);
int whu_lwext4_unlink_open(struct whu_lwext4_volume *volume, const char *path,
                          int *open_handles);
int whu_lwext4_create_file(struct whu_lwext4_volume *volume, const char *path,
                           uint32_t mode);
int whu_lwext4_create_fifo(struct whu_lwext4_volume *volume, const char *path,
                           uint32_t mode);
int whu_lwext4_create_special(struct whu_lwext4_volume *volume, const char *path,
                              uint32_t mode, uint32_t dev);
int whu_lwext4_lookup(struct whu_lwext4_volume *volume, const char *path,
                      uint32_t *inode, uint32_t *mode);
int whu_lwext4_mkdir(struct whu_lwext4_volume *volume, const char *path);
int whu_lwext4_rmdir(struct whu_lwext4_volume *volume, const char *path);
int whu_lwext4_rename(struct whu_lwext4_volume *volume, const char *old_path,
                      const char *new_path);
int whu_lwext4_rename2(struct whu_lwext4_volume *volume, const char *old_path,
                       const char *new_path, unsigned flags,
                       struct whu_lwext4_rename_result *result);
int whu_lwext4_link(struct whu_lwext4_volume *volume, const char *old_path,
                    const char *new_path);
int whu_lwext4_symlink(struct whu_lwext4_volume *volume, const char *target,
                       const char *path);
int whu_lwext4_readlink(struct whu_lwext4_volume *volume, const char *path,
                        char *buffer, size_t capacity, size_t *length);
/* Read user.* metadata from a pinned inode; capacity zero queries the size. */
int whu_lwext4_get_user_xattr(struct whu_lwext4_volume *volume, uint32_t inode,
                              const char *name, void *buffer, size_t capacity);
int whu_lwext4_list_xattr(struct whu_lwext4_volume *, uint32_t, char *, size_t, bool show_trusted);
/* cookie is the next lwext4 directory byte offset; returns 1 entry, 0 EOF. */
int whu_lwext4_readdir(struct whu_lwext4_volume *volume, const char *path,
                       uint64_t *cookie, struct whu_lwext4_dirent *entry);
int whu_lwext4_dir_open(struct whu_lwext4_volume *volume, const char *path,
                        struct whu_lwext4_dir **out);
int whu_lwext4_dir_read(struct whu_lwext4_dir *directory, uint64_t *cookie,
                        struct whu_lwext4_dirent *entry);
int whu_lwext4_dir_close(struct whu_lwext4_dir *directory);
/* Returns 1 when the handle still uses pathname-based metadata lookup. */
int whu_lwext4_dir_stat_removed(struct whu_lwext4_dir *directory,
                                struct whu_lwext4_stat *stat);
int whu_lwext4_stat_path(struct whu_lwext4_volume *volume, const char *path,
                         struct whu_lwext4_stat *stat);
/* The caller holds a live inode or ensures its name cannot change. */
int whu_lwext4_stat_inode(struct whu_lwext4_volume *volume, uint32_t ino,
                          uint32_t type, struct whu_lwext4_stat *stat);
int whu_lwext4_statfs(struct whu_lwext4_volume *volume,
                      struct whu_lwext4_statfs *statfs);
int whu_lwext4_chmod(struct whu_lwext4_volume *volume, const char *path,
                     uint32_t mode);
int whu_lwext4_chown(struct whu_lwext4_volume *volume, const char *path,
                     uint32_t uid, uint32_t gid);
/* Caller pins this inode or serializes its lookup with namespace mutation. */
int whu_lwext4_chown_inode(struct whu_lwext4_volume *volume, uint32_t ino,
                           uint32_t uid, uint32_t gid, uint64_t now_ns);
int whu_lwext4_chmod_inode(struct whu_lwext4_volume *volume, uint32_t ino,
                           uint32_t mode, uint64_t now_ns);
struct ext4_inode_ref;
/* Stamp a newly allocated, unlinked inode before its existing metadata write. */
void whu_lwext4_init_inode_times(struct ext4_inode_ref *, uint64_t now_ns);
/* valid selects atime/mtime. A successful change also writes ctime. */
int whu_lwext4_set_times_inode(struct whu_lwext4_volume *volume, uint32_t ino,
                               const struct whu_lwext4_stat *times);
int whu_lwext4_set_times(struct whu_lwext4_volume *volume, const char *path,
                         int64_t atime, uint32_t atime_nsec,
                         int64_t mtime, uint32_t mtime_nsec,
                         int64_t ctime, uint32_t ctime_nsec);

#endif
