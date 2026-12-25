#ifndef WHU_LINUX_SIGNAL_H
#define WHU_LINUX_SIGNAL_H

#include "types.h"

struct task_group;

#define LINUX_NSIG 64
#define LINUX_RT_SIGNAL_MIN 34 // 32/33 retain their directed libc semantics.
#define LINUX_SIGKILL 9
#define LINUX_SIGSEGV 11
#define LINUX_SIGPIPE 13
#define LINUX_SIGALRM 14
#define LINUX_SIGVTALRM 26
#define LINUX_SIGPROF 27
#define LINUX_SIGCHLD 17
#define LINUX_SIGCONT 18
#define LINUX_SIGSTOP 19
#define LINUX_SIGXCPU 24
#define LINUX_SIGXFSZ 25
#define LINUX_SIG_DFL 0UL
#define LINUX_SIG_IGN 1UL
#define LINUX_SA_NOCLDSTOP 0x00000001UL
#define LINUX_SA_NOCLDWAIT 0x00000002UL
#define LINUX_SA_SIGINFO 0x00000004UL
#define LINUX_SA_RESTORER 0x04000000UL
#define LINUX_SA_ONSTACK 0x08000000UL
#define LINUX_SA_RESTART 0x10000000UL
#define LINUX_SA_INTERRUPT 0x20000000UL
#define LINUX_SA_NODEFER 0x40000000UL
#define LINUX_SA_RESETHAND 0x80000000UL
#define LINUX_CLD_EXITED 1
#define LINUX_CLD_KILLED 2
#define LINUX_CLD_DUMPED 3
#define LINUX_CLD_STOPPED 5
#define LINUX_CLD_CONTINUED 6
#define LINUX_SI_KERNEL 128
#define LINUX_SI_TKILL (-6)
#define LINUX_SI_TIMER (-2)
#define LINUX_ERESTARTSYS 512
#define LINUX_EQUIESCE 513 // Internal safe-point retry; never a user errno.
#define LINUX_ERESTARTNOHAND 514

// 内核规范化表示；用户 raw24/raw32 的字段顺序不能直接套用此结构。
struct linux_sigaction {
  uint64 handler, flags, restorer, mask;
};

struct linux_signal_info {
  int sender, code, status, error;
  uint uid, charge_slot; // charge_slot is private, never copied into userspace.
  union {
    uint64 address, value;
  };
  uint64 utime, stime;
};

struct linux_sigstack {
  uint64 sp;
  uint flags, padding;
  uint64 size;
};

struct linux_sighand;
struct linux_rt_pending;

// Cross-task access to private pending signals takes p.lock.
struct linux_signals {
  struct linux_sighand *sighand;
  struct linux_rt_pending *rt_pending; // More than one instance of a realtime signal.
  struct linux_signal_info info[LINUX_NSIG];
  uint64 blocked, pending;
  int legacy32;
  int fatal_signum;
  int stop_signum, stop_pending, continued_pending;
  uint64 syscall_a0, syscall_epc;
  int syscall_active;
  uint64 saved_mask;
  int mask_active, restore_mask;
  struct linux_sigstack altstack;
};

struct proc;

void linux_signal_init(void);
uint64 linux_signal_page(void);
int linux_signal_proc_init(struct proc *, struct linux_sighand *);
void linux_signal_proc_destroy(struct proc *);
void linux_signal_fork(struct proc *, struct proc *, uint64 clone_flags);
int linux_signal_exec_prepare(struct proc *, struct linux_sighand **);
void linux_signal_exec_discard(struct linux_sighand *);
void linux_signal_exec(struct proc *, int new_linux_abi, struct linux_sighand *);
struct linux_sigaction linux_signal_disposition(struct proc *, int);

// queue 持目标 proc.lock；CONT 的恢复/父通知调用者还须持 wait_lock。
// 返回 0 或负 errno；CONT 实际恢复时设置 continued_pending。
int linux_signal_queue_locked(struct proc *, int, int, int, int);
int linux_signal_thread_post_locked(struct proc *, int, const struct linux_signal_info *);
// Same existing permission/state checks, without publishing a pending signal.
// Caller holds target proc.lock; STOP callers use this before discarding CONT.
int linux_signal_can_queue_locked(struct proc *, int);
// wait_lock and representative p.lock held. Pending belongs to the group;
// caller wakes all members after enqueue so any eligible task can consume it.
int linux_signal_group_queue_locked(struct proc *, int, int, int, int);
int linux_signal_group_post_locked(struct proc *, int, const struct linux_signal_info *);
int linux_signal_group_timer_queue_locked(struct proc *, int, struct linux_signal_info);
int linux_signal_timer_slot_reserve_locked(struct task_group *);
void linux_signal_timer_slots_release_locked(struct task_group *, uint);
void linux_signal_posix_exec_locked(struct proc *);
void linux_signal_discard_pending(uint64 *, struct linux_signal_info *,
                                  struct linux_rt_pending **, uint64);
// 调用者持 wait_lock；返回是否应自动回收，实际回收由 proc 生命周期负责。
int linux_signal_notify_parent(struct proc *, int, int);
void linux_signal_force(struct proc *, int, int, uint64);
// Complete signal and group work, then leave IRQs disabled for mm admission.
void linux_prepare_user_return(struct proc *);
int linux_signal_pending(struct proc *);
// Only from an admitted single-CPU user trap with IRQs masked.
int linux_signal_user_ready(struct proc *);
// Real killed/deliverable signal wins over an internal safe-point request.
int linux_signal_wait_interrupt(struct proc *);
// Futex retains its queue/deadline across default STOP and internal checkpoints.
// No futex/VM/PT/task/relationship lock may be held by the caller.
int linux_signal_futex_stop(struct proc *);
// 成功登记返回0；真实信号/killed为-EINTR，内部静止为-EQUIESCE；失败不登记chan。
int sleep_prepare_interruptible(void *);

// epc 已越过 syscall 指令，a0 尚未被分派结果覆盖。
void linux_signal_syscall_enter(struct proc *);
int linux_signal_mask_begin(struct proc *, uint64, uint64);
void linux_signal_mask_end(struct proc *, int interrupted);

uint64 sys_linux_rt_sigaction(void);
uint64 sys_linux_rt_sigprocmask(void);
uint64 sys_linux_rt_sigpending(void);
struct file;
struct file_iovec;
uint64 sys_linux_signalfd4(void);
int linux_signalfd_poll(struct file *);
long linux_signalfd_read(struct file *, struct file_iovec **, int, int);
uint64 sys_linux_rt_sigsuspend(void);
uint64 sys_linux_rt_sigtimedwait(void);
uint64 sys_linux_rt_sigqueueinfo(void);
uint64 sys_linux_pidfd_send_signal(void);
uint64 sys_linux_rt_sigreturn(void);
uint64 sys_linux_sigaltstack(void);
uint64 sys_linux_kill(void);
uint64 sys_linux_tkill(void);
uint64 sys_linux_tgkill(void);

// proc.c 提供：stop 完成 wait 事件/父通知并调度；kill 负责 PID/权限选择。
void linux_proc_stop(struct proc *, int);
int linux_kill(int, int);
int linux_tkill(int, int, int);
void linux_reap_ignored_children(struct proc *);
void linux_reap_ignored_children_locked(struct proc *);

#endif
