#include "param.h"
#include "types.h"
#include "memlayout.h"
#include "elf.h"
#include "arch.h"
#include "defs.h"
#include "spinlock.h"
#include "proc.h"
#include "fs.h"
#include "boot/boot.h"
#include "page.h"

// Existing copy APIs also build unpublished exec/fork roots. Only the current
// published mm needs locking; all other roots passed here are caller-private.
static struct mm_context *
current_mm(pagetable_t root)
{
  struct proc *p=myproc();
  return p && p->mm && p->mm->root==root ? p->mm : 0;
}
static struct mm_context *
pt_enter(pagetable_t root)
{
  struct mm_context *mm=current_mm(root);
  if(!mm || mm_pt_holding(mm))return 0;
  mm_pt_lock(mm);return mm;
}
static void pt_leave(struct mm_context *mm) { if(mm)mm_pt_unlock(mm); }

/*
 * the kernel's page table.
 */
pagetable_t kernel_pagetable;

extern char etext[];
#if defined(__riscv)
extern char erodata[];
#endif

extern char trampoline[]; // trampoline.S

// Make a direct-map page table for the kernel.
pagetable_t
kvmmake(void)
{
  pagetable_t kpgtbl;

  kpgtbl = (pagetable_t)kalloc();
  memset(kpgtbl, 0, PGSIZE);
  kernel_pagetable = kpgtbl;

#if defined(__riscv)
  // Device mappings are RISC-V platform resources; LA uses uncached DMW.
  kvmmap(kpgtbl, UART0, UART0, PGSIZE, PTE_R | PTE_W);
  kvmmap(kpgtbl, RTC0, RTC0, PGSIZE, PTE_R | PTE_W);

  // virtio mmio disk interface
  kvmmap(kpgtbl, VIRTIO0, VIRTIO0, PGSIZE, PTE_R | PTE_W);
  kvmmap(kpgtbl, VIRTIO1, VIRTIO1, PGSIZE, PTE_R | PTE_W);

  // PLIC
  kvmmap(kpgtbl, PLIC, PLIC, 0x4000000, PTE_R | PTE_W);

  // map kernel text executable and read-only.
  kvmmap(kpgtbl, KERNBASE, KERNBASE, (uint64)etext - KERNBASE, PTE_R | PTE_X);

  kvmmap(kpgtbl,(uint64)etext,(uint64)etext,(uint64)erodata-(uint64)etext,PTE_R);
  for(uint i=0;i<boot_info.resources.ram_count;i++) {
    uint64 first=boot_info.resources.ram[i].start;
    uint64 end=boot_info.resources.ram[i].end;
    if(first<kva_to_pa((uint64)erodata))first=kva_to_pa((uint64)erodata);
    if(first<end)kvmmap(kpgtbl,pa_to_kva(first),first,end-first,PTE_R|PTE_W);
  }
#endif

  // map the trampoline for trap entry/exit to
  // the highest virtual address in the kernel.
  kvmmap(kpgtbl, TRAMPOLINE, (uint64)trampoline, PGSIZE, PTE_R | PTE_X);

  // allocate and map a kernel stack for each process.
  proc_mapstacks(kpgtbl);

  return kpgtbl;
}

// add a mapping to the kernel page table.
// only used when booting.
// does not flush TLB or enable paging.
void
kvmmap(pagetable_t kpgtbl, uint64 va, uint64 pa, uint64 sz, int perm)
{
  if (mappages(kpgtbl, va, sz, pa, perm) != 0)
    panic("kvmmap");
}

// Initialize the kernel_pagetable, shared by all CPUs.
void
kvminit(void)
{
  kernel_pagetable = kvmmake();
}

// Switch the current CPU's h/w page table register to
// the kernel's page table, and enable paging.
void
kvminithart()
{
  // wait for any previous writes to the page table memory to finish.
  arch_vm_activate(kernel_pagetable);
}

// Return the address of the PTE in page table pagetable
// that corresponds to virtual address va.  If alloc!=0,
// create any required page-table pages.
//
// The risc-v Sv39 scheme has three levels of page-table
// pages. A page-table page contains 512 64-bit PTEs.
// A 64-bit virtual address is split into five fields:
//   39..63 -- must be zero.
//   30..38 -- 9 bits of level-2 index.
//   21..29 -- 9 bits of level-1 index.
//   12..20 -- 9 bits of level-0 index.
//    0..11 -- 12 bits of byte offset within the page.
pte_t *
walk(pagetable_t pagetable, uint64 va, int alloc)
{
  if (va >= MAXVA) {
#if defined(__riscv)
    if (pagetable != kernel_pagetable || va < RV_KERNEL_HALF)
#else
    if (pagetable != kernel_pagetable || va < KSTACK(NPROC - 1) || va >= KSTACK_TOP)
#endif
      panic("walk");
  }

  for (int level = PTLEVELS - 1; level > 0; level--) {
    pte_t *pte = &pagetable[PX(level, va)];
    if (*pte & PTE_V) {
      if(pte_is_leaf(*pte))panic("walk: large leaf unsupported");
      pagetable = (pagetable_t)pa_to_kva(PTE2PA(*pte));
    } else {
      if (!alloc || (pagetable = (pde_t *)kalloc()) == 0)
        return 0;
      memset(pagetable, 0, PGSIZE);
      __atomic_store_n(pte,PA2PTE(kva_to_pa((uint64)pagetable))|PTE_V,__ATOMIC_RELEASE);
    }
  }
  return &pagetable[PX(0, va)];
}

