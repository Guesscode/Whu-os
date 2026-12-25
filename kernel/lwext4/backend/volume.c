#include "volume.h"
#include "admission.h"
#include "errno.h"
#include "object.h"
#include <ext4_errno.h>
#include <ext4_fs.h>
#include <ext4_misc.h>
#include <ext4_super.h>
#include <stddef.h>
#include <string.h>

static struct {
  const struct whu_lwext4_sleep_lock_ops *locks;
  void *context;
  struct whu_lwext4_volume *volumes[CONFIG_EXT4_MOUNTPOINTS_COUNT];
  uint64_t next_generation;
} registry;

int
whu_lwext4_registry_init(const struct whu_lwext4_sleep_lock_ops *locks,
                        void *context)
{
  if (registry.locks || !locks || !locks->lock || !locks->unlock)
    return -22;
  registry.locks = locks;
  registry.context = context;
  return 0;
}

static void mount_lock(void)
{
  registry.locks->lock(registry.context);
}

static void mount_unlock(void)
{
  registry.locks->unlock(registry.context);
}

static const struct ext4_lock mount_callbacks = {
  .lock = mount_lock, .unlock = mount_unlock,
};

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
  for (unsigned i = 0; i < CONFIG_EXT4_MOUNTPOINTS_COUNT; i++)
    if (registry.volumes[i] == volume) {
      registry.volumes[i] = 0;
      break;
    }
}

