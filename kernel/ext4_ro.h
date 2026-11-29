#ifndef XV6_EXT4_RO_H
#define XV6_EXT4_RO_H

// 调用者提供只读字节接口；返回 0 表示完整读取，否则表示 I/O 失败。
typedef int (*ext4_ro_read_fn)(void *ctx, unsigned long long offset,
                               void *data, unsigned int length);

struct ext4_ro_geometry {
  unsigned long long blocks;
  unsigned int inodes;
  unsigned int block_size;
  unsigned int first_data_block;
  unsigned int blocks_per_group;
  unsigned int inodes_per_group;
  unsigned int inode_size;
  unsigned int descriptor_size;
  unsigned int compat;
  unsigned int incompat;
  unsigned int ro_compat;
  unsigned char uuid[16];
};

// ext4 CRC32C 的增量形式：使用者传入初值和继续计算的中间状态。
unsigned int ext4_ro_crc32c(unsigned int seed, const void *data, unsigned int length);

// 只解析并验证受支持的几何与特性，不代表元数据校验或挂载成功。
int ext4_ro_geometry_read(ext4_ro_read_fn read, void *ctx,
                          unsigned long long capacity,
                          struct ext4_ro_geometry *result);
// 如调用栈空间有限，调用者可提供至少 1024 字节的临时缓冲区。
int ext4_ro_geometry_read_scratch(ext4_ro_read_fn read, void *ctx,
                                  unsigned long long capacity,
                                  struct ext4_ro_geometry *result, void *scratch);

#define EXT4_RO_IO          (-1)
#define EXT4_RO_FORMAT      (-2)
#define EXT4_RO_UNSUPPORTED (-3)
#define EXT4_RO_NOT_FOUND   (-4)
#define EXT4_RO_NOT_DIR     (-5)
#define EXT4_RO_CHECKSUM    (-6)

struct ext4_ro_volume {
  ext4_ro_read_fn read;
  void *ctx;
  unsigned long long capacity;
  struct ext4_ro_geometry geometry;
};

struct ext4_ro_inode {
  unsigned long long size;
  unsigned long long blocks;
  unsigned int mode;
  unsigned int flags;
  unsigned int number;
  unsigned int links;
  unsigned int uid;
  unsigned int gid;
  unsigned int atime, mtime, ctime;
  unsigned char extent_root[60];
};

// scratch 须独占且至少 4096 字节；输出缓冲区不能与 scratch 重叠。
int ext4_ro_open(const struct ext4_ro_volume *volume, const char *path,
                 void *scratch, struct ext4_ro_inode *inode);
int ext4_ro_pread(const struct ext4_ro_volume *volume,
                  const struct ext4_ro_inode *inode, unsigned long long offset,
                  void *data, unsigned int length, void *scratch,
                  unsigned int *actual);
// Resolve a complete file block to an on-disk byte offset. Return 1 for
// a hole or an ineligible range, 0 for a data block, or an ext4 error.
int ext4_ro_data_block(const struct ext4_ro_volume *, const struct ext4_ro_inode *,
                        unsigned long long offset, void *scratch,
                        unsigned long long *disk_offset);
// open returns the final inode without following symlinks. readlink copies
// at most length raw target bytes, sets actual, and never appends a NUL.
// Supports bounded fast links and the existing extent format; pread remains
// restricted to regular files. The same scratch/non-overlap contract applies.
int ext4_ro_readlink(const struct ext4_ro_volume *volume,
                     const struct ext4_ro_inode *inode, void *data,
                     unsigned int length, void *scratch, unsigned int *actual);

struct ext4_ro_dirent {
  unsigned int inode;
  unsigned char type;
  unsigned char name_len;
  char name[256];
};
// Returns 0 for an entry, 1 at EOF, or a negative error. Updates byte offset.
int ext4_ro_readdir(const struct ext4_ro_volume *, const struct ext4_ro_inode *,
                    unsigned long long *offset, void *scratch, struct ext4_ro_dirent *);

#endif
