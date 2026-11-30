#ifndef WHU_PAGE_H
#define WHU_PAGE_H
#define PAGE_ZERO 1U
#define PAGE_DMA32 2U
struct page_stats { uint64 free_pages, allocations, global_locks, cache_hits, managed_pages; };
int page_alloc(uint, uint, void **);
int page_free(void *, uint);
void page_get(void *);
uint page_refs(void *);
uint page_batch_alloc(void **, uint, uint);
uint page_batch_alloc_above(void **, uint, uint, uint64);
void page_batch_free(void **, uint);
void page_get_stats(struct page_stats *);
#endif
