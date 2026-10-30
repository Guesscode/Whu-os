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
};

// 只解析并验证受支持的几何与特性，不代表元数据校验或挂载成功。
int ext4_ro_geometry_read(ext4_ro_read_fn read, void *ctx,
                          unsigned long long capacity,
                          struct ext4_ro_geometry *result);

#endif