// 在稀疏地址空间中跳过缺失的整个下级树；避免按虚拟空洞逐页扫描。
// The fork walk may coalesce adjacent zero slots under the parent
// PT lock. Bound IRQ-off work to 64 entries at one level. In particular,
// an invalid but nonzero stack reservation must still be inherited.
static inline pte_t *
walk_span_limit(pagetable_t root, uint64 va, uint64 *next, uint64 skip_until)
{
  if (va >= MAXVA) panic("walk_span");
  for (int level = PTLEVELS - 1; ; level--) {
    uint slot = PX(level, va);
    pte_t pte = root[slot];
    if (!level) {
      *next = va + PGSIZE;
      if (!skip_until || pte) return &root[slot];
    } else if (pte & PTE_V) {
      if (pte_is_leaf(pte)) panic("walk_span: large leaf unsupported");
      root = (void *)pa_to_kva(PTE2PA(pte));
      continue;
    }
    uint64 span = 1UL << (PGSHIFT + 9 * level);
    *next = (va | (span - 1)) + 1;
    if (skip_until && !pte) {
      uint last = slot | 63U;
      while (slot < last && *next < skip_until && root[slot + 1] == 0) {
        slot++;
        *next += span;
      }
    }
    return 0;
  }
}

static pte_t *
walk_span(pagetable_t root, uint64 va, uint64 *next)
{
  return walk_span_limit(root, va, next, 0);
}

static inline int
user_readable_pte(pte_t pte)
{
  return (pte & PTE_V) && pte_is_user(pte) && pte_is_leaf(pte) &&
         (pte & PTE_R) && !(pte & PTE_NONE);
}

static pte_t
readable_user_leaf(pagetable_t root, uint64 va)
{
  if (va >= MAXVA)
    return 0;
  pte_t *slot = walk(root, va, 0);
  pte_t pte = slot ? *slot : 0;
  return user_readable_pte(pte) ? pte : 0;
}

// Return the kernel alias of a user page, or zero if it is not readable.
uint64
walkaddr(pagetable_t pagetable, uint64 va)
{
  pte_t pte = readable_user_leaf(pagetable, va);
  return pte ? pa_to_kva(PTE2PA(pte)) : 0;
}

// Create PTEs for virtual addresses starting at va that refer to
// physical addresses starting at pa.
// va and size MUST be page-aligned.
// Returns 0 on success, -1 if walk() couldn't
// allocate a needed page-table page.
int
mappages(pagetable_t pagetable, uint64 va, uint64 size, uint64 pa, int perm)
{
  uint64 a, last;
  pte_t *pte;

  if ((va % PGSIZE) != 0)
    panic("mappages: va not aligned");

  if ((size % PGSIZE) != 0)
    panic("mappages: size not aligned");

  if (size == 0)
    panic("mappages: size");

  struct mm_context *locked=pt_enter(pagetable);
  int result=0;
  a = va;
  last = va + size - PGSIZE;
  for (;;) {
    if ((pte = walk(pagetable, a, 1)) == 0) { result=-1;break; }
    if ((*pte & PTE_V) || pte_is_stack_reservation(*pte))
      panic("mappages: remap");
    __atomic_store_n(pte,pte_leaf(kva_to_pa(pa),perm),__ATOMIC_RELEASE);
    if (a == last)
      break;
    a += PGSIZE;
    pa += PGSIZE;
  }
#if defined(__riscv)
  // The hart may have cached a failed translation, even for a newly
  // populated leaf. Kernel entry no longer implicitly invalidates it.
  struct mm_context *mm = current_mm(pagetable);
  uint64 installed = result ? a - va : size;
  if (mm && installed) tlb_flush_mm_users_locked(mm, va, installed);
#endif
  pt_leave(locked);
  return result;
}

// create an empty user page table.
// returns 0 if out of memory.
pagetable_t
uvmcreate()
{
  pagetable_t pagetable;
  pagetable = (pagetable_t)kalloc();
  if (pagetable == 0)
    return 0;
  memset(pagetable, 0, PGSIZE);
#if defined(__riscv)
  // The kernel half is immutable once the scheduler can create processes.
  memmove(pagetable + 256, kernel_pagetable + 256, PGSIZE / 2);
#endif
  return pagetable;
}

// Remove npages of mappings starting from va. va must be
// page-aligned. It's OK if the mappings don't exist.
// Optionally free the physical memory. Return the number of installed leaves removed.
static uint64
unmap_leaves(pagetable_t pagetable, uint64 va, uint64 npages, int do_free, uint64 *mask)
{
  uint64 a;
  pte_t *pte;

  if ((va % PGSIZE) != 0)
    panic("uvmunmap: not aligned");

  struct mm_context *locked=pt_enter(pagetable);
  struct tlb_gather gather;
  tlb_gather_begin(&gather,pagetable);
  if(va>=MAXVA || npages>(MAXVA-va)/PGSIZE)panic("uvmunmap: range");
  uint64 stop = va + npages * PGSIZE;
  uint64 next, removed = 0;
  for (a = va; a < stop; a = next) {
    pte = walk_span(pagetable, a, &next);
    if (!pte) continue;
    // The caller owns a private root or holds PT throughout. Neither
    // TLB acknowledgement nor page retirement prunes a leaf table.
    // Once a leaf array is found, revisit the tree only at its boundary.
    next = a + (PXMASK + 1 - PX(0, a)) * PGSIZE;
    if (next > stop) next = stop;
    for (; a < next; a += PGSIZE, ++pte) {
      pte_t entry = *pte;
      *pte = 0;
      if (!(entry & PTE_V)) continue;
      if (mask) *mask |= 1UL << ((a - va) / PGSIZE);
      removed++;
      tlb_gather_add(&gather, a, PTE2PA(entry), do_free);
    }
  }
  tlb_gather_finish(&gather);
  pt_leave(locked);
  return removed;
}

uint64
uvmunmap(pagetable_t root, uint64 va, uint64 npages, int do_free)
{
  return unmap_leaves(root, va, npages, do_free, 0);
}

// Report only detached leaves. File-backed frames remain pinned until
// the caller gets the mask after the TLB gather has completed.
uint64
uvmunmap_shared(pagetable_t root, uint64 va, uint64 npages, uint64 *mask)
{
  if (npages > 64 || !mask) panic("uvmunmap_shared: mask");
  *mask = 0;
  return unmap_leaves(root, va, npages, 0, mask);
}

