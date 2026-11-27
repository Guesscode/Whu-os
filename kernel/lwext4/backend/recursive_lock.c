#include "recursive_lock.h"

static void recursive_lock(void *context)
{
  struct whu_lwext4_recursive_lock *lock = context;
  uint64_t cookie = lock->owner_cookie();

  if (lock->depth) {
    if (lock->owner == cookie) {
      lock->depth++;
      return;
    }
  }
  lock->base->lock(lock->base_context);
  lock->owner = cookie;
  lock->depth = 1;
}

static void recursive_unlock(void *context)
{
  struct whu_lwext4_recursive_lock *lock = context;

  if (!lock->depth)
    return;
  if (--lock->depth)
    return;
  lock->owner = 0;
  lock->base->unlock(lock->base_context);
}

static const struct whu_lwext4_sleep_lock_ops recursive_ops = {
  .lock = recursive_lock,
  .unlock = recursive_unlock,
};

int
whu_lwext4_recursive_lock_init(
    struct whu_lwext4_recursive_lock *lock,
    const struct whu_lwext4_sleep_lock_ops *base, void *base_context,
    uint64_t (*owner_cookie)(void))
{
  if (!lock || !base || !base->lock || !base->unlock || !base_context ||
      !owner_cookie)
    return -22;
  lock->base = base;
  lock->base_context = base_context;
  lock->owner_cookie = owner_cookie;
  lock->owner = 0;
  lock->depth = 0;
  return 0;
}

const struct whu_lwext4_sleep_lock_ops *
whu_lwext4_recursive_lock_ops(void)
{
  return &recursive_ops;
}
