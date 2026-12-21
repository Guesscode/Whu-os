#include "types.h"
#include "param.h"
#include "arch.h"
#include "memlayout.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "fs.h"
#include "file.h"
#include "proc.h"
#include "defs.h"
#include "linux_signal.h"
#include "linux_poll.h"
#include "fcntl.h"
#include "linux_itimer.h"
#include "linux_posix_timer.h"
#include "syscall.h"
#include "boot/boot.h"
#include "clock-image.h"

extern char vdso_start[], vdso_end[];
#define RESTORER_OFFSET (PGSIZE - 16)

#define SIGNAL_BIT(sig) (1UL << ((sig) - 1))
#define UNBLOCKABLE (SIGNAL_BIT(LINUX_SIGKILL) | SIGNAL_BIT(LINUX_SIGSTOP))
#define STOP_SIGNALS (SIGNAL_BIT(19) | SIGNAL_BIT(20) | SIGNAL_BIT(21) | SIGNAL_BIT(22))
#define SIGNAL_USER_TOP SIGTRAMP
#define SS_ONSTACK 1U
#define SS_DISABLE 2
#define SS_AUTODISARM (1U << 31)
#define MINSIGSTKSZ 2048

#define RT_EXTRA_CAPACITY 64

struct linux_rt_entry {
  int sig;
  struct linux_signal_info info;
};

// Each signal's head occupies its existing info slot. Allocate this page only
// if another instance must wait behind a head in the same pending scope.
struct linux_rt_pending {
  uint count, timer_slots;
  struct linux_rt_entry entries[RT_EXTRA_CAPACITY];
};
_Static_assert(sizeof(struct linux_rt_pending) <= PGSIZE, "realtime pending fits one page");

static struct spinlock signal_charge_lock;
static struct signal_charge {
  uint uid, count;
} signal_charges[NPROC];

static int
charge_rt_signal(struct proc *target, struct linux_signal_info *info)
{
  uint uid = target->uids.real;
  uint64 limit = __atomic_load_n(&target->group->limits.sigpending.current, __ATOMIC_RELAXED);
  int bypass = info->code >= 0;
  if (!limit && !bypass) return -11;
  acquire(&signal_charge_lock);
  int slot = -1;
  for (uint i = 0; i < NPROC; i++) {
    uint index = (uid + i) % NPROC;
    struct signal_charge *entry = &signal_charges[index];
    if (entry->count && entry->uid == uid) {
      slot = index;
      break;
    }
    if (slot < 0 && !entry->count) slot = index;
  }
  int result = -11;
  if (slot >= 0) {
    struct signal_charge *entry = &signal_charges[slot];
    if (entry->count < limit || bypass) {
      entry->uid = uid;
      entry->count++;
      info->charge_slot = slot + 1;
      result = 0;
    }
  }
  release(&signal_charge_lock);
  return result;
}

static void
release_signal_charge(struct linux_signal_info *info)
{
  if (!info->charge_slot) return;
  struct signal_charge *entry = &signal_charges[info->charge_slot - 1];
  acquire(&signal_charge_lock);
  if (!entry->count) panic("realtime signal charge");
  entry->count--;
  info->charge_slot = 0;
  release(&signal_charge_lock);
}

static struct linux_rt_pending *
signal_queue(struct linux_rt_pending **extra)
{
  if (!*extra) {
    struct linux_rt_pending *queue = kalloc();
    if (!queue) return 0;
    queue->count = queue->timer_slots = 0;
    *extra = queue;
  }
  return *extra;
}

static void
drop_empty_queue(struct linux_rt_pending **extra)
{
  struct linux_rt_pending *queue = *extra;
  if (queue && !queue->count && !queue->timer_slots) {
    *extra = 0;
    kfree(queue);
  }
}

int
linux_signal_timer_slot_reserve_locked(struct task_group *group)
{
  acquire(&group->sig_lock);
  struct linux_rt_pending *queue = signal_queue(&group->rt_pending);
  int result = -11;
  if (queue && queue->count + queue->timer_slots < RT_EXTRA_CAPACITY) {
    queue->timer_slots++;
    result = 0;
  }
  release(&group->sig_lock);
  return result;
}

void
linux_signal_timer_slots_release_locked(struct task_group *group, uint count)
{
  if (!count) return;
  acquire(&group->sig_lock);
  struct linux_rt_pending *queue = group->rt_pending;
  if (!queue || queue->timer_slots < count) panic("POSIX timer signal reservation");
  queue->timer_slots -= count;
  drop_empty_queue(&group->rt_pending);
  release(&group->sig_lock);
}

static int
post_signal(uint64 *pending, struct linux_signal_info *heads,
            struct linux_rt_pending **extra, int sig, struct linux_signal_info info,
            struct proc *target)
{
  uint64 bit = SIGNAL_BIT(sig);
  if (!(*pending & bit)) {
    if (target && sig >= LINUX_RT_SIGNAL_MIN) {
      int error = charge_rt_signal(target, &info);
      if (error && info.code < 0) return error;
    }
    heads[sig - 1] = info;
    *pending |= bit;
    return 0;
  }
  if (sig < LINUX_RT_SIGNAL_MIN && info.code != LINUX_SI_TIMER) {
    if (heads[sig - 1].code != LINUX_SI_TIMER) return 0;
    struct linux_rt_pending *queue = *extra;
    for (uint i = 0; queue && i < queue->count; i++)
      if (queue->entries[i].sig == sig && queue->entries[i].info.code != LINUX_SI_TIMER) return 0;
  }
  struct linux_rt_pending *queue = signal_queue(extra);
  // kill can preserve the existing pending bit when memory is exhausted.
  // Directed realtime sends report that the new instance could not queue.
  uint reserve = queue && info.code != LINUX_SI_TIMER ? queue->timer_slots : 0;
  if (!queue || queue->count + reserve >= RT_EXTRA_CAPACITY)
    return info.code == 0 ? 0 : -11;
  if (target && sig >= LINUX_RT_SIGNAL_MIN) {
    int error = charge_rt_signal(target, &info);
    if (error) {
      drop_empty_queue(extra);
      return info.code == 0 ? 0 : error;
    }
  }
  queue->entries[queue->count++] = (struct linux_rt_entry){sig, info};
  return 0;
}

static struct linux_signal_info
take_signal(uint64 *pending, struct linux_signal_info *heads,
            struct linux_rt_pending **extra, int sig, int consume)
{
  struct linux_signal_info result = heads[sig - 1];
  if (consume) release_signal_charge(&result);
  struct linux_rt_pending *queue = *extra;
  if (queue) {
    for (uint i = 0; i < queue->count; i++) {
      if (queue->entries[i].sig != sig)
        continue;
      heads[sig - 1] = queue->entries[i].info;
      queue->count--;
      memmove(&queue->entries[i], &queue->entries[i + 1],
              (queue->count - i) * sizeof(queue->entries[0]));
      drop_empty_queue(extra);
      return result;
    }
  }
  *pending &= ~SIGNAL_BIT(sig);
  heads[sig - 1] = (struct linux_signal_info){0};
  return result;
}

void
linux_signal_discard_pending(uint64 *pending, struct linux_signal_info *heads,
                             struct linux_rt_pending **extra, uint64 mask)
{
  uint64 discarded = *pending & mask;
  *pending &= ~mask;
  for (int sig = LINUX_RT_SIGNAL_MIN; discarded >> (sig - 1); sig++) {
    if (discarded & SIGNAL_BIT(sig)) release_signal_charge(&heads[sig - 1]);
    if (sig == LINUX_NSIG) break;
  }
  struct linux_rt_pending *queue = *extra;
  if (!queue)
    return;
  uint left = 0;
  for (uint i = 0; i < queue->count; i++) {
    if (mask & SIGNAL_BIT(queue->entries[i].sig))
      release_signal_charge(&queue->entries[i].info);
    else
      queue->entries[left++] = queue->entries[i];
  }
  queue->count = left;
  drop_empty_queue(extra);
}

struct signal_info {
  int signo, error, code, padding;
  union {
    struct {
      int pid, uid, status, padding;
      uint64 utime, stime;
    } child;
    struct {
      int pid;
      uint uid;
      uint64 value;
    } queued;
    struct { int id, overrun; uint64 value; } timer;
    uint64 address;
    char padding[112];
  } data;
};

// Linux's LP64 kernel copies this prefix for siginfo layouts it recognizes.
#define SIGNAL_INFO_PREFIX 48
_Static_assert(__builtin_offsetof(struct signal_info, data.child.stime) + sizeof(uint64)
               == SIGNAL_INFO_PREFIX, "Linux siginfo input prefix");
_Static_assert(__builtin_offsetof(struct signal_info, data.queued.value) == 24,
               "Linux queued siginfo value");

#if defined(__riscv)
struct signal_fp {
  uint64 regs[32];
  uint32 fcsr;
  uint32 unused[67];
} __attribute__((aligned(16)));
struct signal_mcontext {
  uint64 regs[32];
  struct signal_fp fp;
};
#else
struct signal_mcontext {
  uint64 pc, regs[32];
  uint32 flags, padding;
} __attribute__((aligned(16)));
struct signal_extension {
  uint32 magic, size;
  uint64 padding;
};
struct signal_fp {
  uint64 regs[32], fcc;
  uint32 fcsr, padding;
};
#endif

struct signal_ucontext {
  uint64 flags, link;
  struct linux_sigstack stack;
  uint64 mask[16];
  struct signal_mcontext machine;
};

