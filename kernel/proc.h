#if defined(__riscv)
#include "arch/riscv/context.h"
#else
#include "arch/loongarch/context.h"
#endif

#include "mm.h"
#include "linux_mmap.h"
#include "linux_signal.h"
#include "linux_gids.h"
#include "linux_cred.h"

#define LINUX_CLONE_CHILD_SETTID  0x01000000UL
#define LINUX_CLONE_CHILD_CLEARTID 0x00200000UL
#define LINUX_CLONE_VM             0x00000100UL
#define LINUX_CLONE_FS             0x00000200UL
#define LINUX_CLONE_FILES          0x00000400UL
#define LINUX_CLONE_SIGHAND        0x00000800UL
#define LINUX_CLONE_VFORK          0x00004000UL
#define LINUX_CLONE_PARENT         0x00008000UL
#define LINUX_CLONE_SETTLS          0x00080000UL
#define LINUX_CLONE_THREAD          0x00010000UL
#define LINUX_CLONE_SYSVSEM         0x00040000UL
#define LINUX_CLONE_PARENT_SETTID   0x00100000UL
#define LINUX_CLONE_DETACHED        0x00400000UL

// Per-CPU state.
struct cpu {
  struct proc *proc;      // The process running on this cpu, or null.
  struct context context; // swtch() here to enter scheduler().
  int noff;               // Depth of push_off() nesting.
  int intena;             // Were interrupts enabled before push_off()?
  int rt_preempted;       // This switch was caused by an RT timer wakeup.
};

extern struct cpu cpus[NCPU];

enum procstate { UNUSED, USED, SLEEPING, RUNNABLE, RUNNING, ZOMBIE, STOPPED };
enum syscall_abi { ABI_XV6, ABI_LINUX };
#define LINUX_STICKY_TIMEOUTS 0x04000000U

struct linux_rlimit64 { uint64 current, maximum; };
struct group_limits {
  struct linux_rlimit64 stack, core, rss, nproc, locks, rtprio, memlock, fsize, nice, sigpending, cpu;
};

enum group_phase { GROUP_RUNNING, GROUP_EXEC_PREPARE, GROUP_EXEC_COMMIT, GROUP_EXITING };
struct linux_cpu_itimer {
  uint64 remaining, interval, initial_charge_skip;
};
struct linux_posix_timers;
// Relationship/state fields use wait_lock. Signal pending has its own inner
// lock, ordered wait_lock -> task lock -> sig_lock -> sighand lock.
struct task_group {
  int ref, tgid;
  int pgid, sid; // wait_lock; inherited by fork, retained by exec
  int did_exec; // wait_lock; a parent can only change a child's PGID before exec
  int child_subreaper; // wait_lock; retained by exec, cleared for a new group
  enum group_phase phase;
  uint64 epoch, exec_owner_cookie;
  uint64 vfork_cookie; // Initial child's task cookie until it detaches its mm.
  struct proc *anchor;
  uint64 anchor_cookie;
  struct task_group *parent; // borrowed; reparent before the parent is reaped
  uint64 parent_creator; // Cookie of the parent thread at fork.
  uint live, preparing, draining, stopped;
  uint channel_waiters; // wait_lock, sleepers on this exact group pointer
  int exit_kind, exit_status, fatal_signum, zombie, notified;
  int pidfd_events; // Published atomically for poll without wait_lock.
  int stop_signum, stop_pending, continued_pending, stop_requested, stop_notified;
  uint64 start_clock, user_ticks, system_ticks, child_user_ticks, child_system_ticks;
  uint64 retired_runtime; // Dispatched hardware ticks of retired members.
  uint64 stat_user, stat_system, stat_child_user, stat_child_system; // Hardware ticks.
  struct group_limits limits; // Shared by threads, protected by wait_lock.
  // ITIMER_REAL uses wait_lock. An expired periodic timer keeps its phase
  // until the process dequeues SIGALRM and the timer can be queued again.
  struct task_group *alarm_next;
  uint64 alarm_deadline, alarm_interval;
  int alarm_armed;
  struct linux_cpu_itimer cpu_itimer[2]; // ITIMER_VIRTUAL and ITIMER_PROF.
  uint cpu_itimer_active; // Published atomically for the timer interrupt.
  struct linux_posix_timers *posix_timers;
  uint posix_timer_nextid, posix_cpu_active;
  struct spinlock sig_lock;
  uint64 signal_generation; // A pending signal may make a signalfd readable.
  uint64 pending;
  struct linux_rt_pending *rt_pending;
  struct linux_signal_info info[LINUX_NSIG];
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
  uint record_count;  // POSIX byte-range locks owned by this table.
  uint64 nofile_cur, nofile_max;
  struct file *ofile[NOFILE];
  // Under lock, a set bit pins the classification of an installed
  // ordinary descriptor. Clear it on detach or replacement.
  uint64 always_ready[(NOFILE + 63) / 64];
  uchar cloexec[NOFILE];
  uchar reserved[NOFILE]; // Unpublished pipe slots; allocators must skip them.
};
_Static_assert(sizeof(struct files_context) <= PGSIZE, "files context fits one page");

