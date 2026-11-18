#include "slice.h"
#include <ext4_errno.h>

static int
absolute_range(const struct whu_lwext4_sector_slice *slice,
               uint64_t relative_sector, uint32_t count,
               uint64_t *absolute_sector)
{
  if (!slice || !absolute_sector || !count ||
      relative_sector > slice->sector_count ||
      count > slice->sector_count - relative_sector ||
      slice->start_sector > UINT64_MAX - relative_sector)
    return EINVAL;
  *absolute_sector = slice->start_sector + relative_sector;
  if (*absolute_sector > slice->device_sector_count ||
      count > slice->device_sector_count - *absolute_sector)
    return EINVAL;
  return EOK;
}

static int
slice_read(void *context, uint64_t sector, void *buffer, uint32_t count)
{
  struct whu_lwext4_sector_slice *slice = context;
  uint64_t absolute;
  if (!buffer) return EINVAL;
  int error = absolute_range(slice, sector, count, &absolute);
  if (error) return error;
  return slice->device_ops->read(slice->device_context, absolute, buffer, count);
}

static int
slice_write(void *context, uint64_t sector, const void *buffer, uint32_t count)
{
  struct whu_lwext4_sector_slice *slice = context;
  uint64_t absolute;
  if (!buffer) return EINVAL;
  int error = absolute_range(slice, sector, count, &absolute);
  if (error) return error;
  return slice->device_ops->write(slice->device_context, absolute, buffer, count);
}

static int
slice_flush(void *context)
{
  struct whu_lwext4_sector_slice *slice = context;
  return slice->device_ops->flush(slice->device_context);
}

int
whu_lwext4_sector_slice_init(
    struct whu_lwext4_sector_slice *slice,
    const struct whu_lwext4_sector_ops *device_ops, void *device_context,
    int device_writable, uint64_t device_sector_count, uint64_t start_sector,
    uint64_t slice_sector_count)
{
  if (!slice || !device_ops || !device_ops->read || !device_ops->write ||
      !device_sector_count || !slice_sector_count ||
      start_sector > device_sector_count ||
      slice_sector_count > device_sector_count - start_sector)
    return EINVAL;
  if (!device_ops->flush)
    return ENOTSUP;
  if (device_writable != 1) return device_writable ? EINVAL : EROFS;
  slice->device_ops = device_ops;
  slice->device_context = device_context;
  slice->device_sector_count = device_sector_count;
  slice->start_sector = start_sector;
  slice->sector_count = slice_sector_count;
  slice->volume_ops.read = slice_read;
  slice->volume_ops.write = slice_write;
  slice->volume_ops.flush = slice_flush;
  return EOK;
}
