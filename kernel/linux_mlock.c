#include "types.h"
#include "arch.h"
#include "spinlock.h"
#include "mm.h"
#include "defs.h"

#define LOCK_BITS_PER_WORD 64
#define LOCK_WORDS ((PGSIZE - 3 * sizeof(uint64)) / sizeof(uint64))
#define LOCK_PAGES (LOCK_WORDS * LOCK_BITS_PER_WORD)

// Sorted by virtual page number. One bitmap page covers a contiguous
// window; removing mappings can split locked ranges without allocating.
struct linux_mlock_chunk {
  struct linux_mlock_chunk *next;
  uint64 first;
  uint64 count;
  uint64 pages[LOCK_WORDS];
};
_Static_assert(sizeof(struct linux_mlock_chunk) == PGSIZE, "mlock bitmap page");

static uint64
first_locked_index(const struct linux_mlock_chunk *chunk, uint64 first)
{
  return first > chunk->first ? first - chunk->first : 0;
}

static uint64
end_locked_index(const struct linux_mlock_chunk *chunk, uint64 end)
{
  uint64 offset = end - chunk->first;
  return offset < LOCK_PAGES ? offset : LOCK_PAGES;
}

// A lower rlimit does not revoke existing locks. New requests must still
// fit the current total, with already locked pages in their range charged once.
int
linux_mlock_fits(struct mm_context *mm, uint64 start, uint64 end, uint64 bytes)
{
  if (!mm_vm_holding(mm)) panic("mlock bitmap without VM transaction");
  uint64 locked = __atomic_load_n(&mm->locked_pages, __ATOMIC_RELAXED);
  uint64 limit = bytes / PGSIZE;
  if (locked > limit) return 0;
  uint64 available = limit - locked;
  uint64 first = start / PGSIZE, last = end / PGSIZE;
  uint64 requested = last - first;
  if (requested <= available) return 1;
  uint64 overlap = requested - available;

  for (struct linux_mlock_chunk *chunk = mm->mlock;
       chunk && chunk->first < last; chunk = chunk->next) {
    uint64 hi = end_locked_index(chunk, last);
    for (uint64 n = first_locked_index(chunk, first); n < hi; n++)
      if ((chunk->pages[n / LOCK_BITS_PER_WORD] & (1UL << (n % LOCK_BITS_PER_WORD))) &&
          --overlap == 0)
        return 1;
  }
  return 0;
}

static void
discard_empty_chunks(struct mm_context *mm)
{
  struct linux_mlock_chunk **slot = &mm->mlock;
  while (*slot) {
    struct linux_mlock_chunk *chunk = *slot;
    if (chunk->count)
      slot = &chunk->next;
    else {
      *slot = chunk->next;
      kfree(chunk);
    }
  }
}

int
linux_mlock_add(struct mm_context *mm, uint64 start, uint64 end)
{
  if (!mm_vm_holding(mm)) panic("mlock bitmap without VM transaction");
  uint64 first = start / PGSIZE, limit = end / PGSIZE;
  if (first == limit) return 0;
  uint64 base = first - first % LOCK_PAGES;
  struct linux_mlock_chunk **slot = &mm->mlock;
  for (; base < limit; base += LOCK_PAGES) {
    while (*slot && (*slot)->first < base)
      slot = &(*slot)->next;
    if (*slot && (*slot)->first == base) continue;
    struct linux_mlock_chunk *chunk = (void *)kalloc();
    if (!chunk) {
      discard_empty_chunks(mm);
      return -11;
    }
    memset(chunk, 0, sizeof(*chunk));
    chunk->first = base;
    chunk->next = *slot;
    *slot = chunk;
  }
  uint64 added = 0;
  for (struct linux_mlock_chunk *chunk = mm->mlock;
       chunk && chunk->first < limit; chunk = chunk->next) {
    uint64 hi = end_locked_index(chunk, limit);
    for (uint64 n = first_locked_index(chunk, first); n < hi; n++) {
      uint64 *word = &chunk->pages[n / LOCK_BITS_PER_WORD];
      uint64 bit = 1UL << (n % LOCK_BITS_PER_WORD);
      if (!(*word & bit)) {
        *word |= bit;
        chunk->count++;
        added++;
      }
    }
  }
  if (added)
    __atomic_add_fetch(&mm->locked_pages, added, __ATOMIC_RELAXED);
  return 0;
}

int
linux_mlock_overlap(struct mm_context *mm, uint64 start, uint64 end)
{
  if (!mm->mlock || start == end) return 0;
  if (!mm_vm_holding(mm)) panic("mlock bitmap without VM transaction");
  uint64 first = start / PGSIZE, limit = end / PGSIZE;
  for (struct linux_mlock_chunk *chunk = mm->mlock;
       chunk && chunk->first < limit; chunk = chunk->next) {
    uint64 hi = end_locked_index(chunk, limit);
    for (uint64 n = first_locked_index(chunk, first); n < hi; n++)
      if (chunk->pages[n / LOCK_BITS_PER_WORD] & (1UL << (n % LOCK_BITS_PER_WORD)))
        return 1;
  }
  return 0;
}

void
linux_mlock_remove(struct mm_context *mm, uint64 start, uint64 end)
{
  if (!mm->mlock || start == end) return;
  if (!mm_vm_holding(mm)) panic("mlock bitmap without VM transaction");
  uint64 first = start / PGSIZE, limit = end / PGSIZE;
  uint64 removed = 0;
  for (struct linux_mlock_chunk *chunk = mm->mlock;
       chunk && chunk->first < limit; chunk = chunk->next) {
    uint64 hi = end_locked_index(chunk, limit);
    for (uint64 n = first_locked_index(chunk, first); n < hi; n++) {
      uint64 *word = &chunk->pages[n / LOCK_BITS_PER_WORD];
      uint64 bit = 1UL << (n % LOCK_BITS_PER_WORD);
      if (*word & bit) {
        *word &= ~bit;
        chunk->count--;
        removed++;
      }
    }
  }
  discard_empty_chunks(mm);
  if (removed)
    __atomic_sub_fetch(&mm->locked_pages, removed, __ATOMIC_RELAXED);
}

void
linux_mlock_clear(struct mm_context *mm)
{
  if (!mm->mlock) return;
  while (mm->mlock) {
    struct linux_mlock_chunk *chunk = mm->mlock;
    mm->mlock = chunk->next;
    kfree(chunk);
  }
  __atomic_store_n(&mm->locked_pages, 0, __ATOMIC_RELAXED);
}
