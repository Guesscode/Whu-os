#include "types.h"
#include "futex.h"
#include "linux_itimer.h"
#include "linux_posix_timer.h"
#include "syscall.h"
#include "param.h"
#include "memlayout.h"
#include "arch.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "fs.h"
#include "file.h"
#include "fcntl.h"
#include "proc.h"
#include "linux_perf.h"
#include "linux_poll.h"
#include "linux_system.h"
#include "disk.h"
#include "linux_mount.h"
#include "linux_poll.h"
#include "defs.h"
#include "boot/boot.h"

struct cpu cpus[NCPU];

struct proc proc[NPROC];

struct proc *initproc;

int nextpid = 1;
static uint64 next_task_cookie = 1;
struct spinlock pid_lock;

extern void forkret(void);
static void freeproc(struct proc *p);
static struct proc *group_live_task_locked(struct task_group *);
static int post_task_group_locked(struct task_group *, int, const struct linux_signal_info *, int *);
// Protected by wait_lock. Exit only visits tasks that have registered.
static struct proc *parent_death_watchers;
static uint occupied_slots;
// The first slot beyond every successfully allocated task.
static uint task_slot_limit;
// On UP every slot below this bound is occupied. Only reservation
// and release under a task lock can change the bound.
static uint occupied_prefix;

// FIFO is introduced for the one-CPU image. The task lock protects each
// priority, and IRQ masking serializes queue order and selection on that CPU.
static uint fifo_tasks;
static struct proc *fifo_members[NPROC];
static uint64 fifo_order;
// A nondefault nice value only selects weighted dispatch while its task
// can compete for the CPU. Idle tasks retain the nice value for readback.
static uint runnable_weighted_tasks;
static uint64 sched_min_vruntime;

enum { NICE_MIN = -20, NICE_MAX = 19, SCHED_NICE_ZERO_WEIGHT = 1024,
       SCHED_IDLE_WEIGHT = 3 };

// Linux's standard relative weights for nice values -20 through 19.
static const uint sched_nice_weight[] = {
  88761, 71755, 56483, 46273, 36291, 29154, 23254, 18705, 14949, 11916,
   9548,  7620,  6100,  4904,  3906,  3121,  2501,  1991,  1586,  1277,
   1024,   820,   655,   526,   423,   335,   272,   215,   172,   137,
    110,    87,    70,    56,    45,    36,    29,    23,    18,    15,
};

static int
sched_active(enum procstate state)
{
  return state == RUNNABLE || state == RUNNING;
}

static void
sched_set_state_locked(struct proc *p, enum procstate state)
{
  if (p->sched_weight != SCHED_NICE_ZERO_WEIGHT) {
    if (!sched_active(p->state) && sched_active(state))
      __atomic_add_fetch(&runnable_weighted_tasks, 1, __ATOMIC_RELEASE);
    else if (sched_active(p->state) && !sched_active(state))
      __atomic_sub_fetch(&runnable_weighted_tasks, 1, __ATOMIC_RELEASE);
  }
  p->state = state;
}

static void
set_task_nice_locked(struct proc *p, int value)
{
  uint weight = p->sched_policy == SCHED_IDLE ? SCHED_IDLE_WEIGHT :
                sched_nice_weight[value - NICE_MIN];
  if (sched_active(p->state)) {
    if (p->sched_weight == SCHED_NICE_ZERO_WEIGHT && weight != SCHED_NICE_ZERO_WEIGHT)
      __atomic_add_fetch(&runnable_weighted_tasks, 1, __ATOMIC_RELEASE);
    else if (p->sched_weight != SCHED_NICE_ZERO_WEIGHT && weight == SCHED_NICE_ZERO_WEIGHT)
      __atomic_sub_fetch(&runnable_weighted_tasks, 1, __ATOMIC_RELEASE);
  }
  p->nice_value = value;
  p->sched_weight = weight;
}

static void
set_fifo_priority_locked(struct proc *p,int priority)
{
  if (!p->fifo_priority && priority) {
    fifo_members[fifo_tasks]=p;
    __atomic_add_fetch(&fifo_tasks,1,__ATOMIC_RELEASE);
  } else if (p->fifo_priority && !priority) {
    uint index=0;
    while (index<fifo_tasks && fifo_members[index]!=p) index++;
    if (index==fifo_tasks) panic("FIFO member missing");
    uint last=__atomic_sub_fetch(&fifo_tasks,1,__ATOMIC_RELEASE);
    fifo_members[index]=fifo_members[last];
    fifo_members[last]=0;
  }
  if (p->fifo_priority != priority) {
    p->fifo_priority=priority;
    p->fifo_order=priority ? ++fifo_order : 0;
  }
}

void
proc_make_runnable_locked(struct proc *p)
{
  if (p->fifo_priority)
    p->fifo_order=++fifo_order;
  sched_set_state_locked(p, RUNNABLE);
}

static struct proc *
lock_task_by_tid(int tid)
{
  if (!tid) {
    struct proc *p=myproc();
    acquire(&p->lock);
    return p;
  }
  for (struct proc *p=proc;p<&proc[NPROC];p++) {
    acquire(&p->lock);
    if (p->state!=UNUSED && p->state!=USED && p->pid==tid)
      return p;
    release(&p->lock);
  }
  return 0;
}

static int
sched_same_owner(const struct proc *caller, const struct proc *target)
{
  return caller->uids.effective == target->uids.real ||
         caller->uids.effective == target->uids.effective;
}

int
proc_sched_affinity_access(int tid)
{
  if (tid < 0) return -3;
  struct proc *caller = myproc();
  proc_signal_lock();
  struct proc *target = lock_task_by_tid(tid);
  int result = -3;
  if (target) {
    int permitted = sched_same_owner(caller, target) ||
                    (caller->caps.effective & LINUX_CAP_SYS_NICE);
    result = permitted ? 0 : -1;
    release(&target->lock);
  }
  proc_signal_unlock();
  return result;
}

int
proc_sched_priority(int tid)
{
  if (tid<0) return -22;
  struct proc *p=lock_task_by_tid(tid);
  if (!p) return -3;
  int priority=p->fifo_priority;
  release(&p->lock);
  return priority;
}

static int
sched_policy_for_tid(int tid, int include_reset)
{
  if (tid < 0) return -22;
  struct proc *p = lock_task_by_tid(tid);
  if (!p) return -3;
  int policy = p->sched_policy;
  if (include_reset && p->sched_reset_on_fork) policy |= SCHED_RESET_ON_FORK;
  release(&p->lock);
  return policy;
}

int
proc_sched_policy(int tid)
{
  return sched_policy_for_tid(tid, 0);
}

int
proc_sched_policy_flags(int tid)
{
  return sched_policy_for_tid(tid, 1);
}

uint64
proc_sched_quantum_ns(void)
{
  return clock_ticks_to_ns(clock_tick_interval());
}

int
proc_sched_set_priority(int tid, int priority, int policy, int reset_on_fork)
{
  if (tid<0) return -22;
  int keep_policy = policy == KEEP_SCHED_POLICY;
  if (!keep_policy && priority && boot_info.cpu_count!=1) return -95;
  struct proc *caller = myproc();
  proc_signal_lock();
  struct proc *p = lock_task_by_tid(tid);
  int error = -3;
  if (p) {
    uint64 limit = p->group->limits.rtprio.current;
    int change_rt_policy = !keep_policy && priority && policy != p->sched_policy;
    int raise_rt_priority = priority > p->fifo_priority && (uint64)priority > limit;
    int clear_reset = !keep_policy && p->sched_reset_on_fork && !reset_on_fork;
    int leave_idle = !keep_policy && p->sched_policy == SCHED_IDLE && policy != SCHED_IDLE &&
                     (uint64)(NICE_MAX + 1 - p->nice_value) > p->group->limits.nice.current;

    // Priority zero denotes OTHER. setparam must preserve the policy that
    // is current when the change is applied, including for a remote TID.
    if (keep_policy && ((priority != 0) != (p->fifo_priority != 0) ||
                        priority < 0 || priority > 99)) {
      error = -22;
    } else if (!(caller->caps.effective & LINUX_CAP_SYS_NICE) &&
               (!sched_same_owner(caller, p) ||
                (change_rt_policy && !limit) || raise_rt_priority || clear_reset || leave_idle)) {
      error = -1;
    } else {
      set_fifo_priority_locked(p, priority);
      if (!keep_policy) {
        p->sched_policy = policy;
        p->sched_reset_on_fork = reset_on_fork;
        set_task_nice_locked(p, p->nice_value);
        if (priority) p->timer_slack_ns = 0;
        else if (!p->timer_slack_ns) p->timer_slack_ns = p->default_timer_slack_ns;
      }
      error = 0;
    }
    release(&p->lock);
  }
  proc_signal_unlock();
  return error;
}

// The wait lock serializes the parent's scheduler settings with priority
// setters. The unpublished child is locked and has no run-queue membership.
static void
sched_fork_locked(struct proc *parent, struct proc *child)
{
  int reset = parent->sched_reset_on_fork;
  child->sched_policy = reset && parent->fifo_priority ? SCHED_OTHER : parent->sched_policy;
  child->sched_reset_on_fork = 0;
  set_fifo_priority_locked(child, reset ? 0 : parent->fifo_priority);
  child->sched_vruntime = parent->sched_vruntime;
  int nice = parent->nice_value;
  if (reset && (parent->fifo_priority || nice < 0)) nice = 0;
  set_task_nice_locked(child, nice);
}

static struct proc *
next_fifo_task(void)
{
  if (!__atomic_load_n(&fifo_tasks,__ATOMIC_ACQUIRE)) return 0;
  struct proc *best=0;
  int priority=0;
  uint64 order=0;
  // FIFO tasks are admitted only in a one-CPU boot. The caller already
  // masks interrupts, so the live membership and execution states are stable.
  for (uint i=0;i<fifo_tasks;i++) {
    struct proc *p=fifo_members[i];
    if (p->state==RUNNABLE &&
        (p->fifo_priority>priority || (p->fifo_priority==priority && p->fifo_order<order))) {
      best=p;priority=p->fifo_priority;order=p->fifo_order;
    }
  }
  return best;
}

static struct proc *
next_weighted_task(uint64 *vruntime)
{
  struct proc *best = 0;
  uint64 floor = __atomic_load_n(&sched_min_vruntime, __ATOMIC_RELAXED);
  uint limit = __atomic_load_n(&task_slot_limit, __ATOMIC_ACQUIRE);
  int smp = boot_info.cpu_count != 1;
  for (struct proc *p = proc; p < proc + limit; p++) {
    if (smp) acquire(&p->lock);
    if (p->state == RUNNABLE && !p->fifo_priority) {
      uint64 time = p->sched_vruntime;
      // A waking or new task must not spend idle time accumulating credit.
      if (time < floor) time = floor;
      if (!best || time < *vruntime) {
        best = p;
        *vruntime = time;
      }
    }
    if (smp) release(&p->lock);
  }
  return best;
}

