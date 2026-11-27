#ifndef WHU_LWEXT4_RECURSIVE_LOCK_H
#define WHU_LWEXT4_RECURSIVE_LOCK_H

#include <stdint.h>
#include "volume.h"

/* Wraps a non-recursive sleep lock so the same task may re-enter. lwext4
 * nests the mount lock; A should pass acquiresleep/releasesleep through this
 * adapter with owner_cookie = proc_task_cookie, instead of changing sleeplock. */
struct whu_lwext4_recursive_lock {
  const struct whu_lwext4_sleep_lock_ops *base;
  void *base_context;
  uint64_t (*owner_cookie)(void);
  uint64_t owner;
  uint32_t depth;
};

/* Fills lock and returns the ops to pass to volume_mount*. context for those
 * ops is the recursive_lock itself. owner_cookie must never return 0 while a
 * real task holds the lock. Returns 0 or -EINVAL. */
int whu_lwext4_recursive_lock_init(
    struct whu_lwext4_recursive_lock *lock,
    const struct whu_lwext4_sleep_lock_ops *base, void *base_context,
    uint64_t (*owner_cookie)(void));

/* Stable ops table; lock/unlock take a whu_lwext4_recursive_lock *. */
const struct whu_lwext4_sleep_lock_ops *
whu_lwext4_recursive_lock_ops(void);

#endif