// The pinned library's mount lookup uses the first matching prefix.
static int reserve_slot(const char *device_name, const char *mount_path)
{
  int slot = -16;
  size_t path_length = strlen(mount_path);
  for (unsigned i = 0; i < CONFIG_EXT4_MOUNTPOINTS_COUNT; i++) {
    struct whu_lwext4_volume *other = registry.volumes[i];
    if (!other) {
      if (slot < 0)
        slot = i;
      continue;
    }
    size_t other_length = strlen(other->mount_path);
    size_t shorter = path_length < other_length ? path_length : other_length;
    if (!strcmp(device_name, other->device_name) ||
        !strncmp(mount_path, other->mount_path, shorter))
      return -16;
  }
  return slot;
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

static int
volume_mount_locked(struct whu_lwext4_volume *volume,
                    const struct whu_lwext4_sector_ops *device_ops,
                    void *device_context, uint64_t sector_count,
                    const char *device_name, const char *mount_path,
                    bool allow_ext_attr, bool readonly)
{
  struct ext4_sblock superblock;
  int error;

  if (!volume || volume->state != WHU_LWEXT4_VOLUME_EMPTY ||
      !valid_name(device_name, CONFIG_EXT4_MAX_BLOCKDEV_NAME, 0) ||
      !valid_name(mount_path, CONFIG_EXT4_MAX_MP_NAME, 1) ||
      !device_ops || !device_ops->read || !device_ops->write ||
      sector_count < 4 || sector_count > UINT64_MAX / WHU_LWEXT4_SECTOR_SIZE)
    return -22;

  int slot = reserve_slot(device_name, mount_path);
  if (slot < 0)
    return slot;
  error = device_ops->read(device_context, 2, &superblock, 2);
  if (error)
    return -5;
  error = whu_lwext4_admit_writable(&superblock,
                                    sector_count * WHU_LWEXT4_SECTOR_SIZE,
                                    allow_ext_attr, &volume->block_size);
  if (error)
    return whu_lwext4_to_linux_errno(error);

  volume->sleep_locks = registry.locks;
  volume->lock_context = registry.context;
  volume->open_handles = 0;
  volume->live_objects = 0;
  volume->readonly_super_pending = false;
  volume->write_lease_suspended = false;
  if (++registry.next_generation == 0) ++registry.next_generation;
  volume->generation = registry.next_generation;
  strcpy(volume->device_name, device_name);
  strcpy(volume->mount_path, mount_path);
  registry.volumes[slot] = volume;

  error = whu_lwext4_blockdev_init(&volume->blockdev, device_ops,
                                   device_context, sector_count);
  if (error)
    return cleanup_failed_mount(volume, error);

  error = ext4_device_register(&volume->blockdev.device, volume->device_name);
  if (error)
    return cleanup_failed_mount(volume, error);
  volume->state = WHU_LWEXT4_VOLUME_REGISTERED;

  error = ext4_mount(volume->device_name, volume->mount_path, readonly);
  if (error)
    return cleanup_failed_mount(volume, error);
  volume->state = WHU_LWEXT4_VOLUME_MOUNTED;

  error = ext4_mount_setup_locks(volume->mount_path, &mount_callbacks);
  if (error)
    return cleanup_failed_mount(volume, error);
  if (!readonly) error = whu_lwext4_orphan_recover(volume);
  if (error)
    return cleanup_failed_mount(volume, error);
  return 0;
}

int
whu_lwext4_volume_mount(struct whu_lwext4_volume *volume,
                        const struct whu_lwext4_sector_ops *device_ops,
                        void *device_context, uint64_t sector_count,
                        const char *device_name, const char *mount_path)
{
  if (!registry.locks)
    return -22;
  mount_lock();
  int error = volume_mount_locked(volume, device_ops, device_context,
                                  sector_count, device_name, mount_path,
                                  false, false);
  mount_unlock();
  return error;
}

int
whu_lwext4_volume_mount_disk_mode(
    struct whu_lwext4_volume *volume, uint minor,
    const char *device_name, const char *mount_path, bool readonly)
{
  if (!registry.locks || !volume)
    return -22;
  mount_lock();
  int error = -22;
  if (volume->state == WHU_LWEXT4_VOLUME_EMPTY) {
    error = whu_lwext4_disk_bridge_init_mode(&volume->disk_bridge, minor, readonly);
    if (!error)
      error = volume_mount_locked(
          volume, &volume->disk_bridge.sector_ops, &volume->disk_bridge,
          volume->disk_bridge.capacity_bytes / DISK_SECTOR_SIZE,
          device_name, mount_path, minor == DISK_TEST, readonly);
  }
  mount_unlock();
  return error;
}

int
whu_lwext4_volume_mount_disk(struct whu_lwext4_volume *volume, uint minor,
                           const char *device_name, const char *mount_path)
{
  return whu_lwext4_volume_mount_disk_mode(volume, minor, device_name, mount_path,
                                         false);
}

int
whu_lwext4_volume_sync(struct whu_lwext4_volume *volume)
{
  int error;
  if (!registry.locks || !volume)
    return -22;
  mount_lock();
  if (volume->state != WHU_LWEXT4_VOLUME_MOUNTED) {
    mount_unlock();
    return -22;
  }
  error = whu_lwext4_blockdev_retry_pending(&volume->blockdev);
  if (error) {
    mount_unlock();
    return whu_lwext4_to_linux_errno(error);
  }
  error = ext4_cache_flush(volume->mount_path);
  {
    int write_error = whu_lwext4_blockdev_check_write_error(&volume->blockdev);
    if (!error && write_error) error = write_error;
  }
  if (!error && volume->readonly_super_pending) {
    struct ext4_fs *fs = volume->blockdev.device.fs;
    error = ext4_sb_write(fs->bdev, &fs->sb);
  }
  if (!error)
    error = whu_lwext4_blockdev_flush(&volume->blockdev);
  if (!error)
    volume->readonly_super_pending = false;
  mount_unlock();
  return whu_lwext4_to_linux_errno(error);
}

int
whu_lwext4_volume_remount_readonly(struct whu_lwext4_volume *volume)
{
  if (!registry.locks || !volume) return -22;
  mount_lock();
  int rc = -22;
  if (volume->state != WHU_LWEXT4_VOLUME_MOUNTED) goto out;
  struct ext4_fs *fs = volume->blockdev.device.fs;
  if (fs->read_only) {
    rc = volume->readonly_super_pending ? whu_lwext4_volume_sync(volume) : 0;
    goto out;
  }
  rc = whu_lwext4_object_prepare_readonly(volume);
  if (!rc) rc = whu_lwext4_volume_sync(volume);
  if (rc) goto out;

  // A failed superblock write or flush may have reached the disk. Once the
  // clean state is staged, keep the write barrier in force until it is durable.
  volume->write_lease_suspended = true;
  fs->read_only = true;
  ext4_set16(&fs->sb, state, EXT4_SUPERBLOCK_STATE_VALID_FS);
  volume->readonly_super_pending = true;
  rc = whu_lwext4_volume_sync(volume);
out:
  mount_unlock();
  return rc;
}

// Resume only a lease that was mounted writable and subsequently suspended.
int
whu_lwext4_volume_restore_writable(struct whu_lwext4_volume *volume)
{
  if (!registry.locks || !volume) return -22;
  mount_lock();
  int rc = -22;
  if (volume->state != WHU_LWEXT4_VOLUME_MOUNTED) goto out;
  struct ext4_fs *fs = volume->blockdev.device.fs;
  if (!fs->read_only) { rc = 0; goto out; }
  if (!volume->write_lease_suspended) { rc = -30; goto out; }
  rc = whu_lwext4_volume_sync(volume);
  if (rc) goto out;

  // The dirty marker must reach stable storage before any writer can run.
  ext4_set16(&fs->sb, state, EXT4_SUPERBLOCK_STATE_ERROR_FS);
  int error = ext4_sb_write(fs->bdev, &fs->sb);
  if (!error) error = whu_lwext4_blockdev_flush(&volume->blockdev);
  rc = whu_lwext4_to_linux_errno(error);
  if (rc) {
    // The failed transfer may have reached the medium. Keep writers blocked
    // and restore the clean marker on the next sync or unmount.
    ext4_set16(&fs->sb, state, EXT4_SUPERBLOCK_STATE_VALID_FS);
    volume->readonly_super_pending = true;
  } else {
    fs->read_only = false;
    volume->write_lease_suspended = false;
  }
out:
  mount_unlock();
  return rc;
}

int
whu_lwext4_volume_unmount(struct whu_lwext4_volume *volume)
{
  int error;
  if (!registry.locks || !volume)
    return -22;
  mount_lock();
  if (volume->state == WHU_LWEXT4_VOLUME_UNMOUNTED_REGISTERED) {
    int result = finish_unmount(volume);
    mount_unlock();
    return result;
  }
  if (volume->state == WHU_LWEXT4_VOLUME_UNREGISTER_FAILED) {
    error = unregister_device(volume);
    if (!error)
      clear_volume_registration(volume);
    mount_unlock();
    return whu_lwext4_to_linux_errno(error);
  }
  if (volume->state == WHU_LWEXT4_VOLUME_UNMOUNTING) {
    error = whu_lwext4_blockdev_retry_pending(&volume->blockdev);
    if (error) {
      mount_unlock();
      return whu_lwext4_to_linux_errno(error);
    }
    goto unmount;
  }
  if (volume->state != WHU_LWEXT4_VOLUME_MOUNTED) {
    mount_unlock();
    return -22;
  }
  error = whu_lwext4_object_reap(volume);
  if (error) {
    mount_unlock();
    return error;
  }
  if (volume->open_handles || volume->live_objects) {
    mount_unlock();
    return -16;
  }
  error = whu_lwext4_volume_sync(volume);
  if (error) {
    mount_unlock();
    return error;
  }
  // The clean superblock may reach media even when the write reports EIO.
  // Keep the volume closed to new operations and let unmount retry the write.
  volume->state = WHU_LWEXT4_VOLUME_UNMOUNTING;
unmount:
  error = ext4_umount(volume->mount_path);
  if (error) {
    mount_unlock();
    return whu_lwext4_to_linux_errno(error);
  }
  volume->state = WHU_LWEXT4_VOLUME_UNMOUNTED_REGISTERED;
  if (volume->unmounted) volume->unmounted(volume->generation);
  error = finish_unmount(volume);
  mount_unlock();
  return error;
}