struct signal_frame {
  struct signal_info info;
  struct signal_ucontext context;
#if !defined(__riscv)
  struct signal_extension fp_header;
  struct signal_fp fp;
  struct signal_extension end;
#endif
};

#define OFFSET(type, field) __builtin_offsetof(type, field)
_Static_assert(sizeof(struct signal_info) == 128, "Linux siginfo size");
_Static_assert(sizeof(struct linux_sigstack) == 24, "Linux stack_t size");
_Static_assert(OFFSET(struct signal_ucontext, mask) == 40, "ucontext mask");
_Static_assert(OFFSET(struct signal_ucontext, machine) == 176, "ucontext machine");
_Static_assert(OFFSET(struct signal_frame, context) == 128, "rt frame context");
#if defined(__riscv)
_Static_assert(sizeof(struct signal_mcontext) == 784, "RV mcontext size");
_Static_assert(sizeof(struct signal_ucontext) == 960, "RV ucontext size");
_Static_assert(sizeof(struct signal_frame) == 1088, "RV rt frame size");
_Static_assert(OFFSET(struct signal_fp, fcsr) == 256, "RV fcsr offset");
#else
_Static_assert(sizeof(struct signal_mcontext) == 272, "LA mcontext size");
_Static_assert(sizeof(struct signal_ucontext) == 448, "LA ucontext size");
_Static_assert(OFFSET(struct signal_frame, fp_header) == 576, "LA extension offset");
_Static_assert(sizeof(struct signal_fp) == 272, "LA FPU context size");
_Static_assert(sizeof(struct signal_frame) == 880, "LA rt frame size");
#endif

extern char linux_sigreturn_start[], linux_sigreturn_end[];
#if defined(__riscv)
asm(".pushsection .rodata.linux_sigreturn,\"a\",@progbits\n"
    ".balign 4\n.global linux_sigreturn_start, linux_sigreturn_end\n"
    "linux_sigreturn_start:\n.option push\n.option norvc\n"
    "li a7, 139\necall\n.option pop\n"
    "linux_sigreturn_end:\n.popsection\n");
#else
asm(".pushsection .rodata.linux_sigreturn,\"a\",@progbits\n"
    ".balign 4\n.global linux_sigreturn_start, linux_sigreturn_end\n"
    "linux_sigreturn_start:\nli.d $a7, 139\nsyscall 0\n"
    "linux_sigreturn_end:\n.popsection\n");
#endif

static void *signal_page;

void
linux_signal_init(void)
{
  initlock(&signal_charge_lock, "signal charges");
  if (signal_page)
    return;
  signal_page = kalloc();
  if (!signal_page)
    panic("signal return page");
  memset(signal_page, 0, PGSIZE);
  uint image_size = vdso_end - vdso_start;
  if (image_size > RESTORER_OFFSET || VDSO_FREQUENCY_OFFSET + sizeof(struct boot_clock_base) > image_size ||
      linux_sigreturn_end - linux_sigreturn_start > 16) panic("vDSO layout");
  memmove(signal_page, vdso_start, image_size);
  boot_clock_base((struct boot_clock_base *)((char *)signal_page + VDSO_FREQUENCY_OFFSET));
  memmove((char *)signal_page + RESTORER_OFFSET, linux_sigreturn_start,
          linux_sigreturn_end - linux_sigreturn_start);
}

uint64
linux_signal_page(void)
{
  return (uint64)signal_page;
}

static uint64
clean_mask(uint64 mask)
{
  return mask & ~UNBLOCKABLE;
}

static int
default_ignored(int sig)
{
  return sig == LINUX_SIGCHLD || sig == LINUX_SIGCONT || sig == 23 || sig == 28;
}

static int
ignored_handler(uint64 handler, int sig)
{
  return handler == LINUX_SIG_IGN || (handler == LINUX_SIG_DFL && default_ignored(sig));
}

static int
ignored(struct linux_signals *s, int sig)
{
  acquire(&s->sighand->lock);
  uint64 handler = s->sighand->action[sig - 1].handler;
  release(&s->sighand->lock);
  return ignored_handler(handler, sig);
}

struct linux_sigaction
linux_signal_disposition(struct proc *p, int sig)
{
  struct linux_sighand *h = p->signals.sighand;
  acquire(&h->lock);
  struct linux_sigaction action = h->action[sig - 1];
  release(&h->lock);
  return action;
}

// Caller holds p.lock. Report unblocked signals with a handler or default action.
static int
pending_locked(struct proc *p)
{
  acquire(&p->group->sig_lock);
  uint64 ready = (p->signals.pending | p->group->pending) & ~p->signals.blocked;
  release(&p->group->sig_lock);
  for (int sig = 1; ready && sig <= LINUX_NSIG; sig++)
    if ((ready & SIGNAL_BIT(sig)) && !ignored(&p->signals, sig))
      return 1;
  return 0;
}

// Caller holds p.lock; a group signal is claimed only by an eligible task.
// Moving that one instance into private pending lets stop/delivery keep their
// existing p.lock recheck, without assigning blocked process signals to a task.
static int
claim_pending_locked(struct proc *p, uint64 wanted, int *rearm, int peek_alarm)
{
  acquire(&p->group->sig_lock);
  uint64 private = p->signals.pending & wanted;
  uint64 ready = private | (p->group->pending & wanted);
  // Retain legacy ordinary-signal ordering. Linux dequeues private signals
  // ahead of the group scope when selecting queued realtime work.
  if (private && (ready >> (LINUX_RT_SIGNAL_MIN - 1)))
    ready = private;
  uint64 synchronous = ready & (SIGNAL_BIT(4) | SIGNAL_BIT(5) | SIGNAL_BIT(7) |
                                SIGNAL_BIT(8) | SIGNAL_BIT(11) | SIGNAL_BIT(31));
  if (ready & SIGNAL_BIT(LINUX_SIGKILL)) ready = SIGNAL_BIT(LINUX_SIGKILL);
  else if (synchronous) ready = synchronous;
  if (ready) {
    // Return the number directly. Every consumer needs it to index
    // the disposition or siginfo array, not a second scan of the mask.
    uint64 bit = ready & -ready;
#if defined(__riscv)
    // Base RV64IMAC lacks ctz. Index the isolated bit in six tests.
    int sig = 1;
    uint64 value = bit;
    for (int step = 32; step; step >>= 1)
      if (value >> step) { value >>= step; sig += step; }
#else
    int sig = 1 + __builtin_ctzl(bit);
#endif
    // The futex stop check should leave a pending interval timer or
    // realtime instance available to actual signal delivery.
    if (peek_alarm && (sig == LINUX_SIGALRM || sig >= LINUX_RT_SIGNAL_MIN ||
        (!(private & bit) && p->group->info[sig - 1].code == LINUX_SI_TIMER)) &&
        !ignored(&p->signals, sig)) {
      release(&p->group->sig_lock);
      return sig;
    }
    int group_alarm = 0;
    if (!(p->signals.pending & bit)) {
      p->signals.pending |= bit;
      p->signals.info[sig - 1] = take_signal(&p->group->pending, p->group->info,
                                             &p->group->rt_pending, sig, 0);
      group_alarm = sig == LINUX_SIGALRM && p->signals.info[sig - 1].code != LINUX_SI_TIMER;
    }
    release(&p->group->sig_lock);
    // Callers that can claim a group SIGALRM hold wait_lock.
    if (group_alarm) *rearm = linux_itimer_alarm_dequeued_locked(p->group);
    return sig;
  }
  release(&p->group->sig_lock);
  return 0;
}

int
linux_signal_proc_init(struct proc *p, struct linux_sighand *shared)
{
  memset(&p->signals, 0, sizeof(p->signals));
  p->signals.altstack.flags = SS_DISABLE;
  // The running caller owns the source table throughout clone. Hold a
  // reference now so failure and retirement use the same destroy path.
  if (shared) {
    acquire(&shared->lock);
    shared->ref++;
    release(&shared->lock);
    p->signals.sighand = shared;
    return 0;
  }
  struct linux_sighand *h = (struct linux_sighand *)kalloc();
  if (!h) return -1;
  memset(h, 0, sizeof(*h));
  initlock(&h->lock, "sighand");
  h->ref = 1;
  p->signals.sighand = h;
  return 0;
}

void
linux_signal_proc_destroy(struct proc *p)
{
  linux_signal_discard_pending(&p->signals.pending, p->signals.info,
                               &p->signals.rt_pending, ~0UL);
  struct linux_sighand *h = p->signals.sighand;
  if (!h) return;
  p->signals.sighand = 0;
  acquire(&h->lock);
  int last = --h->ref == 0;
  release(&h->lock);
  if (last) kfree(h);
}

void
linux_signal_fork(struct proc *parent, struct proc *child, uint64 clone_flags)
{
  int share_sighand = clone_flags & LINUX_CLONE_SIGHAND;
  acquire(&parent->lock);
  struct linux_sighand *h=parent->signals.sighand;
  if (!share_sighand) {
    acquire(&h->lock);
    memmove(child->signals.sighand->action, h->action, sizeof(h->action));
    release(&h->lock);
  }
  child->signals.blocked = parent->signals.blocked;
  child->signals.legacy32 = parent->signals.legacy32;
  if (!(clone_flags & LINUX_CLONE_VM) || (clone_flags & LINUX_CLONE_VFORK))
    child->signals.altstack = parent->signals.altstack;
  release(&parent->lock);
}

