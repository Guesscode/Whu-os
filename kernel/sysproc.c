#include "types.h"
#include "futex.h"
#include "syscall.h"
#include "arch.h"
#include "boot/boot.h"
#include "defs.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"
#include "vm.h"

// Internal quiescence unwinds resource-owning syscall frames before parking.
// This task-owned state survives only that internal retry, never a user return.
// poll input and a persistent futex waiter each own at most one private page.
void
linux_wait_reset(struct proc *p)
{
  void *buffer = p->wait_restart.buffer;
  if (buffer && p->wait_restart.nr == LINUX_SYS_futex) futex_wait_reset(p);
  memset(&p->wait_restart, 0, sizeof(p->wait_restart));
  if (buffer) kfree(buffer);
}
#include "linux_system.h"

// Native init's completion path; this is not a Linux reboot implementation.
uint64
sys_poweroff(void)
{
  if (proc_tid(myproc()) != 1)
    return -1;
  platform_shutdown(0);
}

uint64
sys_exit(void)
{
  int n;
  argint(0, &n);
  kexit(n);
  return 0; // not reached
}

// raw exit ends only this task; exit_group fixes one reason for the group.
uint64
sys_linux_exit(void)
{
  int status;
  argint(0, &status);
  kexit(status & 0xff);
  return 0;
}

uint64
sys_linux_exit_group(void)
{
  int status;argint(0,&status);proc_exit_group(status&255,0);return 0;
}

// Linux brk 的失败结果是原 break，不是 -errno。
// 临时布局将堆放在解释器及栈之后；限制堆大小以防耗尽整个内核。
uint64
sys_linux_brk(void)
{
  struct proc *p=myproc();uint64 requested;
  argaddr(0,&requested);
  mm_vm_lock(p->mm);mm_user_pause(p->mm);
  uint64 old=p->mm->linux_brk,result=old;
  if(!requested || requested<p->mm->linux_brk_min || requested>=SIGTRAMP ||
     requested-p->mm->linux_brk_min>LINUX_BRK_LIMIT)goto done;
  if(requested>old) {
    if(!uvmalloc(p->mm->root,old,requested,PTE_W))goto done;
  } else if(requested<old)uvmdealloc(p->mm->root,old,requested);
  mm_pt_lock(p->mm);p->mm->linux_brk=requested;
  if(p->mm->sz<requested)p->mm->sz=requested;
  mm_pt_unlock(p->mm);result=requested;
done:
  mm_user_resume(p->mm);mm_vm_unlock(p->mm);return result;
}

uint64
sys_linux_madvise(void)
{
  uint64 address, length;
  int advice;
  argaddr(0, &address);
  argaddr(1, &length);
  argint(2, &advice);
  return linux_madvise(myproc(), address, length, advice);
}

uint64
sys_linux_msync(void)
{
  uint64 address, length;
  int flags;
  argaddr(0, &address);
  argaddr(1, &length);
  argint(2, &flags);
  return linux_msync(myproc(), address, length, flags);
}

uint64
sys_linux_mmap(void)
{
  struct proc *p = myproc();
  uint64 addr, len, prot, flags, fd, off;
  argaddr(0, &addr); argaddr(1, &len); argaddr(2, &prot);
  argaddr(3, &flags); argaddr(4, &fd); argaddr(5, &off);
  return linux_mmap(p, addr, len, prot, flags, fd, off);
}

uint64
sys_linux_munmap(void)
{
  uint64 addr, len;
  argaddr(0, &addr); argaddr(1, &len);
  return linux_munmap(myproc(), addr, len);
}

uint64
sys_linux_mprotect(void)
{
  uint64 addr, len, prot;
  argaddr(0, &addr); argaddr(1, &len); argaddr(2, &prot);
  return linux_mprotect(myproc(), addr, len, prot);
}

uint64
sys_getpid(void)
{
  return proc_tid(myproc());
}

uint64
sys_linux_getpid(void)
{
  return proc_tgid(myproc());
}

uint64
sys_linux_gettid(void)
{
  return proc_tid(myproc());
}

uint64
sys_linux_getppid(void)
{
  return proc_parent_tgid(myproc());
}

// Linux ABI personality information; release denotes the compatibility ABI,
// not a claim that this kernel is built from Linux sources.
struct linux_time { long sec; long subsec; };
_Static_assert(sizeof(struct linux_time) == 16, "Linux timespec64/timeval size");