static void
advance_sched_floor(uint64 time)
{
  uint64 old = __atomic_load_n(&sched_min_vruntime, __ATOMIC_RELAXED);
  while (old < time &&
         !__atomic_compare_exchange_n(&sched_min_vruntime, &old, time, 1,
                                      __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
}

// Includes sleeping FIFO and RR tasks. A wake from a partial trapframe
// must not bypass the complete return path's RT deadline check.
int
proc_sched_rt_active(void)
{
  return __atomic_load_n(&fifo_tasks, __ATOMIC_ACQUIRE) != 0;
}

// Return through the existing scheduler after all signal/IRQ locks are gone.
int
proc_sched_preempt(void)
{
  if (!proc_sched_rt_active()) return 0;
  push_off();
  struct proc *p=mycpu()->proc;
  struct proc *next=p && mycpu()->noff==1 ? next_fifo_task() : 0;
  int ready=next && (next->fifo_priority>p->fifo_priority ||
    (next->fifo_priority==p->fifo_priority && next->fifo_order<p->fifo_order));
  pop_off();
  return ready;
}


// Keep room for a publisher and a task still finishing its off-CPU retirement.
int proc_slots_pressure(void)
{ return __atomic_load_n(&occupied_slots,__ATOMIC_ACQUIRE)>=NPROC-2; }
static void group_finalize_locked(struct task_group *);
static void task_release_context(struct proc *);
static void group_stop_current_locked(struct proc *,int);

extern char trampoline[]; // trampoline.S

// helps ensure that wakeups of wait()ing
// parents are not lost. helps obey the
// memory model for group parent/member/lifecycle relationships.
// must be acquired before any p->lock.
struct spinlock wait_lock;

// Allocate pages for each process's kernel stack.
// Map it high in memory, followed by an invalid
// guard page.
void
proc_mapstacks(pagetable_t kpgtbl)
{
  struct proc *p;

  for (p = proc; p < &proc[NPROC]; p++) {
    uint64 va = KSTACK((int)(p - proc));
    for (int page = 0; page < KSTACK_PAGES; page++) {
      char *pa = kalloc();
      if (pa == 0)
        panic("kalloc");
      kvmmap(kpgtbl, va + page * PGSIZE, (uint64)pa, PGSIZE, PTE_R | PTE_W);
    }
  }
}

// initialize the proc table.
static void linux_load_init(void);

void
procinit(void)
{
  struct proc *p;

  linux_load_init();
  initlock(&pid_lock, "nextpid");
  initlock(&wait_lock, "wait_lock");
  futex_init();
  for (p = proc; p < &proc[NPROC]; p++) {
    initlock(&p->lock, "proc");
    p->sched_weight = SCHED_NICE_ZERO_WEIGHT;
    p->state = UNUSED;
    p->kstack = KSTACK((int)(p - proc));
  }
}

// Must be called with interrupts disabled,
// to prevent race with process being moved
// to a different CPU.
int
cpuid()
{
  int id = boot_cpu_id();
  return id;
}

// Return this CPU's cpu struct.
// Interrupts must be disabled.
struct cpu *
mycpu(void)
{
  if (boot_info.cpu_count == 1)
    return &cpus[0];
  return &cpus[cpuid()];
}

// Return the current struct proc *, or zero if none.
struct proc *
myproc(void)
{
  // A task preempted on the only CPU must resume on that same CPU, with
  // its own current-task pointer restored before it runs another instruction.
  if (boot_info.cpu_count == 1)
    return cpus[0].proc;
  push_off();
  struct cpu *c = mycpu();
  struct proc *p = c->proc;
  pop_off();
  return p;
}

int
proc_tid(const struct proc *p)
{
  return p->pid;
}

int
proc_tgid(const struct proc *p)
{
  return p->group->tgid;
}

uint64
proc_task_cookie(const struct proc *p)
{
  return p->task_cookie;
}

uint64
proc_trapframe_va(const struct proc *p)
{
  return TRAPFRAME - (uint64)(p - proc) * PGSIZE;
}

static void group_get(struct task_group *g)
{ __atomic_add_fetch(&g->ref,1,__ATOMIC_RELAXED); }
static void group_put(struct task_group *g)
{
  int remaining=__atomic_sub_fetch(&g->ref,1,__ATOMIC_ACQ_REL);
  if(remaining<0)panic("group reference");
  if(!remaining) {
    if(g->alarm_armed || g->alarm_next || g->alarm_interval || g->posix_timers)
      panic("freeing group with interval timer");
    linux_signal_discard_pending(&g->pending, g->info, &g->rt_pending, ~0UL);
    kfree(g);
  }
}
// The child's mm attachment has gone away. Check its allocation cookie,
// since another member of its group can also exec or retire.
static void
vfork_complete_locked(struct task_group *g, uint64 cookie)
{
  if (__atomic_load_n(&g->vfork_cookie, __ATOMIC_RELAXED) == cookie) {
    __atomic_store_n(&g->vfork_cookie, 0, __ATOMIC_RELEASE);
    wakeup(&g->vfork_cookie);
  }
}

void
proc_vfork_exec(struct proc *p)
{
  struct task_group *g = p->group;
  if (!__atomic_load_n(&g->vfork_cookie, __ATOMIC_ACQUIRE))
    return;
  acquire(&wait_lock);
  vfork_complete_locked(g, p->task_cookie);
  release(&wait_lock);
}

static void
vfork_wait(struct proc *p, struct task_group *child)
{
  acquire(&wait_lock);
  while (__atomic_load_n(&child->vfork_cookie, __ATOMIC_RELAXED)) {
    acquire(&p->lock);
    p->chan = p->killed || p->exec_interrupt || p->exec_die ? 0 : &child->vfork_cookie;
    release(&p->lock);
    release(&wait_lock);
    sleep();
    // Peer exec or a group stop can suspend this call. Resume the same
    // wait if the checkpoint returns so clone cannot publish twice.
    proc_user_checkpoint();
    acquire(&wait_lock);
  }
  p->vfork_child = 0;
  group_put(child);
  release(&wait_lock);
}

int
linux_pidfd_poll(struct task_group *g)
{
  return __atomic_load_n(&g->pidfd_events, __ATOMIC_ACQUIRE);
}

void
linux_pidfd_close(struct task_group *g)
{
  group_put(g);
}

static struct task_group *
group_alloc_single(int tgid)
{
  struct task_group *g=(struct task_group *)kalloc();
  if(g) {
    memset(g,0,sizeof(*g));g->ref=1;g->tgid=tgid;g->epoch=1;
    g->pgid=g->sid=tgid;
    uint64 stack = (uint64)LINUX_USERSTACK * PGSIZE;
    g->limits.stack = (struct linux_rlimit64){stack, stack};
    g->limits.rss = g->limits.locks = g->limits.cpu = (struct linux_rlimit64){~0UL, ~0UL};
    g->limits.nproc = (struct linux_rlimit64){NPROC, NPROC};
    g->limits.sigpending = (struct linux_rlimit64){NPROC, NPROC};
    g->limits.fsize = (struct linux_rlimit64){~0UL, ~0UL};
    // RLIMIT_RTPRIO starts at zero for both the soft and hard limits.
    uint64 memlock = 8 * 1024 * 1024;
    g->limits.memlock = (struct linux_rlimit64){memlock, memlock};
    initlock(&g->sig_lock,"group signals");
  }
  return g;
}
static int parent_tgid_locked(struct proc *p)
{ return p->group->parent?p->group->parent->tgid:0; }
int proc_parent_tgid(struct proc *p)
{
  // Reparenting and reaping run in task context. With a single online
  // CPU, masking interrupts pins both borrowed groups for this read.
  if (boot_info.cpu_count == 1) {
    int enabled = arch_irq_save();
    int id = parent_tgid_locked(p);
    if (enabled) intr_on();
    return id;
  }
  acquire(&wait_lock);
  int id = parent_tgid_locked(p);
  release(&wait_lock);
  return id;
}
// Published groups retain their identity until reaped. The caller holds
// wait_lock; a proc lock also excludes slots still being allocated.
static struct task_group *
pgid_member_locked(int pgid)
{
  for (struct proc *p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    struct task_group *g = p->group;
    int member = p->state != UNUSED && p->state != USED &&
                 g->anchor == p && g->pgid == pgid;
    release(&p->lock);
    if (member) return g;
  }
  return 0;
}

static int
setpgid_locked(struct task_group *caller, int pid, int pgid)
{
  struct task_group *target = caller;
  if (pid != caller->tgid) {
    target = 0;
    for (struct proc *p = proc; p < &proc[NPROC]; p++) {
      acquire(&p->lock);
      if (p->state != UNUSED && p->state != USED && p->pid == pid)
        target = p->group;
      release(&p->lock);
      if (target) break;
    }
    if (!target) return -3;                 // ESRCH
    if (target->tgid != pid) return -22;    // EINVAL: explicit non-leader TID
    if (target->parent != caller) return -3;
    if (target->sid != caller->sid) return -1;
    if (target->did_exec) return -13;       // EACCES
  }
  if (target->sid == pid) return -1;        // EPERM: session leader
  if (pgid != pid && pgid != target->pgid) {
    struct task_group *member = pgid_member_locked(pgid);
    if (!member || member->sid != caller->sid) return -1;
  }
  target->pgid = pgid;
  return 0;
}

int
proc_setpgid(int pid, int pgid)
{
  struct task_group *caller = myproc()->group;
  if (!pid) pid = caller->tgid;
  if (!pgid) pgid = pid;
  if (pgid < 0) return -22;
  acquire(&wait_lock);
  int result = setpgid_locked(caller, pid, pgid);
  release(&wait_lock);
  return result;
}

int
proc_get_group_id(int pid, int session)
{
  if (pid < 0) return -3;
  acquire(&wait_lock);
  struct proc *task = lock_task_by_tid(pid);
  int result = -3;
  if (task) {
    // A process remains visible until wait reaps it. An exiting non-leader
    // thread loses its TID once it becomes a zombie.
    if (task->state != ZOMBIE || task->group->anchor == task)
      result = session ? task->group->sid : task->group->pgid;
    release(&task->lock);
  }
  release(&wait_lock);
  return result;
}

int
proc_new_session(void)
{
  struct task_group *g = myproc()->group;
  acquire(&wait_lock);
  // The original group leader may have moved while other members remain.
  int result = -1;
  if (g->sid != g->tgid && !pgid_member_locked(g->tgid)) {
    result = g->tgid;
    g->pgid = g->sid = result;
  }
  release(&wait_lock);
  return result;
}

enum { IOPRIO_PROCESS = 1, IOPRIO_PGRP, IOPRIO_USER };
enum { IOPRIO_NONE, IOPRIO_RT, IOPRIO_BE, IOPRIO_IDLE };
enum { IOPRIO_CLASS_SHIFT = 13, IOPRIO_LEVELS = 8, IOPRIO_GET = -1 };

// wait_lock and task->lock are held. The caller owns its current credentials.
// Process queries return the saved value; group/user queries use the
// scheduling class when no explicit class is set.
static int
task_ioprio_locked(struct proc *caller, struct proc *task, int priority, int effective)
{
  if (priority != IOPRIO_GET) {
    if (task->uids.real != caller->uids.real &&
        task->uids.real != caller->uids.effective &&
        !(caller->caps.effective & LINUX_CAP_SYS_NICE))
      return -1;
    if (!task->exiting) task->io_priority = priority;
    return 0;
  }
  if (!effective || task->io_priority) return task->io_priority;
  int class = IOPRIO_BE;
  switch (task->sched_policy) {
  case SCHED_FIFO: case SCHED_RR: case SCHED_DEADLINE: class = IOPRIO_RT; break;
  case SCHED_IDLE: class = IOPRIO_IDLE; break;
  }
  int level = (task->nice_value - NICE_MIN) / 5;
  return (class << IOPRIO_CLASS_SHIFT) | level;
}

static int
linux_ioprio(int which, int who, int priority)
{
  if (which < IOPRIO_PROCESS || which > IOPRIO_USER) return -22;
  if (which == IOPRIO_USER ? (uint)who == (uint)-1 : who < 0) return -3;
  struct proc *caller = myproc();

  int result = -3;
  acquire(&wait_lock);
  if (which == IOPRIO_PROCESS) {
    struct proc *task = lock_task_by_tid(who);
    if (task) {
      if (task->state != ZOMBIE || task->group->anchor == task)
        result = task_ioprio_locked(caller, task, priority, 0);
      release(&task->lock);
    }
  } else {
    int pgid = who ? who : caller->group->pgid;
    // Linux v6.1 queries the caller's real UID for USER/0. The setter
    // selects the numeric UID 0 in that case.
    uint uid = !who && priority == IOPRIO_GET ? caller->uids.real : (uint)who;
    struct proc *end = proc + __atomic_load_n(&task_slot_limit, __ATOMIC_ACQUIRE);
    for (struct proc *task = proc; task < end; task++) {
      acquire(&task->lock);
      if (task->state == UNUSED || task->state == USED ||
          (task->state == ZOMBIE && task->group->anchor != task) ||
          (which == IOPRIO_USER ? task->uids.real != uid : task->group->pgid != pgid)) {
        release(&task->lock);
        continue;
      }
      int value = task_ioprio_locked(caller, task, priority, 1);
      release(&task->lock);
      // Linux group setters stop on the first denied member.
      if (value < 0) { result = value; break; }
      if (result < 0 || value < result) result = value;
    }
  }
  release(&wait_lock);
  return result;
}

uint64
sys_linux_ioprio_set(void)
{
  int which, who, encoded;
  argint(0, &which);
  argint(1, &who);
  argint(2, &encoded);
  // The priority is 16 bits. RT authorization precedes range validation.
  ushort priority = encoded;
  int class = priority >> IOPRIO_CLASS_SHIFT;
  int level = priority & ((1 << IOPRIO_CLASS_SHIFT) - 1);
  if (class == IOPRIO_RT &&
      !(myproc()->caps.effective & (LINUX_CAP_SYS_ADMIN | LINUX_CAP_SYS_NICE)))
    return -1;
  if (class > IOPRIO_IDLE || (class == IOPRIO_NONE && level) ||
      ((class == IOPRIO_RT || class == IOPRIO_BE) && level >= IOPRIO_LEVELS))
    return -22;
  return linux_ioprio(which, who, priority);
}

uint64
sys_linux_ioprio_get(void)
{
  int which, who;
  argint(0, &which);
  argint(1, &who);
  return linux_ioprio(which, who, IOPRIO_GET);
}

enum { PRIO_PROCESS, PRIO_PGRP, PRIO_USER, NICE_GET = NICE_MAX + 1 };

static int
task_nice_locked(struct proc *caller, struct proc *target, int value, int result)
{
  if (value == NICE_GET) {
    // Linux returns 40..1 from the syscall. libc decodes that to -20..19.
    int encoded = NICE_GET - target->nice_value;
    return result < encoded ? encoded : result;
  }
  if (!(caller->caps.effective & LINUX_CAP_SYS_NICE)) {
    if (!sched_same_owner(caller, target)) return -1;
    if (value < target->nice_value &&
        (uint64)(NICE_GET - value) > target->group->limits.nice.current)
      return -13;
  }
  set_task_nice_locked(target, value);
  // A successful group member does not erase an earlier permission error.
  return result == -3 ? 0 : result;
}

static int
linux_task_priority(int which, int who, int value)
{
  if (which < PRIO_PROCESS || which > PRIO_USER) return -22;
  if (which == PRIO_USER ? (uint)who == (uint)-1 : who < 0) return -3;
  struct proc *caller = myproc();
  int result = -3;
  proc_signal_lock();
  if (which == PRIO_PROCESS) {
    struct proc *target = lock_task_by_tid(who);
    if (target) {
      if (target->state != ZOMBIE || target->group->anchor == target)
        result = task_nice_locked(caller, target, value, result);
      release(&target->lock);
    }
  } else {
    int pgid = who ? who : caller->group->pgid;
    uint uid = who ? (uint)who : caller->uids.real;
    struct proc *end = proc + __atomic_load_n(&task_slot_limit, __ATOMIC_ACQUIRE);
    for (struct proc *p = proc; p < end; p++) {
      acquire(&p->lock);
      if (p->state != UNUSED && p->state != USED &&
          (p->state != ZOMBIE || p->group->anchor == p) &&
          (which == PRIO_USER ? p->uids.real == uid : p->group->pgid == pgid))
        result = task_nice_locked(caller, p, value, result);
      release(&p->lock);
    }
  }
  proc_signal_unlock();
  return result;
}

uint64
sys_linux_getpriority(void)
{
  int which, who;
  argint(0, &which);
  argint(1, &who);
  return linux_task_priority(which, who, NICE_GET);
}

uint64
sys_linux_setpriority(void)
{
  int which, who, value;
  argint(0, &which);
  argint(1, &who);
  argint(2, &value);
  if (value < NICE_MIN) value = NICE_MIN;
  if (value > NICE_MAX) value = NICE_MAX;
  return linux_task_priority(which, who, value);
}

struct proc *
proc_parent_anchor_locked(struct proc *p)
{
  struct task_group *g=p->group->parent;
  if(!g)return 0;
  for(struct proc *q=proc;q<proc+NPROC;q++)
    if(q->group==g && q->state!=UNUSED && q->state!=USED &&
       q->state!=ZOMBIE && !q->exiting)return q;
  return 0;
}
// wait_common and the exec owner use the group pointer as their exact
// channel. Registration and the last possible early wake share wait_lock.
// Count even a waiter already made runnable until it has reacquired the lock.
static void
group_sleep_locked(struct task_group *g)
{
  g->channel_waiters++;
  release(&wait_lock);
  sleep();
  acquire(&wait_lock);
  g->channel_waiters--;
}

static void
group_progress_locked(struct task_group *g)
{
  if (g->channel_waiters) wakeup(g);
}

// Signals still wake group members on any channel.
void proc_group_wake_locked(struct task_group *g)
{
  if(!g)return;
  // wait_lock excludes membership changes. On a single hart it also
  // pins all registrations, including those not yet asleep.
  int stable = boot_info.cpu_count == 1 && !intr_get();
  uint limit = stable ? __atomic_load_n(&task_slot_limit, __ATOMIC_ACQUIRE) : NPROC;
  for (struct proc *p = proc; p < proc + limit; p++) {
    if (p->group != g || (stable && !p->chan)) continue;
    acquire(&p->lock);
    if(p->group==g && p->state!=UNUSED && p->state!=USED && p->chan) {
      p->chan=0;
      if(p->state==SLEEPING)proc_make_runnable_locked(p);
    }
    release(&p->lock);
  }
}
void proc_signal_lock(void) { acquire(&wait_lock); }
void proc_signal_unlock(void) { release(&wait_lock); }
void
proc_signal_discard_locked(struct task_group *g,uint64 mask)
{
  for(struct proc *p=proc;p<proc+NPROC;p++) {
    // Linux disposition changes discard pending instances in this group,
    // even when another independent group happens to share its sighand.
    if(p->group!=g)continue;
    acquire(&p->lock);
    if(p->state!=UNUSED && p->group==g) {
      linux_signal_discard_pending(&p->signals.pending, p->signals.info,
                                   &p->signals.rt_pending, mask);
    }
    release(&p->lock);
  }
  acquire(&g->sig_lock);
  linux_signal_discard_pending(&g->pending, g->info, &g->rt_pending, mask);
  release(&g->sig_lock);
}
void proc_group_kick(void)
{
  uint here=cpuid();
  for(uint i=0;i<boot_info.cpu_count;i++)if(i!=here)arch_cpu_kick(i);
}
static void
group_exit_request_locked(struct task_group *g,int status,int fatal)
{
  linux_itimer_cancel_locked(g);
  linux_posix_timer_cancel_locked(g);
  if(!g->exit_kind) {g->exit_kind=1;g->exit_status=status;g->fatal_signum=fatal;}
  if(g->phase!=GROUP_EXEC_COMMIT)g->phase=GROUP_EXITING;
  g->epoch++;
  // wait_lock pins published membership. With IRQs masked on the
  // only CPU, skip unrelated slots before taking the task lock.
  int single = boot_info.cpu_count == 1;
  uint limit = single ? __atomic_load_n(&task_slot_limit, __ATOMIC_ACQUIRE) : NPROC;
  for (struct proc *q = proc; q < proc + limit; q++) {
    if (single && q->group != g) continue;
    acquire(&q->lock);
    if(q->group==g && q->state!=UNUSED && q->state!=USED && q->state!=ZOMBIE) {
      q->killed=1;q->chan=0;
      if(q->state==SLEEPING || q->state==STOPPED)proc_make_runnable_locked(q);
    }
    release(&q->lock);
  }
  group_progress_locked(g);
}
void
proc_exit_group(int status,int fatal)
{
  struct proc *p=myproc();
  acquire(&wait_lock);group_exit_request_locked(p->group,status,fatal);release(&wait_lock);
  proc_group_kick();kexit(status);__builtin_unreachable();
}
// Called only after a syscall/trap has released its resource locks. Merely
// being SLEEPING inside filesystem I/O is not a safe exec parking point.
void
proc_user_checkpoint(void)
{
  struct proc *p=myproc();
  for(;;) {
    acquire(&wait_lock);acquire(&p->lock);
    struct task_group *g=p->group;
    if(p->killed || p->exec_die || g->phase==GROUP_EXITING) {
      int status=g->exit_kind?g->exit_status:-1;
      release(&p->lock);release(&wait_lock);kexit(status);
    }
    if((g->phase==GROUP_EXEC_PREPARE || g->phase==GROUP_EXEC_COMMIT) &&
       g->exec_owner_cookie!=p->task_cookie) {
      p->exec_parked=1;p->chan=&g->exec_owner_cookie;
      release(&p->lock);
      group_progress_locked(g); // Owner progress and peer parking use different channels.
      release(&wait_lock);sleep();continue;
    }
    p->exec_parked=0;p->exec_interrupt=0;
    if(g->stop_requested && !p->group_stopped) {
      int sig=g->stop_requested;release(&p->lock);
      group_stop_current_locked(p,sig);continue;
    }
    if(p->exec_restore_stopped) {
      p->exec_restore_stopped=0;
      sched_set_state_locked(p, STOPPED);
      p->chan=0;
      release(&wait_lock);sched();release(&p->lock);continue;
    }
    release(&p->lock);release(&wait_lock);return;
  }
}
int
proc_group_exec_prepare(struct proc *p)
{
  struct task_group *g=p->group;
  acquire(&wait_lock);
  if(g->phase!=GROUP_RUNNING) {release(&wait_lock);return -11;}
  g->phase=GROUP_EXEC_PREPARE;g->exec_owner_cookie=p->task_cookie;g->epoch++;
  // Members publish their slots before joining under wait_lock. No new
  // member can join during PREPARE, even while the owner sleeps.
  struct proc *end = proc + __atomic_load_n(&task_slot_limit, __ATOMIC_ACQUIRE);
  for(struct proc *q=proc;q<end;q++) {
    acquire(&q->lock);
    if(q!=p && q->group==g && q->state!=UNUSED && q->state!=USED && q->state!=ZOMBIE) {
      q->exec_interrupt=1;q->chan=0;
      if(q->state==STOPPED)q->exec_restore_stopped=1;
      if(q->state==SLEEPING || q->state==STOPPED)proc_make_runnable_locked(q);
    }
    release(&q->lock);
  }
  proc_group_kick();
  for(;;) {
    if(g->phase!=GROUP_EXEC_PREPARE || p->killed) {release(&wait_lock);return -4;}
    int ready=!g->preparing && !g->draining;
    for(struct proc *q=proc;q<end && ready;q++) {
      acquire(&q->lock);
      if(q!=p && q->group==g && q->state!=UNUSED && !q->retired &&
         (q->state==USED || q->exiting || !q->exec_parked))ready=0;
      release(&q->lock);
    }
    if(ready) {release(&wait_lock);return 0;}
    sleep_prepare(g);
    group_sleep_locked(g);
  }
}
void
proc_group_exec_abort(struct proc *p)
{
  struct task_group *g=p->group;
  acquire(&wait_lock);
  if(g->exec_owner_cookie==p->task_cookie && g->phase!=GROUP_EXEC_COMMIT) {
    if(g->phase==GROUP_EXEC_PREPARE)g->phase=GROUP_RUNNING;
    g->exec_owner_cookie=0;g->epoch++;
    for(struct proc *q=proc;q<proc+NPROC;q++) {
      acquire(&q->lock);
      if(q->group==g) {
        q->exec_interrupt=0;
        if(q->chan==&g->exec_owner_cookie) {
          q->chan=0;if(q->state==SLEEPING)proc_make_runnable_locked(q);
        }
      }
      release(&q->lock);
    }
    group_progress_locked(g);
  }
  release(&wait_lock);
}
int
proc_group_exec_commit(struct proc *p)
{
  struct task_group *g=p->group;
  acquire(&wait_lock);
  if(g->phase!=GROUP_EXEC_PREPARE || g->exec_owner_cookie!=p->task_cookie || p->killed) {
    release(&wait_lock);return -4;
  }
  g->phase=GROUP_EXEC_COMMIT;g->epoch++;
  g->did_exec=1;
  // PREPARE already closed membership. Each member published its slot
  // before it could join the group under wait_lock.
  struct proc *end = proc + __atomic_load_n(&task_slot_limit, __ATOMIC_ACQUIRE);
  for(struct proc *q=proc;q<end;q++) {
    acquire(&q->lock);
    if(q!=p && q->group==g && q->state!=UNUSED && q->state!=ZOMBIE) {
      if(!q->exec_parked)panic("exec peer outside safe point");
      q->exec_die=1;q->chan=0;
      if(q->state==SLEEPING || q->state==STOPPED)proc_make_runnable_locked(q);
    }
    release(&q->lock);
  }
  proc_group_kick();
  while(g->live!=1 || g->preparing || g->draining) {
    sleep_prepare(g);
    group_sleep_locked(g);
  }
  struct proc *old=g->anchor;
  if(old!=p) {
    if(!old || !old->retired || old->task_cookie!=g->anchor_cookie)panic("exec leader anchor");
    g->anchor=p;g->anchor_cookie=p->task_cookie;
    if(old==initproc)initproc=p;
    acquire(&old->lock);freeproc(old);release(&old->lock);
    acquire(&p->lock);p->pid=g->tgid;p->start_clock=g->start_clock;release(&p->lock);
  }
  if(g->posix_timer_nextid) {
    linux_posix_timer_cancel_locked(g);
    linux_signal_posix_exec_locked(p);
  }
  release(&wait_lock);return 0;
}
void
proc_group_exec_finish(struct proc *p)
{
  struct task_group *g=p->group;
  acquire(&wait_lock);
  if(g->phase!=GROUP_EXEC_COMMIT || g->exec_owner_cookie!=p->task_cookie)panic("exec finish owner");
  g->exec_owner_cookie=0;g->phase=g->exit_kind?GROUP_EXITING:GROUP_RUNNING;g->epoch++;
  p->exec_interrupt=p->exec_parked=p->exec_restore_stopped=p->group_stopped=0;
  g->stopped=g->stop_pending=g->continued_pending=0;
  group_progress_locked(g);release(&wait_lock);
}

static struct file *
fd_get(struct proc *p, int fd, int allow_path, int *cloexec)
{
  if (fd < 0 || fd >= NOFILE) return 0;
  // On a uniprocessor the slot lookup and its OFD pin form one short
  // non-scheduling region, including when another task shares the table.
  int single = boot_info.cpu_count == 1;
  int enabled = 0;
  if (single) enabled = arch_irq_save();
  else acquire(&p->files->lock);
  struct file *f = p->files->ofile[fd];
  if (f && f->path_only && !allow_path) f = 0;
  if (f) {
    if (single) filedup_locked(f);
    else filedup(f);
    if (cloexec) *cloexec = p->files->cloexec[fd];
  }
  if (single) {
    if (enabled) intr_on();
  } else release(&p->files->lock);
  return f;
}

struct file *
proc_fdget(struct proc *p, int fd)
{
  return fd_get(p, fd, 0, 0);
}

struct file *
proc_fdget_any(struct proc *p, int fd)
{
  return fd_get(p, fd, 1, 0);
}

struct file *
proc_fdget_cloexec(struct proc *p, int fd, int *cloexec)
{
  return fd_get(p, fd, 1, cloexec);
}

struct file *
proc_fdtake(struct proc *p, int fd)
{
  if (fd < 0 || fd >= NOFILE) return 0;
  acquire(&p->files->lock);
  struct file *f = p->files->ofile[fd];
  int records_released = f && record_close(p->files, f);
  p->files->ofile[fd] = 0;
  p->files->always_ready[fd / 64] &= ~(1UL << (fd % 64));
  p->files->cloexec[fd] = 0;
  release(&p->files->lock);
  if (records_released) record_wake();
  return f;
}

// After exec has installed its private table, detach in fd order.
// The caller closes these files after switching the image.
int
proc_fdtake_cloexec(struct proc *p, struct file **closing)
{
  struct files_context *files = p->files;
  int count = 0, wake = 0;
  acquire(&files->lock);
  for (int fd = 0; fd < NOFILE; fd++) {
    if (!files->cloexec[fd] || !files->ofile[fd]) continue;
    struct file *f = files->ofile[fd];
    wake |= record_close(files, f);
    files->ofile[fd] = 0;
    files->always_ready[fd / 64] &= ~(1UL << (fd % 64));
    files->cloexec[fd] = 0;
    closing[count++] = f;
  }
  release(&files->lock);
  if (wake) record_wake();
  return count;
}

// Reserve both slots before exposing either file. A failed user copy releases
// only unpublished reservations, never a descriptor another task has reused.
int
proc_fdreserve_pair(struct proc *p, int fd[2])
{
  struct files_context *files = p->files;
  int count = 0;
  acquire(&files->lock);
  for (int i = 0; i < NOFILE && i < files->nofile_cur && count < 2; i++)
    if (!files->ofile[i] && !files->reserved[i]) fd[count++] = i;
  if (count == 2) files->reserved[fd[0]] = files->reserved[fd[1]] = 1;
  release(&files->lock);
  return count == 2 ? 0 : -24;
}

static void
check_fd_pair(struct files_context *files, const int fd[2])
{
  for (int i = 0; i < 2; i++)
    if (fd[i] < 0 || fd[i] >= NOFILE || !files->reserved[fd[i]] || files->ofile[fd[i]])
      panic("pipe fd reservation");
  if (fd[0] == fd[1]) panic("pipe duplicate reservation");
}

void
proc_fdrelease_pair(struct proc *p, const int fd[2])
{
  struct files_context *files = p->files;
  acquire(&files->lock);
  check_fd_pair(files, fd);
  files->reserved[fd[0]] = files->reserved[fd[1]] = 0;
  release(&files->lock);
}

void
proc_fdpublish_pair(struct proc *p, const int fd[2], struct file *rf, struct file *wf,
                    int cloexec)
{
  struct files_context *files = p->files;
  acquire(&files->lock);
  check_fd_pair(files, fd);
  files->ofile[fd[0]] = rf;
  files->ofile[fd[1]] = wf;
  files->cloexec[fd[0]] = files->cloexec[fd[1]] = !!cloexec;
  files->reserved[fd[0]] = files->reserved[fd[1]] = 0;
  release(&files->lock);
}

// The last task owning a table closes its slots. File teardown may sleep, so
// neither the table lock nor a proc lock can span fileclose().
static void
files_put(struct files_context *files)
{
  acquire(&files->lock);
  if (--files->ref > 0) {
    release(&files->lock);
    return;
  }
  int records_released = record_release(files);
  release(&files->lock);
  if (records_released) record_wake();
  for (int fd = 0; fd < NOFILE; fd++) {
    if (files->reserved[fd]) panic("free reserved fd");
    struct file *f = files->ofile[fd];
    files->ofile[fd] = 0;
    if (f) fileclose(f);
  }
  kfree(files);
}

int
proc_files_exec_prepare(struct proc *p, struct files_context **prepared)
{
  *prepared = 0;
  struct files_context *old = p->files;
  acquire(&old->lock);
  int shared = old->ref > 1;
  release(&old->lock);
  if (!shared) return 0;
  struct files_context *copy = (struct files_context *)kalloc();
  if (!copy) return -12;
  memset(copy, 0, sizeof(*copy));
  initlock(&copy->lock, "files");
  copy->ref = 1;
  acquire(&old->lock);
  copy->nofile_cur = old->nofile_cur;
  copy->nofile_max = old->nofile_max;
  for (int fd = 0; fd < NOFILE; fd++)
    if (old->ofile[fd]) {
      copy->ofile[fd] = filedup(old->ofile[fd]);
      copy->cloexec[fd] = old->cloexec[fd];
    }
  // Other tasks' in-progress reservations are not inherited by exec.
  release(&old->lock);
  *prepared = copy;
  return 0;
}

struct files_context *
proc_files_exec_commit(struct proc *p, struct files_context *prepared)
{
  if (!prepared) return 0;
  struct files_context *old = p->files;
  acquire(&old->lock);
  if (old->ref == 1) record_exec(old, prepared);
  release(&old->lock);
  acquire(&p->lock);
  p->files = prepared;
  release(&p->lock);
  return old;
}

void
proc_files_exec_discard(struct files_context *prepared)
{
  if (prepared) files_put(prepared);
}

int
proc_fd_close_range(struct proc *p, uint first, uint last, int unshare, int cloexec)
{
  if (unshare) {
    struct files_context *prepared;
    int error = proc_files_exec_prepare(p, &prepared);
    if (error) return error;
    if (prepared) {
      acquire(&p->lock);
      struct files_context *old = p->files;
      p->files = prepared;
      release(&p->lock);
      // A private table owns new fd references. POSIX locks on the old table
      // remain with whoever still uses that table, as with Linux unshare.
      files_put(old);
    }
  }
  if (first >= NOFILE) return 0;
  if (last >= NOFILE) last = NOFILE - 1;
  if (cloexec) {
    struct files_context *files = p->files;
    acquire(&files->lock);
    for (uint fd = first; fd <= last; fd++)
      if (files->ofile[fd]) files->cloexec[fd] = 1;
    release(&files->lock);
  } else {
    for (uint fd = first; fd <= last; fd++) {
      struct file *file = proc_fdtake(p, fd);
      // Linux ignores individual close results in a range. Each slot has
      // been detached and released even if a backend reports a write error.
      if (file) fileclose(file);
    }
  }
  return 0;
}

static void
fs_put(struct fs_context *fs)
{
  acquire(&fs->lock);
  if (--fs->ref > 0) { release(&fs->lock); return; }
  struct inode *cwd = fs->cwd;
  struct linux_mount *mount = fs->cwd_mount;
  fs->cwd = 0; fs->cwd_mount = 0;
  release(&fs->lock);
  if (cwd) { begin_op(); iput(cwd); end_op(); }
  if (mount) linux_mount_put(mount);
  kfree(fs);
}

// The namespace lock stabilizes directory identity across the copy and publication.
static void
fs_copy_locked(struct fs_context *destination, const struct fs_context *source)
{
  destination->umask = source->umask;
  safestrcpy(destination->linux_cwd, source->linux_cwd, sizeof(destination->linux_cwd));
  destination->linux_cwd_valid = source->linux_cwd_valid;
  destination->linux_cwd_backend = source->linux_cwd_backend;
  destination->cwd_ext4_ino = source->cwd_ext4_ino;
  destination->cwd_rw_mount = source->cwd_rw_mount;
  destination->cwd_mount = source->cwd_mount;
  destination->cwd_fat_entry = source->cwd_fat_entry;
  if (destination->cwd_mount) linux_mount_get(destination->cwd_mount);
  destination->cwd = source->cwd ? idup(source->cwd) : 0;
}

uint64
sys_linux_unshare(void)
{
  const uint64 new_mount_namespace = 0x00020000;
  const uint64 supported = LINUX_CLONE_FILES | LINUX_CLONE_FS | LINUX_CLONE_SYSVSEM;
  uint64 flags;
  argaddr(0, &flags);
  if (flags & ~(supported | new_mount_namespace)) return -22;
  struct proc *p = myproc();
  if (flags & new_mount_namespace)
    return p->caps.effective & LINUX_CAP_SYS_ADMIN ? -95 : -1;

  struct files_context *files = 0;
  if (flags & LINUX_CLONE_FILES) {
    int error = proc_files_exec_prepare(p, &files);
    if (error) return error;
  }

  struct fs_context *old_fs = p->fs, *fs = 0;
  if (flags & LINUX_CLONE_FS) {
    acquire(&old_fs->lock);
    int shared = old_fs->ref > 1;
    release(&old_fs->lock);
    if (shared) {
      fs = (struct fs_context *)kalloc();
      if (!fs) {
        proc_files_exec_discard(files);
        return -12;
      }
      memset(fs, 0, sizeof(*fs));
      initlock(&fs->lock, "fs");
      fs->ref = 1;
      linux_namespace_lock();
      acquire(&old_fs->lock);
      fs_copy_locked(fs, old_fs);
      release(&old_fs->lock);
    }
  }
  struct files_context *old_files = p->files;
  acquire(&p->lock);
  if (fs) p->fs = fs;
  if (files) p->files = files;
  release(&p->lock);
  if (fs) {
    linux_namespace_unlock();
    fs_put(old_fs);
  }
  if (files) files_put(old_files);
  if (flags & LINUX_CLONE_SYSVSEM) linux_sem_exit(p);
  return 0;
}

static int
alloc_identity(struct proc *p)
{
  acquire(&pid_lock);
  if (nextpid >= LINUX_PID_MAX) {
    release(&pid_lock);
    return -1;
  }
  // Zero denotes no owner. Exhaustion must not reuse a stable identity.
  if (!next_task_cookie) panic("task cookie exhausted");
  p->pid = nextpid++;
  p->task_cookie = next_task_cookie++;
  release(&pid_lock);
  return 0;
}

// Look in the process table for an UNUSED proc.
// If found, initialize state required to run in the kernel,
// and return with p->lock held.
// If there are no free procs, or a memory allocation fails, return 0.
static struct proc *
allocproc(int *error, uint64 flags)
{
  struct proc *p;
  *error = -11; // No task slot or numeric identity remains.

  uint start = boot_info.cpu_count == 1 ?
      __atomic_load_n(&occupied_prefix, __ATOMIC_RELAXED) : 0;
  for (p = proc + start; p < &proc[NPROC]; p++) {
    // The lock still decides who claims a free slot. A busy slot may
    // be passed over just as it could be freed after a locked check.
    if (boot_info.cpu_count == 1 &&
        __atomic_load_n(&p->state, __ATOMIC_RELAXED) != UNUSED) continue;
    acquire(&p->lock);
    if (p->state == UNUSED) {
      goto found;
    } else {
      release(&p->lock);
    }
  }
  return 0;

found:
  if (alloc_identity(p) < 0) {
    release(&p->lock);
    return 0;
  }
  // The scan itself remains preemptible. Advance the bound only
  // when this reservation extends the current occupied prefix.
  if (boot_info.cpu_count == 1 && (uint)(p - proc) == occupied_prefix)
    occupied_prefix++;
  __atomic_add_fetch(&occupied_slots,1,__ATOMIC_RELEASE);
  *error = -12; // All remaining failures allocate task-owned resources.
  p->supplementary_groups = 0;
  // On UP kclone transfers this locked slot directly to wait_lock.
  // No observer can see a member before clone registration. Take the
  // final reference now instead of creating a temporary group and
  // discarding its signal queues and resource limits a few lines later.
  int join = boot_info.cpu_count == 1 && (flags & LINUX_CLONE_THREAD);
  if (join) {
    p->group = myproc()->group;
    group_get(p->group);
  } else {
    p->group = group_alloc_single(proc_tid(p));
  }
  if (!p->group) {
    freeproc(p);
    release(&p->lock);
    return 0;
  }
  p->start_clock = r_time();
  if (!join) {
    p->group->anchor=p;p->group->anchor_cookie=p->task_cookie;
    p->group->start_clock=p->start_clock;
  }
  p->clone_source=0;p->clone_epoch=0;p->constructing=p->exiting=p->retired=0;
  p->vfork_child = 0;
  p->sem_undo = 0;
  p->exec_interrupt=p->exec_parked=p->exec_die=p->exec_restore_stopped=p->group_stopped=0;
  memset(&p->wait_restart,0,sizeof(p->wait_restart));
  p->syscall_abi = ABI_XV6;
  p->personality = 0;
  p->timer_slack_ns = p->default_timer_slack_ns = 50000;
  p->gids = (struct linux_gids){0};
  p->uids = (struct linux_uids){0};
  p->caps = (struct linux_caps){.effective=LINUX_CAP_INITIAL, .permitted=LINUX_CAP_INITIAL,
                                .bounding=LINUX_CAP_INITIAL};
  p->parent_death_signal = 0;
  p->parent_death_next = 0;
  p->watched_parent = 0;
  p->parent_death_watching = 0;
  p->set_child_tid = p->clear_child_tid = 0;
  p->robust_head = 0;
  struct linux_sighand *shared = (flags & LINUX_CLONE_SIGHAND) ?
                                  myproc()->signals.sighand : 0;
  if (linux_signal_proc_init(p, shared) < 0) {
    freeproc(p);
    release(&p->lock);
    return 0;
  }
  // Shared resources stay null until kclone attaches a held reference.
  // The failure path releases only resources already attached to this slot.
  if (!(flags & LINUX_CLONE_FILES)) {
    p->files = (struct files_context *)kalloc();
    if (!p->files) {
      freeproc(p);
      release(&p->lock);
      return 0;
    }
    memset(p->files, 0, sizeof(*p->files));
    initlock(&p->files->lock, "files");
    p->files->ref = 1;
    p->files->nofile_cur = p->files->nofile_max = NOFILE;
  }
  p->exe_file = 0;
  if (!(flags & LINUX_CLONE_FS)) {
    p->fs = (struct fs_context *)kalloc();
    if (!p->fs) { freeproc(p); release(&p->lock); return 0; }
    memset(p->fs, 0, sizeof(*p->fs));
    initlock(&p->fs->lock, "fsctx");
    p->fs->ref = 1;
    p->fs->umask = 022;
    safestrcpy(p->fs->linux_cwd, "/", sizeof(p->fs->linux_cwd));
    p->fs->linux_cwd_valid = 1;
    p->fs->linux_cwd_backend = 0;p->fs->cwd_mount = 0;p->fs->cwd_fat_entry=0;
  }
  p->user_ticks = p->system_ticks = 0;
  p->sched_runtime = p->sched_started = 0;
  memset(&p->stat, 0, sizeof(p->stat));
  p->child_user_ticks = p->child_system_ticks = 0;
  p->state = USED;

  // Allocate a trapframe page.
  if ((p->trapframe = (struct trapframe *)kalloc()) == 0) {
    freeproc(p);
    release(&p->lock);
    return 0;
  }
  // Only the trapframe is accessed by C and the assembly entry points.
  // The remainder of this private supervisor page is never user mapped.
  memset(p->trapframe, 0, sizeof(*p->trapframe));

  if (!(flags & LINUX_CLONE_VM)) {
    p->mm = mm_alloc();
    if (p->mm == 0) {
      freeproc(p);
      release(&p->lock);
      return 0;
    }

    // An empty user page table.
    p->mm->root = proc_pagetable(p);
    aspace_init(p->mm,p->mm->root);
    if (p->mm->root == 0) {
      freeproc(p);
      release(&p->lock);
      return 0;
    }
  }
  // Set up new context to start executing at forkret,
  // which returns to user space.
  memset(&p->context, 0, sizeof(p->context));
  p->context.ra = (uint64)forkret;
  p->context.sp = p->kstack + KSTACK_PAGES * PGSIZE;

  // Publish the scan limit before this task can become runnable or arm a
  // wait. A sole hart may shrink the bound after freeing its highest slot.
  uint slot_end = (p - proc) + 1;
  uint limit = __atomic_load_n(&task_slot_limit, __ATOMIC_RELAXED);
  while (limit < slot_end &&
         !__atomic_compare_exchange_n(&task_slot_limit, &limit, slot_end, 0,
                                      __ATOMIC_RELEASE, __ATOMIC_RELAXED))
    ;

  return p;
}

// free a proc structure and the data hanging from it,
// including user pages.
// p->lock must be held.
static void
task_release_context(struct proc *p)
{
  if (p->wait_restart.nr == LINUX_SYS_futex && p->wait_restart.buffer)
    panic("freeproc with live futex wait");
  linux_wait_reset(p); // Pure private-buffer release, including failed alloc.
  // Last native inode release may sleep. Exit drops it before taking p.lock;
  // failed fork installs the executable reference only after fallible work.
  if (p->exe_file)
    panic("freeproc executable reference");
  linux_signal_proc_destroy(p);
  if (p->files) {
    if (p->files->ref != 1) panic("freeproc shared files");
    for (int i = 0; i < NOFILE; i++)
      if (p->files->ofile[i]) panic("freeproc open file");
    kfree(p->files);
    p->files = 0;
  }
  if (p->fs) {
    if (p->fs->ref != 1 || p->fs->cwd || p->fs->cwd_mount)
      panic("freeproc fs context");
    kfree(p->fs);
    p->fs = 0;
  }
  if (p->trapframe && p->mm && p->mm->root)
    mm_trapframe_unmap(p->mm, proc_trapframe_va(p));
  if (p->trapframe)
    kfree((void *)p->trapframe);
  p->trapframe = 0;
  if (p->mm) {
    // Failed construction has not gone through kexit's live-task release.
    if (p->state == USED) mm_live_put(p->mm);
    mm_put(p->mm);
  }
  p->mm = 0;
}

// p->lock already masks interrupts. Only a sole hart can inspect other
// slots here without taking their locks, and no pending task publication
// can race the trim. The caller has set the released slot to UNUSED.
static void
trim_task_slots(struct proc *p)
{
  if (boot_info.cpu_count != 1) return;
  uint limit = __atomic_load_n(&task_slot_limit, __ATOMIC_RELAXED);
  if ((uint)(p - proc) + 1 != limit) return;
  while (limit && proc[limit - 1].state == UNUSED) limit--;
  __atomic_store_n(&task_slot_limit, limit, __ATOMIC_RELEASE);
}

static void
freeproc(struct proc *p)
{
  int occupied=p->task_cookie!=0;
  if (p->vfork_child)
    panic("freeproc with vfork wait");
  task_release_context(p);
  linux_groups_put(p->supplementary_groups);
  p->supplementary_groups = 0;
  if (p->group) {
    if (p->group->anchor == p && p->group->zombie)
      __atomic_store_n(&p->group->pidfd_events,
                      LINUX_POLLIN | LINUX_POLLRDNORM | LINUX_POLLHUP,
                      __ATOMIC_RELEASE);
    group_put(p->group);
  }
  p->group = 0;
  set_fifo_priority_locked(p,0);
  p->sched_policy = SCHED_OTHER;
  set_task_nice_locked(p, 0);
  p->sched_vruntime = 0;
  p->sched_reset_on_fork = 0;
  p->io_priority = 0;
  p->task_cookie = 0;
  p->pid = 0;
  p->name[0] = 0;
  p->chan = 0;
  p->killed = 0;
  p->xstate = 0;
  p->state = UNUSED;
  if (boot_info.cpu_count == 1 && (uint)(p - proc) < occupied_prefix)
    occupied_prefix = p - proc;
  if (occupied) trim_task_slots(p);
  if(occupied && !__atomic_fetch_sub(&occupied_slots,1,__ATOMIC_RELEASE))
    panic("task slot underflow");
}

// The RV trampoline is supervisor-only. UP uses the existing direct
// map for the trapframe. SMP keeps the per-task supervisor slots.
pagetable_t
proc_pagetable(struct proc *p)
{
  pagetable_t pagetable;

  // An empty page table.
  pagetable = uvmcreate();
  if (pagetable == 0)
    return 0;

#if defined(__loongarch__)
  // The exception vector uses the direct-mapped trapframe from CSR 0x30.
  (void)p;
#else
  // map the trampoline code (for system call return)
  // at the highest user virtual address.
  // only the supervisor uses it, on the way
  // to/from user space, so not PTE_U.
  if (mappages(pagetable, TRAMPOLINE, PGSIZE, (uint64)trampoline,
               PTE_R | PTE_X) < 0) {
    uvmfree(pagetable);
    return 0;
  }

  if (boot_info.cpu_count != 1 &&
      mappages(pagetable, proc_trapframe_va(p), PGSIZE, (uint64)p->trapframe,
               PTE_R | PTE_W) < 0) {
    uvmunmap(pagetable, TRAMPOLINE, 1, 0);
    uvmfree(pagetable);
    return 0;
  }
#endif

  return pagetable;
}

// Set up first user process.
void
userinit(void)
{
  struct proc *p;
  int error;

  p = allocproc(&error, 0);
  if (!p) panic("userinit allocation");
  initproc = p;

  p->fs->cwd = namei("/");
  p->group->live=1;

  proc_make_runnable_locked(p);

  release(&p->lock);
}

// Grow or shrink user memory by n bytes.
// Return 0 on success, -1 on failure.
int
growproc(int n)
{
  struct proc *p=myproc();
  int own=!mm_vm_holding(p->mm),error=0;
  if(own)mm_vm_lock(p->mm);
  mm_user_pause(p->mm);
  uint64 sz=p->mm->sz;
  uint64 upper=p->syscall_abi==ABI_LINUX?SIGTRAMP:TF_BANK_BASE;
  if(n>0) {
    if(sz>upper || (uint64)n>upper-sz || !(sz=uvmalloc(p->mm->root,sz,sz+n,PTE_W)))error=-1;
  } else if(n<0) {
    // Native sbrk historically treats an underflowing shrink as a successful
    // no-op. Keep that contract without forming a wrapped new size.
    if((uint64)(-(long)n)<=sz)sz=uvmdealloc(p->mm->root,sz,sz+n);
  }
  if(!error) {mm_pt_lock(p->mm);p->mm->sz=sz;mm_pt_unlock(p->mm);}
  mm_user_resume(p->mm);
  if(own)mm_vm_unlock(p->mm);
  return error;
}
static void
clone_unregister_locked(struct proc *np)
{
  struct task_group *src=np->clone_source;
  if(!np->constructing || !src)panic("clone construction ownership");
  if(!src->preparing)panic("clone preparing underflow");
  src->preparing--;
  if(np->group!=src) {
    if(!np->group->preparing)panic("child preparing underflow");
    np->group->preparing--;
  }
  np->constructing=0;np->clone_source=0;
}
static void
clone_abort(struct proc *np,uint64 flags)
{
  linux_wait_reset(np);
  // Every final resource put is outside relationship/task spinlocks.
  struct files_context *files=np->files;np->files=0;if(files)files_put(files);
  struct file *exe=np->exe_file;np->exe_file=0;if(exe)fileclose(exe);
  acquire(&np->lock);struct fs_context *fs=np->fs;np->fs=0;release(&np->lock);
  if(fs)fs_put(fs);
  if(!(flags&LINUX_CLONE_VM) && np->mm)linux_mmap_clear(np,0);
  acquire(&wait_lock);acquire(&np->lock);
  struct task_group *src=np->clone_source;
  if(np->constructing)clone_unregister_locked(np);
  freeproc(np);release(&np->lock);
  if(src) {group_progress_locked(src);group_finalize_locked(src);group_put(src);}
  release(&wait_lock);
}
int
kclone(uint64 child_stack,uint64 flags,uint64 parent_tid,uint64 child_tid,uint64 tls)
{
  int error,share_private=0;
  struct proc *p=myproc(),*np=allocproc(&error, flags);
  if(!np)return error;
  if (boot_info.cpu_count == 1 && (flags & LINUX_CLONE_THREAD)) {
    handoff_lock_up(&np->lock, &wait_lock);
  } else {
    release(&np->lock);
    acquire(&wait_lock);
  }
  acquire(&np->lock);
  struct task_group *src=p->group;
  if ((flags & LINUX_CLONE_PARENT) && !src->parent) {
    freeproc(np);release(&np->lock);release(&wait_lock);return -22;
  }
  if(src->phase!=GROUP_RUNNING || p->killed) {
    freeproc(np);release(&np->lock);release(&wait_lock);return -11;
  }
  if(flags&LINUX_CLONE_THREAD) {
    if (np->group != src) {
      group_put(np->group);np->group=src;group_get(src);
    }
  } else {
    np->group->limits = src->limits;
    linux_itimer_publish_cpu_locked(np->group);
    np->group->preparing++;
  }
  src->preparing++;group_get(src);
  np->clone_source=src;np->clone_epoch=src->epoch;np->constructing=1;
  release(&np->lock);release(&wait_lock);

  error=-12;
  if ((flags & LINUX_CLONE_SYSVSEM) && linux_sem_clone(p, np) < 0) goto fail;
  mm_vm_lock_paused(p->mm);
  if(flags&LINUX_CLONE_VM) {
    struct mm_context *mm = p->mm;
    if (mm_trapframe_map(mm, proc_trapframe_va(np), np->trapframe))
      goto vm_fail;
    acquire(&np->lock);
    mm_get(mm);
    mm_live_get(mm);
    np->mm = mm;
    release(&np->lock);
  } else {
    uint64 ordinary=p->mm->sz;
    if(p->syscall_abi==ABI_LINUX) {
      uint64 base=linux_mmap_base(p);
      if(ordinary>base)ordinary=base;
      share_private=__atomic_load_n(&p->mm->live,__ATOMIC_ACQUIRE)==1 &&
                 p->mm->linux_brk>mm_cow_start(p->mm);
    }
    np->mm->sz=p->mm->sz;
    if(uvmcopy(p->mm,np->mm->root,ordinary,share_private) || linux_mmap_fork(p,np))goto vm_fail;
    np->mm->sz=p->mm->sz;
    np->mm->linux_stack_min=p->mm->linux_stack_min;
    mm_set_dumpable(np->mm, mm_dumpable(p->mm));
    np->mm->linux_brk_min=p->mm->linux_brk_min;np->mm->linux_brk=p->mm->linux_brk;
  }
  np->syscall_abi=p->syscall_abi;
  np->personality=p->personality;
  np->gids=p->gids;
  np->uids=p->uids;
  np->caps=p->caps;
  np->supplementary_groups=linux_groups_get(p->supplementary_groups);
  if(!(flags&LINUX_CLONE_VM) && np->syscall_abi==ABI_LINUX &&
     mappages(np->mm->root,SIGTRAMP,PGSIZE,linux_signal_page(),PTE_R|PTE_X|PTE_U))goto vm_fail;
  mm_vm_resume_unlock(p->mm);

  linux_namespace_lock();
  if(flags&LINUX_CLONE_FS) {
    acquire(&p->fs->lock);p->fs->ref++;release(&p->fs->lock);
    acquire(&np->lock);np->fs=p->fs;release(&np->lock);
  } else {
    acquire(&p->fs->lock);acquire(&np->fs->lock);
    fs_copy_locked(np->fs, p->fs);
    release(&np->fs->lock);release(&p->fs->lock);
  }
  linux_namespace_unlock();
  linux_signal_fork(p,np,flags);
  np->set_child_tid=(flags&LINUX_CLONE_CHILD_SETTID)?child_tid:0;
  np->clear_child_tid=(flags&LINUX_CLONE_CHILD_CLEARTID)?child_tid:0;
  *np->trapframe=*p->trapframe;np->trapframe->a0=0;
  np->trapframe->fp_live = 0;
  // Inherit the accounting mode, never the parent's time or open interval.
  np->stat.active = p->stat.active;
  np->trapframe->user_start = np->stat.active;
  np->trapframe->user_runtime = 0;
  if(child_stack)np->trapframe->sp=child_stack;
  if(flags&LINUX_CLONE_SETTLS)np->trapframe->tp=tls;
  if(flags&LINUX_CLONE_FILES) {
    acquire(&p->files->lock);p->files->ref++;release(&p->files->lock);
    np->files=p->files;
  } else {
    acquire(&p->files->lock);
    np->files->nofile_cur=p->files->nofile_cur;np->files->nofile_max=p->files->nofile_max;
    for(int i=0;i<NOFILE;i++)if(p->files->ofile[i]) {
      np->files->ofile[i]=filedup(p->files->ofile[i]);np->files->cloexec[i]=p->files->cloexec[i];
    }
    release(&p->files->lock);
  }
  safestrcpy(np->name,p->name,sizeof(p->name));
  if(p->exe_file)np->exe_file=filedup(p->exe_file);
  // A new supervisor trapframe is outside the Linux user accounting
  // range. A shared mm already owns its live VM and RSS counters.
  if (!(flags & LINUX_CLONE_VM) || np->syscall_abi != ABI_LINUX)
    proc_publish_vm(np);
  acquire(&wait_lock);acquire(&np->lock);
  if(src->phase!=GROUP_RUNNING || src->epoch!=np->clone_epoch || p->killed) {
    release(&np->lock);release(&wait_lock);error=-11;goto fail;
  }
  int id=proc_tid(np);
  struct task_group *parent = src;
  if(np->group!=src) {
    // The source may have been reparented during construction. Select the
    // current parent under wait_lock at the same time as child publication.
    if (flags & LINUX_CLONE_PARENT) parent = src->parent;
    np->group->parent=parent;
    np->group->parent_creator = parent == src ? p->task_cookie : src->parent_creator;
    np->group->pgid=src->pgid;np->group->sid=src->sid;
  }
  clone_unregister_locked(np);np->group->live++;
  if(flags&LINUX_CLONE_PARENT_SETTID)
    copyout(p->mm->root,p->mm->sz,parent_tid,(char *)&id,sizeof(id));
  struct task_group *vfork_child = 0;
  if (flags & LINUX_CLONE_VFORK) {
    vfork_child = np->group;
    group_get(vfork_child);
    p->vfork_child = vfork_child;
    __atomic_store_n(&vfork_child->vfork_cookie, np->task_cookie, __ATOMIC_RELEASE);
  }
  sched_fork_locked(p, np);
  // Remote scheduler and timer-slack setters also take wait_lock.
  np->timer_slack_ns = np->default_timer_slack_ns = p->timer_slack_ns;
  np->io_priority = p->io_priority;
  proc_make_runnable_locked(np);
  release(&np->lock);
  if (parent != src) group_progress_locked(parent);
  group_progress_locked(src);group_put(src);release(&wait_lock);
  if (vfork_child)
    vfork_wait(p, vfork_child);
  // Normal trap-return preemption still runs higher-priority runnable tasks.
  return id;
vm_fail:
  mm_vm_resume_unlock(p->mm);
fail:
  linux_sem_exit(np);
  clone_abort(np,flags);
  if(share_private)uvm_cow_restore(p->mm);
  return error;
}
int kfork(void)
{ int id=kclone(0,0,0,0,0);return id<0?-1:id; }

// Namespace lock is held by the rename caller. Include USED children so a
// fork that has already copied cwd cannot publish an obsolete path later.
int
linux_cwd_rebase(const char *old, const char *new, int apply)
{
  int a = strlen(old), b = strlen(new);
  for (struct proc *p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (!p->fs) { release(&p->lock); continue; }
    acquire(&p->fs->lock);
    if (p->state != UNUSED && p->fs->linux_cwd_valid &&
        (p->fs->linux_cwd_backend != 3 || p->fs->cwd_ext4_ino) &&
        !strncmp(p->fs->linux_cwd, old, a) &&
        (!p->fs->linux_cwd[a] || p->fs->linux_cwd[a] == '/')) {
      int tail = strlen(p->fs->linux_cwd + a);
      if (b + tail >= MAXPATH) {
        release(&p->fs->lock); release(&p->lock); return -36;
      }
      if (apply) {
        memmove(p->fs->linux_cwd + b, p->fs->linux_cwd + a, tail + 1);
        memmove(p->fs->linux_cwd, new, b);
      }
    }
    release(&p->fs->lock);
    release(&p->lock);
  }
  return 0;
}

// Parent relationships belong to groups, including a leader that exited
// before its peers. They are reassigned before the last parent anchor is freed.
static struct task_group *
child_reaper_locked(struct task_group *exiting)
{
  for (struct task_group *g = exiting->parent; g; g = g->parent)
    if (g->child_subreaper && g->live && g->phase != GROUP_EXITING)
      return g;
  return initproc->group;
}

static void
parent_death_unwatch_locked(struct proc *p)
{
  if (!p->parent_death_watching) return;
  struct proc **link = &parent_death_watchers;
  while (*link != p)
    link = &(*link)->parent_death_next;
  *link = p->parent_death_next;
  p->parent_death_next = 0;
  p->parent_death_watching = 0;
  p->watched_parent = 0;
}

static int
parent_death_set(struct proc *p, uint64 signal)
{
  if (signal > LINUX_NSIG) return -22;
  if (signal >= 32 && signal < LINUX_RT_SIGNAL_MIN) return -95;
  acquire(&wait_lock);
  if (!signal) {
    parent_death_unwatch_locked(p);
  } else if (!p->parent_death_watching) {
    struct task_group *parent = p->group->parent;
    struct proc *fallback = 0;
    for (struct proc *q = proc; parent && q < proc + NPROC; q++) {
      if (q->group != parent || q->exiting || q->state == UNUSED || q->state == USED)
        continue;
      if (!fallback || q->task_cookie == p->group->parent_creator)
        fallback = q;
      if (q->task_cookie == p->group->parent_creator) break;
    }
    p->watched_parent = fallback ? fallback->task_cookie : 0;
    p->parent_death_next = parent_death_watchers;
    parent_death_watchers = p;
    p->parent_death_watching = 1;
  }
  acquire(&p->lock);
  p->parent_death_signal = signal;
  release(&p->lock);
  release(&wait_lock);
  return 0;
}

static int
parent_death_notify_locked(struct proc *parent)
{
  int kick = 0;
  if (!parent_death_watchers) return kick;
  struct proc *replacement = group_live_task_locked(parent->group);
  struct linux_signal_info info = {.sender = proc_tgid(parent), .uid = parent->uids.real};
  for (struct proc *p = parent_death_watchers; p; p = p->parent_death_next) {
    if (p->watched_parent != parent->task_cookie || p->group->parent != parent->group)
      continue;
    p->watched_parent = replacement ? replacement->task_cookie : 0;
    acquire(&p->lock);
    int signal = p->parent_death_signal;
    release(&p->lock);
    if (signal)
      post_task_group_locked(p->group, signal, &info, &kick);
  }
  return kick;
}

static void
parent_death_adopt_locked(struct task_group *child, struct task_group *reaper)
{
  struct proc *task = group_live_task_locked(reaper);
  child->parent_creator = task ? task->task_cookie : 0;
  for (struct proc *p = parent_death_watchers; p; p = p->parent_death_next)
    if (p->group == child)
      p->watched_parent = child->parent_creator;
}

void
reparent(struct proc *p)
{
  struct task_group *g = p->group;
  struct task_group *reaper = child_reaper_locked(g);
  // wait_lock serializes parent links, and allocation publishes each
  // child's slot before its link is installed.
  struct proc *end = proc + __atomic_load_n(&task_slot_limit, __ATOMIC_ACQUIRE);
  for (struct proc *q = proc; q < end; q++) {
    acquire(&q->lock);
    struct task_group *child = q->group;
    int adopted = 0, adopted_zombie = 0;
    if (child && child->anchor == q && child->parent == g) {
      child->parent = reaper;
      child->parent_creator = 0;
      adopted = 1;
      adopted_zombie = child->zombie;
    }
    release(&q->lock);
    if (adopted && parent_death_watchers)
      parent_death_adopt_locked(child, reaper);
    if (adopted_zombie && reaper != initproc->group) {
      int code = child->fatal_signum ? LINUX_CLD_KILLED : LINUX_CLD_EXITED;
      int status = child->fatal_signum ? child->fatal_signum : child->exit_status & 255;
      if (linux_signal_notify_parent(q, code, status)) {
        child->parent = initproc->group;
        proc_group_wake_locked(initproc->group);
      }
    }
  }
  proc_group_wake_locked(reaper);
}

enum {
  PR_SET_PDEATHSIG = 1, PR_GET_PDEATHSIG,
  PR_GET_DUMPABLE = 3, PR_SET_DUMPABLE,
  PR_SET_NAME = 15, PR_GET_NAME,
  PR_CAPBSET_READ = 23, PR_CAPBSET_DROP,
  PR_SET_TIMERSLACK = 29, PR_GET_TIMERSLACK,
  PR_SET_CHILD_SUBREAPER = 36, PR_GET_CHILD_SUBREAPER,
};

enum {
  CAP_VERSION_1 = 0x19980330,
  CAP_VERSION_2 = 0x20071026,
  CAP_VERSION_3 = 0x20080522,
};

struct cap_word {
  uint effective, permitted, inheritable;
};
_Static_assert(sizeof(struct cap_word) == 12, "Linux capability ABI");

static int
copy_cap_user(struct proc *p, uint64 address, void *value, uint size, int write)
{
  if (!address || address > MAXVA - size)
    return -14;
  linux_mmap_prepare_user(p, address, size, write ? 2 : 1);
  int result = write ? copyout(p->mm->root, p->mm->sz, address, value, size)
                     : copyin(p->mm->root, p->mm->sz, value, address, size);
  return result < 0 ? -14 : 0;
}

// Return the number of 32-bit data words per set, or the Linux ABI error.
static int
cap_words(struct proc *p, uint64 header)
{
  uint version;
  if (copy_cap_user(p, header, &version, sizeof(version), 0)) return -14;
  switch (version) {
  case CAP_VERSION_1: return 1;
  case CAP_VERSION_2:
  case CAP_VERSION_3: return 2;
  }
  version = CAP_VERSION_3;
  return copy_cap_user(p, header, &version, sizeof(version), 1) ? -14 : -22;
}

uint64
sys_linux_capget(void)
{
  uint64 header, data;
  argaddr(0, &header);
  argaddr(1, &data);
  struct proc *p = myproc();
  int words = cap_words(p, header);
  if (!data) return words == -14 ? -14 : 0;
  if (words < 0) return words;
  int tid;
  if (copy_cap_user(p, header + sizeof(uint), &tid, sizeof(tid), 0)) return -14;
  if (tid < 0) return -22;

  struct linux_caps caps;
  if (tid == 0 || tid == proc_tid(p)) {
    caps = p->caps;
  } else {
    struct proc *target;
    for (target = proc; target < proc + NPROC; target++) {
      acquire(&target->lock);
      if (target->state != UNUSED && target->state != USED && proc_tid(target) == tid) {
        caps = target->caps;
        release(&target->lock);
        break;
      }
      release(&target->lock);
    }
    if (target == proc + NPROC) return -3;
  }
  struct cap_word result[2] = {
    {caps.effective, caps.permitted, caps.inheritable},
    {caps.effective >> 32, caps.permitted >> 32, caps.inheritable >> 32},
  };
  return copy_cap_user(p, data, result, words * sizeof(result[0]), 1);
}

static uint64
cap_mask(uint low, uint high)
{
  return (low | ((uint64)high << 32)) & LINUX_CAP_VALID_MASK;
}

// Publish a validated change atomically with other task credential readers.
static int
cap_set_current(struct proc *p, struct linux_caps request)
{
  acquire(&p->lock);
  struct linux_caps old = p->caps;
  uint64 inheritable = request.inheritable & ~old.inheritable;
  if (((inheritable & ~old.permitted) && !(old.effective & LINUX_CAP_SETPCAP)) ||
      (inheritable & ~old.bounding) || (request.permitted & ~old.permitted) ||
      (request.effective & ~request.permitted)) {
    release(&p->lock);
    return -1;
  }
  request.bounding = old.bounding;
  p->caps = request;
  release(&p->lock);
  return 0;
}

uint64
sys_linux_capset(void)
{
  uint64 header, data;
  argaddr(0, &header);
  argaddr(1, &data);
  struct proc *p = myproc();
  int words = cap_words(p, header);
  if (words < 0) return words;
  int tid;
  if (copy_cap_user(p, header + sizeof(uint), &tid, sizeof(tid), 0)) return -14;
  if (tid != 0 && tid != proc_tid(p)) return -1;

  struct cap_word input[2] = {0};
  if (copy_cap_user(p, data, input, words * sizeof(input[0]), 0)) return -14;
  struct linux_caps request = {
    .effective = cap_mask(input[0].effective, input[1].effective),
    .permitted = cap_mask(input[0].permitted, input[1].permitted),
    .inheritable = cap_mask(input[0].inheritable, input[1].inheritable),
  };
  return cap_set_current(p, request);
}

static int
read_task_name(struct proc *p, uint64 address, char *name, uint capacity)
{
  uint copied = 0;
  while (copied < capacity) {
    uint64 start = address + copied;
    if (start >= MAXVA) return -14;
    uint chunk = PGSIZE - start % PGSIZE;
    if (chunk > capacity - copied) chunk = capacity - copied;
    linux_mmap_prepare_user(p, start, chunk, 1);
    if (copyin(p->mm->root, p->mm->sz, name + copied, start, chunk) < 0) return -14;
    for (uint i = copied; i < copied + chunk; i++) {
      if (!name[i]) {
        memset(name + i, 0, capacity - i);
        return 0;
      }
    }
    copied += chunk;
  }
  return 0;
}

int
proc_timerslack(int tid, uint64 *cookie, uint64 *value, int write)
{
  struct proc *caller = myproc();
  acquire(&wait_lock);
  struct proc *target = lock_task_by_tid(tid);
  int error = -3;
  if (target) {
    if (!*cookie || *cookie == target->task_cookie) {
      error = -1;
      if (target == caller || (caller->caps.effective & LINUX_CAP_SYS_NICE)) {
        *cookie = target->task_cookie;
        if (write)
          target->timer_slack_ns = target->fifo_priority ? 0 :
            *value ? *value : target->default_timer_slack_ns;
        else
          *value = target->timer_slack_ns;
        error = 0;
      }
    }
    release(&target->lock);
  }
  release(&wait_lock);
  return error;
}

uint64
sys_linux_prctl(void)
{
  int option;
  uint64 argument;
  argint(0, &option);
  argaddr(1, &argument);
  struct proc *p = myproc();
  if (option == PR_GET_TIMERSLACK || option == PR_SET_TIMERSLACK) {
    acquire(&p->lock);
    uint64 result = 0;
    if (option == PR_GET_TIMERSLACK) result = p->timer_slack_ns;
    else if (!p->fifo_priority)
      p->timer_slack_ns = argument ? argument : p->default_timer_slack_ns;
    release(&p->lock);
    return result;
  }
  if (option == PR_SET_PDEATHSIG)
    return parent_death_set(p, argument);
  if (option == PR_GET_PDEATHSIG) {
    int signal = p->parent_death_signal;
    return copy_cap_user(p, argument, &signal, sizeof(signal), 1);
  }
  if (option == PR_CAPBSET_READ) {
    if (argument > LINUX_CAP_LAST) return -22;
    return !!(p->caps.bounding & (1UL << argument));
  }
  if (option == PR_CAPBSET_DROP) {
    if (!(p->caps.effective & LINUX_CAP_SETPCAP)) return -1;
    if (argument > LINUX_CAP_LAST) return -22;
    acquire(&p->lock);
    p->caps.bounding &= ~(1UL << argument);
    release(&p->lock);
    return 0;
  }
  if (option == PR_GET_DUMPABLE) return mm_dumpable(p->mm);
  if (option == PR_SET_DUMPABLE) {
    if (argument > 1) return -22;
    mm_set_dumpable(p->mm, argument);
    return 0;
  }
  char name[sizeof(p->name)] = {0};
  int subreaper;
  if (option == PR_SET_NAME) {
    int error = read_task_name(p, argument, name, sizeof(name) - 1);
    if (error) return error;
    acquire(&p->lock);
    memmove(p->name, name, sizeof(name));
    release(&p->lock);
    return 0;
  }
  void *data;
  uint size;
  if (option == PR_GET_NAME) {
    acquire(&p->lock);
    safestrcpy(name, p->name, sizeof(name));
    release(&p->lock);
    data = name;
    size = sizeof(name);
  } else if (option == PR_SET_CHILD_SUBREAPER || option == PR_GET_CHILD_SUBREAPER) {
    acquire(&wait_lock);
    if (option == PR_SET_CHILD_SUBREAPER)
      p->group->child_subreaper = !!argument;
    subreaper = p->group->child_subreaper;
    release(&wait_lock);
    if (option == PR_SET_CHILD_SUBREAPER) return 0;
    data = &subreaper;
    size = sizeof(subreaper);
  } else {
    return -22;
  }
  if (argument > MAXVA - size) return -14;
  linux_mmap_prepare_user(p, argument, size, 2);
  return copyout(p->mm->root, p->mm->sz, argument, data, size) < 0 ? -14 : 0;
}

static void
group_finalize_locked(struct task_group *g)
{
  if(g->live || g->preparing || g->draining || g->notified || !g->anchor)return;
  struct proc *anchor=g->anchor;
  if(!anchor->retired || anchor->task_cookie!=g->anchor_cookie)panic("group final anchor");
  reparent(anchor);
  g->zombie=1;g->notified=1;
  __atomic_store_n(&g->pidfd_events, LINUX_POLLIN | LINUX_POLLRDNORM, __ATOMIC_RELEASE);
  anchor->xstate=g->exit_status;anchor->signals.fatal_signum=g->fatal_signum;
  anchor->user_ticks=g->user_ticks;anchor->system_ticks=g->system_ticks;
  anchor->child_user_ticks=g->child_user_ticks;anchor->child_system_ticks=g->child_system_ticks;
  int autoreap=linux_signal_notify_parent(anchor,g->fatal_signum?LINUX_CLD_KILLED:LINUX_CLD_EXITED,
                                        g->fatal_signum?g->fatal_signum:g->exit_status&255);
  if(autoreap)g->parent=initproc->group;
  proc_group_wake_locked(g->parent);
  group_progress_locked(g);
}
// Linux mm_release clears only while another live mm owner exists. Call
// before dropping that live attachment, while the old mappings still exist.
void
linux_clear_child_tid(struct proc *p)
{
  uint64 address=p->clear_child_tid;
  p->clear_child_tid=0;
  if(address && __atomic_load_n(&p->mm->live,__ATOMIC_ACQUIRE)>1) {
    // Four-byte clear and non-private wake use the same PT-stable identity.
    // This cannot take the VM transaction held by an exec owner awaiting peers.
    (void)linux_futex_clear_tid(p->mm,address);
  }
}

uint64
sys_linux_set_robust_list(void)
{
  uint64 head, length;
  argaddr(0, &head); argaddr(1, &length);
  if (length != 24) return -22;
  struct proc *p = myproc();
  // Linux registers the pointer without dereferencing it; NULL unregisters.
  acquire(&p->lock);
  p->robust_head = head;
  release(&p->lock);
  return 0;
}

// PTRACE_MODE_READ_REALCREDS in the initial user namespace. The target task
// lock protects credential fields and the lifetime of its observed mm.
static int
task_readable(const struct proc *caller, const struct proc *target)
{
  if (caller->group == target->group || (caller->caps.effective & LINUX_CAP_SYS_PTRACE))
    return 1;
  uint uid = caller->uids.real, gid = caller->gids.real;
  return uid == target->uids.real && uid == target->uids.effective && uid == target->uids.saved &&
         gid == target->gids.real && gid == target->gids.effective && gid == target->gids.saved &&
         (!target->mm || mm_dumpable(target->mm)) &&
         !(target->caps.permitted & ~caller->caps.permitted);
}

struct proc *
proc_perf_target(int tid, int *error)
{
  struct proc *target = lock_task_by_tid(tid);
  *error = -3;
  if (!target) return 0;
  if (!target->exiting && target->state != ZOMBIE) {
    if (task_readable(myproc(), target)) return target; // Caller holds target->lock.
    *error = -13;
  }
  release(&target->lock);
  return 0;
}

uint64
sys_linux_get_robust_list(void)
{
  int tid;
  uint64 headaddr, lenaddr, head = 0, length = 24;
  argint(0, &tid); argaddr(1, &headaddr); argaddr(2, &lenaddr);
  struct proc *p = myproc();
  int error = -3;
  for (struct proc *q = proc; q < proc + NPROC; q++) {
    acquire(&q->lock);
    if (q->state != UNUSED && q->state != USED &&
        (tid ? q->pid == tid : q == p)) {
      error = task_readable(p, q) ? 0 : -1;
      if (!error) head = q->robust_head;
    }
    release(&q->lock);
    if (error != -3) break;
  }
  if (error) return error;
  // Match Linux's output order; an EFAULT can leave the length copied out.
  if (copyout(p->mm->root, p->mm->sz, lenaddr, (char *)&length, sizeof(length)) ||
      copyout(p->mm->root, p->mm->sz, headaddr, (char *)&head, sizeof(head)))
    return -14;
  return 0;
}

void
kexit(int status)
{
  struct proc *p=myproc();struct task_group *g=p->group;
  linux_wait_reset(p);
  linux_sem_exit(p);
  acquire(&wait_lock);acquire(&p->lock);
  if(g==initproc->group && g->live==1)panic("init exiting");
  if(p->exiting || !g->live)panic("duplicate task exit");
  if (p->vfork_child) {
    group_put(p->vfork_child);
    p->vfork_child = 0;
  }
  int perf_wake = linux_perf_detach_locked(p);
  p->exiting=1;p->exec_parked=0;g->live--;g->draining++;
  int last_group=!g->live;
  if(last_group) {
    linux_itimer_cancel_locked(g);
    linux_posix_timer_cancel_locked(g);
  } else {
    linux_posix_timer_thread_exit_locked(p);
  }
  if(p->group_stopped) {p->group_stopped=0;if(g->stopped)g->stopped--;}
  if(!g->exit_kind && !g->live) {g->exit_status=status;g->phase=GROUP_EXITING;g->epoch++;}
  release(&p->lock);
  parent_death_unwatch_locked(p);
  int parent_death_kick = parent_death_notify_locked(p);
  group_progress_locked(g);release(&wait_lock);
  if (parent_death_kick) proc_group_kick();
  if (perf_wake) linux_poll_notify();

  p->set_child_tid=0;
  linux_robust_exit(p, proc_tid(p));
  linux_clear_child_tid(p);
  if(mm_live_put(p->mm)) {
    if(linux_mmap_clear(p,1)<0) {
      printk("mmap: exit writeback failed pid=%d\n",p->pid);
      status=-1;linux_mmap_clear(p,0);
    }
  }
  struct files_context *files=p->files;p->files=0;files_put(files);
  struct file *exe=p->exe_file;p->exe_file=0;if(exe)fileclose(exe);
  acquire(&p->lock);struct fs_context *fs=p->fs;p->fs=0;release(&p->lock);fs_put(fs);

  acquire(&wait_lock);acquire(&p->lock);
  if(!g->exit_kind && last_group)g->exit_status=status;
  p->io_priority = 0;
  p->xstate=status;p->chan=0;
  sched_set_state_locked(p, ZOMBIE);
  release(&wait_lock);sched();panic("zombie exit");
}
// The sampling interrupt may arrive immediately after a dispatch. A
// 100 ms sample cannot add more time than the task has actually run.
// Bound new charge only, so observers never lose already reported time.
static uint64 sched_runtime_locked(const struct proc *);

static void
stat_prefix_locked(struct proc *p)
{
  uint64 tick = clock_tick_interval();
  uint64 u = __atomic_load_n(&p->user_ticks, __ATOMIC_RELAXED) * tick;
  uint64 s = __atomic_load_n(&p->system_ticks, __ATOMIC_RELAXED) * tick;
  if (u == p->stat.user && s == p->stat.system) return;
  uint64 available = sched_runtime_locked(p) - p->stat.user - p->stat.system;
  u -= p->stat.user;
  s -= p->stat.system;
  if (u > available || s > available - u) {
    // Keep both partial totals monotonic and within their sampled limits.
    // A hardware tick pair fits in one machine word for ordinary runtimes.
    // Use a bounded approximation for the rare very long-running task.
    uint64 user = u, sys = s;
    while (user > ~0UL - sys || (user && available > ~0UL / user)) {
      user >>= 1;
      sys >>= 1;
    }
    uint64 share = user + sys ? available * user / (user + sys) : 0;
    if (share > u) share = u;
    if (available - share > s) share = available - s;
    u = share;
    s = available - share;
  }
  p->stat.user += u;
  p->stat.system += s;
}

// Scheduler alone calls this after swtch and mm CPU reservation release.
// No task lock is carried backwards into wait_lock.
static void
task_retire(struct proc *p,uint64 cookie)
{
  acquire(&wait_lock);acquire(&p->lock);
  if(p->state!=ZOMBIE || p->task_cookie!=cookie || !p->exiting || p->retired)
    panic("task retirement ownership");
  struct task_group *g=p->group;
  task_release_context(p);p->retired=1;
  if(!g->draining)panic("task draining underflow");
  g->draining--;g->user_ticks+=p->user_ticks;g->system_ticks+=p->system_ticks;
  g->retired_runtime += p->sched_runtime;
  if (!p->stat.active) stat_prefix_locked(p);
  g->stat_user += p->stat.user;
  g->stat_system += p->stat.system;
  if(g->anchor!=p)freeproc(p);
  release(&p->lock);
  vfork_complete_locked(g, cookie);
  group_progress_locked(g);group_finalize_locked(g);release(&wait_lock);
}
// The task lock pins the last switch-out pair. Only the current task may
// read its live trapframe and include the unfinished dispatch.
static void
add_stat_runtime(struct linux_process_info *info, struct proc *p)
{
  if (!p->stat.active) stat_prefix_locked(p);
  info->stat_user += p->stat.user;
  info->stat_system += p->stat.system;
  if (p->stat.active && p == myproc() && p->sched_started) {
    uint64 delta = p->sched_runtime + (r_time() - p->sched_started) - p->stat.base;
    uint64 user = p->trapframe->user_runtime;
    info->stat_user += user;
    info->stat_system += delta - user;
  }
}

// wait_lock serializes group retirement and already-reaped child accounting.
static void
group_cpu_usage_locked(struct task_group *g, struct linux_cpu_usage *usage,
                       struct linux_process_info *info)
{
  if (info) {
    info->stat_user = g->stat_user;
    info->stat_system = g->stat_system;
    info->stat_child_user = g->stat_child_user;
    info->stat_child_system = g->stat_child_system;
  }
  usage->user = g->user_ticks;
  usage->system = g->system_ticks;
  if (g->zombie) return;

  struct proc *end = proc + __atomic_load_n(&task_slot_limit, __ATOMIC_ACQUIRE);
  for (struct proc *q = proc; q < end; q++) {
    acquire(&q->lock);
    if (q->group == g && q->state != UNUSED && q->state != USED && !q->retired) {
      usage->user += __atomic_load_n(&q->user_ticks, __ATOMIC_RELAXED);
      usage->system += __atomic_load_n(&q->system_ticks, __ATOMIC_RELAXED);
      if (info) add_stat_runtime(info, q);
    }
    release(&q->lock);
  }
}

void
proc_group_cpu_ticks_locked(struct task_group *g, struct linux_cpu_usage *usage)
{
  group_cpu_usage_locked(g, usage, 0);
}

// The task lock serializes the snapshot with switch-in and switch-out.
static uint64
sched_runtime_locked(const struct proc *p)
{
  return p->sched_runtime + (p->sched_started ? r_time() - p->sched_started : 0);
}

// Preserve previously published USER_HZ samples. From this point on,
// uservec charges intervals between user returns and the next trap.
void
proc_stat_track(void)
{
  struct proc *p = myproc();
  if (p->stat.active) return;
  acquire(&p->lock);
  stat_prefix_locked(p);
  p->stat.base = sched_runtime_locked(p);
  p->stat.active = 1;
  p->trapframe->user_start = 1; // The next user return replaces this marker.
  release(&p->lock);
}

// times(2) needs CPU accounting only. Avoid sampling VM, credentials
// and process names, and use the same user/system split as proc stat.
void
proc_times(long tms[4])
{
  struct proc *p = myproc();
  struct task_group *g = p->group;
  struct linux_process_info snapshot;
  struct linux_cpu_usage ticks;
  proc_stat_track();
  acquire(&wait_lock);
  group_cpu_usage_locked(g, &ticks, &snapshot);
  release(&wait_lock);

  uint64 hz = clock_frequency();
  uint64 values[] = {snapshot.stat_user, snapshot.stat_system,
                     snapshot.stat_child_user, snapshot.stat_child_system};
  for (uint i = 0; i < 4; i++)
    tms[i] = (values[i] / hz) * 100 + (values[i] % hz) * 100 / hz;
}

uint64
proc_sched_runtime(struct proc *p)
{
  acquire(&p->lock);
  uint64 runtime = sched_runtime_locked(p);
  release(&p->lock);
  return runtime;
}

// wait_lock serializes retirement with the sum of all still-live slices.
uint64
proc_group_sched_runtime_locked(struct task_group *group)
{
  uint64 total = group->retired_runtime;
  struct proc *end = proc + __atomic_load_n(&task_slot_limit, __ATOMIC_ACQUIRE);
  for (struct proc *p = proc; p < end; p++) {
    acquire(&p->lock);
    if (p->group == group && p->state != UNUSED && p->state != USED && !p->retired)
      total += sched_runtime_locked(p);
    release(&p->lock);
  }
  return total;
}

int
proc_thread_cpu_time(int tid, struct linux_cpu_usage *usage, uint64 *runtime)
{
  struct proc *caller = myproc();
  struct proc *target = lock_task_by_tid(tid);
  if (!target) return -22;
  int error = target->group == caller->group ? 0 : -22;
  if (!error && usage) {
    usage->user = __atomic_load_n(&target->user_ticks, __ATOMIC_RELAXED);
    usage->system = __atomic_load_n(&target->system_ticks, __ATOMIC_RELAXED);
  }
  if (!error && runtime) *runtime = sched_runtime_locked(target);
  release(&target->lock);
  return error;
}

void
linux_rusage_ticks(int who, struct linux_cpu_usage *usage)
{
  struct proc *p = myproc();
  if (who == LINUX_RUSAGE_THREAD) {
    usage->user = __atomic_load_n(&p->user_ticks, __ATOMIC_RELAXED);
    usage->system = __atomic_load_n(&p->system_ticks, __ATOMIC_RELAXED);
    return;
  }
  acquire(&wait_lock);
  if (who == LINUX_RUSAGE_CHILDREN) {
    usage->user = p->group->child_user_ticks;
    usage->system = p->group->child_system_ticks;
  } else {
    proc_group_cpu_ticks_locked(p->group, usage);
  }
  release(&wait_lock);
}

enum {
  WAIT_NOHANG = 1, WAIT_STOPPED = 2, WAIT_EXITED = 4, WAIT_CONTINUED = 8,
  WAIT_KEEP = 0x01000000,
};

static int
wait_common(uint64 addr,int target,int pgid,int options,int linux_status,struct linux_cpu_usage *usage,
            struct linux_wait_info *info,const struct task_group *target_group)
{
  struct proc *p=myproc();struct task_group *parent=p->group;
  acquire(&wait_lock);
  // A negative group marker selects the caller's process group at entry.
  if (pgid == -1) pgid = parent->pgid;
  for(;;) {
    int havekids=0, runnable_child=0;
    // Child links are installed under wait_lock after slot publication.
    // A child can become visible while this waiter sleeps.
    struct proc *end = proc + __atomic_load_n(&task_slot_limit, __ATOMIC_ACQUIRE);
    for(struct proc *q=proc;q<end;q++) {
      acquire(&q->lock);
      struct task_group *g=q->group;
      if(q->state==UNUSED || !g || g->anchor!=q || g->parent!=parent ||
         (target>0 && g->tgid!=target) || (pgid && g->pgid!=pgid) ||
         (target_group && g != target_group) ||
         (g->zombie && !(options & WAIT_EXITED))) {release(&q->lock);continue;}
      havekids=1;
      int exited=g->zombie,stopped=(options & WAIT_STOPPED) && g->stop_pending;
      int continued=(options & WAIT_CONTINUED) && g->continued_pending;
      if(!exited && !stopped && !continued) {
        if(q->state==RUNNABLE) runnable_child=1;
        release(&q->lock);
        continue;
      }
      int id=g->tgid;
      int status=linux_status?(g->fatal_signum?g->fatal_signum:(g->exit_status&255)<<8):g->exit_status;
      if(!exited)status=stopped?(g->stop_signum<<8)|0x7f:0xffff;
      if(addr && copyout(p->mm->root,p->mm->sz,addr,(char *)&status,sizeof(status))) {
        release(&q->lock);release(&wait_lock);return linux_status?-14:-1;
      }
      if (info) {
        info->pid = id;
        info->uid = q->uids.real;
        if (exited) {
          info->code = g->fatal_signum ? LINUX_CLD_KILLED : LINUX_CLD_EXITED;
          info->status = g->fatal_signum ? g->fatal_signum : g->exit_status & 255;
        } else {
          info->code = stopped ? LINUX_CLD_STOPPED : LINUX_CLD_CONTINUED;
          info->status = stopped ? g->stop_signum : LINUX_SIGCONT;
        }
      }
      if(exited) {
        uint64 user=g->user_ticks+g->child_user_ticks,system=g->system_ticks+g->child_system_ticks;
        if (usage) *usage = (struct linux_cpu_usage){user, system};
        if (!(options & WAIT_KEEP)) {
          parent->child_user_ticks+=user;parent->child_system_ticks+=system;
          parent->stat_child_user += g->stat_user + g->stat_child_user;
          parent->stat_child_system += g->stat_system + g->stat_child_system;
          p->child_user_ticks+=user;p->child_system_ticks+=system;
          g->parent=0;freeproc(q);
        }
      } else if (!(options & WAIT_KEEP)) {
        if(stopped)g->stop_pending=0;
        else g->continued_pending=0;
      }
      release(&q->lock);
      if (usage && !exited) {
        proc_group_cpu_ticks_locked(g, usage);
        usage->user += g->child_user_ticks;
        usage->system += g->child_system_ticks;
      }
      release(&wait_lock);return id;
    }
    if(!havekids || killed(p)) {
      release(&wait_lock);return linux_status?(!havekids?-10:-4):-1;
    }
    if(options & WAIT_NOHANG) {
      release(&wait_lock);
      // A busy poll on one CPU competes with the children it is observing.
      // Let a runnable child use the scheduler without waiting for an event.
      if (runnable_child && boot_info.cpu_count == 1 && proc_sched_policy(0) == SCHED_OTHER)
        yield();
      return 0;
    }
    if(sleep_prepare_interruptible(parent)<0) {
      release(&wait_lock);return linux_status?-LINUX_ERESTARTSYS:-1;
    }
    group_sleep_locked(parent);
  }
}
int kwait(uint64 addr) {return wait_common(addr,-1,0,WAIT_EXITED,0,0,0,0);}
int linux_wait4(int pid,uint64 addr,int options,struct linux_cpu_usage *usage)
{
  if(options & ~(WAIT_NOHANG | WAIT_STOPPED | WAIT_CONTINUED))return -22;
  if(pid==(-2147483647-1))return -3; // Negating the minimum signed pid_t is undefined.
  int pgid = 0;
  if (pid == 0) pgid = -1;
  else if (pid < -1) pgid = -pid;
  return wait_common(addr,pid,pgid,options | WAIT_EXITED,1,usage,0,0);
}

static int
wait_pidfd(int fd, int options, struct linux_wait_info *info, struct linux_cpu_usage *usage)
{
  if (fd < 0) return -22;
  struct file *file = proc_fdget(myproc(), fd);
  if (!file) return -9;
  int result = -9;
  if (file->type == FD_PIDFD) {
    int nonblock = filegetflags(file) & LINUX_O_NONBLOCK;
    int wait_options = options | (nonblock ? WAIT_NOHANG : 0);
    result = wait_common(0, -1, 0, wait_options, 1, usage, info, file->pidfd_group);
    if (!result && nonblock && !(options & WAIT_NOHANG)) result = -11;
  }
  fileclose(file);
  return result;
}

int
linux_waitid(int which, int id, int options, struct linux_wait_info *info,
             struct linux_cpu_usage *usage)
{
  const int events = WAIT_EXITED | WAIT_STOPPED | WAIT_CONTINUED;
  if (!(options & events) || (options & ~(events | WAIT_NOHANG | WAIT_KEEP))) return -22;
  int target = -1, pgid = 0;
  switch (which) {
  case 0: break; // P_ALL ignores the id argument.
  case 1: if (id <= 0) return -22; target = id; break;
  case 2: if (id < 0) return -22; pgid = id ? id : -1; break;
  case 3: return wait_pidfd(id, options, info, usage);
  default: return -22;
  }
  return wait_common(0, target, pgid, options, 1, usage, info, 0);
}
void
linux_reap_ignored_children_locked(struct proc *parent)
{
  acquire(&parent->lock);
  struct linux_sigaction action=linux_signal_disposition(parent,LINUX_SIGCHLD);
  int reap=action.handler==LINUX_SIG_IGN || (action.flags&LINUX_SA_NOCLDWAIT);
  release(&parent->lock);
  if(reap) {
    for(struct proc *q=proc;q<proc+NPROC;q++) {
      acquire(&q->lock);
      if(q->group && q->group->anchor==q && q->group->parent==parent->group && q->group->zombie)
        q->group->parent=initproc->group;
      release(&q->lock);
    }
    proc_group_wake_locked(parent->group);proc_group_wake_locked(initproc->group);
  }
}
void
linux_reap_ignored_children(struct proc *parent)
{
  acquire(&wait_lock);linux_reap_ignored_children_locked(parent);release(&wait_lock);
}

static void
group_stop_current_locked(struct proc *p,int sig)
{
  struct task_group *g=p->group;
  acquire(&p->lock);
  if(!p->group_stopped) {p->group_stopped=1;g->stopped++;}
  release(&p->lock);
  if(g->stopped==g->live && !g->stop_notified) {
    g->stop_signum=sig;g->stop_pending=1;g->stop_notified=1;g->continued_pending=0;
    linux_signal_notify_parent(p,LINUX_CLD_STOPPED,sig);
  }
  acquire(&p->lock);
  sched_set_state_locked(p, STOPPED);
  p->chan=0;
  release(&wait_lock);sched();release(&p->lock);
}
void
linux_proc_stop(struct proc *p,int sig)
{
  acquire(&wait_lock);acquire(&p->lock);
  uint64 bit=1UL<<(sig-1);
  if(!(p->signals.pending&bit) || p->killed ||
     (p->signals.pending&(1UL<<(LINUX_SIGKILL-1)))) {
    release(&p->lock);release(&wait_lock);return;
  }
  struct task_group *g=p->group;
  if((g->phase==GROUP_EXEC_PREPARE || g->phase==GROUP_EXEC_COMMIT) &&
     g->exec_owner_cookie!=p->task_cookie) {
    release(&p->lock);release(&wait_lock);proc_user_checkpoint();return;
  }
  p->signals.pending&=~bit;
  if(!g->stop_requested)g->stop_notified=0;
  g->stop_requested=sig;
  release(&p->lock);
  // Interrupt only user-facing waits; filesystem/OFD cleanup must first
  // release its own locks before the task reaches the checkpoint.
  for(struct proc *q=proc;q<proc+NPROC;q++) {
    if(q->group!=g)continue;
    acquire(&q->lock);
    if(q->group==g && q->state!=UNUSED && q->state!=USED && q->state!=ZOMBIE)
      q->exec_interrupt=1;
    release(&q->lock);
  }
  proc_group_wake_locked(g);proc_group_kick();
  group_stop_current_locked(p,sig);
}
static struct proc *
group_live_task_locked(struct task_group *g)
{
  for(struct proc *p=proc;p<proc+NPROC;p++)
    if(p->group==g && p->state!=UNUSED && p->state!=USED && p->state!=ZOMBIE && !p->exiting)
      return p;
  return 0;
}

int
proc_group_timer_locked(struct task_group *g, int sig)
{
  struct proc *target = group_live_task_locked(g);
  if (!target) return 0;
  acquire(&target->lock);
  int error = linux_signal_group_queue_locked(target, sig, 0, LINUX_SI_KERNEL, 0);
  acquire(&g->sig_lock);
  int pending = !!(g->pending & (1UL << (sig - 1)));
  release(&g->sig_lock);
  release(&target->lock);
  if (error || !pending) return 0;
  proc_group_wake_locked(g);
  return 1;
}
static int
group_continue_locked(struct task_group *g)
{
  int resumed=g->stopped!=0;
  g->stop_requested=g->stopped=g->stop_pending=g->stop_notified=0;
  const uint64 stops=(1UL<<18)|(1UL<<19)|(1UL<<20)|(1UL<<21);
  for(struct proc *p=proc;p<proc+NPROC;p++) {
    if(p->group!=g)continue;
    acquire(&p->lock);
    if(p->group==g && p->state!=UNUSED && p->state!=USED && p->state!=ZOMBIE) {
      p->signals.stop_pending=0;
      linux_signal_discard_pending(&p->signals.pending, p->signals.info,
                                   &p->signals.rt_pending, stops);
      p->group_stopped=p->exec_restore_stopped=0;
      if(g->phase==GROUP_RUNNING)p->exec_interrupt=0;
      if(p->state==STOPPED) {resumed=1;proc_make_runnable_locked(p);p->chan=0;}
    }
    release(&p->lock);
  }
  acquire(&g->sig_lock);
  linux_signal_discard_pending(&g->pending, g->info, &g->rt_pending, stops);
  release(&g->sig_lock);
  if(resumed)g->continued_pending=1;
  return resumed;
}

// The sender is current. wait_lock pins both sessions and target->lock
// makes the target IDs one credential snapshot.
static int
signal_permission_locked(const struct proc *sender, const struct proc *target, int sig)
{
  const struct linux_uids *from = &sender->uids;
  const struct linux_uids *to = &target->uids;
  if (sender->group == target->group || (sender->caps.effective & LINUX_CAP_KILL) ||
      from->real == to->real || from->real == to->saved ||
      from->effective == to->real || from->effective == to->saved ||
      (sig == LINUX_SIGCONT && sender->group->sid == target->group->sid))
    return 0;
  return -1;
}

// wait_lock pins the task group and serializes stop, continue, and exit.
static int
post_task_group_locked(struct task_group *g,int sig,const struct linux_signal_info *info,int *kick)
{
  if(!sig)return 0;
  struct proc *target=group_live_task_locked(g);
  if(!target)return 0;
  if(sig==LINUX_SIGKILL) {
    if(g==initproc->group)return -1;
    group_exit_request_locked(g,-1,sig);
    *kick=1;
    return 0;
  }
  if(sig>=19 && sig<=22) {
    acquire(&target->lock);int error=linux_signal_can_queue_locked(target,sig);release(&target->lock);
    if(error)return error;
    proc_signal_discard_locked(g,1UL<<(LINUX_SIGCONT-1));
  }
  int resumed=sig==LINUX_SIGCONT?group_continue_locked(g):0;
  acquire(&target->lock);
  int result = info->code == LINUX_SI_TIMER ?
      linux_signal_group_timer_queue_locked(target, sig, *info) :
      linux_signal_group_post_locked(target,sig,info);
  release(&target->lock);
  proc_group_wake_locked(g);
  if(resumed)linux_signal_notify_parent(target,LINUX_CLD_CONTINUED,LINUX_SIGCONT);
  *kick=1;
  return result;
}

int
proc_signal_pidfd(struct task_group *g, int sig, const struct linux_signal_info *info)
{
  if (sig < 0 || sig > LINUX_NSIG) return -22;
  if (sig >= 32 && sig < LINUX_RT_SIGNAL_MIN) return -95;
  int kick = 0, result = -3;
  struct proc *caller = myproc();
  acquire(&wait_lock);
  // The OFD pins the group, but after reap its anchor slot can be empty or
  // have another task. A visible zombie still accepts a signal-number probe.
  struct proc *anchor = g->anchor;
  if (anchor) {
    acquire(&anchor->lock);
    int present = anchor->state != UNUSED && anchor->state != USED &&
                  anchor->group == g && anchor->task_cookie == g->anchor_cookie;
    if (present) result = signal_permission_locked(caller, anchor, sig);
    release(&anchor->lock);
    if (!result) result = post_task_group_locked(g, sig, info, &kick);
  }
  release(&wait_lock);
  if (kick) proc_group_kick();
  return result;
}

int
proc_signal_queue_info(int tid, int sig, const struct linux_signal_info *info)
{
  if (tid <= 0)
    return -3;
  struct task_group *target = 0;
  struct proc *caller = myproc();
  int kick = 0, result = -3;
  acquire(&wait_lock);
  for (struct proc *p = proc; p < proc + NPROC; p++) {
    acquire(&p->lock);
    if (p->pid == tid && p->state != UNUSED && p->state != USED) {
      target = p->group;
      result = sig < 0 || sig > LINUX_NSIG ? -22 : signal_permission_locked(caller, p, sig);
    }
    release(&p->lock);
    if (target) break;
  }
  if (!result) result = post_task_group_locked(target, sig, info, &kick);
  release(&wait_lock);
  if (kick) proc_group_kick();
  return result;
}

int
proc_group_timer_event_locked(struct task_group *g, int sig, struct linux_signal_info info, int *queued)
{
  int kick = 0;
  *queued = post_task_group_locked(g, sig, &info, &kick);
  return kick;
}
int
linux_kill(int pid,int sig)
{
  if(sig<0 || sig>LINUX_NSIG)return -22;
  if(sig>=32 && sig<LINUX_RT_SIGNAL_MIN)return -95;
  if(pid==-1)return -38;

  struct proc *caller = myproc();
  const struct linux_signal_info info = {.sender = proc_tgid(caller), .uid = caller->uids.real};
  int result=-3,kick=0;
  acquire(&wait_lock);
  // This running anchor already pins its group. Handle both the
  // permission probe and ordinary signals under the same lock order.
  struct task_group *self = caller->group;
  if (boot_info.cpu_count == 1 && pid > 0 && pid == self->tgid &&
      self->anchor == caller && self->anchor_cookie == caller->task_cookie &&
      self->phase == GROUP_RUNNING && self->live == 1 && !self->preparing &&
      !self->draining && !self->stop_requested && !self->stopped &&
      sig < 32 && sig != LINUX_SIGKILL && (sig < LINUX_SIGCONT || sig > 22) &&
      !caller->chan && !caller->exiting && !caller->exec_interrupt) {
    // wait_lock masks interrupts on the only CPU. For a caught standard
    // signal with an empty group slot there is no queue allocation, no
    // permission boundary and no sleeping peer to wake. Publish in the
    // group scope so a later mask change still has normal kill semantics.
    if (sig && caller->signals.sighand &&
        caller->signals.sighand->action[sig - 1].handler > LINUX_SIG_IGN &&
        !(self->pending & (1UL << (sig - 1)))) {
      self->info[sig - 1] = info;
      self->pending |= 1UL << (sig - 1);
      __atomic_add_fetch(&self->signal_generation, 1, __ATOMIC_RELEASE);
      release(&wait_lock);
      return 0;
    }
    acquire(&caller->lock);
    result = signal_permission_locked(caller, caller, sig);
    if (!result && sig)
      result = linux_signal_group_post_locked(caller, sig, &info);
    release(&caller->lock);
    release(&wait_lock);
    return result;
  }
  long pgid=pid==0?caller->group->pgid:-(long)pid;
  for(struct proc *p=proc;p<proc+NPROC;p++) {
    acquire(&p->lock);
    struct task_group *g=p->group;
    int match=p->state!=UNUSED && p->state!=USED && g->anchor==p &&
              (pid>0?g->tgid==pid:g->pgid==pgid);
    int error = match ? signal_permission_locked(caller, p, sig) : -3;
    release(&p->lock);
    if(!match)continue;
    if (!error) error = post_task_group_locked(g, sig, &info, &kick);
    // A process group send succeeds when at least one member accepts it.
    if(result)result=error;
    if(pid>0)break;
  }
  release(&wait_lock);
  if(kick)proc_group_kick();
  return result;
}
int
linux_tkill(int tgid,int tid,int sig)
{
  if(tgid<0 || tid<=0 || sig<0 || sig>LINUX_NSIG)return -22;
  struct proc *caller = myproc();
  acquire(&wait_lock);
  struct proc *target=0;
  int result = -3;
  for(struct proc *p=proc;p<proc+NPROC;p++) {
    acquire(&p->lock);
    if(p->state!=UNUSED && p->state!=USED && p->state!=ZOMBIE && !p->exiting &&
       p->pid==tid && (!tgid || p->group->tgid==tgid)) {
      target=p;
      result=signal_permission_locked(caller,p,sig);
    }
    release(&p->lock);if(target)break;
  }
  if (result || !sig) {release(&wait_lock);return result;}
  struct task_group *g=target->group;
  if(sig==LINUX_SIGKILL) {
    if(g==initproc->group) {release(&wait_lock);return -1;}
    group_exit_request_locked(g,-1,sig);release(&wait_lock);proc_group_kick();return 0;
  }
  if(sig>=19 && sig<=22) {
    acquire(&target->lock);int error=linux_signal_can_queue_locked(target,sig);release(&target->lock);
    if(error) {release(&wait_lock);return error;}
    proc_signal_discard_locked(g,1UL<<(LINUX_SIGCONT-1));
  }
  int resumed=sig==LINUX_SIGCONT?group_continue_locked(g):0;
  const struct linux_signal_info info = {
    .sender = proc_tgid(caller), .uid = caller->uids.real, .code = LINUX_SI_TKILL,
  };
  acquire(&target->lock);
  result=linux_signal_thread_post_locked(target,sig,&info);
  release(&target->lock);
  if(resumed)linux_signal_notify_parent(target,LINUX_CLD_CONTINUED,LINUX_SIGCONT);
  release(&wait_lock);proc_group_kick();return result;
}

// On UP this cursor belongs to one ordinary scheduler pass. Zero
// disables a direct switch. Only the current CPU with IRQs off writes it.
static uint up_next_slot;

static inline void
dispatch_start(struct proc *p)
{
  uint64 started = r_time();
  p->sched_started = started;
  if (p->perf_events) p->perf_start = started;
}

static inline uint64
dispatch_finish(struct proc *p, uint64 ended)
{
  uint64 elapsed = ended - p->sched_started;
  p->sched_runtime += elapsed;
  p->sched_started = 0;
  if (p->perf_events) {
    p->perf_runtime += ended - p->perf_start;
    p->perf_start = 0;
  }
  if (p->stat.active) {
    uint64 user = p->trapframe->user_runtime;
    uint64 total = p->sched_runtime - p->stat.base;
    if (user > total) panic("user interval exceeds dispatch");
    p->stat.user += user;
    p->stat.system += total - user;
    p->stat.base = p->sched_runtime;
    p->trapframe->user_runtime = 0;
  }
  return elapsed;
}

// Per-CPU process scheduler.
// Each CPU calls scheduler() after setting itself up.
// Scheduler never returns.  It loops, doing:
//  - choose a process to run.
//  - swtch to start running that process.
//  - the last task in this dispatch chain switches back
//    to the scheduler with its own lock held.
void
scheduler(void)
{
  struct proc *p;
  struct cpu *c = mycpu();

  c->proc = 0;
  for (;;) {
    // The most recent process to run may have had interrupts
    // turned off; enable them to avoid a deadlock if all
    // processes are waiting. Then turn them back off
    // to avoid a possible race between an interrupt
    // and wfi.
    intr_on();
    intr_off();

    int found = 0;
    uint limit = boot_info.cpu_count == 1 ?
      __atomic_load_n(&task_slot_limit, __ATOMIC_ACQUIRE) : NPROC;
    uint64 resume_before = 0;
    for (uint slot = 0;;) {
      // A task can block past an RT deadline before the timer IRQ runs.
      // Between dispatches on UP the previous task lock is released,
      // IRQs are off, and no new slice has started. Expire due sleepers
      // before selecting the next task. Leave tick accounting to the IRQ.
      if (found && boot_info.cpu_count == 1 && fifo_tasks)
        boot_clock_poll_rt(0);
      p = next_fifo_task();
      uint64 fair_start = 0;
      int weighted = !p && __atomic_load_n(&runnable_weighted_tasks, __ATOMIC_ACQUIRE);
      // A real-time wakeup within a tick need not cost an ordinary task
      // a full pass over the run queue. Let RT work run first. Resume
      // the interrupted slot only within the same periodic tick.
      if (resume_before) {
        if (p == &proc[slot - 1]) {
          // The interrupted task was promoted and is already selected.
          resume_before = 0;
        } else if (!p) {
          if (!weighted && r_time() < resume_before) slot--;
          resume_before = 0;
        }
      }
      if (weighted) {
        p = next_weighted_task(&fair_start);
        if (!p) break;
      }
      int scanned = !p;
      if (scanned) {
        // With IRQs off on the only CPU, neither RT nor weighted work
        // can appear while we skip an uninterrupted run of idle slots.
        if (boot_info.cpu_count == 1)
          while (slot < limit && proc[slot].state != RUNNABLE) slot++;
        if (slot >= limit) {
          if (limit == NPROC) break;
          // A task that ran during this pass can publish or release slots.
          limit = __atomic_load_n(&task_slot_limit, __ATOMIC_ACQUIRE);
          if (slot >= limit) break;
          continue;
        }
        p=&proc[slot++];
      }
      acquire(&p->lock);
      if (p->state == RUNNABLE) {
        // The task lock protects its state and mm through dispatch. Other CPUs
        // can run tasks sharing the same mm using separate active-mask bits.
        // Switch to chosen process.  It is the process's job
        // to release its lock and then reacquire it
        // before jumping back to us.
        p->state = RUNNING;
        c->proc = p;
        aspace_enter(p->mm,p);
        uint weight = 0;
        if (weighted) {
          if (fair_start < p->sched_vruntime) fair_start = p->sched_vruntime;
          advance_sched_floor(fair_start);
          weight = p->sched_weight;
        }
        // Capture the existing tick boundary even if the pending IRQ is
        // delivered only after switching to the next task.
        uint64 slice_end = scanned && boot_info.cpu_count == 1 && fifo_tasks
                         ? timer_next_deadline() : 0;
        if (boot_info.cpu_count == 1)
          up_next_slot = scanned && !fifo_tasks ? slot : 0;
        dispatch_start(p);
        swtch(&c->context, &p->context);
        uint64 ended = r_time();
        // Each direct switch consumed the very next slot of this pass
        // and accounted for its predecessor. This is the final task,
        // including when it has exited or replaced its address space.
        if (boot_info.cpu_count == 1 && up_next_slot) {
          slot = up_next_slot;
          p = c->proc;
        }
        if (c->rt_preempted) {
          c->rt_preempted = 0;
          if (ended < slice_end) resume_before = slice_end;
        }
        uint64 elapsed = dispatch_finish(p, ended);
        if (weighted) {
          uint64 runtime = elapsed * 1024 / weight;
          p->sched_vruntime = fair_start + (runtime ? runtime : 1);
        }

        // Don't re-enable interrupts on release.
        mycpu()->intena = 0;

        // Process is done running for now.
        // It should have changed its p->state before coming back.
        // exec may replace p->mm while the task is running and transfers its
        // mm turn itself; leave whichever mm the task owns on return.
        aspace_leave(p->mm);
        c->proc = 0;
        found = 1;
        if(p->state==ZOMBIE) {
          uint64 retired_cookie=p->task_cookie;
          release(&p->lock);task_retire(p,retired_cookie);continue;
        }
      }
      release(&p->lock);
    }
    if (found == 0) {
      if (boot_info.cpu_count == 1 && fifo_tasks && boot_clock_poll_rt(1))
        continue;
      // A virtual CPU can advance to the next timer while the host is
      // still servicing a block request. Bound the idle interval only
      // while I/O is outstanding, retaining interrupt-driven completion.
      if (boot_info.cpu_count == 1 && disk_waiting())
        boot_clock_idle_io();
      arch_idle();
    }
  }
}

// Switch to scheduler.  Must hold only p->lock
// and have changed proc->state. Saves and restores
// intena because intena is a property of this
// kernel thread, not this CPU. It should
// be proc->intena and proc->noff, but that would
// break in the few places where a lock is held but
// there's no process.
void
sched(void)
{
  int intena;
  struct proc *p = myproc();

  if (!holding(&p->lock))
    panic("sched p->lock");
  if (mycpu()->noff != 1)
    panic("sched locks");
  if (p->state == RUNNING)
    panic("sched RUNNING");
  if (intr_get())
    panic("sched interruptible");

  struct cpu *c = mycpu();
  intena = c->intena;
  struct context *to = &c->context;
  // No wrap, idle or policy decision here. Only a blocking ordinary
  // dispatch can take the immediately following runnable slot. A hole,
  // any RT task, or weighted competition returns to the scheduler.
  if (boot_info.cpu_count == 1 && p->state == SLEEPING && p->chan &&
      up_next_slot && up_next_slot < NPROC && !fifo_tasks && !c->rt_preempted &&
      !__atomic_load_n(&runnable_weighted_tasks, __ATOMIC_ACQUIRE) &&
      proc[up_next_slot].state == RUNNABLE) {
    struct proc *next = &proc[up_next_slot++];
    dispatch_finish(p, r_time());
    // IRQ exclusion pins both contexts on UP until swtch saves the
    // outgoing stack. Every root maps all supervisor stacks. Drop the
    // old task lock before acquiring the new one, exactly as on return
    // to the scheduler. The incoming task resumes holding its own lock.
    c->intena = 0;
    aspace_leave(p->mm);
    c->proc = 0;
    handoff_lock_up(&p->lock, &next->lock);
    if (next->state != RUNNABLE) panic("UP dispatch state");
    next->state = RUNNING;
    c->proc = next;
    aspace_enter(next->mm, next);
    to = &next->context;
    dispatch_start(next);
  }
  // A resumed task may run on a different CPU or follow another
  // register owner. Restore its own saved FP image on user return.
  p->trapframe->fp_live = 0;
  swtch(&p->context, to);
  mycpu()->intena = intena;
}

// Give up the CPU for one scheduling round.
void
yield(void)
{
  struct proc *p = myproc();
  acquire(&p->lock);
  p->state = RUNNABLE;
  sched();
  release(&p->lock);
}

void
proc_sched_rotate(void)
{
  struct proc *p=myproc();
  acquire(&p->lock);
  proc_make_runnable_locked(p);
  sched();
  release(&p->lock);
}

// Called with a complete trapframe, before returning to user mode.
// An ordinary task may finish a syscall after a real-time deadline
// but before timer delivery. Keep the normal same-tick resume rule.
// The trampoline's partial-save readiness check must never switch.
void
proc_sched_user_preempt(void)
{
  if (!__atomic_load_n(&fifo_tasks, __ATOMIC_ACQUIRE)) return;
  int enabled = arch_irq_save();
  struct cpu *c = mycpu();
  if (boot_info.cpu_count == 1 && !c->noff && !c->proc->fifo_priority &&
      boot_clock_poll_rt(0) && next_fifo_task())
    proc_sched_timer_yield();
  else if (proc_sched_preempt())
    yield();
  if (enabled) intr_on();
}

void
proc_sched_timer_yield(void)
{
  struct proc *p = myproc();
  // FIFO keeps its place on a timer interrupt. If it would be selected
  // again immediately, no context or address-space switch is needed.
  if (boot_info.cpu_count == 1 && p->sched_policy == SCHED_FIFO &&
      !proc_sched_preempt()) return;
  acquire(&p->lock);
  if (boot_info.cpu_count == 1 && !p->fifo_priority && next_fifo_task())
    mycpu()->rt_preempted = 1;
  // The timer exhausts one RR tick. Higher-priority preemption uses yield
  // and preserves position. FIFO keeps its existing queue position.
  if (p->sched_policy == SCHED_RR)
    proc_make_runnable_locked(p);
  else
    p->state = RUNNABLE;
  sched();
  release(&p->lock);
}

// A fork child's very first scheduling by scheduler()
// will swtch to forkret.
void
forkret(void)
{
  static int first = 1;
  struct proc *p = myproc();

  // Still holding p->lock from scheduler.
  release(&p->lock);

  if (first) {
    first = 0;

    // File system initialization must be run in the context of a
    // regular process (e.g., because it calls sleep), and thus cannot
    // be run from main().
    if (disk_partitions_init() < 0) panic("auxiliary partition table");
    fsinit(ROOTDEV);
    // 第二盘使用独立只读探测，不参与 xv6 根文件系统挂载。
    extern void ext4_ro_probe(void);
    ext4_ro_probe();

    // We can invoke kexec() now that file system is initialized.
    // Put the return value (argc) of kexec into a0.
    p->trapframe->a0 = kexec("/init", (char *[]){"/init", 0}, (char *[]){0}, "/init");
    if ((long)p->trapframe->a0 < 0) {
      panic("exec");
    }
  }

  if (p->set_child_tid) {
    uint64 address = p->set_child_tid;
    p->set_child_tid = 0;
    // schedule_tail semantics: write pid_t in the current child's address
    // space and ignore an invalid pointer; Linux holes must remain holes.
    int tid = proc_tid(p);
    copyout(p->mm->root, p->mm->sz, address, (char *)&tid, sizeof(tid));
  }

  // return to user space, mimicing usertrap()'s return.
  arch_user_return();
}

// Register current process as waiting for wakeups on chan.
void
sleep_prepare(void *chan)
{
  struct proc *p = myproc();

  acquire(&p->lock);
  if (chan == 0)
    panic("sleep_prepare: zero chan");
  p->chan = chan;
  release(&p->lock);
}

// Put the thread to sleep.  Assumes sleep_prepare() was called before.
// If the channel registered by sleep_prepare() has been woken up in
// the meantime, do not go to sleep, and instead return immediately.
void
sleep(void)
{
  struct proc *p = myproc();

  acquire(&p->lock);
  if (p->chan != 0) {
    sched_set_state_locked(p, SLEEPING);
    sched();
  }
  release(&p->lock);
}

// The caller links its queue entry with lk held and unlinks it on return.
// On UP, lk already masks interrupts. If no signal or exec work is pending,
// publish the channel and switch under one uninterrupted task lock.
int
sleep_interruptible_on(void *chan, struct spinlock *lk)
{
  struct proc *p = myproc();
  if (boot_info.cpu_count == 1 && chan && !p->killed && !p->exec_interrupt &&
      !((p->signals.pending | p->group->pending) & ~p->signals.blocked)) {
    // The queue entry and channel stay private until the UP switch.
    handoff_lock_up(lk, &p->lock);
    p->chan = chan;
    sched_set_state_locked(p, SLEEPING);
    sched();
    // Restore the original lock order without briefly enabling IRQs.
    handoff_lock_up(&p->lock, lk);
    return 0;
  }
  // Keep signal classification, checkpoint retry and SMP registration
  // identical to the two-phase wait.
  int rc = sleep_prepare_interruptible(chan);
  if (rc < 0) return rc;
  release(lk);
  sleep();
  acquire(lk);
  return 0;
}

// Wake a registered channel witness without scanning unrelated tasks.
void
proc_wake_on(struct proc *p, void *chan)
{
  // A sleeping task has already switched out. On UP the scheduler
  // dropped its lock before this caller could run, and masked IRQs
  // keep the registration stable until the state transition completes.
  // A task still preparing to sleep uses the locked cancellation path.
  if (boot_info.cpu_count == 1 && !intr_get() && p->state == SLEEPING) {
    if (p->chan == chan) {
      p->chan = 0;
      proc_make_runnable_locked(p);
    }
    return;
  }
  acquire(&p->lock);
  if (p->chan==chan) {
    p->chan=0;
    if (p->state==SLEEPING) proc_make_runnable_locked(p);
  }
  release(&p->lock);
}

void
wakeup(void *chan)
{
  uint limit = __atomic_load_n(&task_slot_limit, __ATOMIC_ACQUIRE);
  // A single CPU with interrupts off cannot change a different
  // registration as we pass it. Include matches still preparing to sleep.
  int stable = boot_info.cpu_count == 1 && !intr_get();
  for (struct proc *p = proc; p < proc + limit; p++)
    if (!stable || p->chan == chan)
      proc_wake_on(p, chan);
}

// Kill the process with the given pid.
// The victim won't exit until it tries to return
// to user space (see usertrap() in trap.c).
int
kkill(int pid)
{
  if(pid<=0)return -1;
  acquire(&wait_lock);
  struct task_group *g=0;
  for(struct proc *p=proc;p<proc+NPROC;p++) {
    acquire(&p->lock);
    if(p->state!=UNUSED && p->state!=USED && p->pid==pid)g=p->group;
    release(&p->lock);if(g)break;
  }
  if(g==initproc->group) {release(&wait_lock);return -1;}
  if(g && g->live)group_exit_request_locked(g,-1,0);
  release(&wait_lock);
  if(g)proc_group_kick();
  return g?0:-1;
}

void
setkilled(struct proc *p)
{
  acquire(&p->lock);
  p->killed = 1;
  release(&p->lock);
}

int
killed(struct proc *p)
{
  // The caller only needs a snapshot of this flag. On one CPU an interrupt
  // may set it on either side of the load, just as it may after lock release.
  if (boot_info.cpu_count == 1)
    return __atomic_load_n(&p->killed, __ATOMIC_RELAXED);
  int k;

  acquire(&p->lock);
  k = p->killed;
  release(&p->lock);
  return k;
}

// Copy to either a user address, or kernel address,
// depending on usr_dst.
// Returns 0 on success, -1 on error.
int
either_copyout(int user_dst, uint64 dst, void *src, uint64 len)
{
  struct proc *p = myproc();
  if (user_dst) {
    return copyout(p->mm->root, p->mm->sz, dst, src, len);
  } else {
    memmove((char *)dst, src, len);
    return 0;
  }
}

// Copy from either a user address, or kernel address,
// depending on usr_src.
// Returns 0 on success, -1 on error.
int
either_copyin(void *dst, int user_src, uint64 src, uint64 len)
{
  struct proc *p = myproc();
  if (user_src) {
    return copyin(p->mm->root, p->mm->sz, dst, src, len);
  } else {
    memmove(dst, (char *)src, len);
    return 0;
  }
}

// Print a process listing to console.  For debugging.
// Runs when user types ^P on console.
// No lock to avoid wedging a stuck machine further.
void
procdump(void)
{
  static char *states[] = {
    // clang-format off
    [UNUSED]    = "unused",
    [USED]      = "used",
    [SLEEPING]  = "sleep ",
    [RUNNABLE]  = "runble",
    [RUNNING]   = "run   ",
    [ZOMBIE]    = "zombie",
    [STOPPED]   = "stopped"
    // clang-format on
  };
  struct proc *p;
  char *state;

  printk("\n");
  for (p = proc; p < &proc[NPROC]; p++) {
    if (p->state == UNUSED)
      continue;
    if (p->state >= 0 && p->state < NELEM(states) && states[p->state])
      state = states[p->state];
    else
      state = "???";
    printk("%d %s %s", p->pid, state, p->name);
    printk("\n");
  }
}

static void
process_memory(struct linux_process_info *out, struct mm_context *mm)
{
  if (!mm) return;
  mm_pt_lock(mm);
  out->vm_bytes=mm->published_vm_bytes;
  out->resident_pages=mm->published_resident_pages;
  out->locked_pages=__atomic_load_n(&mm->locked_pages,__ATOMIC_RELAXED);
  mm_pt_unlock(mm);
  mm_put(mm);
}

// The caller holds wait_lock across the group lookup and acquisition.
static struct task_group *
find_group_locked(int pid)
{
  struct task_group *g=0;
  uint limit = __atomic_load_n(&task_slot_limit, __ATOMIC_ACQUIRE);
  for (struct proc *p=proc; p<proc+limit; p++) {
    acquire(&p->lock);
    if(p->state!=UNUSED && p->state!=USED && p->group->anchor==p && p->group->tgid==pid)g=p->group;
    release(&p->lock);if(g)break;
  }
  return g;
}

struct task_group *
linux_pidfd_get_group(int pid)
{
  acquire(&wait_lock);
  struct task_group *g = find_group_locked(pid);
  if (g) group_get(g);
  release(&wait_lock);
  return g;
}

// Process observers use stable published fields, not the mutable page table.
int
linux_process_info(int pid,struct linux_process_info *out)
{
  int found=0;struct mm_context *observed_mm=0;
  acquire(&wait_lock);
  struct task_group *g = find_group_locked(pid);
  if(g) {
    struct proc *p=group_live_task_locked(g);
    if(!p)p=g->anchor;
    acquire(&p->lock);memset(out,0,sizeof(*out));
    out->pid=out->tgid=g->tgid;out->ppid=parent_tgid_locked(p);
    out->pgid=g->pgid;out->sid=g->sid;
    out->gids=p->gids;
    out->uids=p->uids;
    out->num_threads=g->zombie?1:g->live;
    out->state=g->zombie?'Z':g->live && g->stopped==g->live?'T':p->state==SLEEPING?'S':'R';
    safestrcpy(out->name,p->name,sizeof(out->name));
    out->start_clock=g->start_clock;
    out->nice = p->nice_value;
    out->priority = p->fifo_priority ? -p->fifo_priority - 1 : 20 + p->nice_value;
    if(p->mm) {observed_mm=p->mm;mm_get(observed_mm);}
    release(&p->lock);
    if (p != g->anchor) {
      acquire(&g->anchor->lock);
      out->gids = g->anchor->gids;
      out->uids = g->anchor->uids;
      out->nice = g->anchor->nice_value;
      out->priority = g->anchor->fifo_priority ? -g->anchor->fifo_priority - 1 : 20 + out->nice;
      release(&g->anchor->lock);
    }
    struct linux_cpu_usage usage;
    group_cpu_usage_locked(g, &usage, out);
    out->user_ticks=usage.user;out->system_ticks=usage.system;
    out->child_user_ticks=g->child_user_ticks;out->child_system_ticks=g->child_system_ticks;
    found=1;
  }
  release(&wait_lock);
  process_memory(out,observed_mm);
  return found?0:-2;
}

// Called while holding wait_lock and the task lock. The process entry can
// outlive an exited leader, but Linux no longer exposes that group's tasks.
static int
proc_task_visible(struct proc *p, int tgid)
{
  if (p->state == UNUSED || p->state == USED) return 0;
  struct task_group *g=p->group;
  return (!tgid || tgid == g->tgid) &&
         (!g->anchor->retired || g->zombie) && (!p->retired || g->anchor == p);
}

int
linux_task_snapshot(int tgid, int *tids)
{
  uint count=0;
  acquire(&wait_lock);
  uint limit=__atomic_load_n(&task_slot_limit,__ATOMIC_ACQUIRE);
  for (struct proc *p=proc; p<proc+limit; p++) {
    acquire(&p->lock);
    if (proc_task_visible(p,tgid)) tids[count++]=p->pid;
    release(&p->lock);
  }
  release(&wait_lock);
  return count ? (int)count : -2;
}

int
linux_task_info(int tgid, int tid, struct linux_process_info *out)
{
  if (tid <= 0) return -2;
  acquire(&wait_lock);
  struct proc *p=lock_task_by_tid(tid);
  if (!p || !proc_task_visible(p,tgid)) {
    if (p) release(&p->lock);
    release(&wait_lock);
    return -2;
  }
  if (!out) {
    release(&p->lock);
    release(&wait_lock);
    return 0;
  }

  struct task_group *g=p->group;
  memset(out,0,sizeof(*out));
  out->pid=p->pid;out->tgid=g->tgid;out->ppid=parent_tgid_locked(p);
  out->pgid=g->pgid;out->sid=g->sid;out->num_threads=g->zombie?1:g->live;
  out->gids=p->gids;
  out->uids=p->uids;
  out->state=p->state == ZOMBIE ? 'Z' : p->state == STOPPED ? 'T' :
             p->state == SLEEPING ? 'S' : 'R';
  safestrcpy(out->name,p->name,sizeof(out->name));
  out->start_clock=p->start_clock;
  out->nice = p->nice_value;
  out->priority = p->fifo_priority ? -p->fifo_priority - 1 : 20 + p->nice_value;
  out->user_ticks=__atomic_load_n(&p->user_ticks,__ATOMIC_RELAXED);
  out->system_ticks=__atomic_load_n(&p->system_ticks,__ATOMIC_RELAXED);
  if (g->zombie) {
    out->stat_user = g->stat_user;
    out->stat_system = g->stat_system;
  } else {
    add_stat_runtime(out, p);
  }
  out->stat_child_user = g->stat_child_user;
  out->stat_child_system = g->stat_child_system;
  out->child_user_ticks=g->child_user_ticks;out->child_system_ticks=g->child_system_ticks;
  struct mm_context *mm=p->mm;
  if (mm) mm_get(mm);
  release(&p->lock);
  release(&wait_lock);
  process_memory(out,mm);
  return 0;
}

// wait_lock protects group membership. The returned task owns its lock.
static struct proc *
lock_proc_fd_owner(int tgid)
{
  if (tgid <= 0) return 0;
  struct proc *p = lock_task_by_tid(tgid);
  if (p && (p->group->anchor != p || p->group->tgid != tgid)) {
    release(&p->lock);
    return 0;
  }
  return p;
}

int
linux_fd_snapshot(int tgid, uchar *published)
{
  acquire(&wait_lock);
  struct proc *p = lock_proc_fd_owner(tgid);
  if (!p) {
    release(&wait_lock);
    return -2;
  }
  int count=0;
  // Exit marks the task before detaching its table. Exec swaps the table
  // under p->lock, so the leader keeps ownership throughout the scan.
  struct files_context *files=p->exiting ? 0 : p->files;
  if (published) memset(published,0,NOFILE);
  if (files) {
    acquire(&files->lock);
    for (int fd=0;fd<NOFILE;fd++) {
      if (!files->ofile[fd]) continue;
      if (published) published[fd]=1;
      count++;
    }
    release(&files->lock);
  }
  release(&p->lock);
  release(&wait_lock);
  return count;
}

// The task lock stabilizes replacement of a live descriptor table. Exit
// marks the task before dropping table ownership.
static struct file *
task_file_locked(struct proc *p, uint64 fd)
{
  if (p->exiting || !p->files || fd >= NOFILE) return 0;
  struct files_context *files = p->files;
  acquire(&files->lock);
  struct file *file = files->ofile[fd];
  if (file) filedup(file);
  release(&files->lock);
  return file;
}

struct file *
linux_proc_fd_get(int tgid, int fd)
{
  if (tgid != proc_tgid(myproc()) || fd < 0 || fd >= NOFILE) return 0;
  struct file *file = 0;
  acquire(&wait_lock);
  struct proc *p = lock_proc_fd_owner(tgid);
  if (p) {
    file = task_file_locked(p, fd);
    release(&p->lock);
  }
  release(&wait_lock);
  return file;
}

uint64
sys_linux_pidfd_getfd(void)
{
  int pidfd, fd;
  uint64 flags;
  argint(0, &pidfd);
  argint(1, &fd);
  argaddr(2, &flags);
  if (flags) return -22;

  struct proc *caller = myproc();
  struct file *id = proc_fdget(caller, pidfd);
  if (!id) return -9;
  if (id->type != FD_PIDFD) {
    fileclose(id);
    return -9;
  }
  struct task_group *group = id->pidfd_group;
  int result = -3;
  struct file *file = 0;
  acquire(&wait_lock);
  struct proc *p = group->anchor;
  if (p) {
    acquire(&p->lock);
    if (p->group == group && p->task_cookie == group->anchor_cookie &&
        p->state != UNUSED && p->state != USED && !p->exiting) {
      if (!task_readable(caller, p)) result = -1;
      else {
        file = task_file_locked(p, fd);
        result = -9;
      }
    }
    release(&p->lock);
  }
  release(&wait_lock);
  fileclose(id);
  if (!file) return result;

  result = fdalloc_from(file, 0, 1);
  if (result >= 0) return result;
  fileclose(file);
  return -24;
}

static int
kcmp_file_ref(int tid, uint64 fd, int get_file, struct file **result)
{
  if (tid <= 0) return -3;
  struct proc *p = lock_task_by_tid(tid);
  if (!p) return -3;
  int allowed = task_readable(myproc(), p);
  if (allowed && get_file) *result = task_file_locked(p, fd);
  release(&p->lock);
  return allowed ? 0 : -1;
}

uint64
sys_linux_kcmp(void)
{
  enum { KCMP_FILE = 0, KCMP_TYPES = 8 };
  int tid1, tid2, type;
  uint64 fd1, fd2;
  argint(0, &tid1);
  argint(1, &tid2);
  argint(2, &type);
  argaddr(3, &fd1);
  argaddr(4, &fd2);
  struct file *one = 0, *two = 0;
  acquire(&wait_lock);
  int left = kcmp_file_ref(tid1, fd1, type == KCMP_FILE, &one);
  int right = kcmp_file_ref(tid2, fd2, type == KCMP_FILE, &two);
  release(&wait_lock);
  int result;
  if (left == -3 || right == -3) result = -3;
  else if (left || right) result = -1;
  else if ((uint)type >= KCMP_TYPES) result = -22;
  else if (type != KCMP_FILE) result = -95;
  else if (!one || !two) result = -9;
  else {
    // Live OFD references make pointer equality an exact identity test.
    // A per-boot permutation gives a stable order without exposing addresses.
    static uint64 order_salt;
    uint64 salt = __atomic_load_n(&order_salt, __ATOMIC_ACQUIRE);
    if (!salt) {
      uint64 candidate = 0;
      (void)user_random((uchar *)&candidate, sizeof(candidate));
      if (!candidate) candidate = 1;
      if (__atomic_compare_exchange_n(&order_salt, &salt, candidate, 0,
                                      __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        salt = candidate;
    }
    uint64 a = ((uint64)one ^ salt) * 0x9e3779b97f4a7c15UL;
    uint64 b = ((uint64)two ^ salt) * 0x9e3779b97f4a7c15UL;
    result = a == b ? 0 : a < b ? 1 : 2;
  }
  if (one) fileclose(one);
  if (two) fileclose(two);
  return result;
}

int
linux_process_next(int after)
{
  int next=0;acquire(&wait_lock);
  for(struct proc *p=proc;p<proc+NPROC;p++) {
    acquire(&p->lock);
    if(p->state!=UNUSED && p->state!=USED && p->group->anchor==p) {
      int tgid=p->group->tgid;
      if(tgid>after && (!next || tgid<next))next=tgid;
    }
    release(&p->lock);
  }
  release(&wait_lock);return next;
}

static struct {
  struct spinlock lock;
  uint64 load[3]; // Linux sysinfo fixed point, FSHIFT=16
  uint last_tick;
} linux_load;

// Called once per 5 seconds by the existing primary tick owner. Factors are
// Linux's 1/5/15-minute exponential averages (FSHIFT=11 coefficients).
void
linux_load_tick(uint tick)
{
  if ((uint)(tick-linux_load.last_tick)<50) return; // current tick is 100ms
  linux_load.last_tick=tick;
  uint active = 0;
  // The primary timer interrupt excludes all state transitions on UP.
  int stable = boot_info.cpu_count == 1 && !intr_get();
  uint limit = stable ? __atomic_load_n(&task_slot_limit, __ATOMIC_ACQUIRE) : NPROC;
  for (struct proc *p = proc; p < proc + limit; p++) {
    if (!stable) acquire(&p->lock);
    if (p->state == RUNNABLE || p->state == RUNNING) active++;
    if (!stable) release(&p->lock);
  }
  const uint factors[3] = {1884, 2014, 2037};
  acquire(&linux_load.lock);
  for (int i = 0; i < 3; i++) {
    uint64 value = linux_load.load[i]*factors[i] + ((uint64)active<<16)*(2048-factors[i]);
    linux_load.load[i] = (value + 1024) / 2048;
  }
  release(&linux_load.lock);
}

uint
linux_system_processes(uint64 loads[3])
{
  // Allocation publishes the slot before the task becomes visible here.
  uint limit = __atomic_load_n(&task_slot_limit, __ATOMIC_ACQUIRE);
  uint count = 0;
  for (struct proc *p = proc; p < proc + limit; p++) {
    acquire(&p->lock);
    if (p->state != UNUSED && p->state != USED) count++;
    release(&p->lock);
  }
  acquire(&linux_load.lock);
  for (int i = 0; i < 3; i++) loads[i] = linux_load.load[i];
  release(&linux_load.lock);
  return count;
}

static void linux_load_init(void) { initlock(&linux_load.lock, "load average"); }

int linux_mount_cwd_busy(struct linux_mount *m,const struct fat16_node *node)
{
  int found=0;
  for(struct proc *p=proc;p<proc+NPROC;p++) {
    acquire(&p->lock);
    if (p->state!=UNUSED && p->fs) {
      acquire(&p->fs->lock);
      found=p->fs->cwd_mount==m && p->fs->cwd_fat_entry==node->entry_offset;
      release(&p->fs->lock);
    }
    release(&p->lock);if(found)break;
  }
  return found;
}
// The namespace lock spans the directory operation and publication to every
// cwd, including a child copied by clone but not yet runnable.
void linux_cwd_ext4_removed(struct ext4_rw_mount *mount, uint ino, const char *mountpoint)
{
  for(struct proc *p=proc;p<proc+NPROC;p++) {
    acquire(&p->lock);
    if(p->state!=UNUSED && p->fs) {
      acquire(&p->fs->lock);
      if(p->fs->linux_cwd_backend==CWD_EXT4_RW && p->fs->cwd_rw_mount==mount &&
         p->fs->cwd_ext4_ino==ino) {
        p->fs->cwd_ext4_ino=0;
        // A detached cwd retains only its mount for the busy check.
        safestrcpy(p->fs->linux_cwd,mountpoint,sizeof(p->fs->linux_cwd));
      }
      release(&p->fs->lock);
    }
    release(&p->lock);
  }
}

int linux_cwd_under(const char *path)
{
  uint n=strlen(path);int busy=0;
  for(struct proc *p=proc;p<proc+NPROC;p++) {
    acquire(&p->lock);
    if(p->state!=UNUSED && p->fs) {
      acquire(&p->fs->lock);
      // clone can copy cwd before it publishes the child as runnable.
      busy=(p->state != USED || p->fs->linux_cwd_backend == CWD_EXT4_RW ||
            p->fs->linux_cwd_backend == CWD_EXT4_RO) &&
           (!p->fs->linux_cwd_valid || (!strncmp(p->fs->linux_cwd,path,n) &&
            (!p->fs->linux_cwd[n] || p->fs->linux_cwd[n]=='/')));
      release(&p->fs->lock);
    }
    release(&p->lock);if(busy)break;
  }
  return busy;
}
int linux_native_cwd_busy(const char *path)
{
  uint n=strlen(path);int busy=0;
  for(struct proc *p=proc;p<proc+NPROC;p++) {
    acquire(&p->lock);
    if(p->state!=UNUSED && p->fs) {
      acquire(&p->fs->lock);
      busy=((p->state != USED && p->fs->linux_cwd_backend == CWD_NATIVE) ||
            p->fs->linux_cwd_backend == CWD_EXT4_RO) &&
       (!p->fs->linux_cwd_valid || (!strncmp(p->fs->linux_cwd,path,n)&&(!p->fs->linux_cwd[n]||p->fs->linux_cwd[n]=='/')));
      release(&p->fs->lock);
    }
    release(&p->lock);if(busy)break;
  }
  return busy;
}
