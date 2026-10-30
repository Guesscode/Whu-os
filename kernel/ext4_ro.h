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
  unsigned int mode;
  unsigned int flags;
  unsigned char extent_root[60];
};

// scratch 须独占且至少 4096 字节；输出缓冲区不能与 scratch 重叠。
int ext4_ro_open(const struct ext4_ro_volume *volume, const char *path,
                 void *scratch, struct ext4_ro_inode *inode);
int ext4_ro_pread(const struct ext4_ro_volume *volume,
                  const struct ext4_ro_inode *inode, unsigned long long offset,
                  void *data, unsigned int length, void *scratch,
                  unsigned int *actual);

#endif
