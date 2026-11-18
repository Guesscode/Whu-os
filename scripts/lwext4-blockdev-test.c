#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <ext4_errno.h>
#include "kernel/lwext4/backend/blockdev.h"
#include "kernel/lwext4/backend/slice.h"

struct memory_disk {
  uint8_t bytes[4 * WHU_LWEXT4_SECTOR_SIZE];
  int fail_read;
  int fail_write;
  int fail_write_once;
  int fail_flush;
  unsigned flushes;
};

static int disk_read(void *ctx, uint64_t sector, void *out, uint32_t count)
{
  struct memory_disk *disk = ctx;
  if (disk->fail_read) return -1;
  memcpy(out, disk->bytes + sector * WHU_LWEXT4_SECTOR_SIZE,
         (size_t)count * WHU_LWEXT4_SECTOR_SIZE);
  return 0;
}

static int disk_write(void *ctx, uint64_t sector, const void *in, uint32_t count)
{
  struct memory_disk *disk = ctx;
  if (disk->fail_write_once) {
    disk->fail_write_once = 0;
    return -1;
  }
  if (disk->fail_write) return -1;
  memcpy(disk->bytes + sector * WHU_LWEXT4_SECTOR_SIZE, in,
         (size_t)count * WHU_LWEXT4_SECTOR_SIZE);
  return 0;
}

