#include "types.h"
#include "param.h"
#include "arch.h"
#include "memlayout.h"
#include "spinlock.h"
#include "defs.h"
#include "boot/boot.h"
#include "page.h"

// One word per managed page, as in the single-page allocator.
// 1..REF_MAX: order-0 references. High tags identify block heads.
// A zero is an interior page or a head detached during a transition.
// Only kmem.lock can change the free lists. COW may hold its PT lock
// while changing a live reference, so reference operations stay atomic.
#define REF_MAX     0x7fffffffU
#define FREE_HEAD   0x80000000U
#define OWNED_HEAD  0xc0000000U
#define DMA_LIMIT   (1UL << 32)
_Static_assert(PAGE_MAX_ORDER + PGSHIFT < 32, "blocks fit in a DMA32 window");

struct page_range {
  uint64 start, end;
  uint *state;
};

// Free blocks own their list links. No metadata is stored in a live page.
struct run {
  struct run *next;
  struct run **link;
  struct page_range *range;
};

static struct {
  struct spinlock lock;
  struct run *free[PAGE_MAX_ORDER + 1][2]; // below / above 4 GiB
  struct page_range usable[BOOT_MAX_RAM + BOOT_MAX_RESERVED];
  struct page_range *largest;
  uint usable_count;
  struct page_stats stats;
} kmem;

static uint64
block_bytes(uint order)
{
  return (uint64)PGSIZE << order;
}

static uint *
state_at(struct page_range *range, uint64 pa)
{
  return &range->state[(pa - range->start) / PGSIZE];
}

static struct page_range *
find_range(void *page)
{
  uint64 va = (uint64)page, pa = kva_to_pa(va);
  if (!page || (pa & (PGSIZE - 1)) || pa_to_kva(pa) != va) return 0;
  // The usable ranges are immutable after boot. Most order-0 references
  // belong to the interval that also holds the allocator metadata.
  struct page_range *likely = kmem.largest;
  if (likely && pa >= likely->start && pa < likely->end) return likely;
  uint lo = 0, hi = kmem.usable_count;
  while (lo < hi) {
    uint mid = lo + (hi - lo) / 2;
    struct page_range *range = &kmem.usable[mid];
    if (pa < range->start) hi = mid;
    else if (pa >= range->end) lo = mid + 1;
    else return range;
  }
  return 0;
}

// Called during initialization or with kmem.lock held. A naturally
// aligned block at these orders cannot straddle the 4 GiB boundary.
static void
insert_block(struct page_range *range, uint64 pa, uint order)
{
  struct run **head = &kmem.free[order][pa >= DMA_LIMIT];
  struct run *r = (void *)pa_to_kva(pa);
  r->range = range;
  r->next = *head;
  r->link = head;
  if (r->next) r->next->link = &r->next;
  *head = r;
  __atomic_store_n(state_at(range, pa), FREE_HEAD | order, __ATOMIC_RELAXED);
}

static void
remove_block(struct run *r)
{
  *r->link = r->next;
  if (r->next) r->next->link = r->link;
  uint *state = state_at(r->range, kva_to_pa((uint64)r));
  __atomic_store_n(state, 0, __ATOMIC_RELAXED);
}

static void
add_usable(uint64 first, uint64 end)
{
  if (first > ~0UL - (PGSIZE - 1)) return;
  first = PGROUNDUP(first);
  end = PGROUNDDOWN(end);
  if (first >= end) return;
  if (kmem.usable_count == BOOT_MAX_RAM + BOOT_MAX_RESERVED)
    panic("usable memory capacity");
  kmem.usable[kmem.usable_count++] = (struct page_range){first, end, 0};
}

void
kinit(void)
{
  initlock(&kmem.lock, "pages");
  const struct boot_resources *b = &boot_info.resources;
  for (uint i = 0; i < b->ram_count; i++) {
    uint64 cursor = b->ram[i].start, end = b->ram[i].end;
    for (uint j = 0; j < b->reserved_count && cursor < end; j++) {
      uint64 lo = PGROUNDDOWN(b->reserved[j].start);
      if (lo >= end) break;
      if (b->reserved[j].end > ~0UL - (PGSIZE - 1))
        panic("reserved memory overflow");
      uint64 hi = PGROUNDUP(b->reserved[j].end);
      if (hi <= cursor) continue;
      if (lo > cursor) add_usable(cursor, lo);
      cursor = hi;
    }
    add_usable(cursor, end);
  }

  uint64 total = 0, longest = 0;
  struct page_range *metadata = 0;
  for (uint i = 0; i < kmem.usable_count; i++) {
    struct page_range *range = &kmem.usable[i];
    uint64 size = range->end - range->start;
    total += size / PGSIZE;
    if (size > longest) {
      metadata = range;
      longest = size;
    }
  }
  uint64 bytes = PGROUNDUP(total * sizeof(uint));
  if (!metadata || bytes >= longest || total - bytes / PGSIZE < 512)
    panic("insufficient usable RAM");
  uint *state = (void *)pa_to_kva(metadata->start);
  for (uint64 off = 0; off < bytes; off += PGSIZE)
    memset((char *)state + off, 0, PGSIZE);
  metadata->start += bytes;
  kmem.largest = metadata;

  // Decompose each interval independently, aligned to physical address
  // zero rather than to the (possibly unaligned) start of the interval.
  for (uint i = 0; i < kmem.usable_count; i++) {
    struct page_range *range = &kmem.usable[i];
    range->state = state;
    state += (range->end - range->start) / PGSIZE;
    for (uint64 pa = range->start; pa < range->end; ) {
      uint order = PAGE_MAX_ORDER;
      while ((pa & (block_bytes(order) - 1)) || block_bytes(order) > range->end - pa)
        order--;
      insert_block(range, pa, order);
      pa += block_bytes(order);
    }
  }
  kmem.stats.free_pages = kmem.stats.managed_pages = total - bytes / PGSIZE;
}

