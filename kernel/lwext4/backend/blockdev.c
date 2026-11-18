#include "blockdev.h"
#include <ext4_errno.h>
#include <string.h>

static int
request_range(const struct whu_lwext4_blockdev *adapter,
              uint64_t first, uint32_t count)
{
  if (!adapter || !count || first > UINT64_MAX - count ||
      first + count > adapter->sector_count)
    return EINVAL;
  return 0;
}

static int
block_open(struct ext4_blockdev *device)
{
  struct whu_lwext4_blockdev *adapter;
  if (!device || !device->bdif || !device->bdif->p_user)
    return EINVAL;
  adapter = device->bdif->p_user;
  return adapter->ops && adapter->ops->read && adapter->ops->write ? 0 : EINVAL;
}

static int
block_read(struct ext4_blockdev *device, void *buffer, uint64_t block,
           uint32_t count)
{
  struct whu_lwext4_blockdev *adapter;
  int error;
  if (!device || !device->bdif || !buffer || device->bdif->ph_bsize != 512)
    return EINVAL;
  adapter = device->bdif->p_user;
  if (!adapter || !adapter->ops || !adapter->ops->read)
    return EINVAL;
  error = request_range(adapter, block, count);
  if (error)
    return error;
  return adapter->ops->read(adapter->context, block, buffer, count) == 0 ? 0 : EIO;
}

static int
retry_pending_write(struct whu_lwext4_blockdev *adapter)
{
  if (!adapter->retry_pending) return 0;
  if (adapter->ops->write(adapter->context, adapter->retry_sector,
                          adapter->retry_buffer, adapter->retry_count) != 0)
    return EIO;
  adapter->retry_pending = 0;
  adapter->retry_sector = 0;
  adapter->retry_count = 0;
  if (!adapter->write_error_fatal)
    adapter->write_error_recovered = 1;
  return 0;
}

static int
block_write(struct ext4_blockdev *device, const void *buffer, uint64_t block,
            uint32_t count)
{
  struct whu_lwext4_blockdev *adapter;
  int error, had_write_error = 0;
  if (!device || !device->bdif || !buffer || device->bdif->ph_bsize != 512)
    return EINVAL;
  adapter = device->bdif->p_user;
  if (!adapter || !adapter->ops || !adapter->ops->write)
    return EINVAL;
  error = request_range(adapter, block, count);
  if (error)
    return error;
  if (adapter->write_error_fatal) return EIO;
  if (adapter->retry_pending && retry_pending_write(adapter) != 0) {
    /* lwext4 may discard the current dirty buffer after this error. Since the
     * one retry slot is still occupied, fail closed rather than lose both. */
    adapter->write_error_sticky = 1;
    adapter->write_error_fatal = 1;
    adapter->write_error_recovered = 0;
    return EIO;
  }

  for (uint32_t done = 0; done < count;) {
    uint32_t chunk = count - done;
    uint64_t sector = block + done;
    const uint8_t *chunk_buffer = (const uint8_t *)buffer +
        (size_t)done * WHU_LWEXT4_SECTOR_SIZE;
    if (chunk > WHU_LWEXT4_RETRY_SECTORS)
      chunk = WHU_LWEXT4_RETRY_SECTORS;
    if (adapter->retry_pending && retry_pending_write(adapter) != 0) {
      adapter->write_error_sticky = 1;
      adapter->write_error_fatal = 1;
      adapter->write_error_recovered = 0;
      return EIO;
    }
    if (adapter->ops->write(adapter->context, sector, chunk_buffer, chunk) == 0) {
      done += chunk;
      continue;
    }

    /* The ext4 cache free path ignores some immediate flush errors. Preserve
     * the exact failed sector group in bounded adapter storage if the
     * immediate idempotent retry fails too. */
    adapter->write_error_sticky = 1;
    had_write_error = 1;
    if (adapter->ops->write(adapter->context, sector, chunk_buffer, chunk) == 0) {
      if (!adapter->write_error_fatal)
        adapter->write_error_recovered = 1;
    } else {
      memcpy(adapter->retry_buffer, chunk_buffer,
             (size_t)chunk * WHU_LWEXT4_SECTOR_SIZE);
      adapter->retry_sector = sector;
      adapter->retry_count = chunk;
      adapter->retry_pending = 1;
      adapter->write_error_recovered = 0;
    }
    done += chunk;
  }
  return had_write_error ? EIO : 0;
}

static int
block_close(struct ext4_blockdev *device)
{
  return device && device->bdif ? 0 : EINVAL;
}

int
whu_lwext4_blockdev_init(struct whu_lwext4_blockdev *adapter,
                         const struct whu_lwext4_sector_ops *ops,
                         void *context, uint64_t sector_count)
{
  if (!adapter || !ops || !ops->read || !ops->write || !sector_count ||
      sector_count > UINT64_MAX / WHU_LWEXT4_SECTOR_SIZE)
    return EINVAL;
  if (!ops->flush)
    return ENOTSUP;

  adapter->ops = ops;
  adapter->context = context;
  adapter->sector_count = sector_count;
  adapter->write_error_sticky = 0;
  adapter->write_error_recovered = 0;
  adapter->write_error_fatal = 0;
  adapter->retry_pending = 0;
  adapter->retry_sector = 0;
  adapter->retry_count = 0;
  adapter->iface.open = block_open;
  adapter->iface.bread = block_read;
  adapter->iface.bwrite = block_write;
  adapter->iface.close = block_close;
  adapter->iface.lock = 0;
  adapter->iface.unlock = 0;
  adapter->iface.ph_bsize = WHU_LWEXT4_SECTOR_SIZE;
  adapter->iface.ph_bcnt = sector_count;
  adapter->iface.ph_bbuf = adapter->physical_buffer;
  adapter->iface.ph_refctr = 0;
  adapter->iface.bread_ctr = 0;
  adapter->iface.bwrite_ctr = 0;
  adapter->iface.p_user = adapter;
  adapter->device.bdif = &adapter->iface;
  adapter->device.part_offset = 0;
  adapter->device.part_size = sector_count * WHU_LWEXT4_SECTOR_SIZE;
  adapter->device.bc = 0;
  adapter->device.lg_bsize = WHU_LWEXT4_SECTOR_SIZE;
  adapter->device.lg_bcnt = sector_count;
  adapter->device.cache_write_back = 0;
  adapter->device.fs = 0;
  adapter->device.journal = 0;
  return 0;
}

int
whu_lwext4_blockdev_flush(struct whu_lwext4_blockdev *adapter)
{
  if (!adapter || !adapter->ops || !adapter->ops->flush)
    return ENOTSUP;
  return adapter->ops->flush(adapter->context) == 0 ? 0 : EIO;
}

int
whu_lwext4_blockdev_check_write_error(struct whu_lwext4_blockdev *adapter)
{
  if (!adapter) return EINVAL;
  if (!adapter->write_error_sticky) return 0;
  if (adapter->write_error_recovered && !adapter->write_error_fatal &&
      !adapter->retry_pending) {
    adapter->write_error_sticky = 0;
    adapter->write_error_recovered = 0;
  }
  return EIO;
}

int
whu_lwext4_blockdev_retry_pending(struct whu_lwext4_blockdev *adapter)
{
  if (!adapter || !adapter->ops || !adapter->ops->write) return EINVAL;
  if (adapter->write_error_fatal) return EIO;
  return retry_pending_write(adapter);
}
