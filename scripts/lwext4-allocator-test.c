#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "kernel/types.h"
#include "kernel/spinlock.h"
#include "kernel/lwext4/backend/alloc.h"

void initlock(struct spinlock *lock, char *name)
{ lock->locked = 0; lock->name = name; lock->cpu = 0; }
void acquire(struct spinlock *lock)
{ while (__atomic_test_and_set(&lock->locked, __ATOMIC_ACQUIRE)) {} }
void release(struct spinlock *lock)
{ __atomic_clear(&lock->locked, __ATOMIC_RELEASE); }

static int check(int condition, const char *name)
{
  if (!condition) {
    fprintf(stderr, "FAIL %s\n", name);
    return 1;
  }
  return 0;
}

int main(void)
{
  unsigned failed = 0;
  void *a, *b, *c, *d;
  failed |= check(whu_lwext4_allocator_init() == 0, "first init succeeds");
  failed |= check(ext4_user_malloc(0) == 0, "zero allocation rejected");
  failed |= check(ext4_user_malloc(WHU_LWEXT4_MAX_ALLOCATION + 1U) == 0,
                  "single allocation limit");
  failed |= check(ext4_user_calloc(SIZE_MAX, 2) == 0, "calloc overflow");
  a = ext4_user_calloc(32, 4);
  failed |= check(a != 0 && ((uintptr_t)a & 15U) == 0, "aligned allocation");
  if (a) {
    const unsigned char *p = a;
    for (unsigned i = 0; i < 128; i++)
      if (p[i]) failed = 1;
  }
  failed |= check(whu_lwext4_allocator_init() != 0,
                  "repeated init preserves existing allocations");
  b = ext4_user_malloc(WHU_LWEXT4_MAX_ALLOCATION);
  c = ext4_user_malloc(WHU_LWEXT4_MAX_ALLOCATION);
  d = ext4_user_malloc(WHU_LWEXT4_MAX_ALLOCATION);
  failed |= check(b != 0 && c != 0 && d != 0, "bounded allocations fit");
  failed |= check(ext4_user_malloc(WHU_LWEXT4_MAX_ALLOCATION) == 0,
                  "arena exhaustion returns null");
  ext4_user_free((unsigned char *)a + 1);
  ext4_user_free(a);
  ext4_user_free(b);
  ext4_user_free(c);
  ext4_user_free(d);
  a = ext4_user_malloc(WHU_LWEXT4_MAX_ALLOCATION);
  failed |= check(a != 0, "coalescing restores free space");
  ext4_user_free(a);
  b = ext4_user_malloc(64);
  memset(b, 0x5a, 64);
  c = ext4_user_realloc(b, 128);
  failed |= check(c != 0 && ((unsigned char *)c)[0] == 0x5a,
                  "realloc preserves payload");
  ext4_user_free(c);
  if (failed) return 1;
  puts("PASS lwext4 bounded allocator and OOM behavior");
  return 0;
}
