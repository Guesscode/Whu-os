#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <ext4_types.h>
#include <ext4_errno.h>
#include "kernel/lwext4/backend/admission.h"

static int check(int condition, const char *name)
{
  if (!condition) {
    fprintf(stderr, "FAIL %s\n", name);
    return 1;
  }
  return 0;
}

int main(void)
{
  struct ext4_sblock sb;
  uint32_t block_size = 99;
  int failed = 0;

  memset(&sb, 0, sizeof(sb));
  sb.magic = EXT4_SUPERBLOCK_MAGIC;
  sb.state = EXT4_SUPERBLOCK_STATE_VALID_FS;
  sb.rev_level = 1;
  sb.inode_size = 256;
  sb.blocks_count_lo = 4096;
  sb.log_block_size = 2;
  sb.blocks_per_group = 32768;
  sb.inodes_per_group = 8192;
  failed |= check(whu_lwext4_admit_writable(&sb, 4096ULL * 4096, false,
                                            &block_size) == 0 && block_size == 4096,
                  "clean empty-feature profile");

  sb.features_incompatible = EXT4_FINCOM_EXTENTS | EXT4_FINCOM_FILETYPE;
  failed |= check(whu_lwext4_admit_writable(&sb, 4096ULL * 4096, false,
                                            &block_size) == 0 && block_size == 4096,
                  "extent and filetype profile accepted");
  sb.inode_size = 128;
  failed |= check(whu_lwext4_admit_writable(&sb, 4096ULL * 4096, false,
                                            &block_size) == ENOTSUP && block_size == 0,
                  "inode smaller than pinned raw structure rejected");
  sb.inode_size = 256;
  sb.features_incompatible |= EXT4_FINCOM_COMPRESSION;
  block_size = 99;
  failed |= check(whu_lwext4_admit_writable(&sb, 4096ULL * 4096, false,
                                            &block_size) == ENOTSUP && block_size == 0,
                  "unverified incompatible feature rejected");
  sb.features_incompatible = 0;
  sb.features_read_only = EXT4_FRO_COM_SPARSE_SUPER | EXT4_FRO_COM_LARGE_FILE;
  failed |= check(whu_lwext4_admit_writable(&sb, 4096ULL * 4096, false,
                                            &block_size) == 0,
                  "supported read-only-compatible profile accepted");
  sb.features_read_only |= EXT4_FRO_COM_EXTRA_ISIZE;
  failed |= check(whu_lwext4_admit_writable(&sb, 4096ULL * 4096, false,
                                            &block_size) == 0,
                  "extended inode timestamp profile accepted");
  sb.features_read_only = 0;
  sb.features_compatible = EXT4_FCOM_DIR_INDEX;
  block_size = 99;
  failed |= check(whu_lwext4_admit_writable(&sb, 4096ULL * 4096, false,
                                            &block_size) == ENOTSUP && block_size == 0,
                  "directory index rejected");
  sb.features_compatible = EXT4_FCOM_EXT_ATTR;
  block_size = 99;
  failed |= check(whu_lwext4_admit_writable(&sb, 4096ULL * 4096, false,
                                            &block_size) == ENOTSUP && block_size == 0,
                  "extended attributes rejected on legacy volumes");
  failed |= check(whu_lwext4_admit_writable(&sb, 4096ULL * 4096, true,
                                            &block_size) == 0 && block_size == 4096,
                  "extended attributes accepted for a test volume");
  sb.features_compatible |= EXT4_FCOM_DIR_INDEX;
  failed |= check(whu_lwext4_admit_writable(&sb, 4096ULL * 4096, true,
                                            &block_size) == ENOTSUP && block_size == 0,
                  "other compatible features rejected for a test volume");
  sb.features_compatible = 0;
  sb.features_read_only = EXT4_FRO_COM_GDT_CSUM;
  block_size = 99;
  failed |= check(whu_lwext4_admit_writable(&sb, 4096ULL * 4096, false,
                                            &block_size) == ENOTSUP && block_size == 0,
                  "group descriptor checksum rejected");
  sb.features_read_only = EXT4_FRO_COM_DIR_NLINK;
  block_size = 99;
  failed |= check(whu_lwext4_admit_writable(&sb, 4096ULL * 4096, false,
                                            &block_size) == ENOTSUP && block_size == 0,
                  "directory link-count extension rejected");
  sb.features_read_only = EXT4_FRO_COM_HUGE_FILE;
  block_size = 99;
  failed |= check(whu_lwext4_admit_writable(&sb, 4096ULL * 4096, false,
                                            &block_size) == ENOTSUP && block_size == 0,
                  "huge-file extension rejected");
  sb.features_read_only = EXT4_FRO_COM_SPARSE_SUPER |
                          EXT4_FRO_COM_LARGE_FILE |
                          EXT4_FRO_COM_EXTRA_ISIZE;
  sb.features_incompatible = EXT4_FINCOM_RECOVER;
  block_size = 99;
  failed |= check(whu_lwext4_admit_writable(&sb, 4096ULL * 4096, false,
                                            &block_size) == ENOTSUP && block_size == 0,
                  "filesystem requiring recovery rejected");
  sb.features_incompatible = EXT4_FINCOM_MMP;
  block_size = 99;
  failed |= check(whu_lwext4_admit_writable(&sb, 4096ULL * 4096, false,
                                            &block_size) == ENOTSUP && block_size == 0,
                  "multiple mount protection rejected");
  sb.features_incompatible = 0;
  sb.features_read_only = 0;
  sb.features_compatible = EXT4_FCOM_HAS_JOURNAL;
  failed |= check(whu_lwext4_admit_writable(&sb, 4096ULL * 4096, false,
                                            &block_size) == ENOTSUP,
                  "journal rejected");
  sb.features_compatible = 0;
  sb.state = EXT4_SUPERBLOCK_STATE_ERROR_FS;
  failed |= check(whu_lwext4_admit_writable(&sb, 4096ULL * 4096, false,
                                            &block_size) == EROFS,
                  "dirty filesystem rejected");
  sb.state = EXT4_SUPERBLOCK_STATE_VALID_FS;
  failed |= check(whu_lwext4_admit_writable(&sb, 1024, false, &block_size) == EINVAL,
                  "undersized device rejected");
  sb.blocks_count_lo = UINT32_MAX;
  failed |= check(whu_lwext4_admit_writable(&sb, 4096, false, &block_size) == EINVAL,
                  "volume beyond device rejected");

  if (failed)
    return 1;
  puts("PASS lwext4 writable admission boundaries");
  return 0;
}
