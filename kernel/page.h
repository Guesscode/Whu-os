#ifndef WHU_PAGE_H
#define WHU_PAGE_H
#define PAGE_ZERO 1U
#define PAGE_DMA32 2U
#define PAGE_MAX_ORDER 10U
// page_alloc(n) returns 2^n contiguous pages, naturally aligned in PA.
// A higher-order block has one owner. Free only its head at the same order.
// References, kfree and both batch interfaces operate on order-0 pages.
struct page_stats { uint64 free_pages, allocations, global_locks, cache_hits, managed_pages; };
int page_alloc(uint, uint, void **);
int page_free(void *, uint);
void page_get(void *);
uint page_refs(void *);
uint page_batch_alloc(void **, uint, uint);
uint page_batch_alloc_above(void **, uint, uint, uint64);
void page_batch_free(void **, uint);
// Consume the array, dropping one order-0 reference per entry.
void page_put_batch(void **, uint);
void page_get_stats(struct page_stats *);
#endif
