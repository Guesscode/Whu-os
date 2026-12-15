#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "arch.h"
#include "spinlock.h"
#include "proc.h"
#include "linux_poll.h"
#include "linux_epoll.h"
#include "linux_eventfd.h"
#include "linux_inotify.h"
#include "syscall.h"
#include "linux_aio.h"
#include "linux_perf.h"
#include "defs.h"
#include "futex.h"
#include "linux_socket.h"
#include "linux_itimer.h"
#include "linux_timerfd.h"
#include "linux_posix_timer.h"
#include "linux_mqueue.h"

extern uint64 sys_linux_set_robust_list(void);
extern uint64 sys_linux_get_robust_list(void);

// Fetch the uint64 at addr from the current process.
int
fetchaddr(uint64 addr, uint64 *ip)
{
  struct proc *p = myproc();
  if (addr >= p->mm->sz ||
      addr + sizeof(uint64) > p->mm->sz) // both tests needed, in case of overflow
    return -1;
  if (copyin(p->mm->root, p->mm->sz, (char *)ip, addr, sizeof(*ip)) != 0)
    return -1;
  return 0;
}

// Fetch the nul-terminated string at addr from the current process.
// Returns length of string, not including nul, or -1 for error.
int
fetchstr(uint64 addr, char *buf, int max)
{
  struct proc *p = myproc();
  if (copyinstr(p->mm->root, p->mm->sz, buf, addr, max) < 0)
    return -1;
  return strlen(buf);
}

static uint64
argraw(int n)
{
  struct proc *p = myproc();
  switch (n) {
  case 0:
    return p->trapframe->a0;
  case 1:
    return p->trapframe->a1;
  case 2:
    return p->trapframe->a2;
  case 3:
    return p->trapframe->a3;
  case 4:
    return p->trapframe->a4;
  case 5:
    return p->trapframe->a5;
  }
  panic("argraw");
  return -1;
}

// Fetch the nth 32-bit system call argument.
void
argint(int n, int *ip)
{
  *ip = argraw(n);
}

// Retrieve an argument as a pointer.
// Doesn't check for legality, since
// copyin/copyout will do that.
void
argaddr(int n, uint64 *ip)
{
  *ip = argraw(n);
}

// Fetch the nth word-sized system call argument as a null-terminated string.
// Copies into buf, at most max.
// Returns string length if OK (not including nul), -1 if error.
int
argstr(int n, char *buf, int max)
{
  uint64 addr;
  argaddr(n, &addr);
  return fetchstr(addr, buf, max);
}

