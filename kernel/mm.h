#ifndef WHU_MM_H
#define WHU_MM_H
// ASID=0；仅保留当前地址空间同步和批量回收所需接口。
struct aspace {
  int ref; // One owning process until shared-mm clone is enabled.
  pagetable_t root;
  uint64 active, generation, seen[NCPU];
};
struct tlb_gather {
  pagetable_t root;
  uint64 first,end;
  void *retired[32];
  uint count;
};
void aspace_init(struct aspace *,pagetable_t);
void aspace_enter(struct aspace *);
void aspace_leave(struct aspace *);
void tlb_flush_mm_range(struct aspace *,uint64,uint64);
void tlb_gather_begin(struct tlb_gather *,pagetable_t);
void tlb_gather_add(struct tlb_gather *,uint64,uint64,int);
void tlb_gather_finish(struct tlb_gather *);
#endif
