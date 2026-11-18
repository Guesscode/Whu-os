#ifndef WHU_LWEXT4_ALLOC_H
#define WHU_LWEXT4_ALLOC_H

#include <stddef.h>

#define WHU_LWEXT4_ALLOCATOR_BYTES (512U * 1024U)
#define WHU_LWEXT4_MAX_ALLOCATION (128U * 1024U)

/* Run once during process-context kernel initialization, before any lwext4
 * entry point. Returns 0 on initialization, -1 if already initialized. */
int whu_lwext4_allocator_init(void);

void *ext4_user_malloc(size_t size);
void *ext4_user_calloc(size_t count, size_t size);
void *ext4_user_realloc(void *pointer, size_t size);
void ext4_user_free(void *pointer);

#endif