// Prototypes for the functions that handle system calls.
extern uint64 sys_fork(void);
extern uint64 sys_exit(void);
extern uint64 sys_wait(void);
extern uint64 sys_pipe(void);
extern uint64 sys_read(void);
extern uint64 sys_kill(void);
extern uint64 sys_exec(void);
extern uint64 sys_execve(void);
extern uint64 sys_fstat(void);
extern uint64 sys_chdir(void);
extern uint64 sys_dup(void);
extern uint64 sys_getpid(void);
extern uint64 sys_linux_getpid(void);
extern uint64 sys_linux_gettid(void);
extern uint64 sys_sbrk(void);
extern uint64 sys_pause(void);
extern uint64 sys_uptime(void);
extern uint64 sys_open(void);
extern uint64 sys_write(void);
extern uint64 sys_mknod(void);
extern uint64 sys_unlink(void);
extern uint64 sys_link(void);
extern uint64 sys_mkdir(void);
extern uint64 sys_close(void);
extern uint64 sys_sync(void);
extern uint64 sys_poweroff(void);
extern uint64 sys_linux_exit(void);
extern uint64 sys_linux_exit_group(void);
extern uint64 sys_linux_writev(void);
extern uint64 sys_linux_write(void);
extern uint64 sys_linux_read(void);
extern uint64 sys_linux_close(void);
extern uint64 sys_linux_close_range(void);
extern uint64 sys_linux_dup(void);
extern uint64 sys_linux_dup3(void);
extern uint64 sys_linux_fcntl(void);
extern uint64 sys_linux_flock(void);
extern uint64 sys_linux_pipe2(void);
extern uint64 sys_linux_openat(void);
extern uint64 sys_linux_openat2(void);
extern uint64 sys_linux_open_tree(void);
extern uint64 sys_linux_fsopen(void);
extern uint64 sys_linux_fsconfig(void);
extern uint64 sys_linux_fsmount(void);
extern uint64 sys_linux_move_mount(void);
extern uint64 sys_linux_fspick(void);
extern uint64 sys_linux_chdir(void);
extern uint64 sys_linux_fchdir(void);
extern uint64 sys_linux_getcwd(void);
extern uint64 sys_linux_setxattr(void);
extern uint64 sys_linux_lsetxattr(void);
extern uint64 sys_linux_fsetxattr(void);
extern uint64 sys_linux_removexattr(void);
extern uint64 sys_linux_lremovexattr(void);
extern uint64 sys_linux_fremovexattr(void);
extern uint64 sys_linux_getxattr(void);
extern uint64 sys_linux_lgetxattr(void);
extern uint64 sys_linux_fgetxattr(void);
extern uint64 sys_linux_listxattr(void);
extern uint64 sys_linux_llistxattr(void);
extern uint64 sys_linux_flistxattr(void);
extern uint64 sys_linux_execve(void);
extern uint64 sys_linux_execveat(void);
extern uint64 sys_linux_mkdirat(void);
extern uint64 sys_linux_mknodat(void);
extern uint64 sys_linux_fchmod(void);
extern uint64 sys_linux_fchmodat(void);
extern uint64 sys_linux_fchownat(void);
extern uint64 sys_linux_fchown(void);
extern uint64 sys_linux_umask(void);
extern uint64 sys_linux_unshare(void);
extern uint64 sys_linux_unlinkat(void);
extern uint64 sys_linux_fstat(void);
extern uint64 sys_linux_statx(void);
extern uint64 sys_linux_getdents64(void);
extern uint64 sys_linux_brk(void);
extern uint64 sys_linux_getppid(void);
extern uint64 sys_linux_setsid(void);
extern uint64 sys_linux_setpgid(void);
extern uint64 sys_linux_getpgid(void);
extern uint64 sys_linux_getsid(void);
extern uint64 sys_linux_ioprio_set(void);
extern uint64 sys_linux_ioprio_get(void);
extern uint64 sys_linux_setpriority(void);
extern uint64 sys_linux_getpriority(void);
extern uint64 sys_linux_sched_yield(void);
extern uint64 sys_linux_sched_setparam(void);
extern uint64 sys_linux_sched_setscheduler(void);
extern uint64 sys_linux_sched_getscheduler(void);
extern uint64 sys_linux_kcmp(void);
extern uint64 sys_linux_pidfd_open(void);
extern uint64 sys_linux_pidfd_getfd(void);
extern uint64 sys_linux_sched_getparam(void);
extern uint64 sys_linux_sched_setaffinity(void);
extern uint64 sys_linux_sched_getaffinity(void);
extern uint64 sys_linux_sched_get_priority_max(void);
extern uint64 sys_linux_sched_get_priority_min(void);
extern uint64 sys_linux_sched_rr_get_interval(void);
extern uint64 sys_linux_uname(void);
extern uint64 sys_linux_sethostname(void);
extern uint64 sys_linux_setdomainname(void);
extern uint64 sys_linux_personality(void);
extern uint64 sys_linux_mmap(void);
extern uint64 sys_linux_munmap(void);
extern uint64 sys_linux_mprotect(void);
extern uint64 sys_linux_madvise(void);
extern uint64 sys_linux_mlock(void);
extern uint64 sys_linux_mlock2(void);
extern uint64 sys_linux_munlock(void);
extern uint64 sys_linux_mincore(void);
extern uint64 sys_linux_msync(void);
extern uint64 sys_linux_clone(void);
extern uint64 sys_linux_wait4(void);
extern uint64 sys_linux_waitid(void);
extern uint64 sys_linux_membarrier(void);
extern uint64 sys_linux_getrusage(void);
extern uint64 sys_linux_set_tid_address(void);
extern uint64 sys_linux_futex(void);
extern uint64 sys_linux_prctl(void);
extern uint64 sys_linux_capget(void);
extern uint64 sys_linux_capset(void);
extern uint64 sys_linux_getuid(void);
extern uint64 sys_linux_geteuid(void);
extern uint64 sys_linux_getresuid(void);
extern uint64 sys_linux_setreuid(void);
extern uint64 sys_linux_setuid(void);
extern uint64 sys_linux_setresuid(void);
extern uint64 sys_linux_setfsuid(void);
extern uint64 sys_linux_setregid(void);
extern uint64 sys_linux_setgid(void);
extern uint64 sys_linux_setresgid(void);
extern uint64 sys_linux_getresgid(void);
extern uint64 sys_linux_setfsgid(void);
extern uint64 sys_linux_getgid(void);
extern uint64 sys_linux_getegid(void);
extern uint64 sys_linux_getgroups(void);
extern uint64 sys_linux_setgroups(void);
extern uint64 sys_linux_getcpu(void);
extern uint64 sys_linux_pread64(void);
extern uint64 sys_linux_pwrite64(void);
extern uint64 sys_linux_sendfile(void);
extern uint64 sys_linux_copy_file_range(void);
extern uint64 sys_linux_vmsplice(void);
extern uint64 sys_linux_splice(void);
extern uint64 sys_linux_tee(void);
extern uint64 sys_linux_memfd_create(void);
extern uint64 sys_linux_readahead(void);
extern uint64 sys_linux_fadvise64(void);
extern uint64 sys_linux_preadv(void);
extern uint64 sys_linux_pwritev(void);
extern uint64 sys_linux_preadv2(void);
extern uint64 sys_linux_pwritev2(void);
extern uint64 sys_linux_truncate(void);
extern uint64 sys_linux_ftruncate(void);
extern uint64 sys_linux_fallocate(void);
extern uint64 sys_linux_fsync(void);
extern uint64 sys_linux_sync_file_range(void);
extern uint64 sys_linux_sync(void);
extern uint64 sys_linux_syncfs(void);
extern uint64 sys_linux_gettimeofday(void);
extern uint64 sys_linux_clock_gettime(void);
extern uint64 sys_linux_clock_getres(void);
extern uint64 sys_linux_nanosleep(void);
extern uint64 sys_linux_times(void);
extern uint64 sys_linux_rt_sigsuspend(void);

