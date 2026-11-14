#if defined(__riscv)
#include "arch/riscv/context.h"
#else
#include "arch/loongarch/context.h"
#endif

#include "mm.h"
#include "linux_mmap.h"

// Per-CPU state.
struct cpu {
  struct proc *proc;      // The process running on this cpu, or null.
  struct context context; // swtch() here to enter scheduler().
  int noff;               // Depth of push_off() nesting.
  int intena;             // Were interrupts enabled before push_off()?
};

extern struct cpu cpus[NCPU];

enum procstate { UNUSED, USED, SLEEPING, RUNNABLE, RUNNING, ZOMBIE };
enum syscall_abi { ABI_XV6, ABI_LINUX };

// Per-process state
struct proc {
  struct spinlock lock;

  // p->lock must be held when using these:
  enum procstate state; // Process state
  void *chan;           // If non-zero, sleeping on chan
  int killed;           // If non-zero, have been killed
  int xstate;           // Exit status to be returned to parent's wait
  int pid;              // Process ID

  // wait_lock must be held when using this:
  struct proc *parent; // Parent process

  // these are private to the process, so p->lock need not be held.
  enum syscall_abi syscall_abi; // 当前用户镜像的系统调用 ABI
  uint64 kstack;               // Virtual address of kernel stack
  uint64 sz;                   // Size of process memory (bytes)
  uint64 linux_brk_min;        // Linux 堆下界；不允许 brk 收缩到栈或镜像
  uint64 linux_brk;            // current break, independent of mmap high-water mark
  char linux_cwd[MAXPATH];     // Linux virtual filesystem working directory
  uint64 user_ticks, system_ticks, child_user_ticks, child_system_ticks;
  struct aspace mm;
  struct linux_vma vma[LINUX_VMAS]; // mmap arena; private to this unshared mm
  pagetable_t pagetable;       // User page table
  struct trapframe *trapframe; // data page for trampoline.S
  struct context context;      // swtch() here to run process
  struct file *ofile[NOFILE];  // Open files
  struct inode *cwd;           // Current directory
  char name[16];               // Process name (debugging)
};