int
linux_signal_exec_prepare(struct proc *p, struct linux_sighand **prepared)
{
  *prepared=0;
  struct linux_sighand *old=p->signals.sighand;
  acquire(&old->lock);
  int shared=old->ref>1;
  release(&old->lock);
  if (!shared) return 0;
  struct linux_sighand *copy=(struct linux_sighand *)kalloc();
  if (!copy) return -12;
  memset(copy,0,sizeof(*copy));
  initlock(&copy->lock,"sighand");
  copy->ref=1;
  acquire(&old->lock);
  memmove(copy->action,old->action,sizeof(copy->action));
  release(&old->lock);
  *prepared=copy;
  return 0;
}

void
linux_signal_exec_discard(struct linux_sighand *prepared)
{ if (prepared) kfree(prepared); }

void
linux_signal_exec(struct proc *p, int new_linux_abi, struct linux_sighand *prepared)
{
  // 原生/私有/标准 ELF 都重置旧 handler；忽略处置和 mask/pending 继续继承。
  (void)new_linux_abi;
  proc_signal_lock();
  acquire(&p->lock);
  if (prepared) {
    struct linux_sighand *old=p->signals.sighand;
    p->signals.sighand=prepared;
    acquire(&old->lock);
    int last=--old->ref==0;
    release(&old->lock);
    if (last) kfree(old);
  }
  acquire(&p->signals.sighand->lock);
  for (int i = 0; i < LINUX_NSIG; i++) {
    uint64 handler = p->signals.sighand->action[i].handler == LINUX_SIG_IGN ? LINUX_SIG_IGN : LINUX_SIG_DFL;
    memset(&p->signals.sighand->action[i], 0, sizeof(p->signals.sighand->action[i]));
    p->signals.sighand->action[i].handler = handler;
  }
  release(&p->signals.sighand->lock);
  p->signals.legacy32 = 0;
  p->signals.syscall_active = 0;
  p->signals.mask_active = p->signals.restore_mask = 0;
  p->signals.altstack = (struct linux_sigstack){.flags = SS_DISABLE};
  release(&p->lock);
  proc_signal_unlock();
}

static void
wake_signal_locked(struct proc *p)
{
  __atomic_add_fetch(&p->group->signal_generation, 1, __ATOMIC_RELEASE);
  p->chan = 0;
  if (p->state == SLEEPING)
    proc_make_runnable_locked(p);
}

int
linux_signal_can_queue_locked(struct proc *p, int sig)
{
  if (sig < 1 || sig > LINUX_NSIG)
    return -22;
  if (p->state == UNUSED || p->state == USED)
    return -3;
  if (p->state == ZOMBIE)
    return 0;
  if (proc_tgid(p) == 1 && (sig == LINUX_SIGKILL || sig == LINUX_SIGSTOP ||
                      linux_signal_disposition(p, sig).handler == LINUX_SIG_DFL))
    return -1;
  return 0;
}

int
linux_signal_thread_post_locked(struct proc *p, int sig, const struct linux_signal_info *info)
{
  int error=linux_signal_can_queue_locked(p,sig);
  if(error || p->state==ZOMBIE)return error;
  struct linux_signals *s = &p->signals;
  if (sig == LINUX_SIGCONT) {
    s->pending &= ~STOP_SIGNALS;
    if (p->state == STOPPED) {
      proc_make_runnable_locked(p);
      p->chan = 0;
      s->stop_pending = 0;
      s->continued_pending = 1;
    }
  } else if (STOP_SIGNALS & SIGNAL_BIT(sig)) {
    s->pending &= ~SIGNAL_BIT(LINUX_SIGCONT);
  }
  if (sig == LINUX_SIGKILL && p->state == STOPPED)
    proc_make_runnable_locked(p);
  uint64 bit = SIGNAL_BIT(sig);
  // 被屏蔽的信号仍可成为 pending；解除屏蔽时再按当前处置丢弃。
  if (!(s->blocked & bit) && ignored(s, sig))
    return 0;
  error = post_signal(&s->pending, s->info, &s->rt_pending, sig, *info, p);
  if (error) return error;
  wake_signal_locked(p);
  return 0;
}

int
linux_signal_queue_locked(struct proc *p, int sig, int sender, int code, int status)
{
  const struct linux_signal_info info = {.sender = sender, .code = code, .status = status};
  return linux_signal_thread_post_locked(p, sig, &info);
}

int
linux_signal_group_post_locked(struct proc *p, int sig, const struct linux_signal_info *info)
{
  int error=linux_signal_can_queue_locked(p,sig);
  if(error || p->state==ZOMBIE)return error;
  // A group instance remains pending until some unblocked member consumes it.
  uint64 bit = SIGNAL_BIT(sig);
  // A blocked ignored signal still has a real sigpending/sigtimedwait consumer.
  if (!(p->signals.blocked & bit) && ignored(&p->signals, sig)) return 0;
  acquire(&p->group->sig_lock);
  error = post_signal(&p->group->pending, p->group->info, &p->group->rt_pending, sig, *info, p);
  release(&p->group->sig_lock);
  if (error) return error;
  wake_signal_locked(p);
  return 0;
}

static int
timer_pending_update(struct linux_signal_info *queued, const struct linux_signal_info *add)
{
  if (queued->code != LINUX_SI_TIMER || queued->sender != add->sender) return 0;
  if (queued->utime != add->utime) {
    *queued = *add;
  } else {
    uint64 count = (uint64)queued->status + add->status + 1;
    queued->status = count > 0x7fffffffU ? 0x7fffffffU : count;
    queued->stime = add->stime;
  }
  return 1;
}

int
linux_signal_group_timer_queue_locked(struct proc *p, int sig, struct linux_signal_info info)
{
  int error = linux_signal_can_queue_locked(p, sig);
  if (error || p->state == ZOMBIE) return error;
  uint64 bit = SIGNAL_BIT(sig);
  if (!(p->signals.blocked & bit) && ignored(&p->signals, sig)) return 0;
  struct task_group *g = p->group;
  acquire(&g->sig_lock);
  int merged = (g->pending & bit) && timer_pending_update(&g->info[sig - 1], &info);
  struct linux_rt_pending *queue = g->rt_pending;
  for (uint i = 0; !merged && queue && i < queue->count; i++)
    if (queue->entries[i].sig == sig)
      merged = timer_pending_update(&queue->entries[i].info, &info);
  if (!merged) error = post_signal(&g->pending, g->info, &g->rt_pending, sig, info, 0);
  release(&g->sig_lock);
  if (!error) wake_signal_locked(p);
  return error ? error : 1 + merged;
}

static void
discard_timer_signals(uint64 *pending, struct linux_signal_info *heads,
                      struct linux_rt_pending **extra)
{
  struct linux_rt_pending *queue = *extra;
  if (queue) {
    uint left = 0;
    for (uint i = 0; i < queue->count; i++)
      if (queue->entries[i].info.code != LINUX_SI_TIMER)
        queue->entries[left++] = queue->entries[i];
    queue->count = left;
    drop_empty_queue(extra);
  }
  uint64 remaining = *pending;
  for (int sig = 1; remaining; sig++, remaining >>= 1)
    if ((remaining & 1) && heads[sig - 1].code == LINUX_SI_TIMER)
      take_signal(pending, heads, extra, sig, 1);
}

void
linux_signal_posix_exec_locked(struct proc *p)
{
  acquire(&p->lock);
  discard_timer_signals(&p->signals.pending, p->signals.info, &p->signals.rt_pending);
  acquire(&p->group->sig_lock);
  discard_timer_signals(&p->group->pending, p->group->info, &p->group->rt_pending);
  release(&p->group->sig_lock);
  release(&p->lock);
}

int
linux_signal_group_queue_locked(struct proc *p, int sig, int sender, int code, int status)
{
  const struct linux_signal_info info = {.sender = sender, .code = code, .status = status};
  return linux_signal_group_post_locked(p, sig, &info);
}

int
linux_signal_notify_parent(struct proc *child, int code, int status)
{
  struct proc *parent = proc_parent_anchor_locked(child);
  if (!parent)
    return 0;
  acquire(&child->lock);
  uint uid = child->uids.real;
  release(&child->lock);
  acquire(&parent->lock);
  struct linux_sigaction action = linux_signal_disposition(parent, LINUX_SIGCHLD);
  int exiting = code == LINUX_CLD_EXITED || code == LINUX_CLD_KILLED || code == LINUX_CLD_DUMPED;
  int autoreap = exiting && (action.handler == LINUX_SIG_IGN || (action.flags & LINUX_SA_NOCLDWAIT));
  // wait 的状态事件不依赖 SIGCHLD 是否被忽略或设置 NOCLDSTOP。
  if (parent->chan == parent)
    wake_signal_locked(parent);
  if (exiting || !(action.flags & LINUX_SA_NOCLDSTOP)) {
    acquire(&parent->group->sig_lock);
    int pending = (parent->group->pending & SIGNAL_BIT(LINUX_SIGCHLD)) != 0;
    release(&parent->group->sig_lock);
    const struct linux_signal_info info = {.sender = proc_tgid(child), .code = code,
                                           .status = status, .uid = uid};
    linux_signal_group_post_locked(parent, LINUX_SIGCHLD, &info);
    acquire(&parent->group->sig_lock);
    if (!pending && (parent->group->pending & SIGNAL_BIT(LINUX_SIGCHLD))) {
      parent->group->info[LINUX_SIGCHLD - 1].utime = child->user_ticks * 10;
      parent->group->info[LINUX_SIGCHLD - 1].stime = child->system_ticks * 10;
    }
    release(&parent->group->sig_lock);
  }
  release(&parent->lock);
  proc_group_wake_locked(parent->group);
  return autoreap;
}

