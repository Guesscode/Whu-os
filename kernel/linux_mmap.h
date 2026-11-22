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
#define LINUX_MAP_FIXED 0x10
#define LINUX_MAP_ANONYMOUS 0x20
#define LINUX_MAP_DENYWRITE 0x800 // ignored by Linux; it grants no write denial
#define LINUX_MAP_NORESERVE 0x4000 // Advisory; allocation still fails honestly on fault/OOM.
#define LINUX_MAP_STACK 0x20000 // Linux advisory no-op; not automatic stack growth.
struct file;
struct linux_shm_attachment;
struct ext4_rw_mapping;
struct proc;
struct mm_context;
struct inode;
int linux_mmap_sync_all(void);
struct linux_vma {
  uint64 start, end, offset;
  struct file *file;
  uint prot;
  uint flags:30, detached:1, discarded:1; // Detached intervals cannot be faulted back in.
  struct linux_shm_attachment *shm; // SysV attachment, independent of an OFD.
  struct ext4_rw_mapping *rw_mapping; // Original writable-ext4 source range pin.
};
_Static_assert(sizeof(struct linux_vma) == 56, "VMA layout stays bounded");
// Tables use independent order-0 pages; no physical contiguity is required.
struct linux_vma_table {
  struct linux_vma *page[LINUX_VMA_PAGES];
  uint count, pages; // Sorted, compact intervals; unused capacity owns no references.
};
static inline struct linux_vma *
linux_vma_at(const struct linux_vma_table *table, int slot)
{ return &table->page[slot / LINUX_VMA_CHUNK][slot % LINUX_VMA_CHUNK]; }
int linux_vma_table_alloc(struct linux_vma_table *, uint);
void linux_vma_table_free(struct linux_vma_table *);
void linux_vma_table_zero(struct linux_vma_table *);

uint64 linux_mmap_base(struct proc *);
uint64 linux_mmap(struct proc *, uint64, uint64, uint64, uint64, uint64, uint64);
int linux_munmap(struct proc *, uint64, uint64);
int linux_mprotect(struct proc *, uint64, uint64, uint64);
int linux_madvise(struct proc *, uint64, uint64, int);
int linux_msync(struct proc *, uint64, uint64, int);
// Flush only; retains every mapping/reference on both success and failure.
int linux_mmap_flush(struct proc *);
// Write back possibly modified native SHARED cache pages for this inode across
// all address spaces. Caller pins the inode; no VM/PT/inode lock may be held.
// Retains mappings and releases temporary cache pins on success and failure.
int linux_mmap_sync_inode(struct inode *);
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
uint64 linux_mmap_fault_locked(struct proc *, uint64, uint);
// Resolves a lazy file page with no PT lock held by the caller. May sleep.
int linux_mmap_file_fault(struct proc *, uint64, uint);
// Prepare file-backed user buffers outside locks. Positive means a file page
// in the range was accessible, zero means there were no file pages to fault.
int linux_mmap_prefault_file(struct proc *, uint64, uint64, uint);
int linux_mmap_file_access_locked(struct proc *, uint64, uint);
// The ext4 mount lock serializes cache lifetime and size changes.
int linux_mmap_ext4_alias(struct mm_context *,struct ext4_rw_mapping *,uint64,int);
// Fault classification for an access that could not be repaired.
int linux_mmap_fault_signal(struct proc *, uint64, uint);
uint64 linux_mmap_hole_pages(struct mm_context *);
#endif
