#ifndef WHU_FAT16_H
#define WHU_FAT16_H

#include "types.h"

#define FAT16_ATTR_READONLY 0x01
#define FAT16_ATTR_DIRECTORY 0x10
#define FAT16_ATTR_ARCHIVE 0x20
#define FAT16_TIME_ATIME 1
#define FAT16_TIME_MTIME 2
#define FAT16_TIME_BTIME 4
#define FAT16_ROOT_ENTRY (~0UL)

// Offsets are relative to the caller's partition, never to the whole disk.
// Callbacks return 0 only for a complete transfer, or a negative Linux errno.
// The caller serializes all operations with one mount sleeplock and keeps the
// backing device alive. A missing write callback describes a read-only mount.
// Writes are synchronous and uncached here; device durability remains the
// callback's contract. A failed metadata rollback sets volume.faulted, after
// which operations return EIO. This is not a journal or a power-loss guarantee.
struct fat16_io {
  void *context;
  int (*read)(void *, uint64, void *, uint);
  int (*write)(void *, uint64, const void *, uint);
  int (*now_ns)(void *, uint64 *); // optional; unavailable timestamps stay invalid
  uint64 capacity;
};

struct fat16_volume {
  struct fat16_io io;
  uint sector_size, sectors_per_cluster, reserved_sectors, fat_count;
  uint root_entries, fat_sectors, total_sectors, cluster_count, cluster_bytes;
  uint64 fat_offset, fat_bytes, root_offset, root_bytes, data_offset;
  uint next_free;
  int mounted, faulted;
};

// Identity is the directory-entry location plus its real short name. Callers
// must prevent unlink/reuse while a node is open; this backend has no hidden
// deleted-inode cache. Operations refresh fields from the entry before use.
struct fat16_node {
  uint64 entry_offset;
  uint cluster, size;
  uchar attr, short_name[11], time_valid;
  uint64 atime, mtime, btime;
  uint btime_nsec;
};

struct fat16_dirent {
  char name[13]; // real 8.3 alias; no truncation or invented LFN support
  struct fat16_node node;
};
struct fat16_space { uint cluster_bytes, total_clusters, free_clusters; };

int fat16_mount(struct fat16_volume *, const struct fat16_io *);
void fat16_root(struct fat16_volume *, struct fat16_node *);
int fat16_refresh(struct fat16_volume *, struct fat16_node *);
// Real chain allocation, including directory clusters and any allocated tail.
// The fixed root directory has no cluster chain and returns zero.
int fat16_allocated_clusters(struct fat16_volume *, struct fat16_node *, uint *);
// Names are single ASCII 8.3 components, case insensitive. The path walker
// owns separators. LFN lookup/creation is unsupported; existing short aliases
// can be read, but unlink of an LFN-backed entry returns EOPNOTSUPP.
// FAT timestamps are interpreted as UTC; atime is date-only and is not updated
// by reads. Unknown times remain invalid, and FAT has no Unix ctime field.
int fat16_lookup(struct fat16_volume *, struct fat16_node *, const char *, struct fat16_node *);
int fat16_create(struct fat16_volume *, struct fat16_node *, const char *, int, struct fat16_node *);
// Negative errors may accompany a committed data prefix in *actual. No bytes
// beyond that prefix are counted as written. EOF is 0 with *actual == 0.
int fat16_pread(struct fat16_volume *, struct fat16_node *, uint64, void *, uint, uint *);
int fat16_pwrite(struct fat16_volume *, struct fat16_node *, uint64, const void *, uint, uint *);
int fat16_truncate(struct fat16_volume *, struct fat16_node *, uint64);
int fat16_truncate_limited(struct fat16_volume *, struct fat16_node *, uint64, uint64);
int fat16_unlink(struct fat16_volume *, struct fat16_node *, const char *, int);
// Cookie is an aligned byte offset in the directory. 0 entry, 1 EOF, -errno.
int fat16_readdir(struct fat16_volume *, struct fat16_node *, uint64 *, struct fat16_dirent *);
int fat16_statfs(struct fat16_volume *, struct fat16_space *);

#endif