void
page_get(void *page)
{
  struct page_range *range = find_range(page);
  if (!range) panic("page_get: ownership");
  uint *state = state_at(range, kva_to_pa((uint64)page));
  uint old = __atomic_load_n(state, __ATOMIC_RELAXED);
  do {
    if (!old || old >= REF_MAX) panic("page_get: reference count");
  } while (!__atomic_compare_exchange_n(state, &old, old + 1, 0,
                                        __ATOMIC_RELAXED, __ATOMIC_RELAXED));
}

uint
page_refs(void *page)
{
  struct page_range *range = find_range(page);
  if (!range) panic("page_refs: ownership");
  uint *state = state_at(range, kva_to_pa((uint64)page));
  uint n = __atomic_load_n(state, __ATOMIC_ACQUIRE);
  if (!n || n > REF_MAX) panic("page_refs: no live single page");
  return n;
}

static void
lock_pages(void)
{
  acquire(&kmem.lock);
#ifdef PERF_DIAG
  kmem.stats.global_locks++;
#endif
}

// Take the smallest available block, preferring high memory on ties.
// The right half of each split becomes a separate free block.
static void *
take_locked(uint order, uint flags, uint limit, uint *taken)
{
  struct run *r = 0;
  uint found;
  for (found = order; found <= PAGE_MAX_ORDER; found++) {
    if (!(flags & PAGE_DMA32)) r = kmem.free[found][1];
    if (!r) r = kmem.free[found][0];
    if (r) break;
  }
  if (!r) return 0;
  struct page_range *range = r->range;
  uint64 pa = kva_to_pa((uint64)r);
  remove_block(r);
  // A batch starts at the smallest available order. Repeated page
  // allocations would exhaust its left subtree before touching another
  // list. Skip building that subtree when all its pages are requested.
  if (taken) {
    while (order < found && (2U << order) <= limit) order++;
    *taken = 1U << order;
  }
  while (found > order) {
    found--;
    insert_block(range, pa + block_bytes(found), found);
  }
  uint *state = state_at(range, pa);
  if (taken) {
    for (uint i = 0; i < *taken; i++)
      __atomic_store_n(state + i, 1, __ATOMIC_RELEASE);
  } else {
    __atomic_store_n(state, order ? OWNED_HEAD | order : 1, __ATOMIC_RELEASE);
  }
  kmem.stats.free_pages -= 1UL << order;
#ifdef PERF_DIAG
  kmem.stats.allocations += 1UL << order;
#endif
  return r;
}

static void
prepare_block(void *p, uint order, uint flags)
{
  if (flags & PAGE_ZERO) memset(p, 0, block_bytes(order));
#ifdef PAGE_POISON
  else memset(p, 5, block_bytes(order));
#endif
}

int
page_alloc(uint order, uint flags, void **out)
{
  if (!out || order > PAGE_MAX_ORDER || (flags & ~(PAGE_ZERO | PAGE_DMA32)))
    return -95;
  lock_pages();
  void *block = take_locked(order, flags, 0, 0);
  release(&kmem.lock);
  *out = block;
  if (!block) return -12;
  prepare_block(block, order, flags);
  return 0;
}

// Only a same-order free head within the original usable interval can
// merge. The XOR uses the absolute physical address, never the KVA.
static void
return_locked(struct page_range *range, uint64 pa, uint order)
{
  kmem.stats.free_pages += 1UL << order;
  while (order < PAGE_MAX_ORDER) {
    uint64 size = block_bytes(order);
    uint64 other = pa ^ size;
    if (other < range->start || other > range->end - size) break;
    uint *state = state_at(range, other);
    if (__atomic_load_n(state, __ATOMIC_RELAXED) != (FREE_HEAD | order)) break;
    remove_block((struct run *)pa_to_kva(other));
    if (other < pa) pa = other;
    order++;
  }
  insert_block(range, pa, order);
}