void
linux_signal_force(struct proc *p, int sig, int code, uint64 address)
{
  if (sig < 1 || sig >= LINUX_RT_SIGNAL_MIN)
    return;
  proc_signal_lock();
  acquire(&p->lock);
  uint64 bit = SIGNAL_BIT(sig);
  if ((p->signals.blocked & bit) ||
      linux_signal_disposition(p, sig).handler == LINUX_SIG_IGN) {
    acquire(&p->signals.sighand->lock);
    memset(&p->signals.sighand->action[sig - 1], 0,
           sizeof(p->signals.sighand->action[sig - 1]));
    release(&p->signals.sighand->lock);
  }
  p->signals.blocked &= ~bit;
  p->signals.pending &= ~bit;
  if (linux_signal_queue_locked(p, sig, 0, code, 0) == 0)
    p->signals.info[sig - 1].address = address;
  release(&p->lock);
  proc_signal_unlock();
}

int
linux_signal_pending(struct proc *p)
{
  acquire(&p->lock);
  int ready = p->killed || p->exec_interrupt || pending_locked(p);
  release(&p->lock);
  return ready;
}

// Caller holds p.lock. Ordinary interruption keeps its original ABI result;
// a lifecycle-only pause is handled by the dispatcher before user return.
static int
wait_interrupt_locked(struct proc *p)
{
  if(p->killed || pending_locked(p))return -4;
  return p->exec_interrupt?-LINUX_EQUIESCE:0;
}

int
linux_signal_wait_interrupt(struct proc *p)
{
  acquire(&p->lock);
  int error=wait_interrupt_locked(p);
  release(&p->lock);
  return error;
}

int
sleep_prepare_interruptible(void *chan)
{
  if (!chan)
    return -22;
  struct proc *p = myproc();
  acquire(&p->lock);
  int error=wait_interrupt_locked(p);
  if (error) {
    p->chan = 0;
    release(&p->lock);
    return error;
  }
  p->chan = chan;
  release(&p->lock);
  return 0;
}

void
linux_signal_syscall_enter(struct proc *p)
{
  p->signals.syscall_a0 = p->trapframe->a0;
  p->signals.syscall_epc = p->trapframe->epc;
  p->signals.syscall_active = 1;
}

static int
user_range(uint64 addr, uint64 size)
{
  return addr < TF_BANK_BASE && size <= TF_BANK_BASE - addr;
}

static int
read_user(struct proc *p, void *dst, uint64 addr, uint64 size)
{
  return user_range(addr, size) ? copyin(p->mm->root, p->mm->sz, dst, addr, size) : -1;
}

static int
write_user(struct proc *p, uint64 addr, void *src, uint64 size)
{
  return user_range(addr, size) ? copyout(p->mm->root, p->mm->sz, addr, src, size) : -1;
}

int
linux_signal_mask_begin(struct proc *p, uint64 usermask, uint64 sigsetsize)
{
  if (!usermask)
    return 0;
  if (sigsetsize != 8)
    return -22;
  uint64 mask;
  if (read_user(p, &mask, usermask, sizeof(mask)) < 0)
    return -14;
  acquire(&p->lock);
  if (p->signals.mask_active || p->signals.restore_mask) {
    release(&p->lock);
    return -22;
  }
  p->signals.saved_mask = p->signals.blocked;
  p->signals.mask_active = 1;
  p->signals.blocked = clean_mask(mask);
  release(&p->lock);
  return 0;
}

void
linux_signal_mask_end(struct proc *p, int interrupted)
{
  acquire(&p->lock);
  if (p->signals.mask_active) {
    p->signals.mask_active = 0;
    if (interrupted)
      p->signals.restore_mask = 1;
    else
      p->signals.blocked = p->signals.saved_mask;
  }
  release(&p->lock);
}

// On the sole CPU, masking interrupts pins the leaf through the
// value copy. The caller never retains a page-table pointer.
static pte_t
signal_leaf(struct proc *p, uint64 address)
{
  int single = boot_info.cpu_count == 1;
  int enabled = 0;
  if (single) enabled = arch_irq_save();
  else mm_pt_lock(p->mm);
  pte_t *entry = walk(p->mm->root, address, 0);
  pte_t value = entry ? *entry : 0;
  if (!single) mm_pt_unlock(p->mm);
  else if (enabled) intr_on();
  return value;
}

static int
user_pc(struct proc *p, uint64 pc)
{
#if defined(__riscv)
  if (pc & 1)
#else
  if (pc & 3)
#endif
    return 0;
  if (pc >= SIGTRAMP + PGSIZE)
    return 0;
  pte_t entry = signal_leaf(p, pc);
  return (entry & PTE_V) && pte_is_user(entry) && (entry & PTE_X);
}

#if !defined(__riscv)
static int
user_sp(struct proc *p, uint64 sp)
{
  if (sp < 16 || sp > SIGNAL_USER_TOP || (sp & 15))
    return 0;
  pte_t entry = signal_leaf(p, sp - 1);
  return (entry & PTE_V) && pte_is_user(entry) && pte_can_write(entry);
}
#endif

static void __attribute__((noreturn))
signal_die(struct proc *p, int sig)
{
  acquire(&p->lock);
  p->signals.fatal_signum = sig;
  release(&p->lock);
  proc_exit_group(-1, sig);
  __builtin_unreachable();
}

// 两架构 ra 之后正好是其余 30 个用户 GPR；这些字节不含内核字段。
_Static_assert(OFFSET(struct trapframe, fregs) - OFFSET(struct trapframe, ra) == 31 * 8,
               "contiguous user GPRs");

static void
save_machine(struct signal_frame *frame, struct trapframe *tf)
{
  struct signal_mcontext *m = &frame->context.machine;
#if defined(__riscv)
  m->regs[0] = tf->epc;
  memmove(&m->regs[1], &tf->ra, 31 * sizeof(uint64));
  memmove(m->fp.regs, tf->fregs, sizeof(tf->fregs));
  m->fp.fcsr = tf->fcsr;
#else
  m->pc = tf->epc;
  memmove(&m->regs[1], &tf->ra, 31 * sizeof(uint64));
  m->flags = 1; // SC_USED_FP：现有陷阱入口总是保存 FPU。
  frame->fp_header.magic = 0x46505501;
  frame->fp_header.size = sizeof(frame->fp_header) + sizeof(frame->fp);
  memmove(frame->fp.regs, tf->fregs, sizeof(tf->fregs));
  frame->fp.fcsr = tf->fcsr;
  frame->fp.fcc = tf->fcc;
#endif
}

static int
valid_machine(struct proc *p, struct signal_frame *frame)
{
  struct signal_mcontext *m = &frame->context.machine;
#if defined(__riscv)
  // Linux restores the interrupted SP as a general-purpose register.
  // Signal-frame placement is aligned even when the saved SP is not.
  if (!user_pc(p, m->regs[0]))
    return 0;
  // 当前只提供 D 状态；扩展 reserved 和 END header 不接受未知记录。
  if ((m->fp.fcsr & ~0xffU) || m->fp.unused[64] ||
      m->fp.unused[65] || m->fp.unused[66])
    return 0;
#else
  if (!user_pc(p, m->pc) || !user_sp(p, m->regs[3]))
    return 0;
  if (m->regs[0] || m->flags != 1 || m->padding ||
      frame->fp_header.magic != 0x46505501 || frame->fp_header.size != 288 ||
      frame->fp_header.padding || frame->fp.padding ||
      frame->end.magic || frame->end.size || frame->end.padding ||
      (frame->fp.fcsr & ~0x1f1f031fU))
    return 0;
  // fcc 在当前架构 ABI 中是八个各占一字节的布尔条件码。
  if (frame->fp.fcc & ~0x0101010101010101UL)
    return 0;
#endif
  return 1;
}

static void
restore_machine(struct trapframe *tf, struct signal_frame *frame)
{
  struct signal_mcontext *m = &frame->context.machine;
  tf->fp_live = 0; // sigreturn may replace every user FP register.
  memmove(&tf->ra, &m->regs[1], 31 * sizeof(uint64));
#if defined(__riscv)
  tf->epc = m->regs[0];
  memmove(tf->fregs, m->fp.regs, sizeof(tf->fregs));
  tf->fcsr = m->fp.fcsr;
#else
  tf->epc = m->pc;
  memmove(tf->fregs, frame->fp.regs, sizeof(tf->fregs));
  tf->fcsr = frame->fp.fcsr;
  tf->fcc = frame->fp.fcc;
#endif
}

static void
save_info(struct signal_info *info, int sig, struct linux_signal_info *pending)
{
  info->signo = sig;
  info->error = pending->error;
  info->code = pending->code;
  if (pending->code == LINUX_SI_TIMER) {
    info->data.timer.id = pending->sender;
    info->data.timer.overrun = pending->status;
    info->data.timer.value = pending->address;
  } else if (pending->code < 0) {
    info->data.queued.pid = pending->sender;
    info->data.queued.uid = pending->uid;
    info->data.queued.value = pending->value;
  } else if (pending->code > 0 && (sig == 4 || sig == 5 || sig == 7 || sig == 8 || sig == 11))
    info->data.address = pending->address;
  else {
    info->data.child.pid = pending->sender;
    info->data.child.uid = pending->uid;
    if (sig == LINUX_SIGCHLD && pending->code > 0) {
      info->data.child.status = pending->status;
      info->data.child.utime = pending->utime;
      info->data.child.stime = pending->stime;
    }
  }
}

