#include "volume.h"
#include "admission.h"
#include "errno.h"
#include "object.h"
#include <ext4_errno.h>
#include <stddef.h>
#include <string.h>

static struct whu_lwext4_volume *active_volume;
static uint64_t next_generation;

static int unregister_device(struct whu_lwext4_volume *volume)
{
#ifdef WHU_LWEXT4_TEST_HOOKS
  extern int whu_lwext4_test_unregister_fail(void);
  if (whu_lwext4_test_unregister_fail())
    return EIO;
#endif
  return ext4_device_unregister(volume->device_name);
}

static void clear_volume_registration(struct whu_lwext4_volume *volume)
{
  volume->state = WHU_LWEXT4_VOLUME_EMPTY;
  volume->block_size = 0;
  if (active_volume == volume)
    active_volume = 0;
}

static void mount_lock(void)
{
  active_volume->sleep_locks->lock(active_volume->lock_context);
}

static void mount_unlock(void)
{
  active_volume->sleep_locks->unlock(active_volume->lock_context);
}

static int valid_name(const char *name, size_t max_length, int require_slash)
{
  size_t length;
  if (!name || !name[0])
    return 0;
  length = strlen(name);
  if (length > max_length)
    return 0;
  if (require_slash && name[length - 1] != '/')
    return 0;
  return 1;
}

static int cleanup_failed_mount(struct whu_lwext4_volume *volume,
                                int library_error)
{
  int cleanup_error;
  if (volume->state == WHU_LWEXT4_VOLUME_MOUNTED) {
    volume->state = WHU_LWEXT4_VOLUME_UNMOUNTING;
    cleanup_error = ext4_umount(volume->mount_path);
    if (cleanup_error != EOK)
      return whu_lwext4_to_linux_errno(cleanup_error);
    volume->state = WHU_LWEXT4_VOLUME_REGISTERED;
    cleanup_error = whu_lwext4_blockdev_flush(&volume->blockdev);
    if (cleanup_error != EOK && library_error == EOK)
      library_error = cleanup_error;
  }
  if (volume->state == WHU_LWEXT4_VOLUME_REGISTERED) {
    cleanup_error = unregister_device(volume);
    if (cleanup_error != EOK) {
      volume->state = WHU_LWEXT4_VOLUME_UNREGISTER_FAILED;
      return whu_lwext4_to_linux_errno(cleanup_error);
    }
  }
  clear_volume_registration(volume);
  return whu_lwext4_to_linux_errno(library_error);
}

static int finish_unmount(struct whu_lwext4_volume *volume)
{
  int error = whu_lwext4_blockdev_flush(&volume->blockdev);
  if (error)
    return whu_lwext4_to_linux_errno(error);
  error = unregister_device(volume);
  if (error) {
    volume->state = WHU_LWEXT4_VOLUME_UNREGISTER_FAILED;
    return whu_lwext4_to_linux_errno(error);
  }
  clear_volume_registration(volume);
  return 0;
}

int
whu_lwext4_volume_mount(struct whu_lwext4_volume *volume,
                        const struct whu_lwext4_sector_ops *device_ops,
                        void *device_context, uint64_t sector_count,
                        const char *device_name, const char *mount_path,
                        const struct whu_lwext4_sleep_lock_ops *sleep_locks,
                        void *lock_context)
{
  struct ext4_sblock superblock;
  int error;

  if (!volume || volume->state != WHU_LWEXT4_VOLUME_EMPTY || active_volume ||
      !valid_name(device_name, CONFIG_EXT4_MAX_BLOCKDEV_NAME, 0) ||
      !valid_name(mount_path, CONFIG_EXT4_MAX_MP_NAME, 1) ||
      !device_ops || !device_ops->read || !device_ops->write ||
      !sleep_locks || !sleep_locks->lock || !sleep_locks->unlock ||
      sector_count < 4 || sector_count > UINT64_MAX / WHU_LWEXT4_SECTOR_SIZE)
    return -22;

  error = device_ops->read(device_context, 2, &superblock, 2);
  if (error)
    return -5;
  error = whu_lwext4_admit_writable(&superblock,
                                    sector_count * WHU_LWEXT4_SECTOR_SIZE,
                                    &volume->block_size);
  if (error)
    return whu_lwext4_to_linux_errno(error);

  volume->sleep_locks = sleep_locks;
  volume->lock_context = lock_context;
  volume->open_handles = 0;
  volume->live_objects = 0;
  if (++next_generation == 0) ++next_generation;
  volume->generation = next_generation;
  strcpy(volume->device_name, device_name);
  strcpy(volume->mount_path, mount_path);
  volume->mount_locks.lock = mount_lock;
  volume->mount_locks.unlock = mount_unlock;
  active_volume = volume;

  error = whu_lwext4_blockdev_init(&volume->blockdev, device_ops,
                                   device_context, sector_count);
  if (error)
    return cleanup_failed_mount(volume, error);

  error = ext4_device_register(&volume->blockdev.device, volume->device_name);
  if (error)
    return cleanup_failed_mount(volume, error);
  volume->state = WHU_LWEXT4_VOLUME_REGISTERED;

  error = ext4_mount(volume->device_name, volume->mount_path, false);
  if (error)
    return cleanup_failed_mount(volume, error);
  volume->state = WHU_LWEXT4_VOLUME_MOUNTED;

  error = ext4_mount_setup_locks(volume->mount_path, &volume->mount_locks);
  if (error)
    return cleanup_failed_mount(volume, error);
  error = whu_lwext4_orphan_recover(volume);
  if (error)
    return cleanup_failed_mount(volume, error);
  return 0;
}