static int disk_flush(void *ctx)
{
  struct memory_disk *disk = ctx;
  disk->flushes++;
  return disk->fail_flush ? -1 : 0;
}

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
  const struct whu_lwext4_sector_ops ops = { disk_read, disk_write, disk_flush };
  const struct whu_lwext4_sector_ops no_flush_ops = {
    disk_read, disk_write, 0
  };
  struct whu_lwext4_blockdev adapter;
  struct whu_lwext4_sector_slice slice;
  struct memory_disk disk = {0};
  uint8_t input[512], output[512];
  uint8_t slice_output[2 * 512];
  unsigned failed = 0;
  memset(input, 0xa5, sizeof(input));
  failed |= check(whu_lwext4_blockdev_init(&adapter, &no_flush_ops,
                                            &disk, 4) == ENOTSUP,
                  "writable block adapter requires device flush");
  failed |= check(whu_lwext4_sector_slice_init(&slice, &no_flush_ops, &disk,
                                               1, 4, 1, 2) == ENOTSUP,
                  "writable sector slice requires device flush");
  failed |= check(whu_lwext4_blockdev_init(&adapter, &ops, &disk, 4) == 0,
                  "initialize adapter");
  failed |= check(adapter.iface.bwrite(&adapter.device, input, 0, 1) == 0,
                  "write first sector");
  failed |= check(adapter.iface.bwrite(&adapter.device, input, 3, 1) == 0,
                  "write last sector");
  memset(output, 0, sizeof(output));
  failed |= check(adapter.iface.bread(&adapter.device, output, 0, 1) == 0 &&
                  memcmp(input, output, sizeof(input)) == 0,
                  "read first sector");
  failed |= check(adapter.iface.bread(&adapter.device, output, 4, 1) == EINVAL,
                  "reject capacity overrun");
  failed |= check(adapter.iface.bread(&adapter.device, output, UINT64_MAX, 2) == EINVAL,
                  "reject sector overflow");
  failed |= check(adapter.iface.bread(&adapter.device, output, 0, 0) == EINVAL,
                  "reject zero block count");
  disk.fail_read = 1;
  failed |= check(adapter.iface.bread(&adapter.device, output, 0, 1) == EIO,
                  "map read failure");
  disk.fail_read = 0;
  disk.fail_write_once = 1;
  failed |= check(adapter.iface.bwrite(&adapter.device, input, 0, 1) == EIO &&
                  memcmp(disk.bytes, input, sizeof(input)) == 0,
                  "retry failed sector while preserving write error");
  failed |= check(whu_lwext4_blockdev_check_write_error(&adapter) == EIO &&
                  whu_lwext4_blockdev_check_write_error(&adapter) == 0,
                  "report and clear a recovered write error once");
  disk.fail_write = 1;
  failed |= check(adapter.iface.bwrite(&adapter.device, input, 2, 1) == EIO &&
                  adapter.retry_pending,
                  "retain sectors after both immediate write attempts fail");
  disk.fail_write = 0;
  failed |= check(whu_lwext4_blockdev_retry_pending(&adapter) == 0 &&
                  memcmp(disk.bytes + 2 * WHU_LWEXT4_SECTOR_SIZE, input,
                         sizeof(input)) == 0 &&
                  whu_lwext4_blockdev_check_write_error(&adapter) == EIO &&
                  whu_lwext4_blockdev_check_write_error(&adapter) == 0,
                  "sync retry restores the retained sector and reports once");
  disk.fail_write = 1;
  failed |= check(adapter.iface.bwrite(&adapter.device, input, 0, 1) == EIO &&
                  adapter.retry_pending,
                  "map write failure");
  failed |= check(whu_lwext4_blockdev_check_write_error(&adapter) == EIO,
                  "report an unrecovered write failure");
  failed |= check(adapter.iface.bwrite(&adapter.device, input, 1, 1) == EIO &&
                  adapter.write_error_fatal,
                  "a second unresolved sector fails closed");
  disk.fail_write = 0;
  failed |= check(whu_lwext4_blockdev_retry_pending(&adapter) == EIO &&
                  whu_lwext4_blockdev_check_write_error(&adapter) == EIO,
                  "fatal write state remains until adapter reinitialization");
  failed |= check(whu_lwext4_blockdev_flush(&adapter) == 0 && disk.flushes == 1,
                  "flush device");
  disk.fail_flush = 1;
  failed |= check(whu_lwext4_blockdev_flush(&adapter) == EIO,
                  "map flush failure");
  disk.fail_flush = 0;
  memset(disk.bytes, 0, sizeof(disk.bytes));
  disk.bytes[WHU_LWEXT4_SECTOR_SIZE] = 0x31;
  disk.bytes[2 * WHU_LWEXT4_SECTOR_SIZE] = 0x42;
  failed |= check(whu_lwext4_sector_slice_init(&slice, &ops, &disk, 1, 4, 1, 2) == 0,
                  "initialize bounded sector slice");
  memset(slice_output, 0, sizeof(slice_output));
  failed |= check(slice.volume_ops.read(&slice, 0, slice_output, 2) == 0 &&
                  slice_output[0] == 0x31 &&
                  slice_output[WHU_LWEXT4_SECTOR_SIZE] == 0x42,
                  "translate first through last relative sector");
  memset(input, 0x5a, sizeof(input));
  failed |= check(slice.volume_ops.write(&slice, 1, input, 1) == 0 &&
                  disk.bytes[2 * WHU_LWEXT4_SECTOR_SIZE] == 0x5a &&
                  disk.bytes[0] == 0,
                  "write only the selected absolute sector");
  failed |= check(slice.volume_ops.read(&slice, 2, output, 1) == EINVAL &&
                  slice.volume_ops.read(&slice, UINT64_MAX, output, 2) == EINVAL &&
                  slice.volume_ops.read(&slice, 0, 0, 1) == EINVAL,
                  "reject relative range, overflow, and null buffer");
  failed |= check(whu_lwext4_sector_slice_init(&slice, &ops, &disk, 1,
                                               4, 3, 2) == EINVAL &&
                  whu_lwext4_sector_slice_init(&slice, &ops, &disk, 1, 4,
                                               UINT64_MAX, 1) == EINVAL,
                  "reject a slice outside physical capacity");
  failed |= check(whu_lwext4_sector_slice_init(&slice, &ops, &disk, 0,
                                               4, 1, 2) == EROFS,
                  "reject read-only device before writable mount");
  failed |= check(slice.volume_ops.flush(&slice) == 0 && disk.flushes == 3,
                  "translate slice flush to physical device");
  if (failed) return 1;
  puts("PASS writable adapter and slice reject absent flush callbacks");
  puts("PASS lwext4 512-byte block adapter and sector-slice boundaries");
  return 0;
}