// claim_pending_locked selects one signal while preserving group timer rearming.
static int
dequeue_wanted_locked(struct proc *p, uint64 wanted, int *rearm,
                      struct linux_signal_info *info)
{
  int sig = claim_pending_locked(p, wanted, rearm, 0);
  if (sig)
    *info = take_signal(&p->signals.pending, p->signals.info, &p->signals.rt_pending, sig, 1);
  return sig;
}

uint64
sys_linux_signalfd4(void)
{
  int fd, flags;
  uint64 address, size, mask;
  struct proc *p = myproc();
  argint(0, &fd);
  argaddr(1, &address);
  argaddr(2, &size);
  argint(3, &flags);
  if (size != sizeof(mask)) return -22;
  if (read_user(p, &mask, address, sizeof(mask)) < 0) return -14;
  if (flags & ~(LINUX_O_NONBLOCK | LINUX_O_CLOEXEC)) return -22;
  mask = clean_mask(mask);

  if (fd != -1) {
    struct file *f = proc_fdget_any(p, fd);
    if (!f) return -9;
    if (f->type != FD_SIGNALFD) { fileclose(f); return -22; }
    __atomic_store_n(&f->signalfd_mask, mask, __ATOMIC_RELEASE);
    wakeup(f);
    linux_poll_notify();
    fileclose(f);
    return fd;
  }
  struct file *f = filealloc();
  if (!f) return -23;
  f->type = FD_SIGNALFD;
  f->readable = f->writable = 1;
  f->status_flags = O_RDWR | (flags & LINUX_O_NONBLOCK);
  f->signalfd_mask = mask;
  fd = fdalloc_from(f, 0, !!(flags & LINUX_O_CLOEXEC));
  if (fd < 0) { fileclose(f); return -24; }
  return fd;
}

int
linux_signalfd_poll(struct file *f)
{
  struct proc *p = myproc();
  acquire(&p->lock);
  acquire(&p->group->sig_lock);
  uint64 ready = (p->signals.pending | p->group->pending) &
                 __atomic_load_n(&f->signalfd_mask, __ATOMIC_ACQUIRE);
  release(&p->group->sig_lock);
  release(&p->lock);
  return ready ? LINUX_POLLIN : 0;
}

// Read the first matching private or shared notification for the calling task.
// The open file owns only a filter. Enqueue and registration share p.lock.
static int
signalfd_dequeue(struct file *f, struct linux_signal_info *info, int nonblock)
{
  struct proc *p = myproc();
  for (;;) {
    proc_signal_lock();
    acquire(&p->lock);
    int rearm = 0;
    uint64 mask = __atomic_load_n(&f->signalfd_mask, __ATOMIC_ACQUIRE);
    int sig = dequeue_wanted_locked(p, mask, &rearm, info);
    int error = sig ? 0 : nonblock ? -11 : wait_interrupt_locked(p);
    if (!sig && !error) p->chan = f;
    release(&p->lock);
    proc_signal_unlock();
    if (sig) {
      if (rearm) boot_clock_rearm();
      linux_posix_timer_dequeued(p->group, info);
      return sig;
    }
    if (error) return error == -4 ? -LINUX_ERESTARTSYS : error;
    sleep();
  }
}

struct signalfd_record {
  uint signo;
  int error, code;
  uint pid, uid;
  int fd;
  uint timer_id, band, overrun, trapno;
  int status, value;
  uint64 ptr, utime, stime, address;
  char reserved[48];
};
_Static_assert(sizeof(struct signalfd_record) == 128, "signalfd_siginfo ABI");

static struct signalfd_record
signalfd_record(int sig, const struct linux_signal_info *info)
{
  struct signalfd_record record = {.signo = sig, .error = info->error, .code = info->code};
  if (info->code == LINUX_SI_TIMER) {
    record.timer_id = info->sender;
    record.overrun = info->status;
    record.ptr = info->value;
    record.value = (int)info->value;
  } else if (info->code > 0 &&
             (sig == 4 || sig == 5 || sig == 7 || sig == 8 || sig == 11)) {
    record.address = info->address;
  } else {
    record.pid = info->sender;
    record.uid = info->uid;
    if (sig == LINUX_SIGCHLD && info->code > 0) {
      record.status = info->status;
      record.utime = info->utime;
      record.stime = info->stime;
    } else if (info->code < 0 && info->code != LINUX_SI_TKILL) {
      record.ptr = info->value;
      record.value = (int)info->value;
    }
  }
  return record;
}

long
linux_signalfd_read(struct file *f, struct file_iovec **pages, int count, int total)
{
  if (total < (int)sizeof(struct signalfd_record)) return -22;
  int nonblock = filegetflags(f) & LINUX_O_NONBLOCK;
  struct proc *p = myproc();
  int done = 0, index = 0;
  uint64 offset = 0;
  while (total - done >= (int)sizeof(struct signalfd_record)) {
    struct linux_signal_info info;
    int sig = signalfd_dequeue(f, &info, nonblock || done);
    if (sig < 0) return done ? done : sig;
    struct signalfd_record record = signalfd_record(sig, &info);
    uint copied = 0;
    while (copied < sizeof(record)) {
      if (index >= count) return done ? done : -14;
      const struct file_iovec *v = file_iov_at(pages, index);
      uint64 bytes = v->len - offset;
      if (bytes > sizeof(record) - copied) bytes = sizeof(record) - copied;
      if (bytes && copyout(p->mm->root, p->mm->sz, v->base + offset,
                           (char *)&record + copied, bytes) < 0)
        return done ? done : -14;
      offset += bytes;
      copied += bytes;
      if (offset == v->len) { index++; offset = 0; }
    }
    done += sizeof(record);
  }
  return done;
}

struct signal_wait_time { long sec, nsec; };
_Static_assert(sizeof(struct signal_wait_time) == 16, "sigtimedwait timespec64");

static int
signal_wait_expired(uint64 start, const struct signal_wait_time *requested)
{
  uint64 elapsed = r_time() - start, hz = clock_frequency();
  uint64 sec = elapsed / hz, nsec = clock_ticks_to_ns(elapsed % hz);
  return sec > (uint64)requested->sec ||
         (sec == (uint64)requested->sec && nsec >= (uint64)requested->nsec);
}

uint64
sys_linux_rt_sigtimedwait(void)
{
  uint64 setaddr, infoaddr, timeaddr, size, wanted;
  argaddr(0, &setaddr); argaddr(1, &infoaddr);
  argaddr(2, &timeaddr); argaddr(3, &size);
  if (size != sizeof(wanted)) return -22;
  struct proc *p = myproc();
  struct linux_wait_restart *wait=&p->wait_restart;
  struct signal_wait_time requested = {0};
  if(wait->active) {
    if(wait->nr!=LINUX_SYS_rt_sigtimedwait)panic("sigtimedwait restart owner");
    wanted=wait->wanted;
    requested.sec=wait->sec;requested.nsec=wait->nsec;
  } else {
    if (read_user(p, &wanted, setaddr, sizeof(wanted)) < 0) return -14;
    if (timeaddr) {
      if (read_user(p, &requested, timeaddr, sizeof(requested)) < 0) return -14;
      if (requested.sec < 0 || requested.nsec < 0 || requested.nsec >= 1000000000L)
        return -22;
    }
    wanted = clean_mask(wanted);
    wait->active=1;wait->nr=LINUX_SYS_rt_sigtimedwait;
    wait->timed=timeaddr!=0;wait->start=r_time();wait->wanted=wanted;
    wait->sec=requested.sec;wait->nsec=requested.nsec;
  }
  int timed=wait->timed;
  int alarm = !!(wanted & SIGNAL_BIT(LINUX_SIGALRM));
  uint64 start = wait->start;
  for (;;) {
    // SIGALRM dequeue can rearm the group's timer. Serialize with setitimer
    // without taking tickslock: the clock wake itself takes p.lock, which
    // already covers the deadline check and chan registration below.
    if (alarm) proc_signal_lock();
    else if (timed) acquire(&tickslock);
    acquire(&p->lock);
    int rearm = 0;
    struct linux_signal_info pending;
    int sig = dequeue_wanted_locked(p, wanted, &rearm, &pending);
    if (sig) {
      p->chan = 0;
      release(&p->lock);
      if (alarm) proc_signal_unlock();
      else if (timed) release(&tickslock);
      if (rearm) boot_clock_rearm();
      linux_posix_timer_dequeued(p->group, &pending);
      // Like Linux, output EFAULT occurs after consumption. Do not discard
      // wait4's independent child-state event when consuming SIGCHLD here.
      if (infoaddr) {
        struct signal_info info = {0};
        save_info(&info, sig, &pending);
        if (write_user(p, infoaddr, &info, sizeof(info)) < 0) return -14;
      }
      return sig;
    }
    int error = 0;
    // A zero timeout is a poll, not an interruptible sleep: Linux returns
    // EAGAIN when no wanted signal is ready, even if another is deliverable.
    if (timed && !requested.sec && !requested.nsec) error = -11;
    else {
      error=wait_interrupt_locked(p);
      if (!error && timed && signal_wait_expired(start, &requested)) error = -11;
    }
    if (error) {
      p->chan = 0;
      release(&p->lock);
      if (alarm) proc_signal_unlock();
      else if (timed) release(&tickslock);
      return error;
    }
    // Check wanted pending and register the wait in one p.lock interval.
    // Reusing sleep_prepare_interruptible would miss a blocked SIGCHLD in
    // the gap and could overwrite a wakeup. sleep checks the registered chan.
    p->chan = timed ? (void *)&ticks : (void *)&p->signals;
    release(&p->lock);
    if (alarm) proc_signal_unlock();
    else if (timed) release(&tickslock);
    sleep();
  }
}

