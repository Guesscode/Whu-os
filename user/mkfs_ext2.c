#define _FILE_OFFSET_BITS 64
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>

#include <ext4_mkfs.h>
#include "kernel/lwext4/backend/blockdev.h"

enum {
  BLOCK_SIZE = 4096,
  MIN_BLOCKS = 256,
  MAX_GROUP_BLOCKS = BLOCK_SIZE * 8,
};

#define BLKGETSIZE64 _IOR(0x12, 114, uint64_t)

// lwext4 retains the caller's feature fields when no preset is selected.
enum { MKFS_EXPLICIT_FEATURES = 0 };

static const char *program = "mkfs.ext2";

void *ext4_user_malloc(size_t size) { return malloc(size); }
void *ext4_user_calloc(size_t count, size_t size) { return calloc(count, size); }
void *ext4_user_realloc(void *ptr, size_t size) { return realloc(ptr, size); }
void ext4_user_free(void *ptr) { free(ptr); }

_Noreturn void
whu_lwext4_assert_fail(const char *expr, const char *file, unsigned line)
{
  fprintf(stderr, "%s: %s:%u: %s\n", program, file, line, expr);
  _exit(1);
}

// Keep formatter buffers page-aligned when a transfer would straddle a page.
// The kernel's raw block path submits each user-page fragment separately.
static _Alignas(BLOCK_SIZE) unsigned char sector_buffer[BLOCK_SIZE];

static int
sector_transfer(int fd, uint64_t sector, void *buffer, uint32_t count, int writing)
{
  size_t bytes = (size_t)count * WHU_LWEXT4_SECTOR_SIZE;
  off_t offset = (off_t)(sector * WHU_LWEXT4_SECTOR_SIZE);
  unsigned char *next = buffer;
  size_t offset_in_page = (uintptr_t)buffer % BLOCK_SIZE;
  int bounce = offset_in_page && bytes > BLOCK_SIZE - offset_in_page;

  while (bytes) {
    size_t length = bounce && bytes > BLOCK_SIZE ? BLOCK_SIZE : bytes;
    void *data = bounce ? sector_buffer : next;
    if (writing && bounce) memcpy(data, next, length);
    ssize_t result;
    do {
      result = writing ? pwrite(fd, data, length, offset) : pread(fd, data, length, offset);
    } while (result < 0 && errno == EINTR);
    if (result != (ssize_t)length) return -1;
    if (!writing && bounce) memcpy(next, data, length);
    next += length;
    offset += length;
    bytes -= length;
  }
  return 0;
}

static int
sector_read(void *context, uint64_t sector, void *buffer, uint32_t count)
{
  return sector_transfer(*(int *)context, sector, buffer, count, 0);
}

static int
sector_write(void *context, uint64_t sector, const void *buffer, uint32_t count)
{
  return sector_transfer(*(int *)context, sector, (void *)buffer, count, 1);
}

static int
sector_flush(void *context)
{
  int result;
  do {
    result = fsync(*(int *)context);
  } while (result < 0 && errno == EINTR);
  return result;
}

static int
get_capacity(int fd, uint64_t *capacity)
{
  struct stat status;
  if (fstat(fd, &status)) return -1;
  if (S_ISBLK(status.st_mode)) return ioctl(fd, BLKGETSIZE64, capacity);
  if (S_ISREG(status.st_mode) && status.st_size >= 0) {
    *capacity = (uint64_t)status.st_size;
    return 0;
  }
  errno = EINVAL;
  return -1;
}

static int
format(int fd, uint64_t capacity, int ext4)
{
  static const struct whu_lwext4_sector_ops ops = {
    .read = sector_read, .write = sector_write, .flush = sector_flush,
  };
  uint64_t blocks = capacity / BLOCK_SIZE;
  if (blocks < MIN_BLOCKS || blocks > UINT32_MAX) return EINVAL;

  // lwext4 mkfs counts full block groups. Round the usable size down so
  // the last group matches the free block counts written to disk.
  uint64_t groups = (blocks + MAX_GROUP_BLOCKS - 1) / MAX_GROUP_BLOCKS;
  uint32_t group_blocks = (blocks / groups) & ~7U;
  struct ext4_mkfs_info info = {
    .len = groups * group_blocks * BLOCK_SIZE,
    .block_size = BLOCK_SIZE,
    .blocks_per_group = group_blocks,
    .inode_size = 256,
    .feat_compat = EXT4_FCOM_EXT_ATTR,
  };
  if (ext4) {
    // Match the writable backend's feature set. The stock ext4 preset
    // enables indexed directories, which this backend does not admit.
    info.feat_incompat = EXT4_FINCOM_FILETYPE | EXT4_FINCOM_EXTENTS;
    info.feat_ro_compat = EXT4_FRO_COM_SPARSE_SUPER | EXT4_FRO_COM_LARGE_FILE;
  }
  for (size_t done = 0; done < sizeof(info.uuid);) {
    ssize_t size = getrandom(info.uuid + done, sizeof(info.uuid) - done, 0);
    if (size < 0 && errno == EINTR) continue;
    if (size <= 0) return size < 0 ? errno : EIO;
    done += (size_t)size;
  }
  info.uuid[6] = (info.uuid[6] & 0x0f) | 0x40;
  info.uuid[8] = (info.uuid[8] & 0x3f) | 0x80;

  struct whu_lwext4_blockdev adapter;
  struct ext4_fs fs = {0};
  int result = whu_lwext4_blockdev_init(&adapter, &ops, &fd,
                                        capacity / WHU_LWEXT4_SECTOR_SIZE);
  if (result) return result;
  result = ext4_mkfs(&fs, &adapter.device, &info,
                    ext4 ? MKFS_EXPLICIT_FEATURES : F_SET_EXT2);
  return result ? result : whu_lwext4_blockdev_flush(&adapter);
}

int
main(int argc, char **argv)
{
  const char *slash = strrchr(argv[0], '/');
  program = slash ? slash + 1 : argv[0];
  int ext4 = !strcmp(program, "mkfs.ext4");
  const char *device = argc == 2 ? argv[1] : NULL;
  if (argc == 4 && !strcmp(argv[1], "-I") && !strcmp(argv[2], "256"))
    device = argv[3];
  if (!device || device[0] == '-') {
    fprintf(stderr, "usage: %s [-I 256] DEVICE\n", program);
    return 2;
  }
  int fd = open(device, O_RDWR | O_EXCL | O_CLOEXEC);
  if (fd < 0) {
    perror(device);
    return 1;
  }
  uint64_t capacity;
  int result = get_capacity(fd, &capacity) ? errno : format(fd, capacity, ext4);
  if (close(fd) && !result) result = errno;
  if (result) {
    fprintf(stderr, "%s: %s: %s\n", program, device, strerror(result));
    return 1;
  }
  return 0;
}