extern uint64 sys_linux_symlinkat(void);
extern uint64 sys_linux_linkat(void);
extern uint64 sys_linux_renameat(void);
extern uint64 sys_linux_renameat2(void);
extern uint64 sys_linux_faccessat(void);
extern uint64 sys_linux_faccessat2(void);
extern uint64 sys_linux_readlinkat(void);
extern uint64 sys_linux_newfstatat(void);
extern uint64 sys_linux_utimensat(void);
extern uint64 sys_linux_lseek(void);
extern uint64 sys_linux_readv(void);
extern uint64 sys_linux_clock_nanosleep(void);

extern uint64 sys_linux_ioctl(void);
extern uint64 sys_linux_umount2(void);
extern uint64 sys_linux_mount(void);
extern uint64 sys_linux_syslog(void);
extern uint64 sys_linux_sysinfo(void);
extern uint64 sys_linux_prlimit64(void);
#if defined(__riscv)
extern uint64 sys_linux_getrlimit(void);
extern uint64 sys_linux_setrlimit(void);
#endif
extern uint64 sys_linux_getrandom(void);
extern uint64 sys_linux_statfs(void);
extern uint64 sys_linux_fstatfs(void);
extern uint64 sys_linux_msgget(void);
extern uint64 sys_linux_msgctl(void);
extern uint64 sys_linux_msgrcv(void);
extern uint64 sys_linux_msgsnd(void);
extern uint64 sys_linux_shmget(void);
extern uint64 sys_linux_semget(void);
extern uint64 sys_linux_semctl(void);
extern uint64 sys_linux_semtimedop(void);
extern uint64 sys_linux_semop(void);
extern uint64 sys_linux_shmctl(void);
extern uint64 sys_linux_shmat(void);
extern uint64 sys_linux_shmdt(void);
// An array mapping syscall numbers from syscall.h
// to the function that handles the system call.
static uint64 (*syscalls[])(void) = {
  // clang-format off
  [SYS_fork]    = sys_fork,
  [SYS_exit]    = sys_exit,
  [SYS_wait]    = sys_wait,
  [SYS_pipe]    = sys_pipe,
  [SYS_read]    = sys_read,
  [SYS_kill]    = sys_kill,
  [SYS_exec]    = sys_exec,
  [SYS_execve]  = sys_execve,
  [SYS_fstat]   = sys_fstat,
  [SYS_chdir]   = sys_chdir,
  [SYS_dup]     = sys_dup,
  [SYS_getpid]  = sys_getpid,
  [SYS_sbrk]    = sys_sbrk,
  [SYS_pause]   = sys_pause,
  [SYS_uptime]  = sys_uptime,
  [SYS_open]    = sys_open,
  [SYS_write]   = sys_write,
  [SYS_mknod]   = sys_mknod,
  [SYS_unlink]  = sys_unlink,
  [SYS_link]    = sys_link,
  [SYS_mkdir]   = sys_mkdir,
  [SYS_close]   = sys_close,
  [SYS_sync]    = sys_sync,
  [SYS_poweroff] = sys_poweroff,
};