uint64
sys_linux_gettimeofday(void)
{
  uint64 addr, tz;
  argaddr(0, &addr); argaddr(1, &tz);
  struct proc *p = myproc();
  uint64 ns;int error=boot_realtime_ns(&ns);
  if(error)return error;
  struct linux_time tv = { ns / 1000000000ULL, (ns % 1000000000ULL) / 1000 };
  if (addr && copyout(p->mm->root, p->mm->sz, addr, (char *)&tv, sizeof(tv)) < 0)
    return -14;
  if (tz) {
    int zone[2] = {0, 0};
    if (copyout(p->mm->root, p->mm->sz, tz, (char *)zone, sizeof(zone)) < 0)
      return -14;
  }
  return 0;
}

static int
linux_clock_read(int clock, struct linux_time *ts)
{
  if (clock == 0 || clock == 5) {
    uint64 ns;
    int error = boot_realtime_ns(&ns);
    if (error) return error;
    ts->sec = ns / 1000000000UL;
    ts->subsec = ns % 1000000000UL;
  } else if (clock == 1) {
    // Split before converting: the hardware counter can represent more
    // uptime than a single 64-bit count of nanoseconds can hold.
    uint64 ticks_now = r_time(), hz = clock_frequency();
    uint64 seconds = ticks_now / hz;
    if (seconds > 0x7fffffffffffffffUL) return -75;
    ts->sec = seconds;
    ts->subsec = clock_ticks_to_ns(ticks_now % hz);
  }
  else return -22;
  return 0;
}

uint64
sys_linux_clock_gettime(void)
{
  int clock;
  uint64 addr;
  argint(0, &clock); argaddr(1, &addr);
  struct linux_time ts;
  int error = linux_clock_read(clock, &ts);
  if (error) return error;
  struct proc *p = myproc();
  return copyout(p->mm->root, p->mm->sz, addr, (char *)&ts, sizeof(ts)) < 0 ? -14 : 0;
}

static int
linux_clock_sleep(int clock, int absolute, uint64 addr, uint64 rem)
{
  struct linux_time ts;
  struct proc *p = myproc();
  struct linux_wait_restart *saved = &p->wait_restart;
  if (saved->active && saved->nr != (int)p->trapframe->a7)
    panic("clock wait restart owner");
  if (!saved->active) {
    if (copyin(p->mm->root, p->mm->sz, (char *)&ts, addr, sizeof(ts)) < 0) return -14;
    if (ts.sec < 0 || ts.subsec < 0 || ts.subsec >= 1000000000L) return -22;
    saved->active = 1;
    saved->nr = p->trapframe->a7;
    saved->start = r_time();
    saved->sec = ts.sec;
    saved->nsec = ts.subsec;
  }
  ts = (struct linux_time){saved->sec, saved->nsec};
  uint64 start = saved->start, hz = clock_frequency();
  for (;;) {
    uint64 sec, ns;
    if (absolute) {
      struct linux_time now;
      int error = linux_clock_read(clock, &now);
      if (error) return error;
      sec = now.sec; ns = now.subsec;
    } else {
      // POSIX relative CLOCK_REALTIME sleeps measure elapsed time, just as
      // MONOTONIC does; they do not depend on RTC availability or wall jumps.
      uint64 elapsed = r_time() - start;
      sec = elapsed / hz; ns = clock_ticks_to_ns(elapsed % hz);
    }
    if (sec > (uint64)ts.sec ||
        (sec == (uint64)ts.sec && ns >= (uint64)ts.subsec)) return 0;
    int interrupt = linux_signal_wait_interrupt(p);
    if (interrupt == -LINUX_EQUIESCE) return interrupt;
    if (interrupt) {
      if (!absolute && rem) {
        struct linux_time rest = {ts.sec - sec, ts.subsec - (long)ns};
        if (rest.subsec < 0) { rest.sec--; rest.subsec += 1000000000L; }
        if (copyout(p->mm->root, p->mm->sz, rem, (char *)&rest, sizeof(rest)) < 0)
          return -14;
      }
      return -4; // Neither syscall is restarted by a handler's SA_RESTART.
    }
    acquire(&tickslock);
    int error = sleep_prepare_interruptible(&ticks);
    release(&tickslock);
    if (error == -LINUX_EQUIESCE) return error;
    if (!error) sleep();
  }
}

uint64
sys_linux_nanosleep(void)
{
  uint64 addr, rem;
  argaddr(0, &addr); argaddr(1, &rem);
  return linux_clock_sleep(1, 0, addr, rem);
}

uint64
sys_linux_clock_nanosleep(void)
{
  int clock, flags;
  uint64 addr, rem;
  argint(0, &clock); argint(1, &flags); argaddr(2, &addr); argaddr(3, &rem);
  // Supported clock/flag subset: no CPU timers, alarms or time namespaces.
  if ((clock != 0 && clock != 1) || (flags & ~1)) return -22;
  return linux_clock_sleep(clock, flags & 1, addr, rem);
}

