#include "alloc.h"
#include "types.h"
#include "spinlock.h"
#include <stdint.h>
#include <string.h>

extern void initlock(struct spinlock *, char *);
extern void acquire(struct spinlock *);
extern void release(struct spinlock *);

#define ALIGNMENT 16U
#define ALIGN_UP(n) (((n) + ALIGNMENT - 1U) & ~(ALIGNMENT - 1U))

struct __attribute__((aligned(16))) allocation {
  size_t size;
  size_t capacity;
  struct allocation *next;
  uint32_t used;
};

union __attribute__((aligned(16))) arena_storage {
  uint64_t align;
  unsigned char bytes[WHU_LWEXT4_ALLOCATOR_BYTES];
};

static union arena_storage arena;
static struct allocation *blocks;
static struct spinlock allocator_lock;
static int initialized;

int
whu_lwext4_allocator_init(void)
{
  if (initialized)
    return -1;
  initlock(&allocator_lock, "lwext4 alloc");
  blocks = (struct allocation *)arena.bytes;
  blocks->size = 0;
  blocks->capacity = sizeof(arena.bytes) - ALIGN_UP(sizeof(*blocks));
  blocks->next = 0;
  blocks->used = 0;
  initialized = 1;
  return 0;
}

void *
ext4_user_malloc(size_t size)
{
  struct allocation *block;
  size_t aligned;
  void *result = 0;

  if (!initialized || !size || size > WHU_LWEXT4_MAX_ALLOCATION ||
      size > SIZE_MAX - (ALIGNMENT - 1U))
    return 0;
  aligned = ALIGN_UP(size);
  acquire(&allocator_lock);
  for (block = blocks; block; block = block->next) {
    if (block->used || block->capacity < aligned)
      continue;
    if (block->capacity >= aligned + ALIGN_UP(sizeof(*block)) + ALIGNMENT) {
      struct allocation *split = (struct allocation *)
        ((unsigned char *)(block + 1) + aligned);
      split->size = 0;
      split->capacity = block->capacity - aligned - ALIGN_UP(sizeof(*split));
      split->next = block->next;
      split->used = 0;
      block->next = split;
      block->capacity = aligned;
    }
    block->size = size;
    block->used = 1;
    result = block + 1;
    break;
  }
  release(&allocator_lock);
  return result;
}

void *
ext4_user_calloc(size_t count, size_t size)
{
  void *result;
  if (!count || !size || count > SIZE_MAX / size)
    return 0;
  result = ext4_user_malloc(count * size);
  if (result)
    memset(result, 0, count * size);
  return result;
}

void
ext4_user_free(void *pointer)
{
  struct allocation *block, *previous = 0;
  if (!initialized || !pointer)
    return;
  acquire(&allocator_lock);
  for (block = blocks; block; previous = block, block = block->next) {
    if ((void *)(block + 1) == pointer)
      break;
  }
  if (block && block->used) {
    block->used = 0;
    if (block->next && !block->next->used) {
      block->capacity += ALIGN_UP(sizeof(*block->next)) + block->next->capacity;
      block->next = block->next->next;
    }
    if (previous && !previous->used) {
      previous->capacity += ALIGN_UP(sizeof(*block)) + block->capacity;
      previous->next = block->next;
    }
  }
  release(&allocator_lock);
}

void *
ext4_user_realloc(void *pointer, size_t size)
{
  struct allocation *block;
  size_t old_size = 0;
  void *replacement;
  if (!pointer)
    return ext4_user_malloc(size);
  if (!size) {
    ext4_user_free(pointer);
    return 0;
  }
  if (!initialized || size > WHU_LWEXT4_MAX_ALLOCATION)
    return 0;
  acquire(&allocator_lock);
  for (block = blocks; block; block = block->next)
    if ((void *)(block + 1) == pointer && block->used) {
      old_size = block->size;
      break;
    }
  release(&allocator_lock);
  if (!old_size)
    return 0;
  replacement = ext4_user_malloc(size);
  if (!replacement)
    return 0;
  memcpy(replacement, pointer, old_size < size ? old_size : size);
  ext4_user_free(pointer);
  return replacement;
}
