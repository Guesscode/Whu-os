#include "ext4_ro.h"

// 不做末尾异或，以便按 ext4 的中间 CRC 状态继续计算。
unsigned int
ext4_ro_crc32c(unsigned int crc, const void *data, unsigned int length)
{
  const unsigned char *p = data;
  while (length--) {
    crc ^= *p++;
    for (unsigned int i = 0; i < 8; i++)
      crc = (crc >> 1) ^ (0x82f63b78U & (0U - (crc & 1U)));
  }
  return crc;
}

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
ext4_ro_geometry_read_scratch(ext4_ro_read_fn read, void *ctx,
                              unsigned long long capacity,
                              struct ext4_ro_geometry *result, void *scratch)
{
  unsigned char *sb = scratch;
  struct ext4_ro_geometry g;
  unsigned int log_block_size, rev, inode_groups;
  unsigned long long block_groups;

  if (!read || !result || !sb || capacity < 2048 || read(ctx, 1024, sb, 1024))
    return -1;
  if (le16(sb + 0x38) != 0xef53 || le16(sb + 0x3a) != 1)
    return -1; // 无效、非 clean 或待 fsck 的文件系统不能作为只读基线。

  rev = le32(sb + 0x4c);
  log_block_size = le32(sb + 0x18);
  g.compat = le32(sb + 0x5c);
  g.incompat = le32(sb + 0x60);
  g.ro_compat = le32(sb + 0x64);
  // 不接受未校验元数据；未知 checksum 算法或缺少 metadata_csum 均拒绝。
  if (!(g.ro_compat & 0x400U) || sb[0x175] != 1 ||
      ext4_ro_crc32c(0xffffffffU, sb, 1020) != le32(sb + 1020))
    return -1;
  for (unsigned int i = 0; i < sizeof(g.uuid); i++)
    g.uuid[i] = sb[0x68 + i];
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

int
ext4_ro_geometry_read(ext4_ro_read_fn read, void *ctx,
                      unsigned long long capacity,
                      struct ext4_ro_geometry *result)
{
  unsigned char scratch[1024];
  return ext4_ro_geometry_read_scratch(read, ctx, capacity, result, scratch);
}
