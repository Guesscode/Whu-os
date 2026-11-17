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
#define LINUX_CLONE_PARENT_SETTID 0x00100000UL
#define LINUX_CLONE_DETACHED      0x00400000UL
#define LINUX_CLONE_SYSVSEM       0x00040000UL
#define LINUX_CLONE_THREAD        0x00010000UL
#define LINUX_CLONE_EXIT_SIGNAL_MASK 0x000000ffUL
#define LINUX_WAIT_WCLONE         0x80000000U
#define LINUX_WAIT_WALL            0x40000000U
#define LINUX_CLONE_VM             0x00000100UL
#define LINUX_CLONE_FS             0x00000200UL
#define LINUX_CLONE_FILES          0x00000400UL
#define LINUX_CLONE_SIGHAND        0x00000800UL
#define LINUX_CLONE_SETTLS          0x00080000UL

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
enum group_exec_state { GROUP_EXEC_IDLE, GROUP_EXEC_PREP, GROUP_EXEC_QUIESCE,
                        GROUP_EXEC_COMMIT };

// A task owns this attachment even while being constructed or awaiting reap.
// live_tasks counts published, non-exited tasks; ref also includes zombies.
// Parent relationships still use proc.parent under wait_lock and point at the
// parent group's leader so they remain valid if the creating task exits.
struct task_group {
  int ref;
  int tgid;
  struct proc *leader;
  int live_tasks;
  int exit_event_sent;
  // Lifecycle state is protected by wait_lock, together with parent links.
  int exiting;
  int exit_status;
  int exit_signum;
  int exec_state;
  struct proc *exec_owner;
  int exec_quiesced;
  int exec_retiring;
#ifdef XV6_MMAP_FAULT_COUNT
  uint64 exec_test_barrier;
#endif
  // Protected by wait_lock. Process-directed pending signals stay here until
  // a member can accept them; stop state is accounted across live members.
  uint64 signal_pending;
  struct linux_signal_info signal_info[LINUX_NSIG];
  int stopped_tasks;
  int stop_signum;
  int stop_event_sent;
};
_Static_assert(sizeof(struct task_group) <= PGSIZE, "task group fits one page");

// Signal dispositions have their own lifetime and lock. Fork copies them;
// CLONE_SIGHAND tasks share this object when paired with CLONE_VM.
struct linux_sighand {
  struct spinlock lock;
  int ref;
  struct linux_sigaction action[LINUX_NSIG];
};
_Static_assert(sizeof(struct linux_sighand) <= PGSIZE, "sighand fits one page");

// Descriptor table lifetime is separate from a task. Fork copies it; clone
// may share it with CLONE_FILES.
struct files_context {
  struct spinlock lock;
  int ref;
  uint64 nofile_cur, nofile_max;
  struct file *ofile[NOFILE];
  uchar cloexec[NOFILE];
  uchar reserved[NOFILE]; // Unpublished pipe slots; allocators must skip them.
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
  int exit_signal;      // Linux clone child notification; zero means no signal
  int group_member;     // live_tasks membership, protected by wait_lock
  int exec_quiesce_requested, exec_quiesced, exec_retiring, exec_was_stopped;
  int exec_interrupted_syscall;
  int autoreap;         // nonleader zombie, consumed by scheduler after switch
  int pid;              // User-visible task ID, independent of task_cookie.
  uint64 task_cookie;   // Allocation identity; never changes across exec/yield.
  struct task_group *group;
  uint64 start_clock, vm_bytes, resident_pages; // published process-info snapshot

  // wait_lock must be held when using this:
  struct proc *parent; // Parent process

  // these are private to the process, so p->lock need not be held.
  enum syscall_abi syscall_abi; // 当前用户镜像的系统调用 ABI
  uint64 kstack;               // Virtual address of kernel stack
  uint64 set_child_tid, clear_child_tid; // Linux clone TID addresses; clear/wake pending
  struct files_context *files;
  struct fs_context *fs;
  struct file *exe_file;      // Pinned executed object; independent of its pathname.
  struct linux_signals signals;
  uint64 user_ticks, system_ticks, child_user_ticks, child_system_ticks;
  struct mm_context *mm;
  struct trapframe *trapframe; // data page for trampoline.S
  struct context context;      // swtch() here to run process
  char name[16];               // Process name (debugging)
};

struct exec_clear_tid_snapshot {
  uint64 address;
  uint value;
};

// Use the current task or hold the observed task's lock/lifetime protection.
// The group attachment is immutable after publication until freeproc.
int proc_tid(const struct proc *);
int proc_tgid(const struct proc *);
uint64 proc_task_cookie(const struct proc *);
int proc_group_live_tasks(struct proc *);
int proc_group_exec_requires_dethread(struct proc *);
int proc_group_exec_begin(struct proc *);
int proc_group_exec_quiesce(struct proc *);
int proc_group_exec_wait_quiesced(struct proc *);
#ifdef XV6_MMAP_FAULT_COUNT
int proc_group_exec_test_barrier(struct proc *, int);
#endif
int proc_group_exec_validate(struct proc *);
int proc_group_exec_stage_clear_tids(struct proc *,
    struct exec_clear_tid_snapshot *, int *);
void proc_group_exec_restore_clear_tids(struct proc *,
    struct exec_clear_tid_snapshot *, int);
int proc_group_exec_commit(struct proc *);
int proc_group_exec_wait_retired(struct proc *);
void proc_group_exec_abort(struct proc *);
void proc_group_exec_finish(struct proc *);
void proc_exec_checkpoint(struct proc *);
void proc_group_signal_promote(struct proc *);
uint64 proc_group_signal_pending_mask(struct proc *);
int proc_group_signal_take(struct proc *, uint64, struct linux_signal_info *);
int proc_group_signal_wait_prepare(struct proc *, uint64, void *);
// Acquires wait_lock; locked relationship readers must not call this helper.
int proc_parent_tgid(struct proc *);

// A descriptor lookup pins the open file while the caller may sleep.
// The caller releases the returned reference with fileclose(). Closing a
// descriptor removes its slot first and returns that slot's reference.
// Lock order: files->lock -> ftable.lock for filedup only. Never fileclose
// while holding files->lock: last close may sleep in pipe or inode teardown.
struct file *proc_fdget(struct proc *, int);
struct file *proc_fdtake(struct proc *, int);
struct file *proc_fdtake_cloexec(struct proc *, int);
int proc_fdreserve_pair(struct proc *, int[2]);
void proc_fdrelease_pair(struct proc *, const int[2]);
void proc_fdpublish_pair(struct proc *, const int[2], struct file *, struct file *, int);
int proc_files_exec_prepare(struct proc *, struct files_context **);
// Commit does not sleep; caller releases the returned old table after switching mm.
struct files_context *proc_files_exec_commit(struct proc *, struct files_context *);
void proc_files_exec_discard(struct files_context *);