// Populate a private heap in bounded runs. Break each run at the end
// of a leaf table. Preparing zero pages outside PT keeps the IRQ-off
// window independent of the cost of clearing the pages.
static uint64
grow_heap(struct mm_context *mm, uint64 first, uint64 end)
{
  void *pages[32];
  uint64 va = first;
  while (va < end) {
    uint room = PXMASK + 1 - PX(0, va);
    uint count = (PGROUNDUP(end) - va) / PGSIZE;
    if (count > NELEM(pages)) count = NELEM(pages);
    if (count > room) count = room;
    uint got = page_batch_alloc(pages, count, PAGE_ZERO);
    if (got != count) {
      if (got) page_batch_free(pages, got);
      goto rollback;
    }
    mm_pt_lock(mm);
    pte_t *pte = walk(mm->root, va, 1);
    if (!pte) {
      mm_pt_unlock(mm);
      page_batch_free(pages, count);
      goto rollback;
    }
    for (uint i = 0; i < count; ++i) {
      if ((pte[i] & PTE_V) || pte_is_stack_reservation(pte[i]))
        panic("heap remap");
      uint64 pa = kva_to_pa((uint64)pages[i]);
      __atomic_store_n(&pte[i], pte_leaf(pa, PTE_R | PTE_U | PTE_W), __ATOMIC_RELEASE);
    }
#if defined(__riscv)
    // The existing admission check invalidates failed translations,
    // including those that predate a newly allocated directory.
    tlb_flush_mm_users_locked(mm, va, count * PGSIZE);
#endif
    mm_pt_unlock(mm);
    va += count * PGSIZE;
  }
  return end;

rollback:
  uvmdealloc(mm->root, va, first);
  return 0;
}

// Allocate PTEs and physical memory to grow a process from oldsz to
// newsz, which need not be page aligned.  Returns new size or 0 on error.
uint64
uvmalloc(pagetable_t pagetable, uint64 oldsz, uint64 newsz, int xperm)
{
  char *mem;
  uint64 a;

  if (newsz < oldsz)
    return oldsz;

  oldsz = PGROUNDUP(oldsz);
  if (boot_info.cpu_count == 1 && xperm == PTE_W && newsz > oldsz + PGSIZE) {
    struct mm_context *mm = current_mm(pagetable);
    if (mm && mm->linux_brk_min && oldsz == PGROUNDUP(mm->linux_brk) &&
        newsz < SIGTRAMP && newsz - mm->linux_brk_min <= LINUX_BRK_LIMIT &&
        mm_vm_holding(mm) && mm->user_gate &&
        __atomic_load_n(&mm->live, __ATOMIC_ACQUIRE) == 1)
      return grow_heap(mm, oldsz, newsz);
  }
  for (a = oldsz; a < newsz; a += PGSIZE) {
    if (page_alloc(0,PAGE_ZERO,(void **)&mem)) {
      uvmdealloc(pagetable, a, oldsz);
      return 0;
    }
    if (mappages(pagetable, a, PGSIZE, (uint64)mem, PTE_R | PTE_U | xperm) !=
        0) {
      kfree(mem);
      uvmdealloc(pagetable, a, oldsz);
      return 0;
    }
  }
  return newsz;
}

// Build the page-table hierarchy for the bounded exec stack. Reservation
// leaves carry permissions until their data pages are first accessed.
int
uvm_stack_reserve(pagetable_t root, uint64 base, uint64 top)
{
  for (uint64 va = base; va < top; va += PGSIZE) {
    pte_t *pte = walk(root, va, 1);
    if (!pte) return -1;
    if (*pte) panic("stack reservation overlaps leaf");
    *pte = PTE_NONE | PTE_R | PTE_W;
  }
  return 0;
}

static uint64
commit_stack_page(pte_t *pte)
{
  void *page;
  if (page_alloc(0, PAGE_ZERO, &page)) return 0;
  uint perm = *pte & (PTE_R | PTE_W | PTE_X);
  if (perm & PTE_X) arch_icache_sync();
  __atomic_store_n(pte, pte_leaf(kva_to_pa((uint64)page), PTE_U | perm),
                   __ATOMIC_RELEASE);
  return (uint64)page;
}

// For exec only. This root is private until its initial stack is complete.
int
uvm_stack_copyout(pagetable_t root, uint64 top, uint64 dst, char *data, uint64 size)
{
  if (dst > top || size > top - dst) return -1;
  for (uint64 va = dst; va < dst + size; va = PGROUNDDOWN(va) + PGSIZE) {
    pte_t *pte = walk(root, va, 0);
    if (!pte || !(*pte & PTE_W)) return -1;
    if (pte_is_stack_reservation(*pte) && !commit_stack_page(pte)) return -1;
  }
  return copyout(root, top, dst, data, size);
}

// Deallocate user pages to bring the process size from oldsz to
// newsz.  oldsz and newsz need not be page-aligned, nor does newsz
// need to be less than oldsz.  oldsz can be larger than the actual
// process size.  Returns the new process size.
uint64
uvmdealloc(pagetable_t pagetable, uint64 oldsz, uint64 newsz)
{
  if (newsz >= oldsz)
    return oldsz;

  if (PGROUNDUP(newsz) < PGROUNDUP(oldsz)) {
    int npages = (PGROUNDUP(oldsz) - PGROUNDUP(newsz)) / PGSIZE;
    uvmunmap(pagetable, PGROUNDUP(newsz), npages, 1);
  }

  return newsz;
}

// Detached page tables no longer have concurrent readers. Skip a
// group only if all eight entries are invalid, including non-present
// stack reservations. Both the RV half-root and full tables fit.
static inline int
empty_pte_group(const pte_t *p)
{
  return !((p[0] | p[1] | p[2] | p[3] |
            p[4] | p[5] | p[6] | p[7]) & PTE_V);
}

// A detached leaf array is private to this walk. Borrowed leaves were
// removed and their translations invalidated before the descent. Reuse
// the same bounded reference release as the TLB gather, also for COW.
// Keep the temporary array out of the recursive directory frames.
static __attribute__((noinline)) void
free_leaf_table(pagetable_t table, uint64 base, uint64 owned_end)
{
  void *pages[32];
  uint count = 0;
  for (uint i = 0; i <= PXMASK; ++i) {
    if (!(i & 7) && empty_pte_group(table + i)) { i += 7; continue; }
    pte_t entry = table[i];
    if (!(entry & PTE_V)) continue;
    if (base + (uint64)i * PGSIZE >= owned_end || !pte_is_leaf(entry))
      panic("freewalk: unexpected leaf");
    pages[count++] = (void *)pa_to_kva(PTE2PA(entry));
    if (count == NELEM(pages)) {
      page_put_batch(pages, count);
      count = 0;
    }
  }
  if (count) page_put_batch(pages, count);
}

