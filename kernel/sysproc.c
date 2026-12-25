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
#include "page.h"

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

// One hart can publish a single new heap leaf under PT alone if no VM
// transaction is in flight. Keep directory allocation and every shared
// address space on the general path. No lock is dropped across publication.
static int
brk_extend_leaf(struct mm_context *mm, uint64 requested, int admitted)
{
  if (boot_info.cpu_count != 1) return 0;
  int grew = 0;
  mm_pt_lock(mm);
  uint64 first = PGROUNDUP(mm->linux_brk);
  if (requested > first && requested - first <= PGSIZE && requested < SIGTRAMP &&
      requested - mm->linux_brk_min <= LINUX_BRK_LIMIT && !mm->vm_busy &&
      !mm->user_gate && mm->user_active == (uint64)admitted &&
      __atomic_load_n(&mm->live, __ATOMIC_ACQUIRE) == 1) {
    pte_t *pte = walk(mm->root, first, 0);
    void *page;
    if (pte && !*pte && !page_alloc(0, PAGE_ZERO, &page)) {
      uint64 leaf = pte_leaf(kva_to_pa((uint64)page), PTE_R | PTE_W | PTE_U);
      __atomic_store_n(pte, leaf, __ATOMIC_RELEASE);
#if defined(__riscv)
      asm volatile("sfence.vma %0, zero" :: "r"(first) : "memory");
#else
      uint64 pair = first & ~(2UL * PGSIZE - 1);
      uint64 asid = mm_user_asid(mm);
      io_fence();
      asm volatile("invtlb 0x5, %0, %1" :: "r"(asid), "r"(pair) : "memory");
#endif
      mm->linux_brk = requested;
      if (mm->sz < requested) mm->sz = requested;
      mm->published_vm_bytes += PGSIZE;
      mm->published_resident_pages++;
      grew = 1;
    }
  }
  mm_pt_unlock(mm);
  return grew;
}

// While the sole hart still owns user admission, an existing leaf
// table needs no directory allocation or wait. Keep the full syscall
// for nonresident directories, shared heaps, large results and errors.
int
linux_brk_user_ready(struct proc *p)
{
  uint64 requested = p->trapframe->a0;
  if (!requested || requested > 0x7fffffff || p->wait_restart.active ||
      p->wait_restart.buffer) return -1;
  if (!brk_extend_leaf(p->mm, requested, 1)) return -1;
  return (int)requested;
}

// Linux brk 的失败结果是原 break，不是 -errno。
// 临时布局将堆放在解释器及栈之后；限制堆大小以防耗尽整个内核。
uint64
sys_linux_brk(void)
{
  struct proc *p=myproc();uint64 requested;
  argaddr(0,&requested);
  if (!requested) {
    mm_pt_lock(p->mm);
    uint64 current = p->mm->linux_brk;
    mm_pt_unlock(p->mm);
    return current;
  }
  if (brk_extend_leaf(p->mm, requested, 0)) return requested;
  mm_vm_lock(p->mm);mm_user_pause(p->mm);
  uint64 old=p->mm->linux_brk,result=old;
  int refresh = 0;
  if(requested==old || requested<p->mm->linux_brk_min || requested>=SIGTRAMP ||
     requested-p->mm->linux_brk_min>LINUX_BRK_LIMIT)goto done;
  uint64 first = PGROUNDUP(old), last = PGROUNDUP(requested);
  refresh = first != last;
  uint64 added = 0;
  if(requested>old) {
    // Sample before changing any PTE. A peer leaving a shared mm during
    // growth must not turn a partially published mapping into a delta.
    if (refresh && boot_info.cpu_count == 1 &&
        __atomic_load_n(&p->mm->live, __ATOMIC_ACQUIRE) == 1)
      added = last - first;
    if(!uvmalloc(p->mm->root,old,requested,PTE_W))goto done;
  } else if(requested<old) {
    uvmdealloc(p->mm->root,old,requested);
    linux_mlock_remove(p->mm, PGROUNDUP(requested), PGROUNDUP(old));
  }
  mm_pt_lock(p->mm);
  p->mm->linux_brk = requested;
  if (p->mm->sz < requested) p->mm->sz = requested;
  // uvmalloc installs every new heap page eagerly. mmap starts above
  // the reserved heap, so neither stack reservations nor VMA holes change.
  if (added) {
    p->mm->published_vm_bytes += added;
    p->mm->published_resident_pages += added / PGSIZE;
    refresh = 0;
  }
  mm_pt_unlock(p->mm);
  result = requested;
done:
  // A concurrent observer could have sampled a partial growth before an
  // allocation failure rolled it back. Refresh even on that failure path.
  if (refresh) mm_publish_vm(p->mm, 1);
  mm_user_resume(p->mm);mm_vm_unlock(p->mm);return result;
}

