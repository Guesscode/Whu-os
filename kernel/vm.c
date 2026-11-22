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
    if(first<(uint64)erodata)first=(uint64)erodata;
    if(first<end)kvmmap(kpgtbl,first,first,end-first,PTE_R|PTE_W);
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
  if (va >= MAXVA)
    panic("walk");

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
static pte_t *walk_span(pagetable_t root,uint64 va,uint64 *next)
{
  if(va>=MAXVA)panic("walk_span");
  for(int level=PTLEVELS-1;level>0;level--) {
    pte_t pte=root[PX(level,va)];
    if(!(pte&PTE_V)) {
      uint64 span=1UL<<(PGSHIFT+9*level);
      *next=(va| (span-1))+1;return 0;
    }
    if(pte_is_leaf(pte))panic("walk_span: large leaf unsupported");
    root=(void *)pa_to_kva(PTE2PA(pte));
  }
  *next=va+PGSIZE;return &root[PX(0,va)];
}

// Look up a virtual address, return the physical address,
// or 0 if not mapped.
// Can only be used to look up user pages.
uint64
walkaddr(pagetable_t pagetable, uint64 va)
{
  pte_t *pte;
  uint64 pa;

  if (va >= MAXVA)
    return 0;

  pte = walk(pagetable, va, 0);
  if (pte == 0)
    return 0;
  if ((*pte & PTE_V) == 0)
    return 0;
  if (!pte_is_user(*pte))
    return 0;
  if (!pte_is_leaf(*pte) || !(*pte & PTE_R) || (*pte & PTE_NONE))
    return 0;
  pa = PTE2PA(*pte);
  return pa_to_kva(pa); // kernel-accessible alias; never pass this directly to DMA.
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
    if (*pte & PTE_V)
      panic("mappages: remap");
    __atomic_store_n(pte,pte_leaf(kva_to_pa(pa),perm),__ATOMIC_RELEASE);
    if (a == last)
      break;
    a += PGSIZE;
    pa += PGSIZE;
  }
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
  return pagetable;
}

