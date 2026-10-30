#include "ext4_ro.h"

// 磁盘数据不保证对齐；逐字节读取，避免直接解引用未对齐结构。
static unsigned int
le16(const unsigned char *p)
{
  return (unsigned int)p[0] | ((unsigned int)p[1] << 8);
}

static unsigned int
le32(const unsigned char *p)
{
  return (unsigned int)p[0] | ((unsigned int)p[1] << 8) |
         ((unsigned int)p[2] << 16) | ((unsigned int)p[3] << 24);
}

int
ext4_ro_geometry_read(ext4_ro_read_fn read, void *ctx,
                      unsigned long long capacity,
                      struct ext4_ro_geometry *result)
{
  unsigned char sb[1024];
  struct ext4_ro_geometry g;
  unsigned int log_block_size, rev, inode_groups;
  unsigned long long block_groups;

  if (!read || !result || capacity < 2048 || read(ctx, 1024, sb, sizeof(sb)))
    return -1;
  if (le16(sb + 0x38) != 0xef53 || le16(sb + 0x3a) != 1)
    return -1; // 无效、非 clean 或待 fsck 的文件系统不能作为只读基线。

  rev = le32(sb + 0x4c);
  log_block_size = le32(sb + 0x18);
  g.compat = le32(sb + 0x5c);
  g.incompat = le32(sb + 0x60);
  g.ro_compat = le32(sb + 0x64);
  // 初版只接受初赛镜像使用的 incompat 特性；尤其不能忽略 journal recovery。
  if (rev != 1 || log_block_size != 2 || (g.incompat & ~0x2c2U) != 0 ||
      !(g.incompat & 0x40U))
    return -1;
  g.block_size = 4096;
  g.inodes = le32(sb);
  g.blocks = le32(sb + 0x04);
  if (g.incompat & 0x80U)
    g.blocks |= (unsigned long long)le32(sb + 0x150) << 32;
  g.first_data_block = le32(sb + 0x14);
  g.blocks_per_group = le32(sb + 0x20);
  g.inodes_per_group = le32(sb + 0x28);
  g.inode_size = le16(sb + 0x58);
  g.descriptor_size = (g.incompat & 0x80U) ? le16(sb + 0xfe) : 32;
  if (g.first_data_block != 0 || g.blocks <= g.first_data_block ||
      g.blocks > capacity / g.block_size || g.inodes < 2 ||
      !g.blocks_per_group || !g.inodes_per_group ||
      g.blocks_per_group > g.block_size * 8 ||
      g.inodes_per_group > g.block_size * 8 ||
      g.inode_size < 128 || g.inode_size > g.block_size ||
      (g.inode_size & (g.inode_size - 1)) ||
      g.descriptor_size < ((g.incompat & 0x80U) ? 64U : 32U) ||
      g.descriptor_size > g.block_size || (g.descriptor_size & 7))
    return -1;
  block_groups = (g.blocks - g.first_data_block - 1) / g.blocks_per_group + 1;
  inode_groups = (g.inodes - 1) / g.inodes_per_group + 1;
  if (inode_groups > block_groups)
    return -1;
  *result = g;
  return 0;
}
