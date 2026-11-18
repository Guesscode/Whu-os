#ifndef WHU_LWEXT4_SLICE_H
#define WHU_LWEXT4_SLICE_H

#include "blockdev.h"

/* Translates lwext4-relative sectors to absolute sectors on one physical disk.
 * Keep this object and the lower callbacks alive until the volume is unmounted. */
struct whu_lwext4_sector_slice {
  const struct whu_lwext4_sector_ops *device_ops;
  void *device_context;
  uint64_t device_sector_count;
  uint64_t start_sector;
  uint64_t sector_count;
  struct whu_lwext4_sector_ops volume_ops;
};

/* All capacities and offsets use 512-byte sectors. The slice must fit wholly
 * within the physical device; the lower callbacks receive absolute sectors. */
int whu_lwext4_sector_slice_init(
    struct whu_lwext4_sector_slice *slice,
    const struct whu_lwext4_sector_ops *device_ops, void *device_context,
    int device_writable, uint64_t device_sector_count, uint64_t start_sector,
    uint64_t slice_sector_count);

#endif
