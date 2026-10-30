#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"
#include "vm.h"

uint64
sys_exit(void)
{
  int n;
  argint(0, &n);
  kexit(n);
  return 0; // not reached
}

// 当前内核没有 Linux 线程组；单线程 exit 与 exit_group 均结束进程。
uint64
sys_linux_exit(void)
{
  int status;
  argint(0, &status);
  kexit(status & 0xff);
  return 0;
}

// Linux brk 的失败结果是原 break，不是 -errno。
// 临时布局将堆放在解释器及栈之后；限制堆大小以防耗尽整个内核。
#define LINUX_BRK_LIMIT (32ULL * 1024 * 1024)
uint64
sys_linux_brk(void)
{
  struct proc *p = myproc();
  uint64 requested, old = p->linux_brk;
  argaddr(0, &requested);
  if (!requested || requested < p->linux_brk_min || requested >= TRAPFRAME ||
      requested - p->linux_brk_min > LINUX_BRK_LIMIT)
    return old;
  if (requested > old) {
    if (!uvmalloc(p->pagetable, old, requested, PTE_W))
      return old;
  } else if (requested < old) {
    uvmdealloc(p->pagetable, old, requested);
  }
  p->linux_brk = requested;
  if (p->sz < requested) p->sz = requested;
  return requested;
}

// Initial mmap implementation: private anonymous mappings, eagerly allocated.
// Reserve the preceding 32 MiB for brk so the two allocators never overlap.
uint64
sys_linux_mmap(void)
{
  struct proc *p = myproc();
  uint64 addr, len, prot, flags, fd, off;
  argaddr(0, &addr); argaddr(1, &len); argaddr(2, &prot);
  argaddr(3, &flags); argaddr(4, &fd); argaddr(5, &off);
  if (!len || len > LINUX_BRK_LIMIT || (prot & ~7ULL) ||
      flags != 0x22 || fd != ~0ULL || off || addr)
    return -22;
  if (!(prot & 1) || ((prot & 2) && !(prot & 1)))
    return -95; // unsupported protection, not a silently widened mapping
  uint64 base = PGROUNDUP(p->linux_brk_min + LINUX_BRK_LIMIT);
  if (base < PGROUNDUP(p->sz)) base = PGROUNDUP(p->sz);
  uint64 end = base + PGROUNDUP(len);
  if (end < base || end >= TRAPFRAME) return -12;
  int perm = ((prot & 2) ? PTE_W : 0) | ((prot & 4) ? PTE_X : 0);
  if (!uvmalloc(p->pagetable, base, end, perm)) return -12;
  p->sz = end;
  return base;
}

uint64
sys_getpid(void)
{
  return myproc()->pid;
}

// 父进程指针受 wait_lock 保护，退出重绑定也使用同一把锁。
extern struct spinlock wait_lock;

uint64
sys_linux_getppid(void)
{
  struct proc *p = myproc();
  int pid;

  acquire(&wait_lock);
  pid = p->parent ? p->parent->pid : 0;
  release(&wait_lock);
  return pid;
}

// Linux ABI personality information; release denotes the compatibility ABI,
// not a claim that this kernel is built from Linux sources.
struct linux_time { long sec; long subsec; };

static uint64
realtime_ns(void)
{
  // Reading the low register latches the high register in QEMU's goldfish RTC.
  volatile uint *rtc = (volatile uint *)RTC0;
  uint low = rtc[0];
  uint high = rtc[1];
  return ((uint64)high << 32) | low;
}

uint64
sys_linux_gettimeofday(void)
{
  uint64 addr, tz;
  argaddr(0, &addr); argaddr(1, &tz);
  struct proc *p = myproc();
  uint64 ns = realtime_ns();
  struct linux_time tv = { ns / 1000000000ULL, (ns % 1000000000ULL) / 1000 };
  if (addr && copyout(p->pagetable, p->sz, addr, (char *)&tv, sizeof(tv)) < 0)
    return -14;
  if (tz) {
    int zone[2] = {0, 0};
    if (copyout(p->pagetable, p->sz, tz, (char *)zone, sizeof(zone)) < 0)
      return -14;
  }
  return 0;
}

uint64
sys_linux_clock_gettime(void)
{
  int clock;
  uint64 addr, ns;
  argint(0, &clock); argaddr(1, &addr);
  if (clock == 0) ns = realtime_ns();
  else if (clock == 1) ns = r_time() * 100; // QEMU virt timebase: 10 MHz
  else return -22;
  struct linux_time ts = { ns / 1000000000ULL, ns % 1000000000ULL };
  struct proc *p = myproc();
  return copyout(p->pagetable, p->sz, addr, (char *)&ts, sizeof(ts)) < 0 ? -14 : 0;
}

uint64
sys_linux_nanosleep(void)
{
  uint64 addr, rem;
  struct linux_time ts;
  struct proc *p = myproc();
  argaddr(0, &addr); argaddr(1, &rem);
  if (copyin(p->pagetable, p->sz, (char *)&ts, addr, sizeof(ts)) < 0) return -14;
  if (ts.sec < 0 || ts.subsec < 0 || ts.subsec >= 1000000000L ||
      ts.sec > 0x7fffffffL / 10) return -22;
  uint duration = ts.sec * 10 + (ts.subsec + 99999999) / 100000000;
  acquire(&tickslock);
  uint start = ticks;
  while (ticks - start < duration) {
    if (killed(p)) {
      uint left = duration - (ticks - start);
      release(&tickslock);
      if (rem) {
        struct linux_time rest = { left / 10, (left % 10) * 100000000L };
        if (copyout(p->pagetable, p->sz, rem, (char *)&rest, sizeof(rest)) < 0)
          return -14;
      }
      return -4;
    }
    sleep_prepare(&ticks);
    release(&tickslock);
    sleep();
    acquire(&tickslock);
  }
  release(&tickslock);
  return 0;
}

uint64
sys_linux_times(void)
{
  uint64 addr;
  argaddr(0, &addr);
  struct proc *p = myproc();
  // Timer interrupts account in 100 ms intervals; Linux CLOCK_TICK is 10 ms.
  long tms[4] = { p->user_ticks * 10, p->system_ticks * 10,
                  p->child_user_ticks * 10, p->child_system_ticks * 10 };
  if (addr && copyout(p->pagetable, p->sz, addr, (char *)tms, sizeof(tms)) < 0)
    return -14;
  return r_time() / 100000; // 100 Hz on QEMU's 10 MHz timebase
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
  safestrcpy(u.name[4], "riscv64", 65);
  argaddr(0, &addr);
  struct proc *p = myproc();
  if (copyout(p->pagetable, p->sz, addr, (char *)&u, sizeof(u)) < 0)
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
  uint64 flags, stack;
  argaddr(0, &flags);
  argaddr(1, &stack);
  // A separate address space with SIGCHLD is fork/clone without sharing.
  if (flags != 17) return -22;
  if (stack && (stack & 15)) return -22;
  int pid = kclone(stack);
  return pid < 0 ? -11 : pid;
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
  uint64 addr;
  int t;
  int n;

  argint(0, &n);
  argint(1, &t);
  addr = myproc()->sz;

  if (t == SBRK_EAGER || n < 0) {
    if (growproc(n) < 0) {
      return -1;
    }
  } else {
    // Lazily allocate memory for this process: increase its memory
    // size but don't allocate memory. If the processes uses the
    // memory, vmfault() will allocate it.
    if (addr + n < addr)
      return -1;
    if (addr + n > TRAPFRAME)
      return -1;
    myproc()->sz += n;
  }
  return addr;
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
    sleep_prepare(&ticks);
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