// Traverse a detached hierarchy. Only ordinary leaves below owned_end
// may still be present.
static void
freewalk(pagetable_t pagetable,int level,uint64 base,uint64 owned_end)
{
  if (!level) {
    free_leaf_table(pagetable, base, owned_end);
    kfree((void *)pagetable);
    return;
  }
  int entries = 512;
#if defined(__riscv)
  if (level == PTLEVELS - 1) entries = 256; // shared kernel half
#endif
  for(int i=0;i<entries;i++) {
    if (!(i & 7) && empty_pte_group(pagetable + i)) { i += 7; continue; }
    pte_t pte=pagetable[i];
    if(!(pte&PTE_V))continue;
    uint64 va=base+((uint64)i<<(PGSHIFT+9*level));
    void *page=(void *)pa_to_kva(PTE2PA(pte));
    if (pte_is_leaf(pte)) panic("freewalk: unexpected leaf");
    freewalk(page, level - 1, va, owned_end);
  }
  kfree((void *)pagetable);
}

// Detach only empty lower-level tables. Detached pages temporarily form their
// own free list; release them after invalidating any cached table walks. This
// also rolls back mmap's fallible destination hierarchy preallocation.
static int
prune_empty_tables(pagetable_t table, void **retired, int entries)
{
  int empty = 1;
  for (int i = 0; i < entries; i++) {
    pte_t entry = table[i];
    if (!(entry & PTE_V)) {
      if (pte_is_stack_reservation(entry)) empty = 0;
      continue;
    }
    if (!pte_is_leaf(entry)) {
      pagetable_t child = (void *)pa_to_kva(PTE2PA(entry));
      if (prune_empty_tables(child, retired, 512)) {
        table[i] = 0;
        *(void **)child = *retired;
        *retired = child;
        continue;
      }
    }
    empty = 0;
  }
  return empty;
}

void
uvmprune(pagetable_t root)
{
  struct mm_context *locked=pt_enter(root);
  void *retired = 0;
#if defined(__riscv)
  prune_empty_tables(root, &retired, 256);
#else
  prune_empty_tables(root, &retired, 512);
#endif
  if (!retired) { pt_leave(locked);return; }
  struct proc *p = myproc();
  if (p && p->mm->root == root) tlb_flush_mm_range(p->mm, 0, MAXVA);
  else arch_tlb_flush(root, 0, MAXVA);
  while (retired) {
    void *next = *(void **)retired;
    kfree(retired);
    retired = next;
  }
  pt_leave(locked);
}

void
uvmfree(pagetable_t pagetable)
{
  freewalk(pagetable,PTLEVELS-1,0,0);
}

// Unpublished and permanently detached process roots cannot be entered again.
// Remove borrowed leaves, then acknowledge one global invalidation before
// returning any owned leaf or page-table page to the allocator.
void
uvmfree_final(pagetable_t root,uint64 sz)
{
  uint64 next;
  for(uint64 va=TF_BANK_BASE;va<MAXVA;va=next) {
    pte_t *pte=walk_span(root,va,&next);
    if (!pte) continue;
    // The trapframe bank and trampoline contain borrowed leaves only.
    // Clear up to this table's end without touching the adjacent vDSO.
    uint slots = PXMASK + 1 - PX(0, va);
    if (slots > (MAXVA - va) / PGSIZE) slots = (MAXVA - va) / PGSIZE;
    memset(pte, 0, slots * sizeof(*pte));
    next = va + (uint64)slots * PGSIZE;
  }
  pte_t *stub=walk(root,SIGTRAMP,0);
  if(stub && (*stub&PTE_V) && PTE2PA(*stub)==kva_to_pa(linux_signal_page()))
    *stub=0;
  arch_tlb_flush(root,0,MAXVA);
  freewalk(root,PTLEVELS-1,0,PGROUNDUP(sz));
}

static int
share_ordinary_leaf(struct mm_context *mm, uint64 va, pte_t entry)
{
  if (!(entry & PTE_V) || !pte_is_leaf(entry) || !mm_has_cow_page(mm, va))
    return 0;
  // A resident protected ELF page retains its real permissions. Unlike a
  // PROT_NONE page, the stack guard has neither PTE_U nor PTE_NONE.
  if (va + PGSIZE == mm->linux_stack_min && !pte_is_user(entry) &&
      !(entry & PTE_NONE) && !pte_can_write(entry))
    return 1; // Immutable supervisor guard, retained by both roots.
  if (va < mm->linux_stack_min)
    return pte_is_user(entry) || (entry & PTE_NONE);
  return pte_is_user(entry) && pte_can_write(entry);
}

static uint64
clone_cow_leaves(struct mm_context *mm,pte_t *source,pte_t *child,
                 uint64 va,uint64 sz,int *protected)
{
  // Groups of 32 aligned entries fit in the current leaf table and keep
  // the parent PT lock hold time bounded.
  uint64 end=va+(32-(va/PGSIZE)%32)*PGSIZE;
  for(;va<end && va<sz;va+=PGSIZE,source++,child++) {
    uint64 entry=*source;
    if(!share_ordinary_leaf(mm,va,entry))break;
    if(*child&PTE_V)panic("COW child remap");
    page_get((void *)pa_to_kva(PTE2PA(entry)));
    pte_t inherited=pte_can_write(entry)?pte_as_cow(entry):entry;
    *child=inherited;
    if(inherited!=entry) {
      *source=inherited;
      *protected=1;
    }
  }
  return va;
}