static uint64 (*linux_syscalls[])(void) = {
  [LINUX_SYS_io_setup] = sys_linux_io_setup,
  [LINUX_SYS_io_destroy] = sys_linux_io_destroy,
  [LINUX_SYS_io_submit] = sys_linux_io_submit,
  [LINUX_SYS_io_cancel] = sys_linux_io_cancel,
  [LINUX_SYS_io_getevents] = sys_linux_io_getevents,
  [LINUX_SYS_socket] = sys_linux_socket,
  [LINUX_SYS_socketpair] = sys_linux_socketpair,
  [LINUX_SYS_bind] = sys_linux_bind,
  [LINUX_SYS_listen] = sys_linux_listen,
  [LINUX_SYS_accept] = sys_linux_accept,
  [LINUX_SYS_connect] = sys_linux_connect,
  [LINUX_SYS_getsockname] = sys_linux_getsockname,
  [LINUX_SYS_getpeername] = sys_linux_getpeername,
  [LINUX_SYS_sendto] = sys_linux_sendto,
  [LINUX_SYS_recvfrom] = sys_linux_recvfrom,
  [LINUX_SYS_sendmsg] = sys_linux_sendmsg,
  [LINUX_SYS_recvmsg] = sys_linux_recvmsg,
  [LINUX_SYS_recvmmsg] = sys_linux_recvmmsg,
  [LINUX_SYS_sendmmsg] = sys_linux_sendmmsg,
  [LINUX_SYS_setsockopt] = sys_linux_setsockopt,
  [LINUX_SYS_getsockopt] = sys_linux_getsockopt,
  [LINUX_SYS_shutdown] = sys_linux_shutdown,
  [LINUX_SYS_accept4] = sys_linux_accept4,

  [LINUX_SYS_symlinkat] = sys_linux_symlinkat,
  [LINUX_SYS_linkat] = sys_linux_linkat,
  [LINUX_SYS_renameat] = sys_linux_renameat,
  [LINUX_SYS_renameat2] = sys_linux_renameat2,
  [LINUX_SYS_faccessat] = sys_linux_faccessat,
  [LINUX_SYS_faccessat2] = sys_linux_faccessat2,
  [LINUX_SYS_readlinkat] = sys_linux_readlinkat,
  [LINUX_SYS_newfstatat] = sys_linux_newfstatat,
  [LINUX_SYS_utimensat] = sys_linux_utimensat,
  [LINUX_SYS_lseek] = sys_linux_lseek,
  [LINUX_SYS_readv] = sys_linux_readv,
  [LINUX_SYS_clock_nanosleep] = sys_linux_clock_nanosleep,
  [LINUX_SYS_ioctl] = sys_linux_ioctl,
  [LINUX_SYS_umount2] = sys_linux_umount2,
  [LINUX_SYS_mount] = sys_linux_mount,
  [LINUX_SYS_syslog] = sys_linux_syslog,
  [LINUX_SYS_sysinfo] = sys_linux_sysinfo,
  [LINUX_SYS_prlimit64] = sys_linux_prlimit64,
#if defined(__riscv)
  [LINUX_SYS_getrlimit] = sys_linux_getrlimit,
  [LINUX_SYS_setrlimit] = sys_linux_setrlimit,
#endif
  [LINUX_SYS_getrandom] = sys_linux_getrandom,
  [LINUX_SYS_memfd_create] = sys_linux_memfd_create,
  [LINUX_SYS_statfs] = sys_linux_statfs,
  [LINUX_SYS_fstatfs] = sys_linux_fstatfs,
  [LINUX_SYS_getcwd] = sys_linux_getcwd,
  [LINUX_SYS_setxattr] = sys_linux_setxattr,
  [LINUX_SYS_lsetxattr] = sys_linux_lsetxattr,
  [LINUX_SYS_fsetxattr] = sys_linux_fsetxattr,
  [LINUX_SYS_removexattr] = sys_linux_removexattr,
  [LINUX_SYS_lremovexattr] = sys_linux_lremovexattr,
  [LINUX_SYS_fremovexattr] = sys_linux_fremovexattr,
  [LINUX_SYS_getxattr] = sys_linux_getxattr,
  [LINUX_SYS_lgetxattr] = sys_linux_lgetxattr,
  [LINUX_SYS_fgetxattr] = sys_linux_fgetxattr,
  [LINUX_SYS_listxattr] = sys_linux_listxattr,
  [LINUX_SYS_llistxattr] = sys_linux_llistxattr,
  [LINUX_SYS_flistxattr] = sys_linux_flistxattr,
  [LINUX_SYS_dup] = sys_linux_dup,
  [LINUX_SYS_dup3] = sys_linux_dup3,
  [LINUX_SYS_fcntl] = sys_linux_fcntl,
  [LINUX_SYS_flock] = sys_linux_flock,
  [LINUX_SYS_mkdirat] = sys_linux_mkdirat,
  [LINUX_SYS_mknodat] = sys_linux_mknodat,
  [LINUX_SYS_fchmod] = sys_linux_fchmod,
  [LINUX_SYS_fchmodat] = sys_linux_fchmodat,
  [LINUX_SYS_fchownat] = sys_linux_fchownat,
  [LINUX_SYS_fchown] = sys_linux_fchown,
  [LINUX_SYS_fallocate] = sys_linux_fallocate,
  [LINUX_SYS_umask] = sys_linux_umask,
  [LINUX_SYS_unshare] = sys_linux_unshare,
  [LINUX_SYS_unlinkat] = sys_linux_unlinkat,
  [LINUX_SYS_chdir] = sys_linux_chdir,
  [LINUX_SYS_fchdir] = sys_linux_fchdir,
  [LINUX_SYS_openat] = sys_linux_openat,
  [LINUX_SYS_openat2] = sys_linux_openat2,
  [LINUX_SYS_open_tree] = sys_linux_open_tree,
  [LINUX_SYS_fsopen] = sys_linux_fsopen,
  [LINUX_SYS_fsconfig] = sys_linux_fsconfig,
  [LINUX_SYS_fsmount] = sys_linux_fsmount,
  [LINUX_SYS_move_mount] = sys_linux_move_mount,
  [LINUX_SYS_fspick] = sys_linux_fspick,
  [LINUX_SYS_close] = sys_linux_close,
  [LINUX_SYS_close_range] = sys_linux_close_range,
  [LINUX_SYS_pipe2] = sys_linux_pipe2,
  [LINUX_SYS_getdents64] = sys_linux_getdents64,
  [LINUX_SYS_read] = sys_linux_read,
  [LINUX_SYS_write] = sys_linux_write,
  [LINUX_SYS_writev] = sys_linux_writev,
  [LINUX_SYS_ppoll] = sys_linux_ppoll,
  [LINUX_SYS_epoll_create1] = sys_linux_epoll_create1,
  [LINUX_SYS_eventfd2] = sys_linux_eventfd2,
  [LINUX_SYS_perf_event_open] = sys_linux_perf_event_open,
  [LINUX_SYS_signalfd4] = sys_linux_signalfd4,
  [LINUX_SYS_inotify_init1] = sys_linux_inotify_init1,
  [LINUX_SYS_inotify_add_watch] = sys_linux_inotify_add_watch,
  [LINUX_SYS_inotify_rm_watch] = sys_linux_inotify_rm_watch,
  [LINUX_SYS_epoll_ctl] = sys_linux_epoll_ctl,
  [LINUX_SYS_epoll_pwait] = sys_linux_epoll_pwait,
  [LINUX_SYS_epoll_pwait2] = sys_linux_epoll_pwait2,
  [LINUX_SYS_pidfd_send_signal] = sys_linux_pidfd_send_signal,
  [LINUX_SYS_kcmp] = sys_linux_kcmp,
  [LINUX_SYS_pidfd_open] = sys_linux_pidfd_open,
  [LINUX_SYS_pidfd_getfd] = sys_linux_pidfd_getfd,
  [LINUX_SYS_pselect6] = sys_linux_pselect6,
  [LINUX_SYS_fstat] = sys_linux_fstat,
  [LINUX_SYS_statx] = sys_linux_statx,
  [LINUX_SYS_exit] = sys_linux_exit,
  [LINUX_SYS_exit_group] = sys_linux_exit_group,
  [LINUX_SYS_set_tid_address] = sys_linux_set_tid_address,
  [LINUX_SYS_prctl] = sys_linux_prctl,
  [LINUX_SYS_capget] = sys_linux_capget,
  [LINUX_SYS_capset] = sys_linux_capset,
  [LINUX_SYS_futex] = sys_linux_futex,
  [LINUX_SYS_set_robust_list] = sys_linux_set_robust_list,
  [LINUX_SYS_get_robust_list] = sys_linux_get_robust_list,
  [LINUX_SYS_getpid] = sys_linux_getpid,
  [LINUX_SYS_getppid] = sys_linux_getppid,
  [LINUX_SYS_setsid] = sys_linux_setsid,
  [LINUX_SYS_setpgid] = sys_linux_setpgid,
  [LINUX_SYS_getpgid] = sys_linux_getpgid,
  [LINUX_SYS_getsid] = sys_linux_getsid,
  [LINUX_SYS_ioprio_set] = sys_linux_ioprio_set,
  [LINUX_SYS_ioprio_get] = sys_linux_ioprio_get,
  [LINUX_SYS_gettid] = sys_linux_gettid,
  [LINUX_SYS_nanosleep] = sys_linux_nanosleep,
  [LINUX_SYS_getitimer] = sys_linux_getitimer,
  [LINUX_SYS_setitimer] = sys_linux_setitimer,
  [LINUX_SYS_timer_create] = sys_linux_timer_create,
  [LINUX_SYS_timer_gettime] = sys_linux_timer_gettime,
  [LINUX_SYS_timer_getoverrun] = sys_linux_timer_getoverrun,
  [LINUX_SYS_timer_settime] = sys_linux_timer_settime,
  [LINUX_SYS_timer_delete] = sys_linux_timer_delete,
  [LINUX_SYS_clock_gettime] = sys_linux_clock_gettime,
  [LINUX_SYS_clock_getres] = sys_linux_clock_getres,
  [LINUX_SYS_sched_yield] = sys_linux_sched_yield,
  [LINUX_SYS_sched_setparam] = sys_linux_sched_setparam,
  [LINUX_SYS_sched_setscheduler] = sys_linux_sched_setscheduler,
  [LINUX_SYS_sched_getscheduler] = sys_linux_sched_getscheduler,
  [LINUX_SYS_sched_getparam] = sys_linux_sched_getparam,
  [LINUX_SYS_sched_setaffinity] = sys_linux_sched_setaffinity,
  [LINUX_SYS_sched_getaffinity] = sys_linux_sched_getaffinity,
  [LINUX_SYS_sched_get_priority_max] = sys_linux_sched_get_priority_max,
  [LINUX_SYS_sched_get_priority_min] = sys_linux_sched_get_priority_min,
  [LINUX_SYS_sched_rr_get_interval] = sys_linux_sched_rr_get_interval,
  [LINUX_SYS_kill] = sys_linux_kill,
  [LINUX_SYS_tkill] = sys_linux_tkill,
  [LINUX_SYS_tgkill] = sys_linux_tgkill,
  [LINUX_SYS_rt_sigsuspend] = sys_linux_rt_sigsuspend,
  [LINUX_SYS_rt_sigaction] = sys_linux_rt_sigaction,
  [LINUX_SYS_rt_sigprocmask] = sys_linux_rt_sigprocmask,
  [LINUX_SYS_rt_sigpending] = sys_linux_rt_sigpending,
  [LINUX_SYS_rt_sigtimedwait] = sys_linux_rt_sigtimedwait,
  [LINUX_SYS_sigaltstack] = sys_linux_sigaltstack,
  [LINUX_SYS_rt_sigqueueinfo] = sys_linux_rt_sigqueueinfo,
  [LINUX_SYS_rt_sigreturn] = sys_linux_rt_sigreturn,
  [LINUX_SYS_setpriority] = sys_linux_setpriority,
  [LINUX_SYS_getpriority] = sys_linux_getpriority,
  [LINUX_SYS_gettimeofday] = sys_linux_gettimeofday,
  [LINUX_SYS_getcpu] = sys_linux_getcpu,
  [LINUX_SYS_times] = sys_linux_times,
  [LINUX_SYS_getrusage] = sys_linux_getrusage,
  [LINUX_SYS_uname] = sys_linux_uname,
  [LINUX_SYS_sethostname] = sys_linux_sethostname,
  [LINUX_SYS_setdomainname] = sys_linux_setdomainname,
  [LINUX_SYS_personality] = sys_linux_personality,
  [LINUX_SYS_getuid] = sys_linux_getuid,
  [LINUX_SYS_pread64] = sys_linux_pread64,
  [LINUX_SYS_pwrite64] = sys_linux_pwrite64,
  [LINUX_SYS_sendfile] = sys_linux_sendfile,
  [LINUX_SYS_copy_file_range] = sys_linux_copy_file_range,
  [LINUX_SYS_vmsplice] = sys_linux_vmsplice,
  [LINUX_SYS_splice] = sys_linux_splice,
  [LINUX_SYS_tee] = sys_linux_tee,
  [LINUX_SYS_readahead] = sys_linux_readahead,
  [LINUX_SYS_fadvise64] = sys_linux_fadvise64,
  [LINUX_SYS_preadv] = sys_linux_preadv,
  [LINUX_SYS_pwritev] = sys_linux_pwritev,
  [LINUX_SYS_preadv2] = sys_linux_preadv2,
  [LINUX_SYS_pwritev2] = sys_linux_pwritev2,
  [LINUX_SYS_truncate] = sys_linux_truncate,
  [LINUX_SYS_ftruncate] = sys_linux_ftruncate,
  [LINUX_SYS_sync] = sys_linux_sync,
  [LINUX_SYS_syncfs] = sys_linux_syncfs,
  [LINUX_SYS_fsync] = sys_linux_fsync,
  [LINUX_SYS_fdatasync] = sys_linux_fsync,
  [LINUX_SYS_sync_file_range] = sys_linux_sync_file_range,
  [LINUX_SYS_timerfd_create] = sys_linux_timerfd_create,
  [LINUX_SYS_timerfd_settime] = sys_linux_timerfd_settime,
  [LINUX_SYS_timerfd_gettime] = sys_linux_timerfd_gettime,
  [LINUX_SYS_geteuid] = sys_linux_geteuid,
  [LINUX_SYS_getresuid] = sys_linux_getresuid,
  [LINUX_SYS_setreuid] = sys_linux_setreuid,
  [LINUX_SYS_setuid] = sys_linux_setuid,
  [LINUX_SYS_setresuid] = sys_linux_setresuid,
  [LINUX_SYS_setfsuid] = sys_linux_setfsuid,
  [LINUX_SYS_setregid] = sys_linux_setregid,
  [LINUX_SYS_setgid] = sys_linux_setgid,
  [LINUX_SYS_setresgid] = sys_linux_setresgid,
  [LINUX_SYS_getresgid] = sys_linux_getresgid,
  [LINUX_SYS_setfsgid] = sys_linux_setfsgid,
  [LINUX_SYS_getgid] = sys_linux_getgid,
  [LINUX_SYS_getegid] = sys_linux_getegid,
  [LINUX_SYS_getgroups] = sys_linux_getgroups,
  [LINUX_SYS_setgroups] = sys_linux_setgroups,
  [LINUX_SYS_msgget] = sys_linux_msgget,
  [LINUX_SYS_mq_open] = sys_linux_mq_open,
  [LINUX_SYS_mq_unlink] = sys_linux_mq_unlink,
  [LINUX_SYS_mq_timedsend] = sys_linux_mq_timedsend,
  [LINUX_SYS_mq_timedreceive] = sys_linux_mq_timedreceive,
  [LINUX_SYS_mq_getsetattr] = sys_linux_mq_getsetattr,
  [LINUX_SYS_msgctl] = sys_linux_msgctl,
  [LINUX_SYS_msgrcv] = sys_linux_msgrcv,
  [LINUX_SYS_msgsnd] = sys_linux_msgsnd,
  [LINUX_SYS_shmget] = sys_linux_shmget,
  [LINUX_SYS_semget] = sys_linux_semget,
  [LINUX_SYS_semctl] = sys_linux_semctl,
  [LINUX_SYS_semtimedop] = sys_linux_semtimedop,
  [LINUX_SYS_semop] = sys_linux_semop,
  [LINUX_SYS_shmctl] = sys_linux_shmctl,
  [LINUX_SYS_shmat] = sys_linux_shmat,
  [LINUX_SYS_shmdt] = sys_linux_shmdt,
  [LINUX_SYS_brk] = sys_linux_brk,
  [LINUX_SYS_mmap] = sys_linux_mmap,
  [LINUX_SYS_munmap] = sys_linux_munmap,
  [LINUX_SYS_mprotect] = sys_linux_mprotect,
  [LINUX_SYS_mlock] = sys_linux_mlock,
  [LINUX_SYS_mlock2] = sys_linux_mlock2,
  [LINUX_SYS_munlock] = sys_linux_munlock,
  [LINUX_SYS_mincore] = sys_linux_mincore,
  [LINUX_SYS_madvise] = sys_linux_madvise,
  [LINUX_SYS_msync] = sys_linux_msync,
  [LINUX_SYS_clone] = sys_linux_clone,
  [LINUX_SYS_execve] = sys_linux_execve,
  [LINUX_SYS_execveat] = sys_linux_execveat,
  [LINUX_SYS_membarrier] = sys_linux_membarrier,
  [LINUX_SYS_wait4] = sys_linux_wait4,
  [LINUX_SYS_waitid] = sys_linux_waitid,
  // clang-format on
};

