/* Declarations for the freestanding port; no hosted allocator is linked. */
#ifndef WHU_LWEXT4_STDLIB_H
#define WHU_LWEXT4_STDLIB_H
#include <stddef.h>
void *ext4_user_malloc(size_t);
void *ext4_user_calloc(size_t, size_t);
void *ext4_user_realloc(void *, size_t);
void ext4_user_free(void *);
void qsort(void *, size_t, size_t, int (*)(const void *, const void *));
#endif
