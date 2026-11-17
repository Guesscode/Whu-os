#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "arch.h"
#include "spinlock.h"
#include "proc.h"
#include "linux_system.h"
#include "disk.h"
#include "linux_mount.h"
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
static void wakeup_group_waiters(struct task_group *group);

extern char trampoline[]; // trampoline.S

// helps ensure that wakeups of wait()ing
// parents are not lost. helps obey the
// memory model when using p->parent.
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
  linux_signal_init();
  for (p = proc; p < &proc[NPROC]; p++) {
    initlock(&p->lock, "proc");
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
  int id = cpuid();
  struct cpu *c = &cpus[id];
  return c;
}

// Return the current struct proc *, or zero if none.
struct proc *
myproc(void)
{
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

int
proc_group_live_tasks(struct proc *p)
{
  acquire(&wait_lock);
  int live = p->group->live_tasks;
  release(&wait_lock);
  return live;
}

int
proc_group_exec_requires_dethread(struct proc *p)
{
  acquire(&wait_lock);
  int required = p->group->live_tasks > 1 || p->group->leader != p;
  release(&wait_lock);
  return required;
}

int
proc_group_exec_begin(struct proc *p)
{
  acquire(&wait_lock);
  struct task_group *group = p->group;
  if (group->exiting || group->exec_state != GROUP_EXEC_IDLE) {
    release(&wait_lock);
    return -11;
  }
  group->exec_state = GROUP_EXEC_PREP;
  group->exec_owner = p;
  group->exec_quiesced = 0;
  group->exec_retiring = 0;
  release(&wait_lock);
  return 0;
}

int
proc_group_exec_quiesce(struct proc *p)
{
  acquire(&wait_lock);
  struct task_group *group = p->group;
  if (group->exiting || group->exec_owner != p ||
      group->exec_state != GROUP_EXEC_PREP || group->stopped_tasks) {
    release(&wait_lock);
    return -11;
  }
  group->exec_state = GROUP_EXEC_QUIESCE;
  for (struct proc *peer = proc; peer < &proc[NPROC]; peer++) {
    if (peer == p || peer->group != group || !peer->group_member) continue;
    acquire(&peer->lock);
    peer->exec_quiesce_requested = 1;
    // Cancel the sleep-channel registration even if the task has not switched
    // to SLEEPING yet; sleep() will then return instead of missing this wake.
    peer->chan = 0;
    if (peer->state == SLEEPING) {
      peer->state = RUNNABLE;
    }
    release(&peer->lock);
  }
  release(&wait_lock);
  return 0;
}

int
proc_group_exec_wait_quiesced(struct proc *p)
{
  struct task_group *group = p->group;
  for (;;) {
    acquire(&wait_lock);
    if (group->exiting || group->exec_owner != p ||
        group->exec_state != GROUP_EXEC_QUIESCE) {
      release(&wait_lock);
      return -11;
    }
    int ready = group->exec_quiesced >= group->live_tasks - 1;
    release(&wait_lock);
    if (ready) return 0;
    yield();
  }
}

#ifdef XV6_MMAP_FAULT_COUNT
int
proc_group_exec_test_barrier(struct proc *p, int after_commit)
{
  uint64 address;
  acquire(&wait_lock);
  address = p->group->exec_test_barrier;
  release(&wait_lock);
  if (!address) return 0;

  // The optional post-commit barrier uses words 2..4 of the private control
  // page: enable, reached, acknowledge. Existing pre-commit tests leave the
  // enable word zero and never pause after the irreversible point.
  uint64 offset = after_commit ? 3 * sizeof(uint64) : 0;
  uint64 acknowledged = 0;
  if (after_commit) {
    uint64 enabled = 0;
    if (copyin(p->mm->root, p->mm->sz, (char *)&enabled,
               address + 2 * sizeof(uint64), sizeof(enabled)) < 0)
      return -14;
    if (!enabled) return 0;
  }
  uint64 ready = after_commit ? 2 : 1;
  if (copyout(p->mm->root, p->mm->sz, address + offset,
              (char *)&ready, sizeof(ready)) < 0)
    return -14;
  for (;;) {
    if (copyin(p->mm->root, p->mm->sz, (char *)&acknowledged,
               address + offset + sizeof(ready), sizeof(acknowledged)) < 0)
      return -14;
    if (acknowledged) return 0;
    yield();
  }
}
#endif

int
proc_group_exec_validate(struct proc *p)
{
  acquire(&wait_lock);
  struct task_group *group = p->group;
  int valid = !group->exiting && group->exec_owner == p &&
      group->exec_state == GROUP_EXEC_QUIESCE &&
      group->exec_quiesced >= group->live_tasks - 1 &&
      __atomic_load_n(&p->mm->live, __ATOMIC_ACQUIRE) == group->live_tasks;
  release(&wait_lock);
  return valid ? 0 : -11;
}

int
proc_group_exec_stage_clear_tids(struct proc *p,
    struct exec_clear_tid_snapshot *saved, int *count)
{
  uint64 addresses[NPROC];
  int n = 0;
  *count = 0;

  acquire(&wait_lock);
  struct task_group *group = p->group;
  if (group->exiting || group->exec_owner != p ||
      group->exec_state != GROUP_EXEC_QUIESCE) {
    release(&wait_lock);
    return -11;
  }
  for (struct proc *peer = proc; peer < &proc[NPROC]; peer++) {
    if (peer == p || peer->group != group || !peer->group_member) continue;
    acquire(&peer->lock);
    if (peer->state != UNUSED && peer->state != USED &&
        peer->state != ZOMBIE && peer->clear_child_tid)
      addresses[n++] = peer->clear_child_tid;
    release(&peer->lock);
  }
  release(&wait_lock);

  for (int i = 0; i < n; i++) {
    uint value, zero = 0;
    uint64 address = addresses[i];
    if (copyin(p->mm->root, p->mm->sz, (char *)&value,
               address, sizeof(value)) < 0)
      continue;
    saved[*count] = (struct exec_clear_tid_snapshot){address, value};
    if (copyout(p->mm->root, p->mm->sz, address,
                (char *)&zero, sizeof(zero)) < 0) {
      // copyout can cross a page boundary; undo any writable prefix.
      copyout(p->mm->root, p->mm->sz, address,
              (char *)&value, sizeof(value));
      continue;
    }
    (*count)++;
  }
  return 0;
}

void
proc_group_exec_restore_clear_tids(struct proc *p,
    struct exec_clear_tid_snapshot *saved, int count)
{
  acquire(&wait_lock);
  struct task_group *group = p->group;
  int restore = !group->exiting && group->exec_owner == p &&
      group->exec_state == GROUP_EXEC_QUIESCE;
  release(&wait_lock);
  if (!restore) return;
  while (count > 0) {
    count--;
    copyout(p->mm->root, p->mm->sz, saved[count].address,
            (char *)&saved[count].value, sizeof(saved[count].value));
  }
}

int
proc_group_exec_commit(struct proc *p)
{
  acquire(&wait_lock);
  struct task_group *group = p->group;
  if (group->exiting || group->exec_owner != p ||
      group->exec_state != GROUP_EXEC_QUIESCE ||
      group->exec_quiesced < group->live_tasks - 1 ||
      __atomic_load_n(&p->mm->live, __ATOMIC_ACQUIRE) != group->live_tasks) {
    release(&wait_lock);
    return -11;
  }

  // Move the process anchor before retiring its former leader. The TID itself
  // is transferred only after the scheduler has released that proc slot.
  struct proc *oldleader = group->leader;
  if (oldleader != p) {
    acquire(&oldleader->lock);
    p->parent = oldleader->parent;
    p->exit_signal = oldleader->exit_signal;
    int oldleader_zombie = oldleader->state == ZOMBIE;
    if (oldleader_zombie && !oldleader->autoreap) {
      oldleader->exec_retiring = 1;
      oldleader->autoreap = 1;
      group->exec_retiring++;
    }
    release(&oldleader->lock);
    group->leader = p;
    for (struct proc *child = proc; child < &proc[NPROC]; child++)
      if (child->parent == oldleader) child->parent = p;
  }

  group->stop_signum = 0;
  group->stopped_tasks = 0;
  group->stop_event_sent = 0;
  group->exec_state = GROUP_EXEC_COMMIT;
  for (struct proc *peer = proc; peer < &proc[NPROC]; peer++) {
    if (peer == p || peer->group != group || !peer->group_member) continue;
    acquire(&peer->lock);
    peer->exec_retiring = 1;
    peer->exec_quiesce_requested = 0;
    peer->exec_interrupted_syscall = 0;
    group->exec_retiring++;
    if (peer->state == SLEEPING && peer->chan == group) {
      peer->chan = 0;
      peer->state = RUNNABLE;
    }
    release(&peer->lock);
  }
  release(&wait_lock);
  return 0;
}

int
proc_group_exec_wait_retired(struct proc *p)
{
  struct task_group *group = p->group;
  for (;;) {
    acquire(&wait_lock);
    if (group->exiting || group->exec_owner != p ||
        group->exec_state != GROUP_EXEC_COMMIT) {
      release(&wait_lock);
      return -11;
    }
    int ready = group->exec_retiring == 0;
    release(&wait_lock);
    if (ready) break;
    yield();
  }

  acquire(&wait_lock);
  acquire(&p->lock);
  if (group->exiting || group->exec_owner != p ||
      group->exec_state != GROUP_EXEC_COMMIT) {
    release(&p->lock);
    release(&wait_lock);
    return -11;
  }
  p->pid = group->tgid;
  release(&p->lock);
  release(&wait_lock);
  return 0;
}

void
proc_exec_checkpoint(struct proc *p)
{
  for (;;) {
    acquire(&wait_lock);
    acquire(&p->lock);
    struct task_group *group = p->group;
    if (p->exec_retiring && group->exec_state == GROUP_EXEC_COMMIT &&
        group->exec_owner != p) {
      release(&p->lock);
      release(&wait_lock);
      kexit(0);
    }
    if (!p->exec_quiesce_requested || group->exec_owner == p ||
        group->exec_state != GROUP_EXEC_QUIESCE || group->exiting) {
      if (group->exec_state == GROUP_EXEC_IDLE &&
          p->exec_interrupted_syscall) {
        p->exec_interrupted_syscall = 0;
        p->trapframe->a0 = (uint64)-LINUX_ERESTARTSYS;
      }
      release(&p->lock);
      release(&wait_lock);
      return;
    }
    if (!p->exec_quiesced) {
      p->exec_quiesced = 1;
      group->exec_quiesced++;
    }
    p->chan = group;
    p->state = SLEEPING;
    release(&wait_lock);
    sched();
    release(&p->lock);
  }
}

static void
group_exec_end(struct proc *p)
{
  acquire(&wait_lock);
  struct task_group *group = p->group;
  if (group->exec_owner == p) {
    group->exec_state = GROUP_EXEC_IDLE;
    group->exec_owner = 0;
    group->exec_quiesced = 0;
    group->exec_retiring = 0;
#ifdef XV6_MMAP_FAULT_COUNT
    group->exec_test_barrier = 0;
#endif
    for (struct proc *peer = proc; peer < &proc[NPROC]; peer++) {
      if (peer == p || peer->group != group) continue;
      acquire(&peer->lock);
      peer->exec_quiesced = 0;
      peer->exec_quiesce_requested = 0;
      if (peer->state == SLEEPING && peer->chan == group) {
        peer->chan = 0;
        peer->state = RUNNABLE;
      }
      release(&peer->lock);
    }
  }
  release(&wait_lock);
}

void
proc_group_exec_abort(struct proc *p)
{
  group_exec_end(p);
}

void
proc_group_exec_finish(struct proc *p)
{
  group_exec_end(p);
}

void
proc_group_signal_promote(struct proc *p)
{
  acquire(&wait_lock);
  acquire(&p->lock);
  struct task_group *group = p->group;
  if (group && !group->exiting) {
    for (int sig = 1; sig <= 31; sig++) {
      uint64 bit = 1UL << (sig - 1);
      if (!(group->signal_pending & bit) || (p->signals.blocked & bit))
        continue;
      if (!(p->signals.pending & bit)) {
        p->signals.pending |= bit;
        p->signals.info[sig - 1] = group->signal_info[sig - 1];
      }
      p->signals.process_pending |= bit;
      group->signal_pending &= ~bit;
      memset(&group->signal_info[sig - 1], 0,
             sizeof(group->signal_info[sig - 1]));
    }
  }
  release(&p->lock);
  release(&wait_lock);
}

uint64
proc_group_signal_pending_mask(struct proc *p)
{
  acquire(&wait_lock);
  uint64 pending = p->group ? p->group->signal_pending : 0;
  release(&wait_lock);
  return pending;
}

int
proc_group_signal_take(struct proc *p, uint64 wanted,
                       struct linux_signal_info *info)
{
  int selected = 0;
  acquire(&wait_lock);
  struct task_group *group = p->group;
  if (group) {
    uint64 ready = group->signal_pending & wanted;
    for (int sig = 1; sig <= 31; sig++) {
      uint64 bit = 1UL << (sig - 1);
      if (!(ready & bit)) continue;
      selected = sig;
      *info = group->signal_info[sig - 1];
      group->signal_pending &= ~bit;
      memset(&group->signal_info[sig - 1], 0,
             sizeof(group->signal_info[sig - 1]));
      break;
    }
  }
  release(&wait_lock);
  return selected;
}

int
proc_group_signal_wait_prepare(struct proc *p, uint64 wanted, void *chan)
{
  int retry;
  acquire(&wait_lock);
  acquire(&p->lock);
  struct task_group *group = p->group;
  retry = p->killed || (p->signals.pending & wanted) ||
          linux_signal_pending_locked(p) ||
          (group && (group->signal_pending & wanted));
  if (!retry)
    p->chan = chan;
  release(&p->lock);
  release(&wait_lock);
  return retry;
}

uint64
proc_task_cookie(const struct proc *p)
{
  return p->task_cookie;
}

static int
parent_tgid_locked(struct proc *p)
{
  return p->parent ? proc_tgid(p->parent) : 0;
}

int
proc_parent_tgid(struct proc *p)
{
  acquire(&wait_lock);
  int parent = parent_tgid_locked(p);
  release(&wait_lock);
  return parent;
}

static struct task_group *
group_alloc_single(int tgid, struct proc *leader)
{
  struct task_group *group = (struct task_group *)kalloc();
  if (group) {
    group->ref = 1;
    group->tgid = tgid;
    group->leader = leader;
    group->live_tasks = 1;
    group->exit_event_sent = 0;
    group->exiting = 0;
    group->exit_status = 0;
    group->exit_signum = 0;
    group->exec_state = GROUP_EXEC_IDLE;
    group->exec_owner = 0;
    group->exec_quiesced = 0;
    group->exec_retiring = 0;
#ifdef XV6_MMAP_FAULT_COUNT
    group->exec_test_barrier = 0;
#endif
    group->signal_pending = 0;
    memset(group->signal_info, 0, sizeof(group->signal_info));
    group->stopped_tasks = 0;
    group->stop_signum = 0;
    group->stop_event_sent = 0;
  }
  return group;
}

// Last put is pure memory destruction, including on failed construction.
// Resource contexts have their own references and are not owned by this group.
static void
group_put(struct task_group *group)
{
  int remaining = __atomic_sub_fetch(&group->ref, 1, __ATOMIC_ACQ_REL);
  if (remaining < 0) panic("group reference");
  if (!remaining) kfree(group);
}

static void
group_get(struct task_group *group)
{
  int refs = __atomic_add_fetch(&group->ref, 1, __ATOMIC_ACQ_REL);
  if (refs <= 1) panic("group reference");
}

struct file *
proc_fdget(struct proc *p, int fd)
{
  if (fd < 0 || fd >= NOFILE) return 0;
  acquire(&p->files->lock);
  struct file *f = p->files->ofile[fd];
  if (f) filedup(f);
  release(&p->files->lock);
  return f;
}

struct file *
proc_fdtake(struct proc *p, int fd)
{
  if (fd < 0 || fd >= NOFILE) return 0;
  acquire(&p->files->lock);
  struct file *f = p->files->ofile[fd];
  p->files->ofile[fd] = 0;
  p->files->cloexec[fd] = 0;
  release(&p->files->lock);
  return f;
}

struct file *
proc_fdtake_cloexec(struct proc *p, int fd)
{
  if (fd < 0 || fd >= NOFILE) return 0;
  acquire(&p->files->lock);
  struct file *f = 0;
  if (p->files->cloexec[fd] && p->files->ofile[fd]) {
    f = p->files->ofile[fd];
    p->files->ofile[fd] = 0;
    p->files->cloexec[fd] = 0;
  }
  release(&p->files->lock);
  return f;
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
  release(&files->lock);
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
  p->files = prepared;
  return old;
}

void
proc_files_exec_discard(struct files_context *prepared)
{
  if (prepared) files_put(prepared);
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

static int
alloc_identity(struct proc *p)
{
  acquire(&pid_lock);
  if (nextpid <= 0) {
    release(&pid_lock);
    return -1;
  }
  // Zero denotes no owner. Exhaustion must not reuse a stable identity.
  if (!next_task_cookie) panic("task cookie exhausted");
  p->pid = nextpid;
  nextpid = nextpid == 0x7fffffff ? 0 : nextpid + 1;
  p->task_cookie = next_task_cookie++;
  release(&pid_lock);
  return 0;
}

// Look in the process table for an UNUSED proc.
// If found, initialize state required to run in the kernel,
// and return with p->lock held.
// If there are no free procs, or a memory allocation fails, return 0.
static struct proc *
allocproc(int *error)
{
  struct proc *p;

  *error = -11; // No process slot or task ID is EAGAIN.

  for (p = proc; p < &proc[NPROC]; p++) {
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
  *error = -12; // Every subsequent failure is a resource allocation failure.
  p->group = group_alloc_single(proc_tid(p), p);
  if (!p->group) {
    freeproc(p);
    release(&p->lock);
    return 0;
  }
  p->start_clock = r_time();
  p->group_member = 1;
  p->autoreap = 0;
  p->exec_quiesce_requested = p->exec_quiesced = 0;
  p->exec_retiring = p->exec_was_stopped = 0;
  p->exec_interrupted_syscall = 0;
  p->vm_bytes = p->resident_pages = 0;
  p->syscall_abi = ABI_XV6;
  p->exit_signal = 17;
  p->set_child_tid = p->clear_child_tid = 0;
  if (linux_signal_proc_init(p) < 0) {
    freeproc(p);
    release(&p->lock);
    return 0;
  }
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
  p->exe_file = 0;
  p->fs = (struct fs_context *)kalloc();
  if (!p->fs) { freeproc(p); release(&p->lock); return 0; }
  memset(p->fs, 0, sizeof(*p->fs));
  initlock(&p->fs->lock, "fsctx");
  p->fs->ref = 1;
  safestrcpy(p->fs->linux_cwd, "/", sizeof(p->fs->linux_cwd));
  p->fs->linux_cwd_valid = 1;
  p->fs->linux_cwd_backend = 0;p->fs->cwd_mount = 0;p->fs->cwd_fat_entry=0;
  p->user_ticks = p->system_ticks = 0;
  p->child_user_ticks = p->child_system_ticks = 0;
  p->state = USED;

  // Allocate a trapframe page.
  if ((p->trapframe = (struct trapframe *)kalloc()) == 0) {
    freeproc(p);
    release(&p->lock);
    return 0;
  }
  memset(p->trapframe,0,sizeof(*p->trapframe));

  p->mm = (struct mm_context *)kalloc();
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

  // Set up new context to start executing at forkret,
  // which returns to user space.
  memset(&p->context, 0, sizeof(p->context));
  p->context.ra = (uint64)forkret;
  p->context.sp = p->kstack + KSTACK_PAGES * PGSIZE;

  return p;
}

// free a proc structure and the data hanging from it,
// including user pages.
// p->lock must be held.
static void
freeproc(struct proc *p)
{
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
  if (p->trapframe)
    kfree((void *)p->trapframe);
  p->trapframe = 0;
  if (p->mm) {
    // Failed construction has not gone through kexit's live-task release.
    if (p->state == USED) mm_live_put(p->mm);
    mm_put(p->mm);
  }
  p->mm = 0;
  if (p->group) group_put(p->group);
  p->group = 0;
  p->task_cookie = 0;
  p->pid = 0;
  p->name[0] = 0;
  p->chan = 0;
  p->killed = 0;
  p->xstate = 0;
  p->exit_signal = 0;
  p->group_member = 0;
  p->autoreap = 0;
  p->exec_quiesce_requested = p->exec_quiesced = 0;
  p->exec_retiring = p->exec_was_stopped = 0;
  p->exec_interrupted_syscall = 0;
  p->state = UNUSED;
}

// Create a user page table for a given process, with no user memory,
// but with trampoline and trapframe pages.
pagetable_t
proc_pagetable(struct proc *p)
{
  pagetable_t pagetable;

  // An empty page table.
  pagetable = uvmcreate();
  if (pagetable == 0)
    return 0;

  // map the trampoline code (for system call return)
  // at the highest user virtual address.
  // only the supervisor uses it, on the way
  // to/from user space, so not PTE_U.
  if (mappages(pagetable, TRAMPOLINE, PGSIZE, (uint64)trampoline,
               PTE_R | PTE_X) < 0) {
    uvmfree(pagetable, 0);
    return 0;
  }

  // map the trapframe page just below the trampoline page, for
  // trampoline.S.
  if (mappages(pagetable, TRAPFRAME, PGSIZE, (uint64)(p->trapframe),
               PTE_R | PTE_W) < 0) {
    uvmunmap(pagetable, TRAMPOLINE, 1, 0);
    uvmfree(pagetable, 0);
    return 0;
  }

  return pagetable;
}

// Free a process's page table, and free the
// physical memory it refers to.
void
proc_freepagetable(pagetable_t pagetable, uint64 sz)
{
  uvmunmap(pagetable, TRAMPOLINE, 1, 0);
  uvmunmap(pagetable, TRAPFRAME, 1, 0);
  pte_t *stub=walk(pagetable,SIGTRAMP,0);
  if(stub && (*stub&PTE_V) && PTE2PA(*stub)==kva_to_pa(linux_signal_page()))
    uvmunmap(pagetable, SIGTRAMP, 1, 0);
  uvmfree(pagetable, sz);
}

// Set up first user process.
void
userinit(void)
{
  struct proc *p;
  int error;

  p = allocproc(&error);
  initproc = p;

  p->fs->cwd = namei("/");

  p->state = RUNNABLE;

  release(&p->lock);
}

// Grow or shrink user memory by n bytes.
// Return 0 on success, -1 on failure.
int
growproc(int n)
{
  uint64 sz;
  struct proc *p = myproc();

  sz = p->mm->sz;
  if (n > 0) {
    uint64 upper=p->syscall_abi==ABI_LINUX?SIGTRAMP:TRAPFRAME;
    if (sz + n > upper) {
      return -1;
    }
    if ((sz = uvmalloc(p->mm->root, sz, sz + n, PTE_W)) == 0) {
      return -1;
    }
  } else if (n < 0) {
    sz = uvmdealloc(p->mm->root, sz, sz + n);
  }
  p->mm->sz = sz;
  return 0;
}

// Create a new process, copying the parent.
// Sets up child kernel stack to return as if from fork() system call.
int
kclone(uint64 child_stack, uint64 flags, int exit_signal, uint64 parent_tid,
       uint64 child_tid, uint64 tls)
{
  int i, pid;
  int error;
  struct proc *np;
  struct proc *p = myproc();
  int thread = (flags & LINUX_CLONE_THREAD) != 0;

  // Allocate process.
  if ((np = allocproc(&error)) == 0) return error;
  // USED is not runnable. File-backed VM copies may sleep; do not hold the
  // child's scheduler spinlock across allocation or file reference work.
  release(&np->lock);

  // Fork copies an mm; CLONE_VM pins the already complete mm object.
  if (flags & LINUX_CLONE_VM) {
    mm_live_put(np->mm);
    mm_put(np->mm);
    np->mm = p->mm;
    mm_get(np->mm);
    mm_live_get(np->mm);
  } else {
    uint64 ordinary = p->mm->sz;
    if (p->syscall_abi == ABI_LINUX && ordinary > linux_mmap_base(p))
      ordinary = linux_mmap_base(p);
    np->mm->sz = p->mm->sz;
    if (uvmcopy(p->mm->root, np->mm->root, ordinary) < 0) {
      acquire(&np->lock); freeproc(np); release(&np->lock); return -12;
    }
    if (linux_mmap_fork(p, np) < 0) {
      linux_mmap_clear(np, 0);
      acquire(&np->lock); freeproc(np); release(&np->lock); return -12;
    }
    np->mm->sz = p->mm->sz;
  }
  np->syscall_abi = p->syscall_abi;
  np->exit_signal = exit_signal;
  if(!(flags & LINUX_CLONE_VM) && np->syscall_abi==ABI_LINUX &&
     mappages(np->mm->root,SIGTRAMP,PGSIZE,linux_signal_page(),PTE_R|PTE_X|PTE_U)<0) {
    linux_mmap_clear(np, 0);
    acquire(&np->lock);freeproc(np);release(&np->lock);return -12;
  }
  if (!(flags & LINUX_CLONE_VM)) {
    np->mm->linux_brk_min = p->mm->linux_brk_min;
    np->mm->linux_brk = p->mm->linux_brk;
  }
  linux_namespace_lock();
  if (flags & LINUX_CLONE_FS) {
    acquire(&p->fs->lock); p->fs->ref++; release(&p->fs->lock);
    kfree(np->fs); np->fs = p->fs;
  } else {
    acquire(&p->fs->lock);
    acquire(&np->fs->lock);
    safestrcpy(np->fs->linux_cwd, p->fs->linux_cwd, sizeof(np->fs->linux_cwd));
    np->fs->linux_cwd_valid = p->fs->linux_cwd_valid;
    np->fs->linux_cwd_backend = p->fs->linux_cwd_backend;
    np->fs->cwd_mount = p->fs->cwd_mount;
    np->fs->cwd_fat_entry = p->fs->cwd_fat_entry;
    if (np->fs->cwd_mount) linux_mount_get(np->fs->cwd_mount);
    np->fs->cwd = idup(p->fs->cwd);
    release(&np->fs->lock);
    release(&p->fs->lock);
  }
  linux_namespace_unlock();
  linux_signal_fork(p, np, flags & LINUX_CLONE_SIGHAND);
  np->set_child_tid = (flags & LINUX_CLONE_CHILD_SETTID) ? child_tid : 0;
  np->clear_child_tid = (flags & LINUX_CLONE_CHILD_CLEARTID) ? child_tid : 0;

  // copy saved user registers.
  *(np->trapframe) = *(p->trapframe);

  // Cause fork to return 0 in the child.
  np->trapframe->a0 = 0;
  if (child_stack) np->trapframe->sp = child_stack;
  if (flags & LINUX_CLONE_SETTLS) np->trapframe->tp = tls;

  // A parent slot cannot be removed between observing it and pinning its OFD.
  if (flags & LINUX_CLONE_FILES) {
    acquire(&p->files->lock); p->files->ref++; release(&p->files->lock);
    kfree(np->files); np->files = p->files;
  } else {
    acquire(&p->files->lock);
    np->files->nofile_cur = p->files->nofile_cur;
    np->files->nofile_max = p->files->nofile_max;
    for (i = 0; i < NOFILE; i++)
      if (p->files->ofile[i]) {
        np->files->ofile[i] = filedup(p->files->ofile[i]);
        np->files->cloexec[i] = p->files->cloexec[i];
      }
    release(&p->files->lock);
  }

  safestrcpy(np->name, p->name, sizeof(p->name));
  if (p->exe_file) np->exe_file = filedup(p->exe_file);
  proc_publish_vm(np);

#ifdef XV6_MMAP_FAULT_COUNT
  if (thread && parent_tid && parent_tid != ~0UL) {
    // The race probe passes a valid PARENT_SETTID slot as a private start
    // signal, ensuring the exec peer cannot begin before this exact point.
    uint ready = 1;
    if (parent_tid != ~0UL &&
        copyout(p->mm->root, p->mm->sz, parent_tid, (char *)&ready,
                sizeof(ready)) == 0) {
      if (child_tid != ~0UL && child_tid < p->mm->sz &&
          p->mm->sz - child_tid >= 2 * sizeof(uint64)) {
        acquire(&wait_lock);
        p->group->exec_test_barrier = child_tid;
        release(&wait_lock);
      }
      for (;;) {
        acquire(&wait_lock);
        int exec_started = p->group->exec_state != GROUP_EXEC_IDLE;
        release(&wait_lock);
        if (exec_started) break;
        yield();
      }
    }
  }
#endif

  pid = proc_tid(np);

  acquire(&wait_lock);
  if (p->group->exiting || p->group->exec_state != GROUP_EXEC_IDLE) {
    release(&wait_lock);
    // This late failure follows all fallible preparation. Drop the candidate's
    // private references outside task/group locks before releasing its slot.
    if (np->mm != p->mm) linux_mmap_clear(np, 0);
    struct file *exe = np->exe_file;
    np->exe_file = 0;
    if (exe) fileclose(exe);
    struct files_context *files = np->files;
    np->files = 0;
    files_put(files);
    struct fs_context *fs = np->fs;
    np->fs = 0;
    fs_put(fs);
    acquire(&np->lock);
    freeproc(np);
    release(&np->lock);
    return -11;
  }
  if (thread) {
    struct task_group *private_group = np->group;
    group_get(p->group);
    np->group = p->group;
    group_put(private_group);
    p->group->live_tasks++;
    if (p->group->stop_signum && !p->group->stop_event_sent) {
      int sig = p->group->stop_signum;
      uint64 bit = 1UL << (sig - 1);
      np->signals.pending |= bit;
      np->signals.info[sig - 1] = (struct linux_signal_info){
        .sender = proc_tgid(p), .code = 0
      };
    }
    np->exit_signal = 0;
  }
  np->parent = p->group->leader;
  release(&wait_lock);

  if (flags & LINUX_CLONE_PARENT_SETTID)
    copyout(p->mm->root, p->mm->sz, parent_tid, (char *)&pid, sizeof(pid));

  acquire(&np->lock);
  np->state = RUNNABLE;
  release(&np->lock);

  return pid;
}

int
kfork(void)
{
  int pid = kclone(0, 0, 17, 0, 0, 0);
  return pid < 0 ? -1 : pid;
}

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
    if (p->state != UNUSED && p->fs && p->fs->linux_cwd_valid && !strncmp(p->fs->linux_cwd, old, a) &&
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

// Pass p's abandoned children to init.
// Caller must hold wait_lock.
void
reparent(struct proc *p)
{
  struct proc *pp;

  for (pp = proc; pp < &proc[NPROC]; pp++) {
    acquire(&pp->lock);
    if (pp->group && pp->group->leader == pp && pp->parent &&
        pp->parent->group == p->group) {
      pp->parent = initproc;
      release(&pp->lock);
      wakeup(initproc);
    } else release(&pp->lock);
  }
}

// Exit the current process.  Does not return.
// An exited process remains in the zombie state
// until its parent calls wait().
void
linux_clear_child_tid(struct proc *p)
{
  uint64 address = p->clear_child_tid;
  p->clear_child_tid = 0;
  if (address) {
    uint zero = 0;
    // A stale or invalid registration must not prevent task exit.
    if (copyout(p->mm->root, p->mm->sz, address, (char *)&zero, sizeof(zero)) == 0)
      linux_futex_wake_address(p->mm, address, 1);
  }
}

void
kexit(int status)
{
  struct proc *p = myproc();

  if (p == initproc)
    panic("init exiting");

  // A shared mm keeps its mappings until its last live task exits.
  p->set_child_tid = 0;
  linux_clear_child_tid(p);

  if (mm_live_put(p->mm)) {
    if (linux_mmap_clear(p, 1) < 0) {
      printk("mmap: exit writeback failed pid=%d\n", p->pid);
      status = -1;
      linux_mmap_clear(p, 0);
    }
  }

  struct files_context *files = p->files;
  p->files = 0;
  files_put(files);

  struct file *old_exe = p->exe_file;
  p->exe_file = 0;
  if (old_exe) fileclose(old_exe); // No proc spinlock spans inode/log release.

  acquire(&p->lock);
  struct fs_context *fs = p->fs;
  p->fs = 0;
  release(&p->lock);
  fs_put(fs);

  int cause = 0;
  acquire(&wait_lock);

  // A peer that observes the group exit marker must converge on the same
  // externally visible process status, regardless of which task leaves last.
  if (p->group->exiting) {
    status = p->group->exit_status;
    cause = p->group->exit_signum;
  } else {
    acquire(&p->lock);
    uint64 migrate = p->signals.process_pending & p->signals.pending;
    for (int sig = 1; sig <= 31; sig++) {
      uint64 bit = 1UL << (sig - 1);
      if (!(migrate & bit)) continue;
      if (!(p->group->signal_pending & bit)) {
        p->group->signal_pending |= bit;
        p->group->signal_info[sig - 1] = p->signals.info[sig - 1];
      }
      p->signals.pending &= ~bit;
      p->signals.process_pending &= ~bit;
      memset(&p->signals.info[sig - 1], 0,
             sizeof(p->signals.info[sig - 1]));
    }
    release(&p->lock);
  }

  if (p->exec_retiring && p->group->exec_state == GROUP_EXEC_COMMIT &&
      p->group->exec_owner != p) {
    if (!p->group_member || p->group->live_tasks <= 1)
      panic("exec retire live count");
    p->group_member = 0;
    p->group->live_tasks--;
    acquire(&p->lock);
    p->xstate = 0;
    p->autoreap = 1;
    p->state = ZOMBIE;
    release(&wait_lock);
    sched();
    panic("exec-retired task resumed");
  }

  if (!p->group_member || p->group->live_tasks <= 0)
    panic("task group live count");
  p->group_member = 0;
  int last = --p->group->live_tasks == 0;
  struct proc *leader = p->group->leader;
  int autoreap = 0;
  if (last && !p->group->exit_event_sent) {
    p->group->exit_event_sent = 1;
    if (leader != p) {
      // The leader may have become a zombie earlier. The group's externally
      // visible status belongs to the final live member.
      acquire(&leader->lock);
      leader->xstate = status;
      leader->signals.fatal_signum = cause;
      release(&leader->lock);
    }
    reparent(leader);
    if (leader->exit_signal)
      autoreap = linux_signal_notify_parent(leader,
          cause ? LINUX_CLD_KILLED : LINUX_CLD_EXITED,
          cause ? cause : status & 255);
    struct task_group *parent_group = leader->parent ? leader->parent->group : 0;
    if (autoreap) {
      // Explicit SIG_IGN/NOCLDWAIT has no waitable child for the old parent.
      // The existing init reaper owns the real zombie and releases its resources.
      leader->parent = initproc;
      wakeup(initproc);
    }
    if (parent_group) wakeup_group_waiters(parent_group);
  }

  acquire(&p->lock);

  p->xstate = status;
  p->autoreap = leader != p;
  p->state = ZOMBIE;

  release(&wait_lock);

  // Jump into the scheduler, never to return.
  sched();
  panic("zombie exit");
}

void
kexit_group(int status)
{
  struct proc *current = myproc();
  struct task_group *group = current->group;
  int cause;

  acquire(&current->lock);
  cause = current->signals.fatal_signum;
  release(&current->lock);

  // wait_lock serialises group membership publication and proc parent state.
  // Clone candidates recheck this marker before they attach and become runnable.
  acquire(&wait_lock);
  // The first group-exit request owns the terminal status. A concurrent peer
  // must not make the result depend on which task happens to leave last.
  if (!group->exiting) {
    group->exiting = 1;
    group->exit_status = status;
    group->exit_signum = cause;
    group->signal_pending = 0;
    memset(group->signal_info, 0, sizeof(group->signal_info));
    group->stopped_tasks = 0;
    group->stop_signum = 0;
    group->stop_event_sent = 0;
  }
  status = group->exit_status;
  // A pending exec transaction must not keep killed peers parked or block
  // their final clone/exit cleanup. The first group exit request wins.
  group->exec_state = GROUP_EXEC_IDLE;
  group->exec_owner = 0;
  group->exec_quiesced = 0;
  for (struct proc *p = proc; p < &proc[NPROC]; p++) {
    if (p == current) continue;
    acquire(&p->lock);
    if (p->group == group && p->state != UNUSED && p->state != ZOMBIE) {
      p->killed = 1;
      p->exec_quiesce_requested = 0;
      p->exec_quiesced = 0;
      p->exec_interrupted_syscall = 0;
      if (p->state == SLEEPING || p->state == STOPPED) {
        p->chan = 0;
        p->state = RUNNABLE;
      }
    }
    release(&p->lock);
  }
  release(&wait_lock);
  kexit(status);
}

// Wait for a child process to exit and return its pid.
// Return -1 if this process has no children.
static int
wait_common(uint64 addr, int target, int options, int linux_status)
{
  struct proc *pp;
  int havekids, pid;
  struct proc *p = myproc();

  acquire(&wait_lock);

  for (;;) {
    // Scan through table looking for exited children.
    havekids = 0;
    for (pp = proc; pp < &proc[NPROC]; pp++) {
      acquire(&pp->lock);
      if (pp->group && pp->group->leader == pp && pp->parent &&
          pp->parent->group == p->group) {
        // make sure the child isn't still in exit() or swtch().
        if (linux_status) {
          int wants_clone = (options & LINUX_WAIT_WCLONE) != 0;
          int wants_all = (options & LINUX_WAIT_WALL) != 0;
          if (!wants_all && ((pp->exit_signal != 17) != wants_clone)) {
            release(&pp->lock);
            continue;
          }
        }
        int child_id = linux_status ? proc_tgid(pp) : proc_tid(pp);
        if (target != -1 && child_id != target) {
          release(&pp->lock);
          continue;
        }

        havekids = 1;
        int exited = pp->state == ZOMBIE && pp->group->live_tasks == 0;
        int stopped = linux_status && (options & 2) && pp->state == STOPPED &&
                      pp->signals.stop_pending;
        int continued = linux_status && (options & 8) && pp->signals.continued_pending;
        if (exited || stopped || continued) {
          // Found one.
          pid = child_id;
          int status = linux_status ? (pp->signals.fatal_signum ?
                       pp->signals.fatal_signum : (pp->xstate & 0xff) << 8) : pp->xstate;
          if (!exited) status = stopped ? (pp->signals.stop_signum << 8) | 0x7f : 0xffff;
          if (addr != 0 &&
              copyout(p->mm->root, p->mm->sz, addr, (char *)&status,
                      sizeof(status)) < 0) {
            release(&pp->lock);
            release(&wait_lock);
            return linux_status ? -14 : -1;
          }
          if (!exited) {
            if (stopped) pp->signals.stop_pending = 0;
            else pp->signals.continued_pending = 0;
            release(&pp->lock);
            release(&wait_lock);
            return pid;
          }
          p->child_user_ticks += pp->user_ticks + pp->child_user_ticks;
          p->child_system_ticks += pp->system_ticks + pp->child_system_ticks;
          pp->parent = 0;
          freeproc(pp);
          release(&pp->lock);
          release(&wait_lock);
          return pid;
        }
        release(&pp->lock);
      } else release(&pp->lock);
    }

    // No point waiting if we don't have any children.
    if (!havekids || killed(p)) {
      int err = !havekids ? -10 : -4;
      release(&wait_lock);
      return linux_status ? err : -1;
    }

    if (options & 1) {
      release(&wait_lock);
      return 0;
    }

    // Wait for a child to exit.
    if (sleep_prepare_interruptible(p) < 0) {
      release(&wait_lock);
      return linux_status ? -LINUX_ERESTARTSYS : -1;
    }
    release(&wait_lock);
    sleep();
    acquire(&wait_lock);
  }
}

int
kwait(uint64 addr)
{
  return wait_common(addr, -1, 0, 0);
}

int
linux_wait4(int pid, uint64 addr, int options)
{
  if (pid != -1 && pid <= 0) return -38;
  if (((uint)options & ~(1U | 2U | 8U | LINUX_WAIT_WCLONE | LINUX_WAIT_WALL)) != 0)
    return -22;
  return wait_common(addr, pid, options, 1);
}

// Changes of disposition also release already-exited children. Live children
// keep their parent until exit so getppid and later dispositions stay real.
void
linux_reap_ignored_children(struct proc *parent)
{
  acquire(&wait_lock);
  acquire(&parent->lock);
  struct linux_sigaction action = linux_signal_disposition(parent, LINUX_SIGCHLD);
  int reap = action.handler == LINUX_SIG_IGN || (action.flags & LINUX_SA_NOCLDWAIT);
  release(&parent->lock);
  if (reap) {
    for (struct proc *p = proc; p < &proc[NPROC]; p++) {
      acquire(&p->lock);
      if (!p->group || p->group->leader != p || !p->parent ||
          p->parent->group != parent->group || p->exit_signal != 17) {
        release(&p->lock);
        continue;
      }
      if (p->state == ZOMBIE && p->group->live_tasks == 0) p->parent = initproc;
      release(&p->lock);
    }
    wakeup_group_waiters(parent->group);
    wakeup(initproc);
  }
  release(&wait_lock);
}

void
linux_proc_stop(struct proc *p, int sig)
{
  acquire(&wait_lock);
  acquire(&p->lock);
  uint64 bit = 1UL << (sig - 1);
  if (!(p->signals.pending & bit) || p->killed ||
      (p->signals.pending & (1UL << (LINUX_SIGKILL - 1)))) {
    release(&p->lock);
    release(&wait_lock);
    return;
  }
  p->signals.pending &= ~bit;
  p->signals.stop_signum = sig;
  p->signals.stop_pending = 0;
  p->signals.continued_pending = 0;
  p->state = STOPPED;
  struct task_group *group = p->group;
  if (group->stopped_tasks < group->live_tasks)
    group->stopped_tasks++;
  int notify = group->stopped_tasks == group->live_tasks &&
               !group->stop_event_sent;
  if (notify) {
    group->stop_event_sent = 1;
    group->stop_signum = sig;
    struct proc *leader = group->leader;
    if (leader != p) {
      release(&p->lock);
      acquire(&leader->lock);
      leader->signals.stop_signum = sig;
      leader->signals.stop_pending = 1;
      release(&leader->lock);
      acquire(&p->lock);
    } else {
      p->signals.stop_pending = 1;
    }
    linux_signal_notify_parent(leader, LINUX_CLD_STOPPED, sig);
  }
  // wait_lock serialises group membership and the one group stop event.
  release(&wait_lock);
  sched();
  release(&p->lock);
}

int
linux_kill(int pid, int sig)
{
  if (sig < 0 || sig > LINUX_NSIG) return -22;
  if (sig >= 32) return -95; // no realtime queue or shared-thread groups
  if (pid <= 0) return -38;  // no process-group namespace yet
  int sender = proc_tgid(myproc());
  acquire(&wait_lock);
  struct task_group *group = 0;
  for (struct proc *p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->state != UNUSED && p->state != USED && p->group &&
        p->group->tgid == pid) {
      group = p->group;
      release(&p->lock);
      break;
    }
    release(&p->lock);
  }
  if (!group) {
    release(&wait_lock);
    return -3;
  }
  if (!sig) {
    release(&wait_lock);
    return 0;
  }
  if (group->exiting) {
    release(&wait_lock);
    return 0;
  }
  if (group->tgid == 1 &&
      (sig == LINUX_SIGKILL || sig == LINUX_SIGSTOP ||
       linux_signal_disposition(group->leader, sig).handler == LINUX_SIG_DFL)) {
    release(&wait_lock);
    return -1;
  }
  if (sig == LINUX_SIGKILL) {
    group->exiting = 1;
    group->exit_status = 128 + sig;
    group->exit_signum = sig;
    group->signal_pending = 0;
    memset(group->signal_info, 0, sizeof(group->signal_info));
    group->stopped_tasks = 0;
    group->stop_signum = 0;
    group->stop_event_sent = 0;
    for (struct proc *p = proc; p < &proc[NPROC]; p++) {
      acquire(&p->lock);
      if (p->group == group && p->state != UNUSED && p->state != USED &&
          p->state != ZOMBIE) {
        p->killed = 1;
        p->signals.fatal_signum = sig;
        p->chan = 0;
        if (p->state == SLEEPING || p->state == STOPPED)
          p->state = RUNNABLE;
      }
      release(&p->lock);
    }
    release(&wait_lock);
    return 0;
  }
  uint64 stop_mask = (1UL << (LINUX_SIGSTOP - 1)) |
                     (1UL << (20 - 1)) | (1UL << (21 - 1)) |
                     (1UL << (22 - 1));
  if (sig == LINUX_SIGCONT) {
    int resumed = 0;
    int queued = 0;
    struct proc *fallback = 0;
    group->signal_pending &= ~stop_mask;
    group->stop_signum = 0;
    for (struct proc *p = proc; p < &proc[NPROC]; p++) {
      acquire(&p->lock);
      if (p->group == group && p->state != UNUSED && p->state != USED &&
          p->state != ZOMBIE) {
        if (!fallback) fallback = p;
        p->signals.pending &= ~stop_mask;
        if (p->state == STOPPED) {
          p->state = RUNNABLE;
          p->chan = 0;
          p->signals.stop_pending = 0;
          resumed = 1;
        }
        if (!queued && !(p->signals.blocked & (1UL << (sig - 1)))) {
          int result = linux_signal_queue_locked(p, sig, sender, 0, 0);
          if (result < 0) {
            release(&p->lock);
            release(&wait_lock);
            return result;
          }
          if (p->signals.pending & (1UL << (sig - 1)))
            p->signals.process_pending |= 1UL << (sig - 1);
          queued = 1;
        }
      }
      release(&p->lock);
    }
    if (!queued && fallback && !linux_signal_ignored(fallback, sig)) {
      uint64 bit = 1UL << (sig - 1);
      if (!(group->signal_pending & bit)) {
        group->signal_pending |= bit;
        group->signal_info[sig - 1] = (struct linux_signal_info){
          .sender = sender, .code = 0
        };
      }
    }
    group->stopped_tasks = 0;
    group->stop_event_sent = 0;
    if (resumed) {
      struct proc *leader = group->leader;
      acquire(&leader->lock);
      leader->signals.continued_pending = 1;
      release(&leader->lock);
      linux_signal_notify_parent(leader, LINUX_CLD_CONTINUED, sig);
    }
    release(&wait_lock);
    return 0;
  }
  if ((stop_mask & (1UL << (sig - 1))) &&
      (sig == LINUX_SIGSTOP ||
       linux_signal_disposition(group->leader, sig).handler == LINUX_SIG_DFL)) {
    group->stop_signum = sig;
    group->stop_event_sent = 0;
    group->signal_pending &= ~(1UL << (LINUX_SIGCONT - 1));
    for (struct proc *p = proc; p < &proc[NPROC]; p++) {
      acquire(&p->lock);
      if (p->group == group && p->state != UNUSED && p->state != USED &&
          p->state != ZOMBIE) {
        int result = linux_signal_queue_locked(p, sig, sender, 0, 0);
        if (result < 0) {
          release(&p->lock);
          release(&wait_lock);
          return result;
        }
      }
      release(&p->lock);
    }
    release(&wait_lock);
    return 0;
  }
  int queued = 0;
  struct proc *fallback = 0;
  for (struct proc *p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->group == group && p->state != UNUSED && p->state != USED &&
        p->state != ZOMBIE) {
      if (!fallback) fallback = p;
      if (!(p->signals.blocked & (1UL << (sig - 1)))) {
        int result = linux_signal_queue_locked(p, sig, sender, 0, 0);
        if (result < 0) {
          release(&p->lock);
          release(&wait_lock);
          return result;
        }
        if (p->signals.pending & (1UL << (sig - 1)))
          p->signals.process_pending |= 1UL << (sig - 1);
        queued = 1;
        release(&p->lock);
        break;
      }
    }
    release(&p->lock);
  }
  if (!queued && fallback) {
    if (!linux_signal_ignored(fallback, sig)) {
      uint64 bit = 1UL << (sig - 1);
      if (!(group->signal_pending & bit)) {
        group->signal_pending |= bit;
        group->signal_info[sig - 1] = (struct linux_signal_info){
          .sender = sender, .code = 0
        };
      }
    }
  }
  for (struct proc *p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->group == group && p->state != UNUSED && p->state != USED &&
        p->state != ZOMBIE) {
      p->chan = 0;
      if (p->state == SLEEPING) p->state = RUNNABLE;
    }
    release(&p->lock);
  }
  release(&wait_lock);
  return 0;
}

// Per-CPU process scheduler.
// Each CPU calls scheduler() after setting itself up.
// Scheduler never returns.  It loops, doing:
//  - choose a process to run.
//  - swtch to start running that process.
//  - eventually that process transfers control
//    via swtch back to the scheduler.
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
    for (p = proc; p < &proc[NPROC]; p++) {
      acquire(&p->lock);
      if (p->state == RUNNABLE) {
        struct mm_context *mm = p->mm;
        uint64 cookie = proc_task_cookie(p);
        // Reaping or exec can replace this task/mm while the lock is dropped.
        // A ticket reservation owns a reference until validation/cancellation.
        mm_get(mm);
        // Do not hold p->lock while waiting for a shared-mm turn. An active
        // task may need this lock to inspect or reap the queued task.
        release(&p->lock);
        aspace_wait_turn(mm);
        acquire(&p->lock);
        if (p->state != RUNNABLE || p->mm != mm || proc_task_cookie(p) != cookie) {
          aspace_cancel_turn(mm);
          release(&p->lock);
          mm_put(mm);
          continue;
        }
        // The still-locked task owns its own reference. Do not retain this
        // temporary pin across swtch: a successful exec may change p->mm.
        mm_put(mm);
        // Switch to chosen process.  It is the process's job
        // to release its lock and then reacquire it
        // before jumping back to us.
        p->state = RUNNING;
        c->proc = p;
        aspace_enter_reserved(mm,p);
        swtch(&c->context, &p->context);

        // Don't re-enable interrupts on release.
        mycpu()->intena = 0;

        // Process is done running for now.
        // It should have changed its p->state before coming back.
        // exec may replace p->mm while the task is running and transfers its
        // mm turn itself; leave whichever mm the task owns on return.
        aspace_leave(p->mm);
        c->proc = 0;
        found = 1;
      }
      if (p->autoreap && p->state == ZOMBIE) {
        uint64 cookie = proc_task_cookie(p);
        struct task_group *retire_group = p->group;
        int exec_retiring = p->exec_retiring;
        release(&p->lock);
        acquire(&wait_lock);
        acquire(&p->lock);
        if (p->task_cookie == cookie && p->autoreap && p->state == ZOMBIE) {
          freeproc(p);
          if (exec_retiring) {
            if (!retire_group || retire_group->exec_retiring <= 0)
              panic("exec retire count");
            retire_group->exec_retiring--;
          }
        }
        release(&p->lock);
        release(&wait_lock);
      } else release(&p->lock);
    }
    if (found == 0) {
      // nothing to run; stop running on this core until an interrupt.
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

  intena = mycpu()->intena;
  swtch(&p->context, &mycpu()->context);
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
    p->state = SLEEPING;
    sched();
  }
  release(&p->lock);
}

