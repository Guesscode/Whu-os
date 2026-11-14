#ifndef WHU_LINUX_MMAP_H
#define WHU_LINUX_MMAP_H
#define LINUX_VMAS 32
#define LINUX_BRK_LIMIT (32ULL * 1024 * 1024)
#define LINUX_MAP_LIMIT LINUX_BRK_LIMIT
#define LINUX_MAP_SHARED 1
#define LINUX_MAP_PRIVATE 2
#define LINUX_MAP_ANONYMOUS 0x20
struct file;
struct proc;
struct linux_vma {
  uint64 start, end, offset;
  struct file *file;
  uint prot, flags;
};
uint64 linux_mmap_base(struct proc *);
uint64 linux_mmap(struct proc *, uint64, uint64, uint64, uint64, uint64, uint64);
int linux_munmap(struct proc *, uint64, uint64);
int linux_mprotect(struct proc *, uint64, uint64, uint64);
int linux_mmap_clear(struct proc *, int);
int linux_mmap_fork(struct proc *, struct proc *);
#endif