enum linux_cwd_backend {
  CWD_NATIVE, CWD_PROC, CWD_FAT, CWD_EXT4_RW, CWD_EXT4_RO,
};

struct fs_context {
  struct spinlock lock;
  int ref;
  uint umask; // Low nine creation-mask bits, shared with CLONE_FS.
  struct inode *cwd;
  char linux_cwd[MAXPATH];
  int linux_cwd_valid, linux_cwd_backend;
  // A zero inode while backend 3 is selected means the p3 cwd lost its name.
  uint cwd_ext4_ino;
  struct ext4_rw_mount *cwd_rw_mount;
  struct linux_mount *cwd_mount;
  uint64 cwd_fat_entry;
};
_Static_assert(sizeof(struct fs_context) <= PGSIZE, "fs context fits one page");

// One interrupted kernel wait retains its original deadline/private input.
// This state is never inherited by clone and owns buffer until wait reset.
struct linux_wait_restart {
  int active,nr,timed,mask_installed;
  uint64 start,wanted;
  long sec,nsec;
  void *buffer;
};

// Per-process state
struct proc {
  uint sleep_locks; // Owned only by this task. A locked user copy cannot read a file page.
  struct spinlock lock;

  // p->lock must be held when using these:
  enum procstate state; // Process state
  int fifo_priority;    // Zero selects the ordinary scheduler.
  int sched_policy;     // Linux policy. FIFO and RR use the same priority queue.
  int sched_reset_on_fork;
  int nice_value;       // Linux per-task CPU priority, including for sibling threads.
  uint64 fifo_order;    // Queue order within a priority; also retained on preemption.
  uint64 sched_vruntime;
  uint64 sched_runtime, sched_started; // Hardware ticks spent in dispatched slices.
  // A self observer switches from periodic samples to user boundary times.
  // These published counters cover the prefix ending at stat.base.
  struct { uint64 user, system, base; int active; } stat;
  uint sched_weight;
  uint64 timer_slack_ns, default_timer_slack_ns;
  struct linux_perf_event *perf_events; // Task lock protects attached counting events.
  uint64 perf_runtime, perf_start;
  void *chan;           // If non-zero, sleeping on chan
  int killed;           // If non-zero, have been killed
  int xstate;           // Exit status to be returned to parent's wait
  int pid;              // User-visible task ID, independent of task_cookie.
  ushort io_priority;   // Per-task Linux ioprio, in userspace's encoding.
  uint64 task_cookie;   // Allocation identity; never changes across exec/yield.
  struct task_group *group;
  uint64 start_clock;
  struct linux_gids gids; // Current task writes under p->lock for procfs readers.
  struct linux_uids uids;
  struct linux_caps caps;
  int parent_death_signal;

  // Constructor/retirement and exec ownership use wait_lock, then p->lock.
  struct task_group *clone_source;
  struct task_group *vfork_child; // Reference owned by the waiting creator.
  uint64 clone_epoch;
  struct proc *parent_death_next;
  uint64 watched_parent;
  int parent_death_watching;
  int constructing, exiting, retired;
  // exec_interrupt requests a resource-safe checkpoint for exec or group stop.
  int exec_interrupt, exec_parked, exec_die, exec_restore_stopped, group_stopped;
  struct linux_wait_restart wait_restart;
  struct linux_sem_undo *sem_undo;

