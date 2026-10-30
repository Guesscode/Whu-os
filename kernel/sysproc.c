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
  uint64 requested, old = p->sz;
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
  p->sz = requested;
  return requested;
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

uint64
sys_linux_sched_yield(void)
{
  yield();
  return 0;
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