// Inherit ordinary leaves into a private child root while the parent
// user gate is closed. Drop all installed child references on failure.
int
uvmcopy(struct mm_context *mm,pagetable_t new,uint64 sz,int share_private)
{
  pagetable_t old=mm->root;
  int protected=0,error=0;
  uint64 i=0,next;
  for(;i<sz;i=next) {
    // kclone passes the current, VM-locked source with user admission
    // paused and PT unlocked. It cannot be a private construction root.
    // Keep the bounded PT critical sections, without checking ownership
    // and pinning the same current mm again on every group of leaves.
    mm_pt_lock(mm);
    pte_t *pte = walk_span_limit(old, i, &next, boot_info.cpu_count == 1 ? sz : 0);
    if(!pte) {mm_pt_unlock(mm);continue;}
    uint64 entry=*pte;
    if(pte_is_stack_reservation(entry)) {
      pte_t *child=walk(new,i,1);
      if(!child) {mm_pt_unlock(mm);error=-1;break;}
      // Carry stack permissions without allocating data pages. Like COW
      // inheritance, each group stays in this leaf table under the PT lock.
      uint64 end=i+(32-(i/PGSIZE)%32)*PGSIZE;
      for(next=i;next<end && next<sz;next+=PGSIZE,pte++,child++) {
        if(!pte_is_stack_reservation(*pte))break;
        if(*child)panic("stack child remap");
        *child=*pte;
      }
      mm_pt_unlock(mm);
      continue;
    }
    if(!(entry&PTE_V)) {mm_pt_unlock(mm);continue;}
    uint64 pa=PTE2PA(entry);
    if(share_private && share_ordinary_leaf(mm,i,entry)) {
      pte_t *child=walk(new,i,1);
      if(!child) {mm_pt_unlock(mm);error=-1;break;}
      next=clone_cow_leaves(mm,pte,child,i,sz,&protected);
      mm_pt_unlock(mm);
      continue;
    }
    if(pte_is_cow(entry))
      entry=pte_reprotect(entry,(entry & (PTE_R | PTE_X)) | PTE_W);
    char *mem=kalloc();
    if(!mem) {mm_pt_unlock(mm);error=-1;break;}
    memmove(mem,(void *)pa_to_kva(pa),PGSIZE);
    mm_pt_unlock(mm);
    if(mappages(new,i,PGSIZE,(uint64)mem,PTE_FLAGS(entry))) {
      kfree(mem);error=-1;break;
    }
  }
  // Parent user execution remains paused until this acknowledgement.
  if(protected) {
    mm_pt_lock(mm);
    uint64 first=mm_cow_start(mm);
    tlb_flush_mm_users_locked(mm,first,PGROUNDUP(mm->linux_brk)-first);
    mm_pt_unlock(mm);
  }
  if(error)uvmunmap(new,0,i/PGSIZE,1);
  return error;
}

// A failed clone has already dropped its child mappings. Restore only
// writable pages that are exclusively owned when we retake the PT lock.
void
uvm_cow_restore(struct mm_context *mm)
{
  int changed=0;
  mm_pt_lock(mm);
  uint64 first=mm_cow_start(mm),end=PGROUNDUP(mm->linux_brk);
  uint64 next;
  for(uint64 va=first;va<end;va=next) {
    pte_t *pte=walk_span(mm->root,va,&next);
    if(!pte || !(*pte&PTE_V) || !pte_is_cow(*pte))continue;
    if(page_refs((void *)pa_to_kva(PTE2PA(*pte)))!=1)continue;
    *pte=pte_reprotect(*pte,(*pte & (PTE_R | PTE_X)) | PTE_W);
    changed=1;
  }
  if(changed)tlb_flush_mm_users_locked(mm,first,end-first);
  mm_pt_unlock(mm);
}

static int
writable_user_leaf(pte_t pte)
{
  return (pte&PTE_V) && pte_is_user(pte) && pte_is_leaf(pte) &&
         !(pte&PTE_NONE) && pte_can_write(pte);
}

static uint64
cow_writable(pte_t pte)
{ return pte_reprotect(pte,(pte&(PTE_R|PTE_X))|PTE_W); }

// The old mapping remains a live reference until the caller's shootdown.
static void
cow_install_copy(pte_t *pte,uint64 old,uint64 next)
{
  uint64 entry=cow_writable(*pte);
  memmove((void *)next,(void *)old,PGSIZE);
  if(entry&PTE_X)arch_icache_sync();
  *pte=pte_leaf(kva_to_pa(next),PTE_FLAGS(entry));
}

// The PT lock stabilizes the leaf for callers doing an immediate kernel
// write. Other address spaces can drop their references while we copy.
uint64
vm_write_page_locked(struct mm_context *mm,uint64 va,pte_t *pte)
{
  if(!pte || !writable_user_leaf(*pte))return 0;
  uint64 old=pa_to_kva(PTE2PA(*pte));
  if(!pte_is_cow(*pte))return old;
  if(!mm || !mm_pt_holding(mm))panic("COW write without PT lock");
  uint64 next=old;
  if(page_refs((void *)old)>1) {
    next=(uint64)kalloc();
    if(!next)return 0;
    cow_install_copy(pte,old,next);
  } else {
    *pte=cow_writable(*pte);
  }
  tlb_flush_mm_users_locked(mm,PGROUNDDOWN(va),PGSIZE);
  if(next!=old)kfree((void *)old);
  return next;
}

enum { COW_BATCH_PAGES = 32, COW_BATCH_RESERVE = 1024 };

static int
cow_brk_page(struct mm_context *mm, uint64 va)
{
  return va >= mm->linux_brk_min && va < mm->linux_brk;
}

// Two preceding private writable leaves are a hint to look ahead, without
// carrying a predictor across exec, brk changes or task reuse.
static int
cow_has_private_predecessors(struct mm_context *mm,uint64 va)
{
  if(mm->user_gate || __atomic_load_n(&mm->live,__ATOMIC_ACQUIRE)!=1 ||
     va<mm->linux_brk_min+2*PGSIZE)return 0;
  for(uint i=1;i<=2;i++) {
    pte_t *pte=walk(mm->root,va-i*PGSIZE,0);
    if(!pte || !writable_user_leaf(*pte) || pte_is_cow(*pte) ||
       (*pte&PTE_X) || page_refs((void *)pa_to_kva(PTE2PA(*pte)))!=1)return 0;
  }
  return 1;
}