int
page_free(void *p, uint order)
{
  if (order > PAGE_MAX_ORDER) return -22;
  struct page_range *range = find_range(p);
  if (!range) return -22;
  uint64 pa = kva_to_pa((uint64)p);
  uint *state = state_at(range, pa);
  uint old = __atomic_load_n(state, __ATOMIC_RELAXED);
  uint next;
  do {
    if (order) {
      if (old != (OWNED_HEAD | order)) return -22;
      next = 0;
    } else {
      if (!old || old > REF_MAX) return -22;
      next = old - 1;
    }
  } while (!__atomic_compare_exchange_n(state, &old, next, 0,
                                        __ATOMIC_ACQ_REL, __ATOMIC_RELAXED));
  if (next) return 0;
#ifdef PAGE_POISON
  memset(p, 1, block_bytes(order));
#endif
  lock_pages();
  return_locked(range, pa, order);
  release(&kmem.lock);
  return 0;
}

void *kalloc(void)
{ void *p; return page_alloc(0, 0, &p) ? 0 : p; }
void kfree(void *p)
{ if (page_free(p, 0)) panic("kfree: page not owned by allocator"); }

uint
page_batch_alloc_above(void **pages, uint count, uint flags, uint64 reserve)
{
  if (!pages || (flags & ~(PAGE_ZERO | PAGE_DMA32))) return 0;
  uint n = 0;
  lock_pages();
  while (n < count && kmem.stats.free_pages > reserve) {
    uint64 available = kmem.stats.free_pages - reserve;
    uint limit = count - n, taken;
    if (available < limit) limit = available;
    char *base = take_locked(0, flags, limit, &taken);
    if (!base) break;
    for (uint i = 0; i < taken; i++)
      pages[n++] = base + i * PGSIZE;
  }
  release(&kmem.lock);
  for (uint i = 0; i < n; i++) prepare_block(pages[i], 0, flags);
  return n;
}

uint page_batch_alloc(void **pages, uint count, uint flags)
{ return page_batch_alloc_above(pages, count, flags, 0); }

static void
return_batch(void **pages, uint count)
{
  lock_pages();
  for (uint i = 0; i < count; ) {
    struct run *first = pages[i];
    struct page_range *range = first->range;
    uint64 pa = kva_to_pa((uint64)first);
    uint end = i + 1;
    while (end < count) {
      struct run *next = pages[end];
      if (next->range != range ||
          kva_to_pa((uint64)next) != pa + (uint64)(end - i) * PGSIZE)
        break;
      end++;
    }

    // All references in this run have already reached zero. A naturally
    // aligned complete block can only merge with an outside buddy after
    // its last page is returned. Skip inserting and removing the internal
    // buddies, preserving the order of unrelated free-list entries.
    do {
      uint order = 0;
      while (order < PAGE_MAX_ORDER && (2U << order) <= end - i &&
             !(pa & (block_bytes(order + 1) - 1)))
        order++;
      return_locked(range, pa, order);
      pa += block_bytes(order);
      i += 1U << order;
    } while (i < end);
  }
  release(&kmem.lock);
}

void
page_batch_free(void **pages, uint count)
{
  for (uint i = 0; i < count; i++) {
    struct run *r = pages[i];
    struct page_range *range = find_range(r);
    uint expected = 1;
    if (!range || !__atomic_compare_exchange_n(state_at(range, kva_to_pa((uint64)r)),
          &expected, 0, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
      panic("batch free: expected one reference");
#ifdef PAGE_POISON
    memset(r, 1, PGSIZE);
#endif
    // The page is detached: record its range before taking the lock.
    r->range = range;
  }
  return_batch(pages, count);
}

// After TLB acknowledgement each entry owns one order-0 reference.
// A shared frame is still live and must not be used as list storage.
// Compact only the last releases, retaining the existing free order.
void
page_put_batch(void **pages, uint count)
{
  uint retired = 0;
  for (uint i = 0; i < count; i++) {
    struct run *r = pages[i];
    struct page_range *range = find_range(r);
    if (!range) panic("page_put_batch: ownership");
    uint *state = state_at(range, kva_to_pa((uint64)r));
    uint refs = __atomic_load_n(state, __ATOMIC_RELAXED);
    do {
      if (!refs || refs > REF_MAX) panic("page_put_batch: reference count");
    } while (!__atomic_compare_exchange_n(state, &refs, refs - 1, 0,
                                          __ATOMIC_ACQ_REL, __ATOMIC_RELAXED));
    if (refs > 1) continue;
#ifdef PAGE_POISON
    memset(r, 1, PGSIZE);
#endif
    r->range = range;
    pages[retired++] = r;
  }
  if (retired) return_batch(pages, retired);
}

void page_get_stats(struct page_stats *s)
{ acquire(&kmem.lock); *s = kmem.stats; release(&kmem.lock); }