static void
syscall_restart(struct proc *p, const struct linux_sigaction *action)
{
  struct linux_signals *s = &p->signals;
  uint64 result = p->trapframe->a0;
  if (s->syscall_active && (result == (uint64)-LINUX_ERESTARTSYS ||
                           result == (uint64)-LINUX_ERESTARTNOHAND)) {
    // sigsuspend restarts only when no user handler is selected. A caught
    // signal always returns EINTR, including a handler with SA_RESTART.
    if (!action || (result == (uint64)-LINUX_ERESTARTSYS &&
                    (action->flags & LINUX_SA_RESTART))) {
      p->trapframe->epc = s->syscall_epc - 4;
      p->trapframe->a0 = s->syscall_a0;
    } else
      p->trapframe->a0 = -4;
  }
  s->syscall_active = 0;
}

// Called with no futex/VM/PT/task lock held.
// Return 1 after a default stop, internal checkpoint, or vanished/ignored
// interrupt; a real user handler/fatal pending signal returns 0 for normal
// syscall unwinding. Do not modify syscall_active or build a user frame here.
int
linux_signal_futex_stop(struct proc *p)
{
  for (;;) {
    proc_signal_lock();
    acquire(&p->lock);
    if (p->killed) {
      release(&p->lock);
      proc_signal_unlock();
      return 0;
    }
    if (p->exec_interrupt) {
      release(&p->lock);
      proc_signal_unlock();
      proc_user_checkpoint();
      return 1;
    }
    struct linux_signals *s = &p->signals;
    int rearm = 0;
    int sig = claim_pending_locked(p, ~s->blocked, &rearm, 1);
    if (!sig) {
      release(&p->lock);
      proc_signal_unlock();
      return 1;
    }
    struct linux_sigaction action = linux_signal_disposition(p, sig);
    if (ignored(s, sig)) {
      take_signal(&s->pending, s->info, &s->rt_pending, sig, 1);
      release(&p->lock);
      proc_signal_unlock();
      if (rearm) boot_clock_rearm();
      continue;
    }
    int stop = action.handler == LINUX_SIG_DFL &&
               (STOP_SIGNALS & SIGNAL_BIT(sig));
    release(&p->lock);
    proc_signal_unlock();
    if (stop) linux_proc_stop(p, sig);
    return stop;
  }
}

static int
on_altstack(const struct linux_sigstack *stack, uint64 sp)
{
  return !(stack->flags & SS_AUTODISARM) &&
         sp > stack->sp && sp - stack->sp <= stack->size;
}

static int
set_altstack(struct linux_sigstack *stack, struct linux_sigstack next, uint64 sp)
{
  if (on_altstack(stack, sp))
    return -1;
  uint mode = next.flags & ~SS_AUTODISARM;
  if (mode != 0 && mode != SS_ONSTACK && mode != SS_DISABLE)
    return -22;
  if (mode == SS_DISABLE) {
    next.sp = next.size = 0;
  } else if (next.size < MINSIGSTKSZ) {
    return -12;
  }
  next.padding = 0;
  *stack = next;
  return 0;
}

uint64
sys_linux_sigaltstack(void)
{
  struct proc *p = myproc();
  uint64 in, out;
  argaddr(0, &in);
  argaddr(1, &out);
  struct linux_sigstack old, next;
  if (in && read_user(p, &next, in, sizeof(next)) < 0)
    return -14;
  uint64 sp = p->trapframe->sp;
  acquire(&p->lock);
  old = p->signals.altstack;
  int error = in ? set_altstack(&p->signals.altstack, next, sp) : 0;
  release(&p->lock);
  if (error)
    return error;
  uint flags = old.size ? (on_altstack(&old, sp) ? SS_ONSTACK : 0) : SS_DISABLE;
  old.flags = (old.flags & SS_AUTODISARM) | flags;
  if (out && write_user(p, out, &old, sizeof(old)) < 0)
    return -14;
  return 0;
}

// The user frame is aligned by the caller. Never hold a borrowed
// user alias across a fault, a sleep, or re-enabling interrupts.
static int
write_frame(struct proc *p, uint64 sp, int sig, struct linux_signal_info *info,
            struct linux_sigstack altstack, uint64 old_mask)
{
  struct signal_frame staged;
  struct signal_frame *frame = 0;
  int enabled = 0;
  if (boot_info.cpu_count == 1 && user_range(sp, sizeof(*frame)) &&
      sizeof(*frame) <= PGSIZE - sp % PGSIZE) {
    enabled = arch_irq_save();
    frame = (void *)vm_resident_span_irqoff(p->mm->root, sp, sizeof(*frame), 1);
    if (!frame && enabled) intr_on();
  }
  if (!frame) frame = &staged;
  // save_machine overwrites every GPR after register zero and every FP
  // register. Clear the complement, including all padding in the wire ABI.
  const uint gpr = OFFSET(struct signal_frame, context.machine.regs[1]);
  const uint after_gpr = gpr + 31 * sizeof(uint64);
#if defined(__riscv)
  const uint fp = OFFSET(struct signal_frame, context.machine.fp.regs);
#else
  const uint fp = OFFSET(struct signal_frame, fp.regs);
#endif
  const uint after_fp = fp + sizeof(p->trapframe->fregs);
  memset(frame, 0, gpr);
  memset((char *)frame + after_gpr, 0, fp - after_gpr);
  memset((char *)frame + after_fp, 0, sizeof(*frame) - after_fp);
  save_info(&frame->info, sig, info);
  frame->context.stack = altstack;
  frame->context.mask[0] = old_mask;
  save_machine(frame, p->trapframe);
  if (frame == &staged)
    return write_user(p, sp, frame, sizeof(*frame));
  p->mm->copy_seq++;
  if (enabled) intr_on();
  return 0;
}

static void
linux_signal_deliver(struct proc *p)
{
  for (;;) {
    // Serialize shared-disposition selection/RESETHAND with action updates
    // and their cross-task pending discard. No user copy spans this guard.
    proc_signal_lock();
    acquire(&p->lock);
    if (p->killed) {
      release(&p->lock);
      proc_signal_unlock();
      kexit(-1);
    }
    if (p->exec_interrupt) {
      release(&p->lock);
      proc_signal_unlock();
      // The request may arrive after the caller's first checkpoint. Resolve
      // delivery/restart again after a recoverable pause; returning here could
      // leave ERESTARTSYS/NOHAND unresolved after the caller's second park.
      proc_user_checkpoint();
      continue;
    }
    struct linux_signals *s = &p->signals;
    int rearm = 0;
    int sig = claim_pending_locked(p, ~s->blocked, &rearm, 0);
    if (!sig) {
      // Resolve a no-handler restart before restoring the saved mask. A
      // signal newly unblocked by that restoration must save the rewound PC,
      // so returning from its handler still re-enters the suspended syscall.
      syscall_restart(p, 0);
      if (s->restore_mask) {
        s->blocked = s->saved_mask;
        s->restore_mask = 0;
        release(&p->lock);
        proc_signal_unlock();
        continue;
      }
      release(&p->lock);
      proc_signal_unlock();
      return;
    }
    // The task lock masks IRQs, pinning even a shared sighand on UP.
    struct linux_sigaction action = boot_info.cpu_count == 1
      ? s->sighand->action[sig - 1] : linux_signal_disposition(p, sig);
    if (ignored_handler(action.handler, sig)) {
      take_signal(&s->pending, s->info, &s->rt_pending, sig, 1);
      release(&p->lock);
      proc_signal_unlock();
      if (rearm) boot_clock_rearm();
      continue;
    }
    if (action.handler == LINUX_SIG_DFL && (STOP_SIGNALS & SIGNAL_BIT(sig))) {
      // stop 服务在 wait_lock -> p.lock 下复核并消费该位，避免与 CONT 丢唤醒。
      release(&p->lock);
      proc_signal_unlock();
      linux_proc_stop(p, sig);
      continue;
    }
    struct linux_signal_info info = take_signal(&s->pending, s->info, &s->rt_pending, sig, 1);
    if (action.handler == LINUX_SIG_DFL) {
      release(&p->lock);
      proc_signal_unlock();
      signal_die(p, sig);
    }
    uint64 old_mask = s->restore_mask ? s->saved_mask : s->blocked;
    struct linux_sigstack altstack = s->altstack;
    syscall_restart(p, &action);
    if (action.flags & LINUX_SA_RESETHAND) {
      acquire(&s->sighand->lock);
      s->sighand->action[sig - 1].handler = LINUX_SIG_DFL;
      release(&s->sighand->lock);
    }
    release(&p->lock);
    proc_signal_unlock();
    if (rearm) boot_clock_rearm();
    linux_posix_timer_dequeued(p->group, &info);

    uint64 restorer = (action.flags & LINUX_SA_RESTORER) ? action.restorer : SIGTRAMP + RESTORER_OFFSET;
    uint64 top = p->trapframe->sp;
    int on_stack = on_altstack(&altstack, top);
    int enter_stack = (action.flags & LINUX_SA_ONSTACK) && altstack.size && !on_stack;
    if (enter_stack) {
      if (altstack.sp >= SIGNAL_USER_TOP || altstack.size > SIGNAL_USER_TOP - altstack.sp)
        signal_die(p, LINUX_SIGSEGV);
      top = altstack.sp + altstack.size;
    }
    if (!user_pc(p, action.handler) || !user_pc(p, restorer) ||
        top < sizeof(struct signal_frame) || top > SIGNAL_USER_TOP)
      signal_die(p, LINUX_SIGSEGV);
    uint64 sp = (top - sizeof(struct signal_frame)) & ~15UL;
    if ((on_stack || enter_stack) && sp < altstack.sp)
      signal_die(p, LINUX_SIGSEGV);
    if (write_frame(p, sp, sig, &info, altstack, old_mask) < 0)
      signal_die(p, LINUX_SIGSEGV);

    acquire(&p->lock);
    if (altstack.flags & SS_AUTODISARM)
      s->altstack = (struct linux_sigstack){.flags = SS_DISABLE};
    s->blocked = clean_mask(s->blocked | action.mask |
                  ((action.flags & LINUX_SA_NODEFER) ? 0 : SIGNAL_BIT(sig)));
    s->restore_mask = 0;
    s->mask_active = 0;
    release(&p->lock);
    p->trapframe->epc = action.handler;
    p->trapframe->sp = sp;
    p->trapframe->ra = restorer;
    p->trapframe->a0 = sig;
    p->trapframe->a1 = sp + OFFSET(struct signal_frame, info);
    p->trapframe->a2 = sp + OFFSET(struct signal_frame, context);
    return;
  }
}