void
syscall(void)
{
  uint64 num;
  struct proc *p = myproc();

  num = p->trapframe->a7;
  if (p->syscall_abi == ABI_LINUX) {
    linux_signal_syscall_enter(p);
    // 不得回退到 xv6 表：相同编号可能代表完全不同的调用。
    if (num < NELEM(linux_syscalls) && linux_syscalls[num]) {
      for (;;) {
        uint64 result = linux_syscalls[num]();
        if (result != (uint64)-LINUX_EQUIESCE) {
          linux_wait_reset(p);
          p->trapframe->a0 = result;
          break;
        }
        // All resource-owning frames have unwound. COMMIT can now retire the
        // task; ABORT retries with unchanged registers and original deadline.
        proc_user_checkpoint();
      }
    }
    else {
#ifndef PLATFORM_SUBMISSION
      // Keep loader diagnostics out of the submission test's ordered output.
      printk("linux syscall %d not implemented a0=%p a1=%p a2=%p a3=%p a4=%p a5=%p\n", (int)num, (void *)p->trapframe->a0, (void *)p->trapframe->a1, (void *)p->trapframe->a2, (void *)p->trapframe->a3, (void *)p->trapframe->a4, (void *)p->trapframe->a5);
#endif
      p->trapframe->a0 = -38; // Linux ENOSYS
    }
    // Successful exec publishes the final snapshot before installing the root.
    if (num == LINUX_SYS_shmat || num == LINUX_SYS_shmdt ||
        ((num == LINUX_SYS_execve || num == LINUX_SYS_execveat) &&
         (long)p->trapframe->a0 < 0)) proc_publish_vm(p);
    return;
  }
  if (num > 0 && num < NELEM(syscalls) && syscalls[num]) {
    // Use num to lookup the system call function for num, call it,
    // and store its return value in p->trapframe->a0
    p->trapframe->a0 = syscalls[num]();
    if ((num == SYS_exec || num == SYS_execve) && (long)p->trapframe->a0 < 0)
      proc_publish_vm(p);
  } else {
    printk("%d %s: unknown sys call %d\n", proc_tid(p), p->name, (int)num);
    p->trapframe->a0 = -1;
  }
}