int
whu_lwext4_volume_mount_disk(
    struct whu_lwext4_volume *volume, uint minor,
    const char *device_name, const char *mount_path,
    const struct whu_lwext4_sleep_lock_ops *sleep_locks,
    void *lock_context)
{
  int error;
  if (!volume || volume->state != WHU_LWEXT4_VOLUME_EMPTY)
    return -22;
  error = whu_lwext4_disk_bridge_init(&volume->disk_bridge, minor);
  if (error) return error;
  return whu_lwext4_volume_mount(
      volume, &volume->disk_bridge.sector_ops, &volume->disk_bridge,
      volume->disk_bridge.capacity_bytes / DISK_SECTOR_SIZE,
      device_name, mount_path, sleep_locks, lock_context);
}

int
whu_lwext4_volume_sync(struct whu_lwext4_volume *volume)
{
  int error;
  if (!volume || volume->state != WHU_LWEXT4_VOLUME_MOUNTED)
    return -22;
  volume->sleep_locks->lock(volume->lock_context);
  if (volume->state != WHU_LWEXT4_VOLUME_MOUNTED) {
    volume->sleep_locks->unlock(volume->lock_context);
    return -22;
  }
  error = whu_lwext4_blockdev_retry_pending(&volume->blockdev);
  if (error) {
    volume->sleep_locks->unlock(volume->lock_context);
    return whu_lwext4_to_linux_errno(error);
  }
  error = ext4_cache_flush(volume->mount_path);
  {
    int write_error = whu_lwext4_blockdev_check_write_error(&volume->blockdev);
    if (!error && write_error) error = write_error;
  }
  if (!error)
    error = whu_lwext4_blockdev_flush(&volume->blockdev);
  volume->sleep_locks->unlock(volume->lock_context);
  return whu_lwext4_to_linux_errno(error);
}

int
whu_lwext4_volume_unmount(struct whu_lwext4_volume *volume)
{
  int error;
  if (!volume)
    return -22;
  if (!volume->sleep_locks || !volume->sleep_locks->lock ||
      !volume->sleep_locks->unlock)
    return -22;
  volume->sleep_locks->lock(volume->lock_context);
  if (volume->state == WHU_LWEXT4_VOLUME_UNMOUNTED_REGISTERED) {
    int result = finish_unmount(volume);
    volume->sleep_locks->unlock(volume->lock_context);
    return result;
  }
  if (volume->state == WHU_LWEXT4_VOLUME_UNREGISTER_FAILED) {
    error = unregister_device(volume);
    if (!error)
      clear_volume_registration(volume);
    volume->sleep_locks->unlock(volume->lock_context);
    return whu_lwext4_to_linux_errno(error);
  }
  if (volume->state == WHU_LWEXT4_VOLUME_UNMOUNTING) {
    error = whu_lwext4_blockdev_retry_pending(&volume->blockdev);
    if (error) {
      volume->sleep_locks->unlock(volume->lock_context);
      return whu_lwext4_to_linux_errno(error);
    }
    goto unmount;
  }
  if (volume->state != WHU_LWEXT4_VOLUME_MOUNTED) {
    volume->sleep_locks->unlock(volume->lock_context);
    return -22;
  }
  error = whu_lwext4_object_reap(volume);
  if (error) {
    volume->sleep_locks->unlock(volume->lock_context);
    return error;
  }
  if (volume->open_handles || volume->live_objects) {
    volume->sleep_locks->unlock(volume->lock_context);
    return -16;
  }
  error = whu_lwext4_volume_sync(volume);
  if (error) {
    volume->sleep_locks->unlock(volume->lock_context);
    return error;
  }
  // The clean superblock may reach media even when the write reports EIO.
  // Keep the volume closed to new operations and let unmount retry the write.
  volume->state = WHU_LWEXT4_VOLUME_UNMOUNTING;
unmount:
  error = ext4_umount(volume->mount_path);
  if (error) {
    volume->sleep_locks->unlock(volume->lock_context);
    return whu_lwext4_to_linux_errno(error);
  }
  volume->state = WHU_LWEXT4_VOLUME_UNMOUNTED_REGISTERED;
  error = finish_unmount(volume);
  volume->sleep_locks->unlock(volume->lock_context);
  return error;
}