// On UP, masked IRQs pin both the group phase and the current task.
// Keep lifecycle work on the ordinary checkpoint path. A pending signal
// still uses full delivery and may itself introduce new lifecycle work.
static int
checkpoint_clear(struct proc *p)
{
  return p->group->phase == GROUP_RUNNING && !p->group->stop_requested &&
         !p->killed && !p->exec_die && !p->exec_parked &&
         !p->exec_interrupt && !p->exec_restore_stopped;
}

void
linux_prepare_user_return(struct proc *p)
{
  if (boot_info.cpu_count == 1) {
    int enabled = arch_irq_save();
    if (checkpoint_clear(p)) {
      if (!p->signals.restore_mask &&
          !((p->signals.pending | p->group->pending) & ~p->signals.blocked)) {
        syscall_restart(p, 0);
        return;
      }
      if (enabled) intr_on();
      linux_signal_deliver(p);
      int active = arch_irq_save();
      if (checkpoint_clear(p)) return;
      if (active) intr_on();
      proc_user_checkpoint();
      intr_off();
      return;
    }
    if (enabled) intr_on();
  }
  proc_user_checkpoint();
  linux_signal_deliver(p);
  proc_user_checkpoint();
  intr_off();
}

uint64
sys_linux_rt_sigreturn(void)
{
  struct proc *p = myproc();
  struct signal_frame staged, *frame = 0;
  uint64 sp = p->trapframe->sp;
  if ((sp & 15) || sp >= SIGNAL_USER_TOP || sizeof(staged) > SIGNAL_USER_TOP - sp)
    signal_die(p, LINUX_SIGSEGV);

  // Match write_frame: on UP a resident frame can be validated and
  // restored in place. Do not retain an alias over a sleep or IRQ.
  int enabled = 0;
  if (boot_info.cpu_count == 1 && sizeof(staged) <= PGSIZE - sp % PGSIZE) {
    enabled = arch_irq_save();
    frame = (void *)vm_resident_span_irqoff(p->mm->root, sp, sizeof(staged), 0);
    if (!frame && enabled) intr_on();
  }
  if (!frame) {
    frame = &staged;
    if (read_user(p, frame, sp, sizeof(staged)) < 0)
      signal_die(p, LINUX_SIGSEGV);
  }
  if (!valid_machine(p, frame)) {
    if (frame != &staged && enabled) intr_on();
    signal_die(p, LINUX_SIGSEGV);
  }
  restore_machine(p->trapframe, frame);
  struct linux_sigstack stack = frame->context.stack;
  uint64 mask = frame->context.mask[0];
  // A direct frame still holds UP interrupt exclusion. Finish restoring
  // the mask and stack before making the restored registers observable.
  if (frame == &staged) acquire(&p->lock);
  // The Linux sigreturn ABI ignores altstack state errors in a readable frame.
  set_altstack(&p->signals.altstack, stack, p->trapframe->sp);
  p->signals.blocked = clean_mask(mask);
  p->signals.mask_active = p->signals.restore_mask = 0;
  p->signals.syscall_active = 0;
  if (frame == &staged) release(&p->lock);
  else if (enabled) intr_on();
#if !defined(__riscv)
  // 不能把用户构造的已使能 FP cause 带入内核返回汇编；按 Linux 语义送 SIGFPE。
  uint64 causes = p->trapframe->fcsr & ((p->trapframe->fcsr & 0x1f) << 24);
  if (causes) {
    p->trapframe->fcsr &= ~causes;
    linux_signal_force(p, 8, 128, 0); // SI_KERNEL
  }
#endif
  // 分派器随后写入同一个 a0；不能返回固定 0 覆盖被中断程序的寄存器。
  return p->trapframe->a0;
}

struct signal_action24 { uint64 handler, flags, mask; };
struct signal_action32 { uint64 handler, flags, restorer, mask; };
_Static_assert(sizeof(struct signal_action24) == 24, "standard sigaction wire size");
_Static_assert(sizeof(struct signal_action32) == 32, "legacy RV sigaction wire size");

static int
decode_action_flags(uint64 raw, uint64 *flags, int *legacy)
{
  // User sa_flags may have a sign-extended SA_RESETHAND.
  if (raw >> 32 && raw != (uint64)(long)(int)(uint32)raw) return -22;
  *flags = (uint32)raw & ~LINUX_SA_INTERRUPT;
  uint64 allowed = LINUX_SA_NOCLDSTOP | LINUX_SA_NOCLDWAIT | LINUX_SA_SIGINFO |
                   LINUX_SA_ONSTACK | LINUX_SA_RESTART | LINUX_SA_NODEFER | LINUX_SA_RESETHAND;
#if defined(__riscv)
  allowed |= LINUX_SA_RESTORER;
#endif
  *legacy = (*flags & LINUX_SA_RESTORER) != 0;
  return (*flags & ~allowed) ? -22 : 0;
}

static uint64
update_mask(int how, uint64 old, uint64 bits)
{
  if (how == 0) bits |= old;
  else if (how == 1) bits = old & ~bits;
  return clean_mask(bits);
}

// IRQs remain masked on the sole CPU through validation and commit.
// Consume all input before writing the old value, including aliased
// pointers. No shared state or user byte changes on a fallback.
int
linux_signal_user_ready(struct proc *p)
{
  struct trapframe *tf = p->trapframe;
  struct linux_signals *s = &p->signals;
  int arg = (int)tf->a0;
  uint64 in = tf->a1, out = tf->a2;
  if (tf->a3 != 8 || s->pending || p->group->pending || s->mask_active ||
      p->wait_restart.active || p->wait_restart.buffer)
    return -1;
  if (tf->a7 == LINUX_SYS_rt_sigprocmask) {
    uint64 bits = 0;
    if (in) {
      if ((uint)arg > 2 || !user_range(in, sizeof(bits))) return -1;
      char *src = vm_resident_span_irqoff(p->mm->root, in, sizeof(bits), 0);
      if (!src) return -1;
      memmove(&bits, src, sizeof(bits));
    }
    if (out) {
      if (!user_range(out, sizeof(bits))) return -1;
      char *dst = vm_resident_span_irqoff(p->mm->root, out, sizeof(bits), 1);
      if (!dst) return -1;
      memmove(dst, &s->blocked, sizeof(bits));
      p->mm->copy_seq++;
    }
    if (in) s->blocked = update_mask(arg, s->blocked, bits);
    return 0;
  }
  // Ignored dispositions and child reaping require full dispatch.
  if (tf->a7 != LINUX_SYS_rt_sigaction || arg < 1 || arg > LINUX_NSIG ||
      arg == LINUX_SIGCHLD || arg == LINUX_SIGKILL || arg == LINUX_SIGSTOP ||
      !in || !user_range(in, sizeof(struct signal_action24))) return -1;
  struct signal_action24 wire;
  char *src = vm_resident_span_irqoff(p->mm->root, in, sizeof(wire), 0);
  if (!src) return -1;
  memmove(&wire, src, sizeof(wire));
  struct linux_sigaction action = { .handler = wire.handler, .mask = clean_mask(wire.mask) };
  int legacy;
  if (wire.handler <= LINUX_SIG_IGN ||
      decode_action_flags(wire.flags, &action.flags, &legacy))
    return -1;
  uint bytes = sizeof(wire);
  if (legacy) {
    // The first three words include the restorer instead of the mask.
    // Validate the final word separately but never span a user page here.
    bytes = sizeof(struct signal_action32);
    if (bytes > PGSIZE - in % PGSIZE || !user_range(in, bytes)) return -1;
    action.restorer = wire.mask;
    if (!user_pc(p, action.restorer)) return -1;
    uint64 mask;
    memmove(&mask, src + sizeof(wire), sizeof(mask));
    action.mask = clean_mask(mask);
  }
  struct linux_sigaction *slot = &s->sighand->action[arg - 1];
  if (out) {
    if (!user_range(out, bytes)) return -1;
    char *dst = vm_resident_span_irqoff(p->mm->root, out, bytes, 1);
    if (!dst) return -1;
    if (legacy) {
      struct signal_action32 old = {slot->handler, slot->flags, slot->restorer, slot->mask};
      memmove(dst, &old, sizeof(old));
    } else {
      struct signal_action24 old = {slot->handler, slot->flags, slot->mask};
      memmove(dst, &old, sizeof(old));
    }
    p->mm->copy_seq++;
  }
  if (legacy) s->legacy32 = 1;
  *slot = action;
  return 0;
}