static int
cow_batch_leaf(pte_t *pte)
{
  return pte && writable_user_leaf(*pte) && pte_is_cow(*pte) &&
         !(*pte&PTE_X) && page_refs((void *)pa_to_kva(PTE2PA(*pte)))>1;
}

static uint
cow_batch_count(struct mm_context *mm,uint64 va)
{
  if(!cow_has_private_predecessors(mm,va))return 0;
  uint count=0;
  while(count<COW_BATCH_PAGES && cow_brk_page(mm,va) &&
        cow_batch_leaf(walk(mm->root,va,0))) {
    count++;
    va+=PGSIZE;
  }
  return count;
}

// Called exclusively by a user trap owning the PT lock. No PTE or source
// reference survives the unlock for allocation. Re-read the first leaf and
// each optional leaf under PT before changing it.
static uint64
cow_batch_write_fault(struct mm_context *mm,uint64 va,uint count)
{
  void *new_pages[COW_BATCH_PAGES],*retired[COW_BATCH_PAGES];
  mm_pt_unlock(mm);
  uint obtained=page_batch_alloc_above(new_pages,count,0,COW_BATCH_RESERVE);
  mm_pt_lock(mm);

  pte_t *first=cow_brk_page(mm,va)?walk(mm->root,va,0):0;
  if(!obtained || !first || !writable_user_leaf(*first) || !pte_is_cow(*first) ||
     page_refs((void *)pa_to_kva(PTE2PA(*first)))==1) {
    if(obtained)page_batch_free(new_pages,obtained);
    int shared=first && pte_is_cow(*first);
    uint64 page=vm_write_page_locked(mm,va,first);
    if(page && !shared)arch_tlb_flush_local_all();
    return page;
  }

  // The first reserved page serves the current fault, even if a protection
  // change makes this an executable leaf or prevents the optional copies.
  retired[0]=(void *)pa_to_kva(PTE2PA(*first));
  int lookahead=!(*first&PTE_X) && cow_has_private_predecessors(mm,va);
  cow_install_copy(first,(uint64)retired[0],(uint64)new_pages[0]);
  uint installed=1;
  while(lookahead && installed<obtained) {
    uint64 next=va+installed*PGSIZE;
    if(!cow_brk_page(mm,next))break;
    pte_t *pte=walk(mm->root,next,0);
    if(!cow_batch_leaf(pte))break;
    retired[installed]=(void *)pa_to_kva(PTE2PA(*pte));
    cow_install_copy(pte,(uint64)retired[installed],(uint64)new_pages[installed]);
    installed++;
  }
  tlb_flush_mm_users_locked(mm,va,installed*PGSIZE);
  for(uint i=0;i<installed;i++)kfree(retired[i]);
  if(installed<obtained)page_batch_free(new_pages+installed,obtained-installed);
  return (uint64)new_pages[0];
}

// mark a PTE invalid for user access.
// used by exec for the user stack guard page.
void
uvmclear(pagetable_t pagetable, uint64 va)
{
  pte_t *pte;

  struct mm_context *locked=pt_enter(pagetable);
  pte = walk(pagetable, va, 0);
  if (pte == 0)
    panic("uvmclear");
  // A guard never needs a writable translation, even in supervisor mode.
  // This also lets fork retain the frame without copying its contents.
  *pte &= ~(PTE_U | PTE_W | PTE_D);
  arch_tlb_flush(pagetable,va,PGSIZE);
  pt_leave(locked);
}

static int
copy_file_fault(pagetable_t root, uint64 address, uint access)
{
  if (!intr_get()) return 0;
  struct proc *p = myproc();
  return p && !p->sleep_locks && p->mm->root == root &&
         linux_mmap_file_fault(p, address, access) > 0;
}

static inline int
single_page_span(uint64 address, uint64 len)
{
  return len && len <= PGSIZE - (address & (PGSIZE - 1));
}

// The caller is on the only CPU with interrupts disabled. The returned
// alias is valid only until interrupts are restored. Do not fault or sleep.
char *
vm_resident_span_irqoff(pagetable_t root, uint64 address, uint64 len, int writing)
{
  uint64 offset = address & (PGSIZE - 1);
  if (!single_page_span(address, len)) return 0;
  pte_t pte = readable_user_leaf(root, address);
  if (!pte || (writing && (!(pte & PTE_W) || pte_is_cow(pte)))) return 0;
  return (char *)(pa_to_kva(PTE2PA(pte)) + offset);
}

// Same UP and IRQ-off contract as vm_resident_span_irqoff. Walk once
// within a leaf table. Consecutive virtual pages need not be physically
// adjacent. The caller must discard the entire array on any failure.
int
vm_resident_pages_irqoff(pagetable_t root, uint64 address, uint pages,
                          int writing, char **span)
{
  if (!pages || address >= MAXVA || address % PGSIZE ||
      pages > (MAXVA - address) / PGSIZE || pages > PXMASK + 1 - PX(0, address))
    return 0;
  pte_t *first = walk(root, address, 0);
  if (!first) return 0;
  for (uint i = 0; i < pages; i++) {
    pte_t pte = first[i];
    if (!user_readable_pte(pte) || (writing && (!(pte & PTE_W) || pte_is_cow(pte))))
      return 0;
    span[i] = (char *)pa_to_kva(PTE2PA(pte));
  }
  return 1;
}

static int
copy_single_resident(pagetable_t root, uint64 address, char *kernel, uint64 len, int writing)
{
  if (boot_info.cpu_count != 1 || !single_page_span(address, len)) return 0;
  int enabled = arch_irq_save();
  char *user = vm_resident_span_irqoff(root, address, len, writing);
  if (user) {
    if (writing) {
      memmove(user, kernel, len);
      struct mm_context *mm = current_mm(root);
      if (mm) mm->copy_seq++;
    } else {
      memmove(kernel, user, len);
    }
  }
  if (enabled) intr_on();
  return user != 0;
}