uint64
sys_linux_times(void)
{
  uint64 addr;
  argaddr(0, &addr);
  struct proc *p = myproc();
  // Include retired members and children reaped by any task in this group.
  struct linux_process_info info;
  if(linux_process_info(proc_tgid(p),&info))return -3;
  long tms[4]={info.user_ticks*10,info.system_ticks*10,
               info.child_user_ticks*10,info.child_system_ticks*10};
  if (addr && copyout(p->mm->root, p->mm->sz, addr, (char *)tms, sizeof(tms)) < 0)
    return -14;
  return r_time() / (clock_frequency()/100);
}

struct linux_itimerval {
  struct linux_time interval, value;
};

static int
timeval_ticks(struct linux_time tv, uint64 *result)
{
  if (tv.sec < 0 || tv.subsec < 0 || tv.subsec >= 1000000) return -22;
  uint64 fraction = (uint64)tv.subsec * 1000;
  if ((uint64)tv.sec > (~0UL - fraction) / 1000000000UL) return -75;
  *result = clock_ns_to_ticks((uint64)tv.sec * 1000000000UL + fraction);
  return 0;
}

static struct linux_time
ticks_timeval(uint64 ticks)
{
  uint64 hz = clock_frequency();
  return (struct linux_time){ticks / hz, clock_ticks_to_ns(ticks % hz) / 1000};
}

static int
linux_itimer(int update)
{
  int which;
  uint64 input = 0, output;
  argint(0, &which);
  if (which < 0 || which > 2) return -22;
  if (which) return -95; // CPU-time interval timers need task-clock accounting.
  if (update) argaddr(1, &input);
  argaddr(update ? 2 : 1, &output);
  struct proc *p = myproc();
  uint64 duration = 0, interval = 0;
  if (input) {
    struct linux_itimerval request;
    if (copyin(p->mm->root, p->mm->sz, (char *)&request, input, sizeof(request)) < 0)
      return -14;
    int error = timeval_ticks(request.value, &duration);
    if (!error) error = timeval_ticks(request.interval, &interval);
    if (error) return error;
  }
  uint64 remaining, previous_interval;
  linux_itimer_exchange(update, duration, interval, &remaining, &previous_interval);
  if (update) boot_clock_rearm();
  if (output || !update) {
    struct linux_itimerval old = {ticks_timeval(previous_interval), ticks_timeval(remaining)};
    if (copyout(p->mm->root, p->mm->sz, output, (char *)&old, sizeof(old)) < 0)
      return -14;
  }
  return 0;
}

uint64 sys_linux_getitimer(void) { return linux_itimer(0); }
uint64 sys_linux_setitimer(void) { return linux_itimer(1); }

uint64
sys_linux_getrusage(void)
{
  int who;
  uint64 target;
  argint(0, &who);
  argaddr(1, &target);
  if (who != -1 && who != 0 && who != 1) return -22;
  struct proc *p = myproc();
  struct linux_process_info info;
  if (linux_process_info(proc_tgid(p), &info)) return -3;
  uint64 user = info.user_ticks, system = info.system_ticks;
  uint64 peak = info.peak_resident_pages;
  if (who == -1) {
    user = info.child_user_ticks;
    system = info.child_system_ticks;
    peak = info.child_peak_resident_pages;
  } else if (who == 1) {
    user = __atomic_load_n(&p->user_ticks, __ATOMIC_RELAXED);
    system = __atomic_load_n(&p->system_ticks, __ATOMIC_RELAXED);
  }
  struct linux_rusage {
    struct linux_time user, system;
    long maxrss, counters[13];
  } result = {
    .user = {user / 10, (user % 10) * 100000},
    .system = {system / 10, (system % 10) * 100000},
    .maxrss = peak * (PGSIZE / 1024),
  };
  _Static_assert(sizeof(struct linux_rusage) == 144, "Linux LP64 rusage");
  return copyout(p->mm->root, p->mm->sz, target, (char *)&result, sizeof(result)) < 0 ? -14 : 0;
}

uint64
sys_linux_uname(void)
{
  struct { char name[6][65]; } u;
  uint64 addr;
  memset(&u, 0, sizeof(u));
  safestrcpy(u.name[0], "Linux", 65);
  safestrcpy(u.name[1], "xv6", 65);
  safestrcpy(u.name[2], "5.10.0", 65);
  safestrcpy(u.name[3], "xv6 Linux ABI", 65);
  safestrcpy(u.name[4], ARCH_NAME, 65);
  argaddr(0, &addr);
  struct proc *p = myproc();
  if (copyout(p->mm->root, p->mm->sz, addr, (char *)&u, sizeof(u)) < 0)
    return -14;
  return 0;
}

