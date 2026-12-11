#ifndef WHU_LWEXT4_DISK_BRIDGE_H
#define WHU_LWEXT4_DISK_BRIDGE_H

#include <stdbool.h>
#include "blockdev.h"
#include "../../disk.h"

struct whu_lwext4_disk_bridge {
  uint minor;
  bool readonly;
  uint64 capacity_bytes;
  // Optional submission for a buffered write, protected by the volume lock.
  int (*buffered_write)(uint minor, uint64 offset, const void *data, uint length);
  // Optional read submission, protected by the volume lock.
  int (*read_override)(uint minor, uint64 offset, void *data, uint length);
  struct whu_lwext4_sector_ops sector_ops;
};

/* Bind the existing kernel byte-oriented disk API to lwext4's sector API.
 * Initialization validates the minor, capacity, sector geometry, and write
 * permission before the caller attempts to mount a filesystem. */
int whu_lwext4_disk_bridge_init(struct whu_lwext4_disk_bridge *bridge,
                                uint minor);
int whu_lwext4_disk_bridge_init_mode(struct whu_lwext4_disk_bridge *bridge,
                                   uint minor, bool readonly);

#endif