uint64
sys_linux_rt_sigaction(void)
{
  int sig;
  uint64 newaddr, oldaddr, size;
  argint(0, &sig); argaddr(1, &newaddr); argaddr(2, &oldaddr); argaddr(3, &size);
  if (sig < 1 || sig > LINUX_NSIG || size != 8 ||
      (newaddr && (sig == LINUX_SIGKILL || sig == LINUX_SIGSTOP)))
    return -22;
  struct proc *p = myproc();
  struct linux_sigaction action = {0}, old;
  int legacy = 0;
  if (newaddr) {
    uint64 prefix[2];
    if (read_user(p, prefix, newaddr, sizeof(prefix)) < 0)
      return -14;
    action.handler = prefix[0];
    if (decode_action_flags(prefix[1], &action.flags, &legacy)) return -22;
    if (legacy) {
      struct signal_action32 wire;
      if (read_user(p, &wire, newaddr, sizeof(wire)) < 0)
        return -14;
      action.restorer = wire.restorer;
      action.mask = clean_mask(wire.mask);
      if (action.handler > LINUX_SIG_IGN && !user_pc(p, action.restorer))
        return -22;
    } else {
      struct signal_action24 wire;
      if (read_user(p, &wire, newaddr, sizeof(wire)) < 0)
        return -14;
      action.mask = clean_mask(wire.mask);
    }
  }
  // Serialize the old result, disposition update and this group's pending
  // discard. Shared dispositions do not merge independent groups' pending.
  // User copies take only PT locks.
  proc_signal_lock();
  acquire(&p->lock);
  old = linux_signal_disposition(p, sig);
  int oldlegacy = newaddr ? legacy : p->signals.legacy32;
  release(&p->lock);
  if (oldaddr) {
    int error;
    if (oldlegacy) {
      struct signal_action32 wire = { old.handler, old.flags, old.restorer, old.mask };
      error = write_user(p, oldaddr, &wire, sizeof(wire));
    } else {
      struct signal_action24 wire = { old.handler, old.flags, old.mask };
      error = write_user(p, oldaddr, &wire, sizeof(wire));
    }
    if (error < 0) {
      proc_signal_unlock();
      return -14;
    }
  }
  if (newaddr) {
    acquire(&p->lock);
    acquire(&p->signals.sighand->lock);
    p->signals.sighand->action[sig - 1] = action;
    release(&p->signals.sighand->lock);
    if (legacy)
      p->signals.legacy32 = 1;
    int discard = ignored_handler(action.handler, sig);
    release(&p->lock);
    if(discard)proc_signal_discard_locked(p->group,SIGNAL_BIT(sig));
    if (sig == LINUX_SIGCHLD &&
        (action.handler == LINUX_SIG_IGN || (action.flags & LINUX_SA_NOCLDWAIT)))
      linux_reap_ignored_children_locked(p);
  }
  proc_signal_unlock();
  return 0;
}

uint64
sys_linux_rt_sigprocmask(void)
{
  int how;
  uint64 newaddr, oldaddr, size, mask = 0, old;
  argint(0, &how); argaddr(1, &newaddr); argaddr(2, &oldaddr); argaddr(3, &size);
  if (size != 8 || (newaddr && (how < 0 || how > 2)))
    return -22;
  struct proc *p = myproc();
  if (newaddr && read_user(p, &mask, newaddr, sizeof(mask)) < 0)
    return -14;
  acquire(&p->lock);
  old = p->signals.blocked;
  release(&p->lock);
  if (oldaddr && write_user(p, oldaddr, &old, sizeof(old)) < 0)
    return -14;
  if (newaddr) {
    acquire(&p->lock);
    p->signals.blocked = update_mask(how, p->signals.blocked, mask);
    release(&p->lock);
  }
  return 0;
}

uint64
sys_linux_rt_sigpending(void)
{
  uint64 addr, size, mask;
  argaddr(0, &addr); argaddr(1, &size);
  if (size > 8)
    return -22;
  if (!size)
    return 0;
  struct proc *p = myproc();
  acquire(&p->lock);
  acquire(&p->group->sig_lock);
  mask = (p->signals.pending | p->group->pending) & p->signals.blocked;
  release(&p->group->sig_lock);
  release(&p->lock);
  return write_user(p, addr, &mask, size) < 0 ? -14 : 0;
}

uint64
sys_linux_rt_sigsuspend(void)
{
  uint64 addr, size;
  argaddr(0, &addr); argaddr(1, &size);
  // Unlike ppoll's optional mask, sigsuspend requires an eight-byte sigset.
  if (size != 8)
    return -22;
  if (!addr)
    return -14;
  struct proc *p = myproc();
  struct linux_wait_restart *wait=&p->wait_restart;
  if(wait->active && wait->nr!=LINUX_SYS_rt_sigsuspend)
    panic("sigsuspend restart owner");
  if(!wait->active) {
    int error = linux_signal_mask_begin(p, addr, size);
    if (error < 0) return error;
    wait->active=1;wait->nr=LINUX_SYS_rt_sigsuspend;wait->mask_installed=1;
  }
  // Registration and pending checks share p.lock with signal enqueue. A
  // signal between registration and sleep clears chan, preventing lost wake.
  // Blocked/ignored signals and unrelated wakeups do not complete this call.
  for(;;) {
    int error=sleep_prepare_interruptible(&p->signals);
    if(error==-LINUX_EQUIESCE)return error;
    if(error)break;
    sleep();
  }
  linux_signal_mask_end(p, 1);
  wait->mask_installed=0;
  return -LINUX_ERESTARTNOHAND;
}

static int
decode_queued_signal(const struct signal_info *wire, int self,
                     struct linux_signal_info *info)
{
  if ((wire->code >= 0 || wire->code == LINUX_SI_TKILL) && !self) return -1;
  // Queue and sender layouts are supported here. Timer, poll, and positive
  // kernel codes have different payloads.
  if (wire->code > 0 || wire->code == LINUX_SI_TIMER || wire->code == -5 ||
      (wire->code < -7 && wire->code != -60)) return -95;
  *info = (struct linux_signal_info){
    .sender = wire->data.queued.pid,
    .code = wire->code,
    .error = wire->error,
    .uid = wire->data.queued.uid,
    .value = wire->data.queued.value,
  };
  return 0;
}

uint64
sys_linux_rt_sigqueueinfo(void)
{
  int tid, sig;
  uint64 address;
  argint(0, &tid);
  argint(1, &sig);
  argaddr(2, &address);
  struct proc *p = myproc();
  struct signal_info wire;
  if (read_user(p, &wire, address, SIGNAL_INFO_PREFIX) < 0) return -14;
  struct linux_signal_info info;
  int result = decode_queued_signal(&wire, tid == proc_tid(p), &info);
  return result ? result : proc_signal_queue_info(tid, sig, &info);
}

uint64
sys_linux_pidfd_send_signal(void)
{
  int fd, sig, flags;
  uint64 address;
  argint(0, &fd);
  argint(1, &sig);
  argaddr(2, &address);
  argint(3, &flags);
  if (flags) return -22;

  struct proc *p = myproc();
  struct file *file = proc_fdget(p, fd);
  if (!file) return -9;
  struct task_group *target = file->pidfd_group;
  int result = target ? 0 : -9;
  struct linux_signal_info info = {.sender = proc_tgid(p), .uid = p->uids.real};
  if (target && address) {
    struct signal_info wire;
    if (read_user(p, &wire, address, SIGNAL_INFO_PREFIX) < 0) result = -14;
    else if (sig != wire.signo) result = -22;
    else result = decode_queued_signal(&wire, proc_tid(p) == target->tgid, &info);
  }
  if (!result) result = proc_signal_pidfd(target, sig, &info);
  fileclose(file);
  return result;
}

uint64
sys_linux_kill(void)
{
  int pid, sig;
  argint(0, &pid); argint(1, &sig);
  if (sig < 0 || sig > LINUX_NSIG)
    return -22;
  return linux_kill(pid, sig);
}

uint64
sys_linux_tkill(void)
{
  int tid, sig;
  argint(0, &tid); argint(1, &sig);
  if (tid <= 0 || sig < 0 || sig > LINUX_NSIG) return -22;
  return linux_tkill(0, tid, sig);
}

uint64
sys_linux_tgkill(void)
{
  int tgid, tid, sig;
  argint(0, &tgid); argint(1, &tid); argint(2, &sig);
  if (tgid <= 0 || tid <= 0 || sig < 0 || sig > LINUX_NSIG) return -22;
  return linux_tkill(tgid, tid, sig);
}