// Wake up all processes sleeping on channel chan.
void
wakeup(void *chan)
{
  struct proc *p;

  for (p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->chan == chan) {
      // If the process is waiting for wakeups on this channel,
      // signal that the wakeup happened by clearing p->chan.
      p->chan = 0;

      // If this waiting process has gotten so far as to actually
      // go to sleep, also set it back to RUNNING.
      if (p->state == SLEEPING) {
        p->state = RUNNABLE;
      }
    }
    release(&p->lock);
  }
}

// A process group may wait from any member. Wake every member waiting for a
// child-group event; the normal wait scan under wait_lock chooses the winner.
static void
wakeup_group_waiters(struct task_group *group)
{
  for (struct proc *p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->group == group && p->chan == p) {
      p->chan = 0;
      if (p->state == SLEEPING) p->state = RUNNABLE;
    }
    release(&p->lock);
  }
}

// Kill the process with the given pid.
// The victim won't exit until it tries to return
// to user space (see usertrap() in trap.c).
int
kkill(int pid)
{
  struct proc *p;

  if (pid == 0)
    return -1;

  for (p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (proc_tid(p) == pid) {
      p->killed = 1;
      p->chan = 0;
      if (p->state == SLEEPING || p->state == STOPPED) {
        // Wake process from sleep().
        p->state = RUNNABLE;
      }
      release(&p->lock);
      return 0;
    }
    release(&p->lock);
  }
  return -1;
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

// Process observers use stable published fields, not the mutable page table.
int
linux_process_info(int pid, struct linux_process_info *out)
{
  int found = 0;
  acquire(&wait_lock);
  for (struct proc *p = proc; p < proc + NPROC; p++) {
    acquire(&p->lock);
    if (p->state != UNUSED && p->state != USED && proc_tgid(p) == pid) {
      memset(out, 0, sizeof(*out));
      out->pid = proc_tgid(p);
      out->ppid = parent_tgid_locked(p);
      out->state = p->state == SLEEPING ? 'S' : p->state == ZOMBIE ? 'Z' :
                   p->state == STOPPED ? 'T' : 'R';
      safestrcpy(out->name, p->name, sizeof(out->name));
      out->user_ticks = __atomic_load_n(&p->user_ticks, __ATOMIC_RELAXED);
      out->system_ticks = __atomic_load_n(&p->system_ticks, __ATOMIC_RELAXED);
      out->child_user_ticks = p->child_user_ticks;
      out->child_system_ticks = p->child_system_ticks;
      out->start_clock = p->start_clock;
      out->vm_bytes = p->vm_bytes;
      out->resident_pages = p->resident_pages;
      found = 1;
    }
    release(&p->lock);
    if (found) break;
  }
  release(&wait_lock);
  return found ? 0 : -2;
}

int
linux_process_next(int after)
{
  int next = 0;
  for (struct proc *p = proc; p < proc + NPROC; p++) {
    acquire(&p->lock);
    if (p->state != UNUSED && p->state != USED) {
      int tgid = proc_tgid(p);
      if (tgid > after && (!next || tgid < next)) next = tgid;
    }
    release(&p->lock);
  }
  return next;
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
  for (struct proc *p = proc; p < proc + NPROC; p++) {
    acquire(&p->lock);
    if (p->state == RUNNABLE || p->state == RUNNING) active++;
    release(&p->lock);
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
  uint count = 0;
  for (struct proc *p = proc; p < proc+NPROC; p++) {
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
int linux_native_cwd_busy(const char *path)
{
  uint n=strlen(path);int busy=0;
  for(struct proc *p=proc;p<proc+NPROC;p++) {
    acquire(&p->lock);
    if(p->state!=UNUSED && p->state!=USED && p->fs) {
      acquire(&p->fs->lock);
      busy=!p->fs->linux_cwd_backend &&
       (!p->fs->linux_cwd_valid || (!strncmp(p->fs->linux_cwd,path,n)&&(!p->fs->linux_cwd[n]||p->fs->linux_cwd[n]=='/')));
      release(&p->fs->lock);
    }
    release(&p->lock);if(busy)break;
  }
  return busy;
}