uint64
sys_linux_sched_yield(void)
{
  yield();
  return 0;
}

uint64
sys_linux_clone(void)
{
  uint64 flags, stack, parent_tid, child_tid, tls;
  argaddr(0, &flags);
  argaddr(1, &stack);
  argaddr(2, &parent_tid);
  argaddr(LINUX_CLONE_CHILD_TID_ARG, &child_tid);
  argaddr(LINUX_CLONE_TLS_ARG, &tls);
  // glibc fork also requests child TID lifecycle, without sharing an mm.
  uint64 tid_flags = LINUX_CLONE_CHILD_SETTID | LINUX_CLONE_CHILD_CLEARTID |
                     LINUX_CLONE_SETTLS | LINUX_CLONE_PARENT_SETTID;
  uint64 sharing = LINUX_CLONE_FS | LINUX_CLONE_FILES | LINUX_CLONE_SIGHAND;
  uint64 ignored = LINUX_CLONE_SYSVSEM | LINUX_CLONE_DETACHED;
  uint64 exit_signal = flags & 255;
  uint64 features = flags & ~255UL;
  int thread=features&LINUX_CLONE_THREAD;
  if ((!thread && exit_signal!=LINUX_SIGCHLD) ||
      (thread && exit_signal!=0 && exit_signal!=10 && exit_signal!=LINUX_SIGCHLD) ||
      (features & ~(tid_flags | sharing | ignored | LINUX_CLONE_VM | LINUX_CLONE_THREAD)) ||
      ((flags & LINUX_CLONE_SIGHAND) && !(flags & LINUX_CLONE_VM)) ||
      (thread && !(flags&LINUX_CLONE_SIGHAND))) return -22;
  // Legacy Linux clone passes the supplied SP through unchanged. The libc
  // trampoline, including old RV musl with SP % 16 == 8, restores its C ABI.
  int pid = kclone(stack, flags, parent_tid, child_tid, tls);
  return pid;
}

uint64
sys_linux_set_tid_address(void)
{
  uint64 address;
  argaddr(0, &address);
  myproc()->clear_child_tid = address;
  return proc_tid(myproc());
}

// The existing filesystem/DAC model has exactly one root identity: all
// processes and newly created native objects have uid=gid=0, with no setters,
// set-id exec or capability transition. These queries expose that real fixed
// identity; they do not claim a multi-user credential implementation.
uint64
sys_linux_root_id(void)
{
  return 0;
}

uint64
sys_linux_wait4(void)
{
  int pid, options;
  uint64 addr, usage;
  argint(0, &pid); argaddr(1, &addr); argint(2, &options); argaddr(3, &usage);
  if (usage) return -38;
  return linux_wait4(pid, addr, options);
}

uint64
sys_fork(void)
{
  return kfork();
}

uint64
sys_wait(void)
{
  uint64 p;
  argaddr(0, &p);
  return kwait(p);
}

uint64
sys_sbrk(void)
{
  struct proc *p=myproc();int n,t;
  argint(0,&n);argint(1,&t);
  mm_vm_lock(p->mm);mm_user_pause(p->mm);
  uint64 addr=p->mm->sz,result=addr;
  if(t==SBRK_EAGER || n<0) {
    if(growproc(n))result=~0UL;
  } else {
    uint64 upper=p->syscall_abi==ABI_LINUX?SIGTRAMP:TF_BANK_BASE;
    if(addr>upper || (uint64)n>upper-addr)result=~0UL;
    else {mm_pt_lock(p->mm);p->mm->sz=addr+n;mm_pt_unlock(p->mm);}
  }
  mm_user_resume(p->mm);mm_vm_unlock(p->mm);
  if(result!=~0UL && n)proc_publish_vm(p);
  return result;
}

uint64
sys_pause(void)
{
  int n;
  uint ticks0;

  argint(0, &n);
  if (n < 0)
    n = 0;
  acquire(&tickslock);
  ticks0 = ticks;
  while (ticks - ticks0 < n) {
    if (killed(myproc())) {
      release(&tickslock);
      return -1;
    }
    if (sleep_prepare_interruptible(&ticks) < 0) {
      release(&tickslock);
      return -1;
    }
    release(&tickslock);
    sleep();
    acquire(&tickslock);
  }
  release(&tickslock);
  return 0;
}

uint64
sys_kill(void)
{
  int pid;

  argint(0, &pid);
  return kkill(pid);
}

// return how many clock tick interrupts have occurred
// since start.
uint64
sys_uptime(void)
{
  uint xticks;

  acquire(&tickslock);
  xticks = ticks;
  release(&tickslock);
  return xticks;
}
