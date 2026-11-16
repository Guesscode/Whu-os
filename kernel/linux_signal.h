#ifndef WHU_LINUX_SIGNAL_H
#define WHU_LINUX_SIGNAL_H

#include "types.h"

#define LINUX_NSIG 64
#define LINUX_SIGKILL 9
#define LINUX_SIGSEGV 11
#define LINUX_SIGPIPE 13
#define LINUX_SIGCHLD 17
#define LINUX_SIGCONT 18
#define LINUX_SIGSTOP 19
#define LINUX_SIG_DFL 0UL
#define LINUX_SIG_IGN 1UL
#define LINUX_SA_NOCLDSTOP 0x00000001UL
#define LINUX_SA_NOCLDWAIT 0x00000002UL
#define LINUX_SA_SIGINFO 0x00000004UL
#define LINUX_SA_RESTORER 0x04000000UL
#define LINUX_SA_ONSTACK 0x08000000UL
#define LINUX_SA_RESTART 0x10000000UL
#define LINUX_SA_NODEFER 0x40000000UL
#define LINUX_SA_RESETHAND 0x80000000UL
#define LINUX_CLD_EXITED 1
#define LINUX_CLD_KILLED 2
#define LINUX_CLD_DUMPED 3
#define LINUX_CLD_STOPPED 5
#define LINUX_CLD_CONTINUED 6
#define LINUX_ERESTARTSYS 512
#define LINUX_ERESTARTNOHAND 514

// 内核规范化表示；用户 raw24/raw32 的字段顺序不能直接套用此结构。
struct linux_sigaction {
  uint64 handler, flags, restorer, mask;
};

struct linux_signal_info {
  int sender, code, status;
  uint64 address, utime, stime;
};

struct linux_sighand;

// 跨进程可访问的任务状态由 proc.lock 保护。普通信号合并，尚不提供实时队列。
struct linux_signals {
  struct linux_sighand *sighand;
  struct linux_signal_info info[LINUX_NSIG];
  uint64 blocked, pending, process_pending;
  int legacy32;
  int fatal_signum;
  int stop_signum, stop_pending, continued_pending;
  uint64 syscall_a0, syscall_epc;
  int syscall_active;
  uint64 saved_mask;
  int mask_active, restore_mask;
};

struct proc;

void linux_signal_init(void);
uint64 linux_signal_page(void);
int linux_signal_proc_init(struct proc *);
void linux_signal_proc_destroy(struct proc *);
void linux_signal_fork(struct proc *, struct proc *, int share_sighand);
int linux_signal_exec_prepare(struct proc *, struct linux_sighand **);
void linux_signal_exec_discard(struct linux_sighand *);
void linux_signal_exec(struct proc *, int new_linux_abi, struct linux_sighand *);
struct linux_sigaction linux_signal_disposition(struct proc *, int);

// queue 持目标 proc.lock；CONT 的恢复/父通知调用者还须持 wait_lock。
// 返回 0 或负 errno；CONT 实际恢复时设置 continued_pending。
int linux_signal_queue_locked(struct proc *, int, int, int, int);
// 调用者持 wait_lock；返回是否应自动回收，实际回收由 proc 生命周期负责。
int linux_signal_notify_parent(struct proc *, int, int);
void linux_signal_force(struct proc *, int, int, uint64);
void linux_signal_deliver(struct proc *);
int linux_signal_pending(struct proc *);
// Caller holds p->lock.
int linux_signal_pending_locked(struct proc *);
int linux_signal_ignored(struct proc *, int);
// 成功登记返回 0；可交付信号/原生 killed 返回 -EINTR，尚未登记 chan。
int sleep_prepare_interruptible(void *);

// epc 已越过 syscall 指令，a0 尚未被分派结果覆盖。
void linux_signal_syscall_enter(struct proc *);
int linux_signal_mask_begin(struct proc *, uint64, uint64);
void linux_signal_mask_end(struct proc *, int interrupted);

uint64 sys_linux_rt_sigaction(void);
uint64 sys_linux_rt_sigprocmask(void);
uint64 sys_linux_rt_sigpending(void);
uint64 sys_linux_rt_sigsuspend(void);
uint64 sys_linux_rt_sigtimedwait(void);
uint64 sys_linux_rt_sigreturn(void);
uint64 sys_linux_kill(void);

// proc.c 提供：stop 完成 wait 事件/父通知并调度；kill 负责 PID/权限选择。
void linux_proc_stop(struct proc *, int);
int linux_kill(int, int);
void linux_reap_ignored_children(struct proc *);

#endif
