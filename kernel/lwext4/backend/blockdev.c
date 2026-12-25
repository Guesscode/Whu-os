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
  if (count == 1 && buffer == adapter->physical_buffer &&
      block == adapter->rmw_sector) {
    memcpy(buffer, adapter->rmw_data, WHU_LWEXT4_SECTOR_SIZE);
    return 0;
  }
  return adapter->ops->read(adapter->context, block, buffer, count) == 0 ? 0 : EIO;
}

static void
invalidate_rmw(struct whu_lwext4_blockdev *adapter, uint64_t first, uint32_t count)
{
  if (adapter->rmw_sector >= first && adapter->rmw_sector - first < count)
    adapter->rmw_sector = UINT64_MAX;
}

static int
retry_pending_write(struct whu_lwext4_blockdev *adapter)
{
  if (!adapter->retry_pending) return 0;
  invalidate_rmw(adapter, adapter->retry_sector, adapter->retry_count);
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
  invalidate_rmw(adapter, block, count);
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
  /* Reuse the last completed scratch-sector write for adjacent partial I/O.
   * The mount lease excludes raw writes and the volume lock owns the cache. */
  if (!had_write_error && count == 1 && buffer == adapter->physical_buffer) {
    memcpy(adapter->rmw_data, buffer, WHU_LWEXT4_SECTOR_SIZE);
    adapter->rmw_sector = block;
  }
  return had_write_error ? EIO : 0;
}

static int
read_partial_sector(struct ext4_blockdev *device, void *buffer, uint64_t block)
{
  struct whu_lwext4_blockdev *adapter = device->bdif->p_user;

  device->bdif->bread_ctr++;
  if (block == adapter->rmw_sector) {
    memcpy(buffer, adapter->rmw_data, WHU_LWEXT4_SECTOR_SIZE);
    return 0;
  }
  return block_read(device, buffer, block, 1);
}

static int
block_write_partial(struct ext4_blockdev *device, const void *data,
                    uint64_t block, uint32_t offset, uint32_t length,
                    bool zero_tail)
{
  struct whu_lwext4_blockdev *adapter = device->bdif->p_user;
  uint8_t *scratch = adapter->physical_buffer;
  const uint32_t sector_size = WHU_LWEXT4_SECTOR_SIZE;

  if (offset >= sector_size || length > sizeof(adapter->physical_buffer) - offset)
    return EINVAL;
  uint32_t end = offset + length;
  /* A block-aligned extension owns the suffix beyond EOF. Fill it in
   * the adapter buffer so successive writes can form a single disk run. */
  if (zero_tail && !offset && device->lg_bsize <= sizeof(adapter->physical_buffer) &&
      device->lg_bsize > end && device->lg_bsize % sector_size == 0 &&
      block % (device->lg_bsize / sector_size) == 0) {
    memset(scratch + end, 0, device->lg_bsize - end);
    end = device->lg_bsize;
  }
  uint32_t count = (end + sector_size - 1) / sector_size;
  int error = request_range(adapter, block, count);
  if (error)
    return error;
  if (adapter->write_error_fatal)
    return EIO;

  /* Read untouched edge bytes after replaying any overlapping pending write. */
  if (adapter->retry_pending && adapter->retry_sector < block + count &&
      block < adapter->retry_sector + adapter->retry_count &&
      retry_pending_write(adapter) != 0)
    return EIO;
  if (offset || (count == 1 && !zero_tail)) {
    error = read_partial_sector(device, scratch, block);
    if (error)
      return error;
  }
  uint8_t *last = scratch + (count - 1) * sector_size;
  uint32_t tail = end % sector_size;
  if (tail) {
    if (zero_tail) {
      memset(last + tail, 0, sector_size - tail);
    } else if (count > 1) {
      error = read_partial_sector(device, last, block + count - 1);
      if (error)
        return error;
    }
  }
  memcpy(scratch + offset, data, length);
  error = block_write(device, scratch, block, count);
  device->bdif->bwrite_ctr++;
  if (!error && count > 1 && tail) {
    memcpy(adapter->rmw_data, last, sector_size);
    adapter->rmw_sector = block + count - 1;
  }
  return error;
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
  adapter->rmw_sector = UINT64_MAX;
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
  adapter->iface.bwrite_partial = block_write_partial;
  adapter->iface.partial_write_blocks = WHU_LWEXT4_RETRY_SECTORS;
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