// Remove npages of mappings starting from va. va must be
// page-aligned. It's OK if the mappings don't exist.
// Optionally free the physical memory.
void
uvmunmap(pagetable_t pagetable, uint64 va, uint64 npages, int do_free)
{
  uint64 a;
  pte_t *pte;

  if ((va % PGSIZE) != 0)
    panic("uvmunmap: not aligned");

  struct mm_context *locked=pt_enter(pagetable);
  struct tlb_gather gather;
  tlb_gather_begin(&gather,pagetable);
  if(va>=MAXVA || npages>(MAXVA-va)/PGSIZE)panic("uvmunmap: range");
  uint64 next;
  for (a = va; a < va + npages * PGSIZE; a = next) {
    if ((pte = walk_span(pagetable,a,&next)) == 0) // leaf page table entry allocated?
      continue;
    if ((*pte & PTE_V) == 0) // has physical page been allocated?
      continue;
    uint64 pa = PTE2PA(*pte);
    *pte = 0;
    tlb_gather_add(&gather,a,pa,do_free);
  }
  tlb_gather_finish(&gather);
  pt_leave(locked);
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

// Recursively free page-table pages.
// All leaf mappings must already have been removed.
void
freewalk(pagetable_t pagetable)
{
  // there are 2^9 = 512 PTEs in a page table.
  for (int i = 0; i < 512; i++) {
    pte_t pte = pagetable[i];
    if ((pte & PTE_V) && !pte_is_leaf(pte)) {
      // this PTE points to a lower-level page table.
      uint64 child = PTE2PA(pte);
      freewalk((pagetable_t)pa_to_kva(child));
      pagetable[i] = 0;
    } else if (pte & PTE_V) {
      panic("freewalk: leaf");
    }
  }
  kfree((void *)pagetable);
}

// Detach only empty lower-level tables. Detached pages temporarily form their
// own free list; release them after invalidating any cached table walks. This
// also rolls back mmap's fallible destination hierarchy preallocation.
static int
prune_empty_tables(pagetable_t table, void **retired)
{
  int empty = 1;
  for (int i = 0; i < 512; i++) {
    pte_t entry = table[i];
    if (!(entry & PTE_V)) continue;
    if (!pte_is_leaf(entry)) {
      pagetable_t child = (void *)pa_to_kva(PTE2PA(entry));
      if (prune_empty_tables(child, retired)) {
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
  prune_empty_tables(root, &retired);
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

// Free user memory pages,
// then free page-table pages.
void
uvmfree(pagetable_t pagetable, uint64 sz)
{
  if (sz > 0)
    uvmunmap(pagetable, 0, PGROUNDUP(sz) / PGSIZE, 1);
  freewalk(pagetable);
}

// Given a parent process's page table, copy
// its memory into a child's page table.
// Copies both the page table and the
// physical memory.
// returns 0 on success, -1 on failure.
// frees any allocated pages on failure.
int
uvmcopy(pagetable_t old,pagetable_t new,uint64 sz)
{
  uint64 i=0,next;
  for(;i<sz;i=next) {
    struct mm_context *locked=pt_enter(old);
    pte_t *pte=walk_span(old,i,&next);
    if(!pte || !(*pte&PTE_V)) {pt_leave(locked);continue;}
    uint flags=PTE_FLAGS(*pte);
    char *mem=kalloc();
    if(!mem) {pt_leave(locked);goto err;}
    memmove(mem,(void *)pa_to_kva(PTE2PA(*pte)),PGSIZE);
    pt_leave(locked);
    if(mappages(new,i,PGSIZE,(uint64)mem,flags)) {kfree(mem);goto err;}
  }
  return 0;
err:
  uvmunmap(new,0,i/PGSIZE,1);return -1;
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
  *pte &= ~PTE_U;
  arch_tlb_flush(pagetable,va,PGSIZE);
  pt_leave(locked);
}

// A file fault may wait for disk I/O. Locked callers retain the existing
// non-sleeping copy contract and can prepare their buffers before locking.
static int
copy_file_fault(pagetable_t root,uint64 address,uint access)
{
  if (!intr_get() || !current_mm(root)) return 0;
  return linux_mmap_file_fault(myproc(), address, access) > 0;
}

// Copy from kernel to user.
// Copy len bytes from src to virtual address dstva in a given page table.
// Return 0 on success, -1 on error.
int
copyout(pagetable_t root,uint64 psz,uint64 dst,char *src,uint64 len)
{
  while(len) {
    struct mm_context *locked=pt_enter(root);
    uint64 page=PGROUNDDOWN(dst),pa=walkaddr(root,page);
    if(!pa)pa=vmfault(root,psz,page,0);
    pte_t *pte=pa?walk(root,page,0):0;
    if(!pte || !(*pte&PTE_W)) {
      pt_leave(locked);
      if (copy_file_fault(root, page, 2)) continue;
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

// Copy never waits for the user gate. A file fault snapshots its backing before
// dropping PT for disk I/O and revalidates the address before installation.
int
copyin(pagetable_t root,uint64 psz,char *dst,uint64 src,uint64 len)
{
  while(len) {
    struct mm_context *locked=pt_enter(root);
    uint64 page=PGROUNDDOWN(src),pa=walkaddr(root,page);
    if(!pa)pa=vmfault(root,psz,page,1);
    if(!pa) {
      pt_leave(locked);
      if (copy_file_fault(root, page, 1)) continue;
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
      if (copy_file_fault(root, page, 1)) continue;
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

// allocate and map user memory if process is referencing a page
// that was lazily allocated in sys_sbrk().
// returns 0 if va is invalid or already mapped, or if
// out of physical memory, and physical address if successful.
static uint64
vmfault_locked(pagetable_t pagetable, uint64 psz, uint64 va, uint access)
{
  uint64 mem;
  // Only an explicit anonymous demand-zero VMA hole may fault in for Linux;
  // gaps, ELF/stack guards and file EOF must not gain lazy-sbrk permissions.
  struct proc *p = myproc();
  // The caller may have sampled sz before waiting for the PT lock. A shared
  // sbrk shrink must not be undone by a later lazy fault using that old size.
  if (p && p->mm->root == pagetable) psz = p->mm->sz;
  if (va >= psz) return 0;
  if (p && p->mm->root == pagetable && p->syscall_abi == ABI_LINUX)
    return linux_mmap_fault_locked(p, va, access);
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
    mm_set_resident_pages(p->mm, p->mm->published_resident_pages + 1);
  }
  return mem;
}

uint64
vmfault_access(pagetable_t root,uint64 psz,uint64 va,uint access)
{
  struct mm_context *locked=pt_enter(root);
  uint64 result=vmfault_locked(root,psz,va,access);
  pt_leave(locked);return result;
}

uint64
vmfault(pagetable_t root,uint64 psz,uint64 va,int read)
{ return vmfault_access(root,psz,va,read?1:2); }

int
ismapped(pagetable_t pagetable, uint64 va)
{
  if(va>=MAXVA)return 0;
  struct mm_context *locked=pt_enter(pagetable);
  pte_t *pte=walk(pagetable,va,0);
  int mapped=pte && (*pte&PTE_V);
  pt_leave(locked);return mapped;
}

// The PT lock protects the tree scan against shared-mm mapping changes.
// Observers read published counters, never another CPU's mutable PTEs.
static uint64
user_leaf_pages(pagetable_t table, int level, uint64 base, uint64 limit)
{
  uint64 pages = 0;
  for (uint i = 0; i < 512; i++) {
    pte_t entry = table[i];
    uint64 address = base + ((uint64)i << (PGSHIFT + 9*level));
    if (!(entry & PTE_V) || address >= limit) continue;
    if (pte_is_leaf(entry)) {
      if (pte_is_user(entry) || (entry & PTE_NONE)) pages += 1UL << (9*level);
    } else if (level) {
      pages += user_leaf_pages((pagetable_t)pa_to_kva(PTE2PA(entry)), level-1, address, limit);
    }
  }
  return pages;
}

// A new exec root can prepare this snapshot before its pointer is public.
// Published roots also use this helper after pinning their mm attachment.
void
mm_set_resident_pages(struct mm_context *mm,uint64 pages)
{
  if (!mm_pt_holding(mm)) panic("RSS update without PT lock");
  mm->published_resident_pages = pages;
  if (pages > __atomic_load_n(&mm->peak_resident_pages, __ATOMIC_RELAXED))
    __atomic_store_n(&mm->peak_resident_pages, pages, __ATOMIC_RELAXED);
}

void
mm_publish_vm(struct mm_context *mm,int linux_abi)
{
  mm_pt_lock(mm);
  uint64 limit=linux_abi?SIGTRAMP:TF_BANK_BASE;
  uint64 pages=user_leaf_pages(mm->root,PTLEVELS-1,0,limit);
  uint64 holes=linux_mmap_hole_pages(mm);
  mm->published_vm_bytes=linux_abi?(pages+holes)*PGSIZE:PGROUNDUP(mm->sz);
  mm_set_resident_pages(mm,pages);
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