// Copy from kernel to user.
// Copy len bytes from src to virtual address dstva in a given page table.
// Return 0 on success, -1 on error.
int
copyout(pagetable_t root,uint64 psz,uint64 dst,char *src,uint64 len)
{
  if (copy_single_resident(root, dst, src, len, 1)) return 0;
  while(len) {
    struct mm_context *locked=pt_enter(root);
    uint64 page=PGROUNDDOWN(dst),pa=walkaddr(root,page);
    if(!pa)pa=vmfault(root,psz,page,0);
    pte_t *pte=pa?walk(root,page,0):0;
    if(pte && pte_is_cow(*pte))pa=vm_write_page_locked(current_mm(root),page,pte);
    if(!pa || !pte || !(*pte&PTE_W)) {
      pt_leave(locked);
      if(!pte && !pa && copy_file_fault(root,page,2))continue;
      return -1;
    }
    uint64 n=PGSIZE-(dst-page);if(n>len)n=len;
    memmove((void *)(pa+dst-page),src,n);
    struct mm_context *mm=current_mm(root);
    if(mm)mm->copy_seq++;
    pt_leave(locked);
    len-=n;src+=n;dst=page+PGSIZE;
  }
  return 0;
}

// No VM sleep lock or user gate is acquired by a copy. Callers include pipe
// and wait spinlock paths and inode/OFD-locked file operations.
int
copyin(pagetable_t root,uint64 psz,char *dst,uint64 src,uint64 len)
{
  if (copy_single_resident(root, src, dst, len, 0)) return 0;
  while(len) {
    struct mm_context *locked=pt_enter(root);
    uint64 page=PGROUNDDOWN(src),pa=walkaddr(root,page);
    if(!pa)pa=vmfault(root,psz,page,1);
    if(!pa) {
      pt_leave(locked);
      if(copy_file_fault(root,page,1))continue;
      return -1;
    }
    uint64 n=PGSIZE-(src-page);if(n>len)n=len;
    memmove(dst,(void *)(pa+src-page),n);
    pt_leave(locked);
    len-=n;dst+=n;src=page+PGSIZE;
  }
  return 0;
}
int
copyinstr(pagetable_t root,uint64 psz,char *dst,uint64 src,uint64 max)
{
  while(max) {
    struct mm_context *locked=pt_enter(root);
    uint64 page=PGROUNDDOWN(src),pa=walkaddr(root,page);
    if(!pa)pa=vmfault(root,psz,page,1);
    if(!pa) {
      pt_leave(locked);
      if(copy_file_fault(root,page,1))continue;
      return -1;
    }
    uint64 n=PGSIZE-(src-page);if(n>max)n=max;
    const char *from=(void *)(pa+src-page);
    while(n--) {
      char c=*from++;*dst++=c;max--;
      if(!c) {pt_leave(locked);return 0;}
    }
    pt_leave(locked);src=page+PGSIZE;
  }
  return -1;
}

// First access to an exec stack reservation, with the mm PT lock held.
static uint64
stack_fault_locked(struct mm_context *mm, uint64 va, pte_t *pte, uint access)
{
  uint perm = ((access & 1) ? PTE_R : 0) | ((access & 2) ? PTE_W : 0) |
              ((access & 4) ? PTE_X : 0);
  if (!pte || !perm) return 0;
  if (pte_is_stack_reservation(*pte)) {
    if ((*pte & perm) != perm) return 0;
    uint64 page = commit_stack_page(pte);
    if (page) {
      tlb_flush_mm_range(mm, va, PGSIZE);
      mm->published_resident_pages++;
    }
    return page;
  }
  if (!(*pte & PTE_V) || !pte_is_leaf(*pte) || !pte_is_user(*pte) ||
      (*pte & PTE_NONE)) return 0;
  // Another CPU may have installed the requested leaf before we got PT.
  if (access == 2) {
    int shared = pte_is_cow(*pte);
    uint64 page = vm_write_page_locked(mm, va, pte);
    if (page && !shared) arch_tlb_flush_local_all();
    return page;
  }
  if ((*pte & perm) != perm) return 0;
  arch_tlb_flush_local_all();
  return pa_to_kva(PTE2PA(*pte));
}

// allocate and map user memory if process is referencing a page
// that was lazily allocated in sys_sbrk().
// returns 0 if va is invalid or already mapped, or if
// out of physical memory, and physical address if successful.
static uint64
vmfault_locked(pagetable_t pagetable, uint64 psz, uint64 va, uint access, int user_fault)
{
  uint64 mem;
  // Only an explicit anonymous demand-zero VMA hole may fault in for Linux;
  // gaps, ELF/stack guards and file EOF must not gain lazy-sbrk permissions.
  struct proc *p = myproc();
  // The caller may have sampled sz before waiting for the PT lock. A shared
  // sbrk shrink must not be undone by a later lazy fault using that old size.
  if (p && p->mm->root == pagetable) {
    psz=p->mm->sz;
    uint64 page_va=PGROUNDDOWN(va);
    if(p->syscall_abi==ABI_LINUX && mm_has_stack_page(p->mm,page_va))
      return stack_fault_locked(p->mm,page_va,walk(pagetable,page_va,0),access);
    // Ordinary ELF and brk have page-granular permissions.
    // The write helper rejects nonresident pages, guards and true read-only leaves.
    if(p->syscall_abi==ABI_LINUX && access==2 &&
       mm_has_cow_page(p->mm,PGROUNDDOWN(va))) {
      pte_t *pte=walk(pagetable,va,0);
      int shared=pte && pte_is_cow(*pte);
      if(user_fault && shared) {
        uint64 base=PGROUNDDOWN(va);
        uint count=cow_batch_count(p->mm,base);
        if(count>1)return cow_batch_write_fault(p->mm,base,count);
      }
      uint64 page=vm_write_page_locked(p->mm,va,pte);
      if(page && !shared)arch_tlb_flush_local_all();
      return page;
    }
  }
  if (va >= psz) return 0;
  if (p && p->mm->root == pagetable && p->syscall_abi == ABI_LINUX)
    return linux_mmap_fault_locked(p, va, access, user_fault);
  if (access == 4) return 0; // Native lazy sbrk never grants execute access.
  va = PGROUNDDOWN(va);
  if (ismapped(pagetable, va)) {
    return 0;
  }
  mem = (uint64)kalloc();
  if (mem == 0)
    return 0;
  memset((void *)mem, 0, PGSIZE);
  if (mappages(pagetable, va, PGSIZE, mem, PTE_W | PTE_U | PTE_R) != 0) {
    kfree((void *)mem);
    return 0;
  }
  if (p && p->mm->root == pagetable) {
    // vmfault_locked holds this mm's PT lock; all sharers observe one RSS.
    p->mm->published_resident_pages++;
  }
  return mem;
}

