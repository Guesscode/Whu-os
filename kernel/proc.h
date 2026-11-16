#if defined(__riscv)
#include "arch/riscv/context.h"
#else
#include "arch/loongarch/context.h"
#endif

#include "mm.h"
#include "linux_mmap.h"
#include "linux_signal.h"

#define LINUX_CLONE_CHILD_SETTID  0x01000000UL
#define LINUX_CLONE_CHILD_CLEARTID 0x00200000UL
#define LINUX_CLONE_FS             0x00000200UL
#define LINUX_CLONE_FILES          0x00000400UL

// Per-CPU state.
struct cpu {
  struct proc *proc;      // The process running on this cpu, or null.
  struct context context; // swtch() here to enter scheduler().
  int noff;               // Depth of push_off() nesting.
  int intena;             // Were interrupts enabled before push_off()?
};

extern struct cpu cpus[NCPU];

enum procstate { UNUSED, USED, SLEEPING, RUNNABLE, RUNNING, ZOMBIE, STOPPED };
enum syscall_abi { ABI_XV6, ABI_LINUX };

// Signal dispositions have their own lifetime and lock. Fork copies them;
// future CLONE_SIGHAND tasks may share this object.
struct linux_sighand {
  struct spinlock lock;
  int ref;
  struct linux_sigaction action[LINUX_NSIG];
};
_Static_assert(sizeof(struct linux_sighand) <= PGSIZE, "sighand fits one page");

// Descriptor table lifetime is separate from a task. Fork copies it; clone
// may later share it after the shared-task lifetime rules are in place.
struct files_context {
  struct spinlock lock;
  int ref;
  uint64 nofile_cur, nofile_max;
  struct file *ofile[NOFILE];
  uchar cloexec[NOFILE];
};
_Static_assert(sizeof(struct files_context) <= PGSIZE, "files context fits one page");

struct fs_context {
  struct spinlock lock;
  int ref;
  struct inode *cwd;
  char linux_cwd[MAXPATH];
  int linux_cwd_valid, linux_cwd_backend;
  struct linux_mount *cwd_mount;
  uint64 cwd_fat_entry;
};
_Static_assert(sizeof(struct fs_context) <= PGSIZE, "fs context fits one page");

// Per-process state
struct proc {
  struct spinlock lock;

  // p->lock must be held when using these:
  enum procstate state; // Process state
  void *chan;           // If non-zero, sleeping on chan
  int killed;           // If non-zero, have been killed
  int xstate;           // Exit status to be returned to parent's wait
  int pid;              // Process ID
  uint64 start_clock, vm_bytes, resident_pages; // published process-info snapshot

  // wait_lock must be held when using this:
  struct proc *parent; // Parent process

  // these are private to the process, so p->lock need not be held.
  enum syscall_abi syscall_abi; // 当前用户镜像的系统调用 ABI
  uint64 kstack;               // Virtual address of kernel stack
  uint64 sz;                   // Size of process memory (bytes)
  uint64 linux_brk_min;        // Linux 堆下界；不允许 brk 收缩到栈或镜像
  uint64 linux_brk;            // current break, independent of mmap high-water mark
  uint64 set_child_tid, clear_child_tid; // Linux independent-mm clone lifecycle
  struct files_context *files;
  struct fs_context *fs;
  struct file *exe_file;      // Pinned executed object; independent of its pathname.
  struct linux_signals signals;
  uint64 user_ticks, system_ticks, child_user_ticks, child_system_ticks;
  struct aspace *mm;
  struct linux_vma vma[LINUX_VMAS]; // mmap arena; private to this unshared mm
  pagetable_t pagetable;       // User page table
  struct trapframe *trapframe; // data page for trampoline.S
  struct context context;      // swtch() here to run process
  char name[16];               // Process name (debugging)
};

// A descriptor lookup pins the open file while the caller may sleep.
// The caller releases the returned reference with fileclose(). Closing a
// descriptor removes its slot first and returns that slot's reference.
// Lock order: files->lock -> ftable.lock for filedup only. Never fileclose
// while holding files->lock: last close may sleep in pipe or inode teardown.
struct file *proc_fdget(struct proc *, int);
struct file *proc_fdtake(struct proc *, int);
struct file *proc_fdtake_cloexec(struct proc *, int);