uint64
sys_linux_msync(void)
{
  uint64 address, length, flags;
  argaddr(0, &address);
  argaddr(1, &length);
  argaddr(2, &flags);
  return linux_msync(myproc(), address, length, flags);
}

uint64
sys_linux_mlock(void)
{
  uint64 address, length;
  argaddr(0, &address);
  argaddr(1, &length);
  return linux_mlock(myproc(), address, length, LINUX_MLOCK_IMMEDIATE);
}

uint64
sys_linux_mlock2(void)
{
  uint64 address, length;
  int flags;
  argaddr(0, &address);
  argaddr(1, &length);
  argint(2, &flags);
  if (flags & ~LINUX_MLOCK_ONFAULT) return -22;
  return linux_mlock(myproc(), address, length,
                     flags ? LINUX_MLOCK_ONFAULT : LINUX_MLOCK_IMMEDIATE);
}

uint64
sys_linux_munlock(void)
{
  uint64 address, length;
  argaddr(0, &address);
  argaddr(1, &length);
  return linux_mlock(myproc(), address, length, LINUX_MUNLOCK);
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
sys_linux_setpgid(void)
{
  int pid, pgid;
  argint(0, &pid);
  argint(1, &pgid);
  return proc_setpgid(pid, pgid);
}

uint64
sys_linux_getpgid(void)
{
  int pid;
  argint(0, &pid);
  return proc_get_group_id(pid, 0);
}

uint64
sys_linux_getsid(void)
{
  int pid;
  argint(0, &pid);
  return proc_get_group_id(pid, 1);
}

uint64
sys_linux_setsid(void)
{
  return proc_new_session();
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

enum {
  LINUX_CLOCK_REALTIME = 0,
  LINUX_CLOCK_MONOTONIC = 1,
  LINUX_CLOCK_PROCESS_CPUTIME = 2,
  LINUX_CLOCK_THREAD_CPUTIME = 3,
  LINUX_CLOCK_MONOTONIC_RAW = 4,
  LINUX_CLOCK_REALTIME_COARSE = 5,
  LINUX_CLOCK_MONOTONIC_COARSE = 6,
  LINUX_CLOCK_BOOTTIME = 7,
  LINUX_CLOCK_REALTIME_ALARM = 8,
  LINUX_CLOCK_BOOTTIME_ALARM = 9,
  LINUX_CLOCK_TAI = 11,
};

// Coarse Linux clocks quantize the hardware counter in 10 ms steps.
// Keep this granularity independent of the scheduler and accounting tick.
#define LINUX_COARSE_CLOCK_NS 10000000UL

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

enum { CPUCLOCK_KIND_MASK = 3, CPUCLOCK_VIRT = 1, CPUCLOCK_SCHED = 2,
       CPUCLOCK_PERTHREAD = 4, CPUCLOCK_SHIFT = 3 };

static int
linux_thread_cpu_time(int tid, int kind, struct linux_time *ts)
{
  struct linux_cpu_usage usage;
  uint64 elapsed;
  int sched = kind == CPUCLOCK_SCHED;
  int error = proc_thread_cpu_time(tid, ts && !sched ? &usage : 0, ts && sched ? &elapsed : 0);
  if (error || !ts) return error;

  uint64 hz = clock_frequency();
  if (sched) {
    ts->sec = elapsed / hz;
    ts->subsec = clock_ticks_to_ns(elapsed % hz);
  } else {
    elapsed = usage.user;
    if (kind != CPUCLOCK_VIRT) elapsed += usage.system;
    hz /= clock_tick_interval();
    ts->sec = elapsed / hz;
    ts->subsec = (elapsed % hz) * (1000000000UL / hz);
  }
  return 0;
}

static int
linux_thread_clock_read(int clock, struct linux_time *ts)
{
  int kind = clock & CPUCLOCK_KIND_MASK;
  if (clock >= 0 || !(clock & CPUCLOCK_PERTHREAD) || kind > CPUCLOCK_SCHED)
    return -22;
  return linux_thread_cpu_time((~(uint)clock) >> CPUCLOCK_SHIFT, kind, ts);
}

static int
linux_clock_read(int clock, struct linux_time *ts)
{
  if ((uint)clock > LINUX_CLOCK_BOOTTIME_ALARM && clock != LINUX_CLOCK_TAI)
    return linux_thread_clock_read(clock, ts);
  if (clock == LINUX_CLOCK_THREAD_CPUTIME)
    return linux_thread_cpu_time(0, CPUCLOCK_SCHED, ts);
  if (clock == LINUX_CLOCK_PROCESS_CPUTIME) {
    struct task_group *group = myproc()->group;
    proc_signal_lock();
    uint64 elapsed = proc_group_sched_runtime_locked(group);
    proc_signal_unlock();
    uint64 hz = clock_frequency();
    ts->sec = elapsed / hz;
    ts->subsec = clock_ticks_to_ns(elapsed % hz);
  } else if (clock == LINUX_CLOCK_REALTIME || clock == LINUX_CLOCK_REALTIME_COARSE ||
             clock == LINUX_CLOCK_REALTIME_ALARM || clock == LINUX_CLOCK_TAI) {
    uint64 ns;
    int error = clock == LINUX_CLOCK_TAI ? boot_tai_ns(&ns) : boot_realtime_ns(&ns);
    if (error) return error;
    ts->sec = ns / 1000000000UL;
    ts->subsec = ns % 1000000000UL;
  } else {
    // The guest has neither clock disciplining nor system suspend.
    // Split before converting: the hardware counter can represent more
    // uptime than a single 64-bit count of nanoseconds can hold.
    uint64 ticks_now = r_time(), hz = clock_frequency();
    uint64 seconds = ticks_now / hz;
    if (seconds > 0x7fffffffffffffffUL) return -75;
    ts->sec = seconds;
    ts->subsec = clock_ticks_to_ns(ticks_now % hz);
  }
  if (clock == LINUX_CLOCK_REALTIME_COARSE || clock == LINUX_CLOCK_MONOTONIC_COARSE)
    ts->subsec -= ts->subsec % LINUX_COARSE_CLOCK_NS;
  return 0;
}

#if defined(__riscv)
// A fresh hardware sample, with the same epoch and precision as the full
// syscall. Only the admitted single-hart trap may use the resident alias.
// Never fetch or retain user data across a possible fault or sleep.
int
linux_clock_user_ready(struct proc *p)
{
  struct trapframe *tf = p->trapframe;
  int timeval = tf->a7 == LINUX_SYS_gettimeofday;
  int clock = timeval ? LINUX_CLOCK_REALTIME : (int)tf->a0;
  uint64 addr = timeval ? tf->a0 : tf->a1;
  if ((timeval && tf->a1) || !addr || p->wait_restart.active ||
      p->wait_restart.buffer || p->mm->used_p3_shared ||
      boot_info.cpu_count != 1 || intr_get())
    return -1;

  // Keep CPU clocks and the existing MONOTONIC page certification on
  // their original paths. Only nonblocking clock sources belong here.
  switch (clock) {
  case LINUX_CLOCK_REALTIME:
  case LINUX_CLOCK_MONOTONIC_RAW:
  case LINUX_CLOCK_REALTIME_COARSE:
  case LINUX_CLOCK_MONOTONIC_COARSE:
  case LINUX_CLOCK_BOOTTIME:
    break;
  default:
    return -1;
  }
  struct linux_time now;
  char *dst = vm_resident_span_irqoff(p->mm->root, addr, sizeof(now), 1);
  if (!dst || linux_clock_read(clock, &now)) return -1;
  if (timeval) now.subsec /= 1000;
  memmove(dst, &now, sizeof(now));
  p->mm->copy_seq++;
  return 0;
}
#endif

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
  if (copyout(p->mm->root, p->mm->sz, addr, (char *)&ts, sizeof(ts)) < 0)
    return -14;
#if defined(__riscv)
  if (clock == LINUX_CLOCK_MONOTONIC) {
    uint64 hz = clock_frequency();
    p->trapframe->clock_ns_scale = 1000000000UL % hz ? 0 : 1000000000UL / hz;
    p->trapframe->clock_page = PGROUNDDOWN(addr);
  }
#endif
  return 0;
}

uint64
sys_linux_clock_getres(void)
{
  int clock;
  uint64 addr;
  argint(0, &clock);
  argaddr(1, &addr);
  if (clock == LINUX_CLOCK_TAI) {
    uint64 now;
    int error = boot_tai_ns(&now);
    if (error) return error;
  }
  int uses_tick = 0;
  if ((uint)clock > LINUX_CLOCK_BOOTTIME_ALARM && clock != LINUX_CLOCK_TAI) {
    int error = linux_thread_clock_read(clock, 0);
    if (error) return error;
    uses_tick = (clock & CPUCLOCK_KIND_MASK) != CPUCLOCK_SCHED;
  }
  if (!addr) return 0;

  uint64 hz = clock_frequency();
  uint64 ns = (1000000000UL + hz - 1) / hz;
  if (uses_tick) {
    hz /= clock_tick_interval();
    ns = (1000000000UL + hz - 1) / hz;
  } else if (clock == LINUX_CLOCK_REALTIME_COARSE || clock == LINUX_CLOCK_MONOTONIC_COARSE) {
    ns = LINUX_COARSE_CLOCK_NS;
  }
  struct linux_time resolution = {0, ns};
  struct proc *p = myproc();
  return copyout(p->mm->root, p->mm->sz, addr, (char *)&resolution, sizeof(resolution)) < 0 ? -14 : 0;
}

// Keep the timespec split to retain long waits beyond uint64 nanoseconds.
static uint64
sleep_deadline(uint64 base, uint64 sec, uint64 ns, uint64 hz)
{
  uint64 ticks=clock_ns_to_ticks(ns);
  uint64 available=~0UL-base;
  if (ticks>available || sec>(available-ticks)/hz)
    return ~0UL;
  return base+sec*hz+ticks;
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
    uint64 deadline;
    if (!absolute || clock==1) {
      deadline=sleep_deadline(absolute ? 0 : start,ts.sec,ts.subsec,hz);
    } else {
      uint64 seconds=(uint64)ts.sec-sec;
      long nanos=ts.subsec-(long)ns;
      if (nanos<0) { seconds--; nanos+=1000000000L; }
      deadline=sleep_deadline(r_time(),seconds,nanos,hz);
    }
    if (boot_clock_sleep_until(deadline)==-LINUX_EQUIESCE)
      return -LINUX_EQUIESCE;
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
  // The thread CPU clock has no sleep operation. Detect it before reading
  // the timespec or interpreting flags.
  if (clock == LINUX_CLOCK_THREAD_CPUTIME) return -95;
  // Supported clock/flag subset: no CPU timers, alarms or time namespaces.
  if ((clock != LINUX_CLOCK_REALTIME && clock != LINUX_CLOCK_MONOTONIC &&
       clock != LINUX_CLOCK_BOOTTIME && clock != LINUX_CLOCK_TAI) || (flags & ~1)) return -22;
  if (clock == LINUX_CLOCK_TAI && !(flags & 1)) {
    uint64 now;
    int error = boot_tai_ns(&now);
    if (error) return error;
  }
  return linux_clock_sleep(clock, flags & 1, addr, rem);
}

uint64
sys_linux_times(void)
{
  uint64 addr;
  argaddr(0, &addr);
  struct proc *p = myproc();
  if (addr) {
    long tms[4];
    proc_times(tms);
    if (copyout(p->mm->root, p->mm->sz, addr, (char *)tms, sizeof(tms)) < 0)
      return -14;
  }
  return r_time() / (clock_frequency()/100);
}

// All tasks currently share the initial UTS namespace.
enum { UTS_NAME_SIZE = 65 };
static struct spinlock uts_lock = {.name = "utsname"};
static struct linux_utsname {
  char sysname[UTS_NAME_SIZE], nodename[UTS_NAME_SIZE], release[UTS_NAME_SIZE];
  char version[UTS_NAME_SIZE], machine[UTS_NAME_SIZE], domainname[UTS_NAME_SIZE];
} uts = {
  .sysname = LINUX_UTS_SYSNAME, .nodename = "xv6", .release = LINUX_UTS_RELEASE,
  .version = LINUX_UTS_VERSION, .machine = ARCH_NAME,
};

uint64
sys_linux_uname(void)
{
  struct linux_utsname snapshot;
  uint64 addr;
  argaddr(0, &addr);
  struct proc *p = myproc();
  acquire(&uts_lock);
  snapshot = uts;
  release(&uts_lock);
  if (copyout(p->mm->root, p->mm->sz, addr, (char *)&snapshot, sizeof(snapshot)) < 0)
    return -14;
  return 0;
}

static uint64
linux_set_uts_name(char *field)
{
  struct proc *p = myproc();
  if (!(p->caps.effective & LINUX_CAP_SYS_ADMIN)) return -1;
  uint64 address;
  int length;
  argaddr(0, &address);
  argint(1, &length);
  if (length < 0 || length >= UTS_NAME_SIZE) return -22;
  char name[UTS_NAME_SIZE] = {0};
  if (length && copyin(p->mm->root, p->mm->sz, name, address, length) < 0)
    return -14;
  acquire(&uts_lock);
  memmove(field, name, sizeof(name));
  release(&uts_lock);
  return 0;
}

uint64 sys_linux_sethostname(void) { return linux_set_uts_name(uts.nodename); }
uint64 sys_linux_setdomainname(void) { return linux_set_uts_name(uts.domainname); }

uint64
sys_linux_membarrier(void)
{
  enum {
    QUERY = 0, GLOBAL = 1, GLOBAL_EXPEDITED = 2, REGISTER_GLOBAL = 4,
    PRIVATE_EXPEDITED = 8, REGISTER_PRIVATE = 16,
  };
  int command, flags;
  argint(0, &command);
  argint(1, &flags);
  if (flags) return -22;
  // A single CPU needs a local fence; a multi-CPU run needs remote fences.
  int supported = boot_info.cpu_count == 1 ?
      GLOBAL | GLOBAL_EXPEDITED | REGISTER_GLOBAL | PRIVATE_EXPEDITED | REGISTER_PRIVATE : 0;
  if (command == QUERY) return supported;
  if (!supported) return -22;

  struct mm_context *mm = myproc()->mm;
  switch (command) {
  case REGISTER_GLOBAL:
  case REGISTER_PRIVATE:
    __atomic_fetch_or(&mm->membarrier_registrations, command, __ATOMIC_SEQ_CST);
    return 0;
  case PRIVATE_EXPEDITED:
    if (!(__atomic_load_n(&mm->membarrier_registrations, __ATOMIC_ACQUIRE) & REGISTER_PRIVATE))
      return -1;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    return 0;
  case GLOBAL:
  case GLOBAL_EXPEDITED:
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    return 0;
  default:
    return -22;
  }
}

uint64
sys_linux_personality(void)
{
  int flags;
  argint(0, &flags);
  struct proc *p = myproc();
  uint previous = p->personality;
  if ((uint)flags != 0xffffffffU)
    p->personality = flags;
  return previous;
}

static uint64
linux_sched_set(int tid, int policy, int reset_on_fork, uint64 address)
{
  int priority;
  if (tid < 0 || !address) return -22;
  struct proc *p=myproc();
  if (copyin(p->mm->root,p->mm->sz,(char *)&priority,address,sizeof(priority)) < 0)
    return -14;
  if (policy != KEEP_SCHED_POLICY) {
    int realtime = policy == SCHED_FIFO || policy == SCHED_RR;
    if (realtime ? priority < 1 || priority > 99 : priority != 0) return -22;
  }
  return proc_sched_set_priority(tid, priority, policy, reset_on_fork);
}

uint64
sys_linux_sched_setparam(void)
{
  int tid;
  uint64 address;
  argint(0, &tid);
  argaddr(1, &address);
  return linux_sched_set(tid, KEEP_SCHED_POLICY, 0, address);
}

uint64
sys_linux_sched_setscheduler(void)
{
  int tid, policy;
  uint64 address;
  argint(0, &tid);
  argint(1, &policy);
  argaddr(2, &address);
  int reset_on_fork = !!(policy & SCHED_RESET_ON_FORK);
  policy &= ~SCHED_RESET_ON_FORK;
  if (policy != SCHED_OTHER && policy != SCHED_FIFO && policy != SCHED_RR &&
      policy != SCHED_BATCH && policy != SCHED_IDLE) return -22;
  return linux_sched_set(tid, policy, reset_on_fork, address);
}

uint64
sys_linux_sched_getscheduler(void)
{
  int tid;
  argint(0,&tid);
  return proc_sched_policy_flags(tid);
}

uint64
sys_linux_sched_rr_get_interval(void)
{
  int tid;
  uint64 address;
  argint(0, &tid);
  argaddr(1, &address);
  int policy = proc_sched_policy(tid);
  if (policy < 0) return policy;
  uint64 interval = policy == SCHED_FIFO ? 0 : proc_sched_quantum_ns();
  struct linux_time result = {interval / 1000000000UL, interval % 1000000000UL};
  if (address > MAXVA - sizeof(result)) return -14;
  struct proc *p = myproc();
  linux_mmap_prepare_user(p, address, sizeof(result), 2);
  return copyout(p->mm->root, p->mm->sz, address, (char *)&result, sizeof(result)) < 0 ? -14 : 0;
}

uint64
sys_linux_sched_getparam(void)
{
  int tid;
  uint64 address;
  argint(0,&tid);argaddr(1,&address);
  if (!address) return -22;
  int priority=proc_sched_priority(tid);
  if (priority<0) return priority;
  struct proc *p=myproc();
  return copyout(p->mm->root,p->mm->sz,address,(char *)&priority,sizeof(priority))<0 ? -14 : 0;
}

uint64
sys_linux_sched_getaffinity(void)
{
  _Static_assert(NCPU <= 64,"one-word online CPU mask");
  int tid, size;
  uint64 address;
  argint(0,&tid);argint(1,&size);argaddr(2,&address);
  if ((uint)size<sizeof(uint64) || (uint)size%sizeof(uint64)) return -22;
  int status=proc_sched_priority(tid);
  if (status<0) return status==-22 ? -3 : status;
  uint64 mask=__atomic_load_n(&boot_online_mask,__ATOMIC_ACQUIRE);
  struct proc *p=myproc();
  if (!address || copyout(p->mm->root,p->mm->sz,address,(char *)&mask,sizeof(mask))<0)
    return -14;
  return sizeof(mask);
}

uint64
sys_linux_sched_setaffinity(void)
{
  int tid, size;
  uint64 address, mask=0;
  argint(0,&tid);argint(1,&size);argaddr(2,&address);
  uint len=size;
  if (len>sizeof(mask)) len=sizeof(mask);
  struct proc *p=myproc();
  if (!address || (len && copyin(p->mm->root,p->mm->sz,(char *)&mask,address,len)<0))
    return -14;
  int status = proc_sched_affinity_access(tid);
  if (status) return status;
  uint64 online=__atomic_load_n(&boot_online_mask,__ATOMIC_ACQUIRE);
  if (!(mask&online)) return -22;
  // Every online CPU is already eligible. A stricter SMP mask requires
  // migration support and is diagnosed by a separate candidate.
  return (mask&online)==online ? 0 : -95;
}

static int
store_cpu_location(struct proc *p, uint64 address, uint value)
{
  if (!address) return 0;
  if (address > MAXVA - sizeof(value)) return -14;
  linux_mmap_prepare_user(p, address, sizeof(value), 2);
  return copyout(p->mm->root, p->mm->sz, address, (char *)&value, sizeof(value)) < 0 ? -14 : 0;
}

uint64
sys_linux_getcpu(void)
{
  uint64 cpu_address, node_address;
  argaddr(0, &cpu_address);
  argaddr(1, &node_address);
  struct proc *p = myproc();
  push_off();
  uint cpu = cpuid();
  pop_off();
  int cpu_error = store_cpu_location(p, cpu_address, cpu);
  // Both supported QEMU platforms expose a single memory node.
  int node_error = store_cpu_location(p, node_address, 0);
  return cpu_error ? cpu_error : node_error;
}

// Priority range queries describe the Linux policy, independently of which
// policies this kernel can install on a task.
static int
linux_sched_priority_limit(int realtime_limit)
{
  int policy;
  argint(0, &policy);
  switch (policy) {
  case SCHED_FIFO:
  case SCHED_RR:
    return realtime_limit;
  case SCHED_OTHER:
  case SCHED_BATCH:
  case SCHED_IDLE:
  case SCHED_DEADLINE:
  case SCHED_EXT:
    return 0;
  default:
    return -22;
  }
}

uint64
sys_linux_sched_get_priority_max(void)
{
  return linux_sched_priority_limit(99);
}

uint64
sys_linux_sched_get_priority_min(void)
{
  return linux_sched_priority_limit(1);
}

uint64
sys_linux_sched_yield(void)
{
  proc_sched_rotate();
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
      (features & ~(tid_flags | sharing | ignored | LINUX_CLONE_VM |
                    LINUX_CLONE_THREAD | LINUX_CLONE_PARENT | LINUX_CLONE_VFORK)) ||
      ((flags & LINUX_CLONE_SIGHAND) && !(flags & LINUX_CLONE_VM)) ||
      (thread && (flags & LINUX_CLONE_VFORK)) ||
      (thread && !(flags&LINUX_CLONE_SIGHAND))) return -22;
  // Legacy Linux clone passes the supplied SP through unchanged. The libc
  // trampoline, including old RV musl with SP % 16 == 8, restores its C ABI.
  // On UP a creator can fill the task table in one slice while its
  // children are still waiting to run. Give runnable tasks one turn
  // before the allocation. A genuinely full table still returns EAGAIN.
  if (thread && boot_info.cpu_count == 1 && proc_slots_pressure() &&
      proc_sched_policy(0) == SCHED_OTHER)
    yield();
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

uint64
sys_linux_getuid(void)
{
  return myproc()->uids.real;
}

uint64
sys_linux_geteuid(void)
{
  return myproc()->uids.effective;
}

static int
copy_id_triplet(uint real, uint effective, uint saved)
{
  struct proc *p = myproc();
  uint ids[] = {real, effective, saved};
  for (uint i = 0; i < NELEM(ids); i++) {
    uint64 address;
    argaddr(i, &address);
    linux_mmap_prepare_user(p, address, sizeof(ids[i]), 2);
    if (copyout(p->mm->root, p->mm->sz, address, (char *)&ids[i], sizeof(ids[i])) < 0)
      return -14;
  }
  return 0;
}

uint64
sys_linux_getresuid(void)
{
  struct proc *p = myproc();
  acquire(&p->lock);
  struct linux_uids ids = p->uids;
  release(&p->lock);
  return copy_id_triplet(ids.real, ids.effective, ids.saved);
}

// Hold the task lock across the authorization and credential publication.
static void
commit_uids_locked(struct proc *p, struct linux_uids ids, int fsuid_only)
{
  struct linux_caps caps = p->caps;
  linux_caps_fix_uid(&caps, &p->uids, &ids, fsuid_only);
  if (p->uids.effective != ids.effective || p->uids.filesystem != ids.filesystem)
    p->parent_death_signal = 0;
  if (p->uids.effective != ids.effective || p->uids.filesystem != ids.filesystem ||
      (p->caps.permitted & ~caps.permitted))
    mm_set_dumpable(p->mm, 0);
  p->uids = ids;
  p->caps = caps;
}

uint64
sys_linux_setuid(void)
{
  int uid;
  argint(0, &uid);
  struct proc *p = myproc();
  acquire(&p->lock);
  struct linux_uids ids = p->uids;
  int rc = linux_uids_setuid(&ids, (uint)uid, !!(p->caps.effective & LINUX_CAP_SETUID));
  if (!rc) commit_uids_locked(p, ids, 0);
  release(&p->lock);
  return rc;
}

uint64
sys_linux_setreuid(void)
{
  int real, effective;
  argint(0, &real);
  argint(1, &effective);
  struct proc *p = myproc();
  acquire(&p->lock);
  struct linux_uids ids = p->uids;
  int rc = linux_uids_setreuid(&ids, (uint)real, (uint)effective,
                              !!(p->caps.effective & LINUX_CAP_SETUID));
  if (!rc) commit_uids_locked(p, ids, 0);
  release(&p->lock);
  return rc;
}

uint64
sys_linux_setresuid(void)
{
  int real, effective, saved;
  argint(0, &real);
  argint(1, &effective);
  argint(2, &saved);
  struct proc *p = myproc();
  acquire(&p->lock);
  struct linux_uids ids = p->uids;
  int rc = linux_uids_setresuid(&ids, (uint)real, (uint)effective, (uint)saved,
                               !!(p->caps.effective & LINUX_CAP_SETUID));
  if (!rc) commit_uids_locked(p, ids, 0);
  release(&p->lock);
  return rc;
}

uint64
sys_linux_setfsuid(void)
{
  int uid;
  argint(0, &uid);
  struct proc *p = myproc();
  acquire(&p->lock);
  struct linux_uids ids = p->uids;
  uint previous = linux_uids_setfsuid(&ids, (uint)uid, !!(p->caps.effective & LINUX_CAP_SETUID));
  if (ids.filesystem != previous) commit_uids_locked(p, ids, 1);
  release(&p->lock);
  return previous;
}

uint64
sys_linux_getgid(void)
{
  return myproc()->gids.real;
}

uint64
sys_linux_getegid(void)
{
  return myproc()->gids.effective;
}

uint64
sys_linux_getresgid(void)
{
  struct linux_gids ids = myproc()->gids;
  return copy_id_triplet(ids.real, ids.effective, ids.saved);
}

static void
commit_gids(struct proc *p, struct linux_gids ids)
{
  acquire(&p->lock);
  if (p->gids.effective != ids.effective || p->gids.filesystem != ids.filesystem) {
    mm_set_dumpable(p->mm, 0);
    p->parent_death_signal = 0;
  }
  p->gids = ids;
  release(&p->lock);
}

static int
gid_in_ids(const struct linux_gids *ids, uint gid)
{
  return gid == ids->real || gid == ids->effective || gid == ids->saved;
}

uint64
sys_linux_setgid(void)
{
  int gid;
  argint(0, &gid);
  if (gid == -1) return -22;
  struct proc *p = myproc();
  uint value = (uint)gid;
  struct linux_gids ids = p->gids;
  if (p->caps.effective & LINUX_CAP_SETGID)
    ids.real = ids.saved = value;
  else if (value != ids.real && value != ids.saved)
    return -1;
  ids.effective = ids.filesystem = value;
  commit_gids(p, ids);
  return 0;
}

uint64
sys_linux_setregid(void)
{
  int real, effective;
  argint(0, &real);
  argint(1, &effective);
  struct proc *p = myproc();
  struct linux_gids ids = p->gids;
  if (!(p->caps.effective & LINUX_CAP_SETGID) &&
      ((real != -1 && (uint)real != ids.real && (uint)real != ids.effective) ||
       (effective != -1 && !gid_in_ids(&ids, effective)))) return -1;
  if (real != -1) ids.real = (uint)real;
  if (effective != -1) ids.effective = (uint)effective;
  if (real != -1 || (effective != -1 && (uint)effective != p->gids.real))
    ids.saved = ids.effective;
  ids.filesystem = ids.effective;
  commit_gids(p, ids);
  return 0;
}

uint64
sys_linux_setresgid(void)
{
  int real, effective, saved;
  argint(0, &real);
  argint(1, &effective);
  argint(2, &saved);
  struct proc *p = myproc();
  struct linux_gids ids = p->gids;
  if ((real == -1 || (uint)real == ids.real) &&
      (effective == -1 || ((uint)effective == ids.effective && (uint)effective == ids.filesystem)) &&
      (saved == -1 || (uint)saved == ids.saved))
    return 0;
  if (!(p->caps.effective & LINUX_CAP_SETGID) &&
      ((real != -1 && !gid_in_ids(&ids, real)) ||
       (effective != -1 && !gid_in_ids(&ids, effective)) ||
       (saved != -1 && !gid_in_ids(&ids, saved)))) return -1;
  if (real != -1) ids.real = (uint)real;
  if (effective != -1) ids.effective = (uint)effective;
  if (saved != -1) ids.saved = (uint)saved;
  ids.filesystem = ids.effective;
  commit_gids(p, ids);
  return 0;
}

uint64
sys_linux_setfsgid(void)
{
  int gid;
  argint(0, &gid);
  struct proc *p = myproc();
  struct linux_gids ids = p->gids;
  uint previous = ids.filesystem;
  if (gid != -1 && ((p->caps.effective & LINUX_CAP_SETGID) ||
                    (uint)gid == previous || gid_in_ids(&ids, gid))) {
    ids.filesystem = (uint)gid;
    commit_gids(p, ids);
  }
  return previous;
}

struct linux_rusage {
  struct linux_time user;
  struct linux_time system;
  // This kernel accounts CPU time. Other Linux counters remain untracked.
  long counters[14];
};
_Static_assert(sizeof(struct linux_rusage) == 144, "Linux LP64 rusage layout");

static struct linux_time
usage_timeval(uint64 ticks, uint64 hz)
{
  return (struct linux_time){ticks / hz, (ticks % hz) * 1000000UL / hz};
}

static int
copy_rusage(uint64 addr, const struct linux_cpu_usage *usage)
{
  uint64 hz = clock_frequency() / clock_tick_interval();
  struct linux_rusage value = {
    .user = usage_timeval(usage->user, hz),
    .system = usage_timeval(usage->system, hz),
  };
  struct proc *p = myproc();
  linux_mmap_prepare_user(p, addr, sizeof(value), 2);
  return copyout(p->mm->root, p->mm->sz, addr, (char *)&value, sizeof(value)) < 0 ? -14 : 0;
}

uint64
sys_linux_getrusage(void)
{
  int who;
  uint64 addr;
  argint(0, &who);
  argaddr(1, &addr);
  if (who < LINUX_RUSAGE_CHILDREN || who > LINUX_RUSAGE_THREAD) return -22;
  struct linux_cpu_usage usage;
  linux_rusage_ticks(who, &usage);
  return copy_rusage(addr, &usage);
}

uint64
sys_linux_wait4(void)
{
  int pid, options;
  uint64 addr, usage;
  argint(0, &pid); argaddr(1, &addr); argint(2, &options); argaddr(3, &usage);
  struct linux_cpu_usage ticks;
  if (addr) linux_mmap_prepare_user(myproc(), addr, sizeof(int), 2);
  int result = linux_wait4(pid, addr, options, usage ? &ticks : 0);
  if (result > 0 && usage && copy_rusage(usage, &ticks) < 0) return -14;
  return result;
}

uint64
sys_linux_waitid(void)
{
  int which, id, options;
  uint64 address, usage;
  argint(0, &which);
  argint(1, &id);
  argaddr(2, &address);
  argint(3, &options);
  argaddr(4, &usage);

  struct linux_wait_info info = {0};
  struct linux_cpu_usage ticks;
  int result = linux_waitid(which, id, options, &info, usage ? &ticks : 0);
  if (result > 0 && usage && copy_rusage(usage, &ticks) < 0) return -14;

  if (address) {
    // Linux writes six fields in the LP64 siginfo header and child union.
    int header[] = {result > 0 ? LINUX_SIGCHLD : 0, 0, info.code};
    int child[] = {info.pid, (int)info.uid, info.status};
    struct proc *p = myproc();
    if (address > MAXVA || 128 > MAXVA - address) return -14;
    linux_mmap_prepare_user(p, address, 16 + sizeof(child), 2);
    if (copyout(p->mm->root, p->mm->sz, address, (char *)header, sizeof(header)) < 0 ||
        copyout(p->mm->root, p->mm->sz, address + 16, (char *)child, sizeof(child)) < 0)
      return -14;
  }
  return result > 0 ? 0 : result;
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
