#ifndef WHU_LWEXT4_VOLUME_H
#define WHU_LWEXT4_VOLUME_H

#include <stdint.h>
#include <ext4.h>
#include "blockdev.h"
#include "disk_bridge.h"

/* lock/unlock must succeed when the same task already holds the lock.
 * lwext4 takes this mount lock again from inside a backend call that already
 * holds it. The kernel sleeplock is not recursive: wiring acquiresleep here
 * deadlocks. A wraps it with a per-task depth keyed by proc_task_cookie. */
struct whu_lwext4_sleep_lock_ops {
  void (*lock)(void *context);
  void (*unlock)(void *context);
};

enum whu_lwext4_volume_state {
  WHU_LWEXT4_VOLUME_EMPTY = 0,
  WHU_LWEXT4_VOLUME_REGISTERED,
  WHU_LWEXT4_VOLUME_MOUNTED,
  WHU_LWEXT4_VOLUME_UNMOUNTING,
  WHU_LWEXT4_VOLUME_UNMOUNTED_REGISTERED,
  WHU_LWEXT4_VOLUME_UNREGISTER_FAILED
};

enum whu_lwext4_inode_event {
  WHU_LWEXT4_INODE_LINK_COUNT,
  WHU_LWEXT4_INODE_REMOVED,
};

struct whu_lwext4_volume {
  struct whu_lwext4_disk_bridge disk_bridge;
  struct whu_lwext4_blockdev blockdev;
  const struct whu_lwext4_sleep_lock_ops *sleep_locks;
  void *lock_context;
  enum whu_lwext4_volume_state state;
  uint32_t block_size;
  uint32_t open_handles;
  uint32_t live_objects;
  bool readonly_super_pending;
  bool write_lease_suspended;
  uint64_t generation;
  int (*has_inode_listener)(void);
  void (*inode_event)(uint64_t generation, uint32_t inode, enum whu_lwext4_inode_event);
  /* Called once after the filesystem has been detached under the volume lock. */
  void (*unmounted)(uint64_t generation);
  char device_name[CONFIG_EXT4_MAX_BLOCKDEV_NAME + 1];
  char mount_path[CONFIG_EXT4_MAX_MP_NAME + 1];
};

/* Initialize once before mounting. The recursive lock serializes lwext4's
 * global device/mount tables and backend object table across all volumes. */
int whu_lwext4_registry_init(const struct whu_lwext4_sleep_lock_ops *locks,
                            void *context);
int whu_lwext4_volume_mount(struct whu_lwext4_volume *volume,
                            const struct whu_lwext4_sector_ops *device_ops,
                            void *device_context, uint64_t sector_count,
                            const char *device_name, const char *mount_path);
/* Mount directly from the kernel disk.h minor API. The bridge and callbacks
 * live in the volume, so their context stays valid through unmount. */
int whu_lwext4_volume_mount_disk(struct whu_lwext4_volume *volume, uint minor,
                                 const char *device_name,
                                 const char *mount_path);
int whu_lwext4_volume_mount_disk_mode(struct whu_lwext4_volume *volume,
                                     uint minor, const char *device_name,
                                     const char *mount_path, bool readonly);
int whu_lwext4_volume_sync(struct whu_lwext4_volume *volume);
/* Keep the existing mount and readable inode references. Returns EBUSY
 * while any open writer, writable mapping or live orphan remains. */
int whu_lwext4_volume_remount_readonly(struct whu_lwext4_volume *volume);
int whu_lwext4_volume_restore_writable(struct whu_lwext4_volume *volume);
int whu_lwext4_volume_unmount(struct whu_lwext4_volume *volume);

#endif
