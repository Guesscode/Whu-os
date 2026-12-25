#ifndef WHU_LWEXT4_BLOCKDEV_H
#define WHU_LWEXT4_BLOCKDEV_H

#include <stdint.h>
#include <ext4_blockdev.h>

#define WHU_LWEXT4_SECTOR_SIZE 512U
#define WHU_LWEXT4_RETRY_SECTORS 8U
#define WHU_LWEXT4_RETRY_BYTES \
  (WHU_LWEXT4_RETRY_SECTORS * WHU_LWEXT4_SECTOR_SIZE)

/* Device callbacks complete exactly count sectors or return an error. They
 * run in process context and may sleep. The context and callbacks outlive the
 * registered lwext4 device. */
struct whu_lwext4_sector_ops {
  int (*read)(void *context, uint64_t sector, void *buffer, uint32_t count);
  int (*write)(void *context, uint64_t sector, const void *buffer,
               uint32_t count);
  int (*flush)(void *context);
};

struct whu_lwext4_blockdev {
  struct ext4_blockdev device;
  struct ext4_blockdev_iface iface;
  uint8_t physical_buffer[WHU_LWEXT4_RETRY_BYTES];
  uint8_t rmw_data[WHU_LWEXT4_SECTOR_SIZE];
  uint64_t rmw_sector;
  const struct whu_lwext4_sector_ops *ops;
  void *context;
  uint64_t sector_count;
  uint8_t write_error_sticky;
  uint8_t write_error_recovered;
  uint8_t write_error_fatal;
  uint8_t retry_pending;
  uint64_t retry_sector;
  uint32_t retry_count;
  uint8_t retry_buffer[WHU_LWEXT4_RETRY_BYTES];
};

int whu_lwext4_blockdev_init(struct whu_lwext4_blockdev *adapter,
                             const struct whu_lwext4_sector_ops *ops,
                             void *context, uint64_t sector_count);
int whu_lwext4_blockdev_flush(struct whu_lwext4_blockdev *adapter);
/* A failed sector group is retried in a fixed 4 KiB slot. A recovered error is
 * reported once; another unresolved failure while the slot is occupied makes
 * the adapter fail closed until it is reinitialized. */
int whu_lwext4_blockdev_check_write_error(
    struct whu_lwext4_blockdev *adapter);
int whu_lwext4_blockdev_retry_pending(
    struct whu_lwext4_blockdev *adapter);

#endif
