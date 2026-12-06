#include "admission.h"
#include <ext4_errno.h>
#include <ext4_inode.h>
#include <ext4_misc.h>
#include <ext4_super.h>

/* The writable profiles support extent-backed files, typed directory entries
 * and the read-only-compatible bits used by the private test images. */
#define WHU_ADMIT_INCOMPAT (EXT4_FINCOM_FILETYPE | EXT4_FINCOM_EXTENTS)
#define WHU_ADMIT_RO_COMPAT (EXT4_FRO_COM_SPARSE_SUPER | \
                             EXT4_FRO_COM_LARGE_FILE | \
                             EXT4_FRO_COM_EXTRA_ISIZE)

int
whu_lwext4_admit_writable(const struct ext4_sblock *sb,
                          uint64_t device_bytes, bool allow_ext_attr,
                          uint32_t *block_size_out)
{
  uint32_t compat = allow_ext_attr ? EXT4_FCOM_EXT_ATTR : 0;
  uint32_t log_block, block_size;
  uint16_t inode_size;
  uint64_t blocks;

  if (!sb || !block_size_out || device_bytes < 2048)
    return EINVAL;
  *block_size_out = 0;

  if (ext4_get16(sb, magic) != EXT4_SUPERBLOCK_MAGIC)
    return EINVAL;
  if (ext4_get32(sb, rev_level) != 1)
    return ENOTSUP;
  if (ext4_get16(sb, state) != EXT4_SUPERBLOCK_STATE_VALID_FS ||
      ext4_get32(sb, last_orphan) != 0 || ext4_get32(sb, error_count) != 0)
    return EROFS;
  if (ext4_get32(sb, features_compatible) & ~compat ||
      ext4_get32(sb, features_incompatible) & ~WHU_ADMIT_INCOMPAT ||
      ext4_get32(sb, features_read_only) & ~WHU_ADMIT_RO_COMPAT)
    return ENOTSUP;

  log_block = ext4_get32(sb, log_block_size);
  if (log_block > 2)
    return ENOTSUP;
  block_size = 1024U << log_block;
  if (block_size < 1024 || block_size % 512)
    return EINVAL;
  if ((block_size == 1024 && ext4_get32(sb, first_data_block) != 1) ||
      (block_size > 1024 && ext4_get32(sb, first_data_block) != 0) ||
      !ext4_get32(sb, blocks_per_group) || !ext4_get32(sb, inodes_per_group))
    return EINVAL;
  inode_size = ext4_get16(sb, inode_size);
  if (inode_size < sizeof(struct ext4_inode) || inode_size > block_size ||
      inode_size % 4)
    return ENOTSUP;

  blocks = ext4_sb_get_blocks_cnt((struct ext4_sblock *)sb);
  if (!blocks || blocks > UINT64_MAX / block_size ||
      blocks * block_size > device_bytes)
    return EINVAL;

  *block_size_out = block_size;
  return 0;
}
