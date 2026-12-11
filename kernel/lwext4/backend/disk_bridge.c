#include "disk_bridge.h"
#include <ext4_errno.h>

_Static_assert(DISK_SECTOR_SIZE == WHU_LWEXT4_SECTOR_SIZE,
               "kernel and lwext4 sector sizes must match");

static int bridge_range(const struct whu_lwext4_disk_bridge *bridge,
                        uint64 sector, uint count, uint64 *byte_offset,
                        uint *byte_count)
{
  uint64 sectors;
  if (!bridge || !byte_offset || !byte_count || !count ||
      sector > bridge->capacity_bytes / DISK_SECTOR_SIZE)
    return -22;
  sectors = bridge->capacity_bytes / DISK_SECTOR_SIZE;
  if (count > sectors - sector ||
      sector > UINT64_MAX / DISK_SECTOR_SIZE ||
      count > ((uint)~0U) / DISK_SECTOR_SIZE)
    return -22;
  *byte_offset = sector * DISK_SECTOR_SIZE;
  *byte_count = count * DISK_SECTOR_SIZE;
  return 0;
}

static int bridge_read(void *context, uint64 sector, void *buffer, uint count)
{
  struct whu_lwext4_disk_bridge *bridge = context;
  uint64 offset;
  uint bytes;
  int error;
  if (!buffer) return -22;
  error = bridge_range(bridge, sector, count, &offset, &bytes);
  if (error) return error;
  if (bridge->read_override)
    return bridge->read_override(bridge->minor, offset, buffer, bytes);
  return disk_read(bridge->minor, offset, buffer, bytes);
}

static int bridge_write(void *context, uint64 sector, const void *buffer,
                        uint count)
{
  struct whu_lwext4_disk_bridge *bridge = context;
  uint64 offset;
  uint bytes;
  int error;
  if (!buffer) return -22;
  if (bridge && bridge->readonly) return -30;
  error = bridge_range(bridge, sector, count, &offset, &bytes);
  if (error) return error;
  if (bridge->buffered_write)
    return bridge->buffered_write(bridge->minor, offset, buffer, bytes);
  return disk_write(bridge->minor, offset, buffer, bytes);
}

static int bridge_flush(void *context)
{
  struct whu_lwext4_disk_bridge *bridge = context;
  if (!bridge) return -22;
  if (bridge->readonly) return 0;
  return disk_flush(bridge->minor);
}

int whu_lwext4_disk_bridge_init_mode(struct whu_lwext4_disk_bridge *bridge,
                                   uint minor, bool readonly)
{
  uint64 capacity;
  int error;
  if (!bridge) return -22;
  error = disk_capacity(minor, &capacity);
  if (error) return error;
  int media_readonly = disk_readonly(minor);
  if (media_readonly < 0) return media_readonly;
  if (media_readonly && !readonly) return -30;
  if (!capacity || capacity % DISK_SECTOR_SIZE)
    return -22;
  bridge->minor = minor;
  bridge->readonly = readonly;
  bridge->buffered_write = 0;
  bridge->read_override = 0;
  bridge->capacity_bytes = capacity;
  bridge->sector_ops.read = bridge_read;
  bridge->sector_ops.write = bridge_write;
  bridge->sector_ops.flush = bridge_flush;
  return 0;
}

int whu_lwext4_disk_bridge_init(struct whu_lwext4_disk_bridge *bridge,
                                uint minor)
{
  return whu_lwext4_disk_bridge_init_mode(bridge, minor, false);
}
