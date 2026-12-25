#ifndef WHU_LINUX_MMAP_H
#define WHU_LINUX_MMAP_H
#define LINUX_VMAS 8192
#define LINUX_VMA_CHUNK 64
#define LINUX_VMA_PAGES (LINUX_VMAS / LINUX_VMA_CHUNK)
#define LINUX_BRK_LIMIT (32ULL * 1024 * 1024)
#define LINUX_MAP_LIMIT LINUX_BRK_LIMIT
#define LINUX_RESERVE_LIMIT (128ULL * 1024 * 1024)
#define LINUX_MAP_SHARED 1
#define LINUX_MAP_PRIVATE 2
#define LINUX_MAP_SHARED_VALIDATE 3
#define LINUX_MAP_FIXED 0x10
#define LINUX_MAP_ANONYMOUS 0x20
#define LINUX_MAP_DENYWRITE 0x800 // ignored by Linux; it grants no write denial
#define LINUX_MAP_POPULATE 0x8000
#define LINUX_MAP_NORESERVE 0x4000 // Advisory; allocation still fails honestly on fault/OOM.
#define LINUX_MAP_STACK 0x20000 // Linux advisory no-op; not automatic stack growth.
#define LINUX_MAP_FIXED_NOREPLACE 0x100000
struct file;
struct linux_shm_attachment;
struct linux_memfd_mapping;
struct linux_memfd;
struct ext4_rw_mapping;
struct proc;
struct mm_context;
struct inode;
int linux_mmap_sync_all(void);
struct linux_vma {
  uint64 start, end, offset;
  struct file *file;
  uint prot;
  uint flags:28, fork_flags:2, discarded:1, detached:1;
  struct linux_shm_attachment *shm; // Backing for shared anonymous mmap or SysV shmat.
  struct ext4_rw_mapping *rw_mapping; // Original PRIVATE source range pin.
  struct linux_memfd_mapping *memfd;
};
_Static_assert(sizeof(struct linux_vma) == 64, "VMA layout stays bounded");
// Tables use independent order-0 pages; no physical contiguity is required.
struct linux_vma_table {
  struct linux_vma *page[LINUX_VMA_PAGES];
  uint count, pages; // Sorted, compact intervals; unused capacity owns no references.
  uint dense; // Known to cover [mmap base, last end) without gaps until removal.
};
static inline struct linux_vma *
linux_vma_at(const struct linux_vma_table *table, int slot)
{ return &table->page[slot / LINUX_VMA_CHUNK][slot % LINUX_VMA_CHUNK]; }
int linux_vma_table_alloc(struct linux_vma_table *, uint);
void linux_vma_table_free(struct linux_vma_table *);
void linux_vma_table_zero(struct linux_vma_table *);

enum { SNAPSHOT_NEW = 1, SNAPSHOT_SAME_TAIL = 2 };
const char *linux_pin_private_read(struct proc *, uint64, uint);
int linux_mmap_snapshot_pages(struct proc *, uint64, void **, uint, void *const *, int);
int linux_mmap_deliver_snapshot(struct proc *, uint64, void *, void **, uint, void **, int);
int linux_mmap_exchange_pages(struct proc *, uint64, void **, uint);
uint64 linux_mmap_base(struct proc *);
uint64 linux_mmap(struct proc *, uint64, uint64, uint64, uint64, uint64, uint64);
int linux_munmap(struct proc *, uint64, uint64);
int linux_mprotect(struct proc *, uint64, uint64, uint64);
int linux_madvise(struct proc *, uint64, uint64, int);
int linux_msync(struct proc *, uint64, uint64, uint64);
enum linux_mlock_mode {
  LINUX_MLOCK_IMMEDIATE,
  LINUX_MLOCK_ONFAULT = 1, // The Linux mlock2 flag.
  LINUX_MUNLOCK,
};
int linux_mlock(struct proc *, uint64, uint64, enum linux_mlock_mode);
int linux_mlock_fits(struct mm_context *, uint64, uint64, uint64);
int linux_mlock_add(struct mm_context *, uint64, uint64);
int linux_mlock_overlap(struct mm_context *, uint64, uint64);
void linux_mlock_remove(struct mm_context *, uint64, uint64);
void linux_mlock_clear(struct mm_context *);
int linux_mmap_file_fault(struct proc *, uint64, uint);
int linux_mmap_user_file_fault(struct proc *, uint64, uint);
void linux_mmap_prepare_user(struct proc *, uint64, uint64, uint);
// Flush only; retains every mapping/reference on both success and failure.
int linux_mmap_flush(struct proc *);
// Write back possibly modified native SHARED cache pages for this inode across
// all address spaces. Caller pins the inode; no VM/PT/inode lock may be held.
// Retains mappings and releases temporary cache pins on success and failure.
int linux_mmap_sync_inode(struct inode *);
int linux_mmap_sync_inode_range(struct inode *, uint64, uint64);
// Exec holds the VM transaction and pauses user execution across both calls.
// Prepare retains all mappings and may fail. Commit uses only existing native
// blocks after irreversible peer termination/clear-TID; it cannot return errno.
// Release rechecks copy_seq and drops exactly one live-mm attachment under PT;
// the last owner detaches mappings before unlocking, then drops refs outside PT.
int linux_mmap_exec_prepare(struct proc *);
void linux_mmap_exec_release(struct proc *);
int linux_mmap_clear(struct proc *, int);
int linux_mmap_fork(struct proc *, struct proc *);
// Only discarded anonymous PRIVATE holes can be restored. Caller holds PT;
// this takes no VM transaction or filesystem lock, including for user copies.
uint64 linux_mmap_fault_locked(struct proc *, uint64, uint, int user_fault);
// Fault classification; initial mappings remain eagerly populated.
int linux_mmap_fault_signal(struct proc *, uint64, uint);
uint64 linux_mmap_hole_pages(struct mm_context *);
void linux_mmap_invalidate_memfd(struct mm_context *, struct linux_memfd *,
                                 uint64 first, uint64 end, const char *page);
#endif