  // these are private to the process, so p->lock need not be held.
  enum syscall_abi syscall_abi; // 当前用户镜像的系统调用 ABI
  uint personality;     // Linux execution domain and per-task ABI flags.
  uint64 kstack;               // Virtual address of kernel stack
  uint64 set_child_tid, clear_child_tid; // Linux clone TID addresses; clear/wake pending
  uint64 robust_head; // Per-task LP64 user list; p.lock protects registration/query.
  struct linux_groups *supplementary_groups; // Immutable list, private reference.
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

struct linux_cpu_usage {
  uint64 user;
  uint64 system;
};

struct linux_wait_info {
  int pid;
  uint uid;
  int code;
  int status;
};

enum { LINUX_RUSAGE_CHILDREN = -1, LINUX_RUSAGE_SELF, LINUX_RUSAGE_THREAD };

// Use the current task or hold the observed task's lock/lifetime protection.
// The group attachment remains stable through construction and retirement.
int proc_tid(const struct proc *);
int proc_signal_queue_info(int, int, const struct linux_signal_info *);
int proc_signal_pidfd(struct task_group *, int, const struct linux_signal_info *);
int proc_tgid(const struct proc *);
uint64 proc_task_cookie(const struct proc *);
uint64 proc_trapframe_va(const struct proc *);
void proc_user_checkpoint(void);
struct proc *proc_parent_anchor_locked(struct proc *);
void proc_group_wake_locked(struct task_group *);
struct task_group *linux_pidfd_get_group(int);
int linux_pidfd_poll(struct task_group *);
void linux_pidfd_close(struct task_group *);
int proc_group_timer_locked(struct task_group *, int);
int proc_group_timer_event_locked(struct task_group *, int, struct linux_signal_info, int *);
void proc_group_cpu_ticks_locked(struct task_group *, struct linux_cpu_usage *);
int proc_thread_cpu_time(int, struct linux_cpu_usage *, uint64 *);
uint64 proc_sched_runtime(struct proc *);
void proc_times(long [4]);
void proc_stat_track(void);
uint64 proc_group_sched_runtime_locked(struct task_group *);
void proc_group_kick(void);
void proc_signal_lock(void);
void proc_signal_unlock(void);
// Relationship lock held; no task/sighand/group-signal lock held by caller.
void proc_signal_discard_locked(struct task_group *,uint64);
void linux_reap_ignored_children_locked(struct proc *);
int proc_group_exec_prepare(struct proc *);
void proc_group_exec_abort(struct proc *);
int proc_group_exec_commit(struct proc *);
void proc_group_exec_finish(struct proc *);
void proc_vfork_exec(struct proc *);
void proc_exit_group(int, int) __attribute__((noreturn));
int proc_slots_pressure(void);
int linux_tkill(int, int, int);
// Acquires wait_lock; locked relationship readers must not call this helper.
int proc_parent_tgid(struct proc *);
int proc_new_session(void);
int proc_setpgid(int pid, int pgid);
int proc_get_group_id(int pid, int session);
enum { SCHED_OTHER = 0, SCHED_FIFO = 1, SCHED_RR = 2, SCHED_BATCH = 3,
       SCHED_IDLE = 5, SCHED_DEADLINE = 6, SCHED_EXT = 7 };
enum { KEEP_SCHED_POLICY = -1, SCHED_RESET_ON_FORK = 0x40000000 };
int proc_sched_priority(int tid);
int proc_sched_affinity_access(int tid);
int proc_sched_policy(int tid);
int proc_sched_policy_flags(int tid);
int proc_sched_set_priority(int tid, int priority, int policy, int reset_on_fork);
uint64 proc_sched_quantum_ns(void);
void proc_sched_timer_yield(void);
void proc_sched_user_preempt(void);
void proc_sched_rotate(void);
int proc_sched_preempt(void);
void proc_make_runnable_locked(struct proc *);
int sleep_interruptible_on(void *, struct spinlock *);
void proc_wake_on(struct proc *, void *);

// A descriptor lookup pins the open file while the caller may sleep.
// The caller releases the returned reference with fileclose(). Closing a
// descriptor removes its slot first and returns that slot's reference.
// Lock order: files->lock -> ftable.lock for filedup only. Never fileclose
// while holding files->lock: last close may sleep in pipe or inode teardown.
struct file *proc_fdget(struct proc *, int);
struct file *proc_fdget_any(struct proc *, int);
struct file *proc_fdget_cloexec(struct proc *, int, int *);
struct file *proc_fdtake(struct proc *, int);
int proc_fdtake_cloexec(struct proc *, struct file **);
int proc_fdreserve_pair(struct proc *, int[2]);
void proc_fdrelease_pair(struct proc *, const int[2]);
void proc_fdpublish_pair(struct proc *, const int[2], struct file *, struct file *, int);
int proc_fd_close_range(struct proc *, uint, uint, int, int);
int proc_files_exec_prepare(struct proc *, struct files_context **);
// Commit does not sleep; caller releases the returned old table after switching mm.
struct files_context *proc_files_exec_commit(struct proc *, struct files_context *);
void proc_files_exec_discard(struct files_context *);