uint64
vmfault_access(pagetable_t root,uint64 psz,uint64 va,uint access)
{
  struct mm_context *locked=pt_enter(root);
  uint64 result=vmfault_locked(root,psz,va,access,0);
  pt_leave(locked);return result;
}

uint64
vmfault(pagetable_t root,uint64 psz,uint64 va,int read)
{ return vmfault_access(root,psz,va,read?1:2); }

int
vmfault_user(struct proc *p, uint64 address, uint access)
{
  struct mm_context *mm=p->mm;
  mm_pt_lock(mm);
  uint64 page=vmfault_locked(mm->root,mm->sz,address,access,1);
  mm_pt_unlock(mm);
  if (page) return 1;
  if (p->syscall_abi != ABI_LINUX) return 0;
  intr_on();
  return linux_mmap_user_file_fault(p, address, access);
}

int
ismapped(pagetable_t pagetable, uint64 va)
{
  if(va>=MAXVA)return 0;
  struct mm_context *locked=pt_enter(pagetable);
  pte_t *pte=walk(pagetable,va,0);
  int mapped=pte && (*pte&PTE_V);
  pt_leave(locked);return mapped;
}

// Walk the loader or brk range, skipping holes and preserving logical
// permissions across COW and lazy stack faults.
uint64
vm_next_user_range(struct mm_context *mm, uint64 *start, uint64 limit, uint *prot)
{
  uint64 va = *start;
  int current = -1;
  mm_pt_lock(mm);
  while (va < limit) {
    uint64 next;
    pte_t *leaf = walk_span(mm->root, va, &next);
    pte_t entry = leaf ? *leaf : 0;
    int perm = -1;
    if ((entry & PTE_V && (pte_is_user(entry) || (entry & PTE_NONE))) ||
        pte_is_stack_reservation(entry)) {
      perm = 0;
      if (!(entry & PTE_V) || !(entry & PTE_NONE)) {
        if (entry & PTE_R) perm |= 1;
        if ((entry & PTE_W) || pte_is_cow(entry)) perm |= 2;
        if (entry & PTE_X) perm |= 4;
      }
    }
    if (current >= 0 && current != perm) break;
    if (current < 0 && perm >= 0) {
      current = perm;
      *start = va;
      *prot = perm;
    }
    va = next < limit ? next : limit;
  }
  mm_pt_unlock(mm);
  return current < 0 ? 0 : va;
}

// The PT lock protects the tree scan against shared-mm mapping changes.
// Observers read published counters, never another CPU's mutable PTEs.
static uint64
user_leaf_pages(pagetable_t table, int level, uint64 base, uint64 limit,
                uint64 *stack_holes)
{
  uint64 pages = 0;
  if (base >= limit) return 0;
  // Visit exactly the slots whose first address is below the bound,
  // including the final partially covered subtree.
  uint shift = PGSHIFT + 9*level;
  uint64 needed = 1 + ((limit - 1 - base) >> shift);
  uint count = needed < 512 ? (uint)needed : 512;
  for (uint i = 0; i < count; i++) {
    pte_t entry = table[i];
    if (!(entry & PTE_V)) {
      if (!level && pte_is_stack_reservation(entry)) (*stack_holes)++;
      continue;
    }
    uint64 address = base + ((uint64)i << shift);
    if (pte_is_leaf(entry)) {
      if (pte_is_user(entry) || (entry & PTE_NONE)) pages += 1UL << (9*level);
    } else if (level) {
      pages += user_leaf_pages((pagetable_t)pa_to_kva(PTE2PA(entry)), level-1,
                               address, limit, stack_holes);
    }
  }
  return pages;
}

// A new exec root can prepare this snapshot before its pointer is public.
// Published roots also use this helper after pinning their mm attachment.
void
mm_publish_vm(struct mm_context *mm,int linux_abi)
{
  mm_pt_lock(mm);
  uint64 limit=linux_abi?SIGTRAMP:TF_BANK_BASE;
  // In a stable, single-owner Linux root, sz bounds the entire ELF,
  // reserved stack, brk and all mapped intervals. The high signal and
  // supervisor pages are outside the snapshot. Keep the full bound for
  // shared roots and for in-flight VM changes, including heap growth.
  if (linux_abi && boot_info.cpu_count == 1 && !mm->vm_busy &&
      !mm->user_gate && mm->sz && mm->linux_brk <= mm->sz && mm->sz < limit &&
      __atomic_load_n(&mm->live, __ATOMIC_ACQUIRE) == 1)
    limit = PGROUNDUP(mm->sz);
  uint64 holes=0;
  uint64 pages=user_leaf_pages(mm->root,PTLEVELS-1,0,limit,&holes);
  holes+=linux_mmap_hole_pages(mm);
  mm->published_vm_bytes=linux_abi?(pages+holes)*PGSIZE:PGROUNDUP(mm->sz);
  mm->published_resident_pages=pages;
  mm_pt_unlock(mm);
}
void
proc_publish_vm(struct proc *p)
{
  // Exec changes the pointer under p.lock. Pin before dropping that lock;
  // statistics and the page-table scan never carry a relationship/task lock.
  acquire(&p->lock);
  struct mm_context *mm=p->mm;
  int linux_abi=p->syscall_abi==ABI_LINUX;
  if(mm)mm_get(mm);
  release(&p->lock);
  if(!mm)return;
  mm_publish_vm(mm,linux_abi);
  mm_put(mm);
}
