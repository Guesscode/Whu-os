#include "types.h"
#include "arch.h"
#include "boot/boot.h"
#include "defs.h"
#include "param.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "proc.h"
#include "fs.h"
#include "file.h"
#include "linux_poll.h"
#include "linux_socket.h"
#include "linux_signal.h"
#include "syscall.h"

struct linux_pollfd {
  int fd;
  short events, revents;
};

struct poll_time {
  long sec, nsec;
};

typedef uint64 poll_word __attribute__((__may_alias__));

struct poll_sleeper {
  struct proc *proc;
  struct poll_sleeper *next;
};

static struct {
  struct spinlock lock;
  uint64 generation;
  struct poll_sleeper *sleepers;
} poll_events;

void
linux_poll_init(void)
{
  initlock(&poll_events.lock, "poll readiness");
}

void
linux_poll_notify(void)
{
  // When this is the only CPU and the caller has masked interrupts,
  // no other task can add a waiter or publish another event here.
  // A suspended scanner still needs the generation change on resumption.
  if (boot_info.cpu_count == 1 && !intr_get() && !poll_events.sleepers) {
    uint64 seq = __atomic_load_n(&poll_events.generation, __ATOMIC_RELAXED);
    __atomic_store_n(&poll_events.generation, seq + 1, __ATOMIC_RELEASE);
    return;
  }
  acquire(&poll_events.lock);
  // Scanners sample the generation before their locked registration.
  uint64 generation = __atomic_load_n(&poll_events.generation, __ATOMIC_RELAXED);
  __atomic_store_n(&poll_events.generation, generation + 1, __ATOMIC_RELEASE);
  // A registered wait ends at the first broadcast. A woken scanner
  // rechecks all descriptors and takes a fresh generation before it
  // can register again. Do not traverse the same runnable tasks on
  // every event while they are waiting to be dispatched.
  while (poll_events.sleepers) {
    struct poll_sleeper *waiter = poll_events.sleepers;
    poll_events.sleepers = waiter->next;
    proc_wake_on(waiter->proc, &poll_events);
    waiter->proc = 0; // Detached under the lock, before the stack can unwind.
  }
  release(&poll_events.lock);
}

struct poll_generation
linux_poll_sample(struct proc *p)
{
  return (struct poll_generation){
    __atomic_load_n(&poll_events.generation, __ATOMIC_ACQUIRE),
    __atomic_load_n(&p->group->signal_generation, __ATOMIC_ACQUIRE)
  };
}

// File readiness can change while walking descriptors. A masked signal wakes
// its own target directly, so check its generation again after registering.
int
linux_poll_wait(struct proc *p, struct poll_generation before, uint64 deadline)
{
  struct poll_sleeper waiter = {.proc = p};
  struct clock_waiter clock;
  acquire(&poll_events.lock);
  if (before.events != __atomic_load_n(&poll_events.generation, __ATOMIC_RELAXED)) {
    release(&poll_events.lock);
    return 0;
  }
  int error = deadline ? boot_clock_wait_prepare(&clock, deadline, &poll_events) :
                         sleep_prepare_interruptible(&poll_events);
  if (error) {
    release(&poll_events.lock);
    return error < 0 ? error : 0;
  }
  // With IRQs masked, sample the periodic deadline on the only CPU.
  // Its timer interrupt will process registered waiters and rearm for
  // the next deadline. A later poll timeout cannot advance that interrupt.
  int rearm = deadline && (boot_info.cpu_count != 1 || deadline < timer_next_deadline());
  waiter.next = poll_events.sleepers;
  poll_events.sleepers = &waiter;
  release(&poll_events.lock);
  if (before.signals != __atomic_load_n(&p->group->signal_generation, __ATOMIC_ACQUIRE))
    proc_wake_on(p, &poll_events);
  if (rearm) boot_clock_rearm();
  sleep();
  if (deadline) boot_clock_wait_cancel(&clock);
  acquire(&poll_events.lock);
  if (waiter.proc) {
    // A signal, timeout or internal interruption won the race.
    struct poll_sleeper **link = &poll_events.sleepers;
    while (*link != &waiter) link = &(*link)->next;
    *link = waiter.next;
  }
  release(&poll_events.lock);
  return 0;
}

#define SELECT_WORDS ((NOFILE + 63) / 64)
struct select_bits {
  uint64 input[3][SELECT_WORDS];
  uint64 output[3][SELECT_WORDS];
};
_Static_assert(sizeof(struct select_bits) <= PGSIZE, "select sets fit one scratch page");

_Static_assert(sizeof(struct linux_pollfd) == 8, "Linux pollfd size");
_Static_assert(__builtin_offsetof(struct linux_pollfd, revents) == 6,
               "Linux pollfd revents offset");
_Static_assert(sizeof(struct poll_time) == 16, "Linux timespec64 size");
_Static_assert(NOFILE * sizeof(struct linux_pollfd) <= PGSIZE,
               "poll descriptors fit in one scratch page");

// Compare elapsed hardware time without multiplying a user-supplied seconds
// count into nanoseconds. Rounding the elapsed fraction down prevents an
// expiry before the requested duration, even between scheduler ticks.
static int
poll_time_left(uint64 start, const struct poll_time *requested,
               struct poll_time *left)
{
  uint64 elapsed = r_time() - start, hz = clock_frequency();
  uint64 sec = elapsed / hz;
  uint64 nsec = clock_ticks_to_ns(elapsed % hz);
  if (sec > (uint64)requested->sec ||
      (sec == (uint64)requested->sec && nsec >= (uint64)requested->nsec)) {
    left->sec = left->nsec = 0;
    return 0;
  }
  left->sec = requested->sec - sec;
  left->nsec = requested->nsec - (long)nsec;
  if (left->nsec < 0) {
    left->sec--;
    left->nsec += 1000000000L;
  }
  return 1;
}

static int
fd_events(struct proc *p, int fd, int select)
{
  int events = linux_socket_fd_events(p, fd);
  if (events >= 0) return events;
  struct file *f = select ? proc_fdget_any(p, fd) : proc_fdget(p, fd);
  if (!f) return LINUX_POLLNVAL;
  // A valid path-only slot satisfies all requested select sets. In ppoll the
  // ordinary fd lookup has already rejected it.
  events = f->path_only ? LINUX_POLLIN | LINUX_POLLOUT | LINUX_POLLPRI : filepoll(f);
  fileclose(f);
  return events;
}

static int
poll_scan(struct proc *p, struct linux_pollfd *fds, uint nfds)
{
  int ready = 0;
  for (uint i = 0; i < nfds; i++) {
    int fd = fds[i].fd;
    fds[i].revents = 0;
    if (fd < 0) continue;
    int mask = (ushort)fds[i].events | LINUX_POLLERR | LINUX_POLLHUP | LINUX_POLLNVAL;
    fds[i].revents = fd_events(p, fd, 0) & mask;
    if (fds[i].revents) ready++;
  }
  return ready;
}

// Both targets can count a word without a libgcc popcount helper.
static inline uint
ready_count(uint64 bits)
{
  bits -= (bits >> 1) & 0x5555555555555555UL;
  bits = (bits & 0x3333333333333333UL) + ((bits >> 2) & 0x3333333333333333UL);
  bits = (bits + (bits >> 4)) & 0x0f0f0f0f0f0f0f0fUL;
  return (bits * 0x0101010101010101UL) >> 56;
}

// A descriptor installed in a locked table pins its file type. Classify
// ordinary files lazily and reuse the result until close or replacement.
// Path-only handles need exceptional readiness. Dynamic sources still
// use the event scan, including when mixed with ordinary files.
static int
select_static_scan(struct proc *p, struct select_bits *sets, uint nfds)
{
  struct files_context *files = p->files;
  int ready = 0;
  acquire(&files->lock);
  for (uint base = 0; base < nfds; base += 64) {
    uint slot = base / 64;
    uint64 mask = nfds - base >= 64 ? ~0UL : (1UL << (nfds - base)) - 1;
    uint64 reads = sets->input[0][slot] & mask;
    uint64 writes = sets->input[1][slot] & mask;
    uint64 excepts = sets->input[2][slot] & mask;
    uint64 pending = (reads | writes | excepts) & ~files->always_ready[slot];
    uint64 paths = 0;
    for (uint fd = base; pending; fd++, pending >>= 1) {
      if (!(pending & 1)) continue;
      struct file *f = files->ofile[fd];
      if (f && f->path_only)
        paths |= 1UL << (fd - base);
      else if (f && (f->type == FD_INODE || f->type == FD_EXT4 ||
                     f->type == FD_PROC || f->type == FD_FAT || f->type == FD_EXT4_RW))
        files->always_ready[slot] |= 1UL << (fd - base);
      else {
        release(&files->lock);
        return -1;
      }
    }
    sets->output[0][slot] = reads;
    sets->output[1][slot] = writes;
    sets->output[2][slot] = excepts & paths;
    ready += ready_count(reads) + ready_count(writes) + ready_count(excepts & paths);
  }
  release(&files->lock);
  return ready;
}

static int
select_scan(struct proc *p, struct select_bits *sets, uint nfds, int sockets_irqoff)
{
  if (!sockets_irqoff && nfds > 64) {
    int ready = select_static_scan(p, sets, nfds);
    if (ready >= 0) return ready;
  }
  int ready = 0;
  for (uint base = 0; base < nfds; base += 64) {
    uint slot = base / 64;
    uint64 reads = sets->input[0][slot], writes = sets->input[1][slot];
    uint64 excepts = sets->input[2][slot], pending = reads | writes | excepts;
    uint64 readable = 0, writable = 0, exceptional = 0;
    for (uint fd = base; pending && fd < nfds; fd++, pending >>= 1) {
      if (!(pending & 1)) continue;
      int events = sockets_irqoff ? linux_socket_fd_events_irqoff(p, fd) : fd_events(p, fd, 1);
      if (events < 0 || (events & LINUX_POLLNVAL)) return -9;
      uint64 bit = 1UL << (fd - base);
      if ((reads & bit) && (events & (LINUX_POLLIN | LINUX_POLLRDNORM | LINUX_POLLRDBAND |
                                      LINUX_POLLHUP | LINUX_POLLERR))) {
        readable |= bit;
        ready++;
      }
      if ((writes & bit) && (events & (LINUX_POLLOUT | LINUX_POLLWRNORM | LINUX_POLLWRBAND |
                                       LINUX_POLLERR))) {
        writable |= bit;
        ready++;
      }
      if ((excepts & bit) && (events & LINUX_POLLPRI)) {
        exceptional |= bit;
        ready++;
      }
    }
    sets->output[0][slot] = readable;
    sets->output[1][slot] = writable;
    sets->output[2][slot] = exceptional;
  }
  return ready;
}

// A nonzero relative timeout has one deadline across readiness rescans
// and internal syscall restarts. Zero is reserved for untimed sleeps.
static uint64
poll_deadline(uint64 start, const struct poll_time *requested)
{
  uint64 ticks = clock_ns_to_ticks(requested->nsec);
  uint64 room = ~0UL - start, hz = clock_frequency();
  if (ticks > room || (uint64)requested->sec > (room - ticks) / hz) return ~0UL;
  return start + requested->sec * hz + ticks;
}

static uint64
poll_wait(uint64 address,uint64 count,uint64 timeaddr,uint64 maskaddr,uint64 masksize,
          const uint64 *setaddr)
{
  // Check the complete register value before narrowing or multiplying.
  if (count > NOFILE) return -22;
  uint64 bytes = setaddr ? ((count + 63) / 64) * sizeof(uint64) :
                          count * sizeof(struct linux_pollfd);
  if (!setaddr && bytes && address > ~0UL - bytes) return -14;
  if (setaddr && bytes)
    for (int i = 0; i < 3; i++)
      if (setaddr[i] && setaddr[i] > ~0UL - bytes) return -14;

  struct proc *p = myproc();
  struct linux_wait_restart *saved = &p->wait_restart;
  if (saved->active && saved->nr != (int)p->trapframe->a7)
    panic("poll restart owner");
  struct poll_time requested = {0}, left;
  uint64 start;
  int result = 0;
  struct linux_pollfd *fds;
  struct select_bits initial_sets;
  void *buffer = saved->buffer;
  if (!saved->active) {
    if (timeaddr) {
      if (timeaddr > ~0UL - sizeof(requested) ||
          copyin(p->mm->root, p->mm->sz, (char *)&requested, timeaddr,
                 sizeof(requested)) < 0) return -14;
      if (requested.sec < 0 || requested.nsec < 0 ||
          requested.nsec >= 1000000000L) return -22;
    }
    start = r_time();
    result = linux_signal_mask_begin(p, maskaddr, masksize);
    if (result < 0) return result;
    saved->active = 1;
    saved->nr = p->trapframe->a7;
    saved->start = start;
    saved->sec = requested.sec;
    saved->nsec = requested.nsec;
    saved->timed = timeaddr != 0;
    saved->mask_installed = 1;
    if (bytes) {
      if (setaddr) {
        // Ready descriptors can complete in a single scan. Keep the initial
        // snapshot on this stack until a wait or internal restart is possible.
        buffer = &initial_sets;
        memset(&initial_sets, 0, sizeof(initial_sets));
        for (int i = 0; i < 3; i++)
          if (setaddr[i] && copyin(p->mm->root, p->mm->sz, (char *)initial_sets.input[i],
                                  setaddr[i], bytes) < 0) {
            result = -14;
            goto out;
          }
      } else {
        buffer = saved->buffer = kalloc();
        if (!buffer) { result = -12; goto out; }
        if (copyin(p->mm->root, p->mm->sz, buffer, address, bytes) < 0) {
          result = -14;
          goto out;
        }
      }
    }
  }
  start = saved->start;
  requested = (struct poll_time){saved->sec, saved->nsec};
  fds = buffer;
  uint64 deadline = timeaddr && (requested.sec || requested.nsec) ?
                    poll_deadline(start, &requested) : 0;
  for (;;) {
    struct poll_generation before = linux_poll_sample(p);
    result = setaddr ? select_scan(p, buffer, (uint)count, 0) :
                       poll_scan(p, fds, (uint)count);
    if (result || (timeaddr && !poll_time_left(start, &requested, &left)))
      break;
    if (buffer == &initial_sets) {
      buffer = saved->buffer = kalloc();
      if (!buffer) { result = -12; goto out; }
      memmove(buffer, &initial_sets, sizeof(initial_sets));
    }
    result = linux_signal_wait_interrupt(p);
    if (result) {
      // A default STOP/ignored wake does not finish pselect. Classify it
      // through the existing signal wait path without losing this deadline
      // or restoring/re-reading the caller's temporary mask.
      if(result==-4 && p->trapframe->a7==LINUX_SYS_pselect6 && linux_signal_futex_stop(p))continue;
      break;
    }

    // With neither descriptors nor deadline only a signal/quiescence event
    // can complete this wait. Register on the task's signal channel, as
    // sigsuspend does, instead of making every tick render it runnable.
    if(!count && !timeaddr) {
      int error=sleep_prepare_interruptible(&p->signals);
      if(error<0){
        result=error;
        if(result==-4 && p->trapframe->a7==LINUX_SYS_pselect6 && linux_signal_futex_stop(p))continue;
        break;
      }
      sleep();continue;
    }

    if (timeaddr && !poll_time_left(start, &requested, &left)) break;
    int error = linux_poll_wait(p, before, deadline);
    if (error < 0) {
      result = error;
      if(result==-4 && p->trapframe->a7==LINUX_SYS_pselect6 && linux_signal_futex_stop(p))continue;
      break;
    }
  }

  // Preserve the copied input, temporary mask and deadline until an internal
  // exec/stop pause is resolved. The dispatcher retries after ABORT; exit
  // releases the saved page if COMMIT terminates this task.
  if (result == -LINUX_EQUIESCE) return result;

  // Preserve every input slot, including negative and duplicate descriptors.
  // Only revents is an output; a bad slot is POLLNVAL, a bad array is EFAULT.
  if (setaddr) {
    // Inputs were snapshotted before any write. Aliased sets therefore have
    // Linux's read/write/except copyout order; errors/EINTR leave them alone.
    struct select_bits *sets = buffer;
    if (result >= 0 && bytes)
      for (int i = 0; i < 3; i++)
        if (setaddr[i] && copyout(p->mm->root, p->mm->sz, setaddr[i],
                                 (char *)sets->output[i], bytes) < 0) {
          result = -14;
          break;
        }
  } else for (uint i = 0; i < count; i++) {
    uint64 dest = address + i * sizeof(*fds) +
                  __builtin_offsetof(struct linux_pollfd, revents);
    if (copyout(p->mm->root, p->mm->sz, dest, (char *)&fds[i].revents,
                sizeof(fds[i].revents)) < 0) {
      result = -14;
      break;
    }
  }

out:
  // linux_wait_reset owns the saved page on normal return and task exit.
  start = saved->start;
  requested = (struct poll_time){saved->sec, saved->nsec};
  // Raw Linux ppoll updates nonzero timeouts; libc hides that with a copy.
  // As in Linux poll_select_finish(), this special writeback may fail without
  // replacing the syscall result (for example, a read-only timeout object).
  if (timeaddr && (requested.sec || requested.nsec) && !(p->personality & LINUX_STICKY_TIMEOUTS)) {
    poll_time_left(start, &requested, &left);
    copyout(p->mm->root, p->mm->sz, timeaddr, (char *)&left, sizeof(left));
  }
  // EINTR retains the temporary mask until signal delivery selects a handler.
  // Real signals return EINTR regardless of SA_RESTART. Internal quiescence
  // has already returned above and never reaches userspace.
  if (saved->mask_installed) linux_signal_mask_end(p, result == -4);
  return result;
}

uint64 sys_linux_ppoll(void)
{
  uint64 address,count,timeaddr,maskaddr,masksize;
  argaddr(0,&address);argaddr(1,&count);argaddr(2,&timeaddr);
  argaddr(3,&maskaddr);argaddr(4,&masksize);
  return poll_wait(address,count,timeaddr,maskaddr,masksize,0);
}

// Probe a single socket word or a bounded set of static files while
// a single CPU has interrupts masked. Validate all input and output
// pages before publishing any result. Real waits use the full path.
static int
select_resident(struct proc *p, uint nfds, const uint64 addr[3], uint64 timeaddr)
{
  int enabled = arch_irq_save();
  int result = -1;
  uint bytes = ((nfds + 63) / 64) * sizeof(uint64);
  struct select_bits sets;
  char *user[3], *timeout = 0;
  struct poll_time requested = {0}, left;
  if (p->signals.mask_active || p->signals.restore_mask) goto out;
  if (timeaddr) {
    timeout = vm_resident_span_irqoff(p->mm->root, timeaddr, sizeof(requested), 1);
    if (!timeout) goto out;
    memmove(&requested, timeout, sizeof(requested));
    if (requested.sec < 0 || requested.nsec < 0 || requested.nsec >= 1000000000L)
      goto out;
  }
  int timed = requested.sec || requested.nsec;
  uint64 start = timed ? r_time() : 0;
  uint64 last_page = PGROUNDDOWN(timeaddr);
  char *mapping = timeout ? timeout - (timeaddr - last_page) : 0;
  for (int i = 0; i < 3; i++) {
    user[i] = 0;
    if (!addr[i]) {
      memset(sets.input[i], 0, bytes);
      continue;
    }
    uint64 page = PGROUNDDOWN(addr[i]), offset = addr[i] - page;
    // All three masks need the same permissions. Interrupts stay disabled
    // until copyout finishes, so a validated page is still writable here.
    if (mapping && page == last_page && offset <= PGSIZE - bytes) {
      user[i] = mapping + offset;
    } else {
      user[i] = vm_resident_span_irqoff(p->mm->root, addr[i], bytes, 1);
      if (!user[i]) goto out;
      last_page = page;
      mapping = user[i] - offset;
    }
    if (bytes == sizeof(uint64) && offset % sizeof(uint64) == 0)
      sets.input[i][0] = *(const poll_word *)user[i];
    else
      memmove(sets.input[i], user[i], bytes);
  }
  int ready = nfds > 64 ? select_static_scan(p, &sets, nfds) :
                          select_scan(p, &sets, nfds, 1);
  if (ready < 0 || (!ready && (timed || !timeaddr))) goto out;
  // Inputs and socket states were all captured before the first write. Match
  // the normal read/write/except/timeout copy order even for aliased pointers.
  for (int i = 0; i < 3; i++) {
    if (!user[i]) continue;
    if (bytes == sizeof(uint64) && addr[i] % sizeof(uint64) == 0)
      *(poll_word *)user[i] = sets.output[i][0];
    else
      memmove(user[i], sets.output[i], bytes);
    p->mm->copy_seq++;
  }
  if (timed && !(p->personality & LINUX_STICKY_TIMEOUTS)) {
    poll_time_left(start, &requested, &left);
    memmove(timeout, &left, sizeof(left));
    p->mm->copy_seq++;
  }
  result = ready;
out:
  if (enabled) intr_on();
  return result;
}

// Only the active user hart can change this task's tables or socket state.
// Inputs which would require fault handling or a temporary mask use normal entry.
int
linux_pselect_user_ready(struct proc *p)
{
  struct trapframe *tf = p->trapframe;
  int nfds = (int)tf->a0;
  if (nfds <= 0 || nfds > NOFILE || p->wait_restart.active || p->wait_restart.buffer)
    return -1;
  if (tf->a5) {
    uint64 mask[2];
    char *input = vm_resident_span_irqoff(p->mm->root, tf->a5, sizeof(mask), 0);
    if (!input) return -1;
    memmove(mask, input, sizeof(mask));
    if (mask[0]) return -1;
  }
  uint64 sets[3] = {tf->a1, tf->a2, tf->a3};
  return select_resident(p, nfds, sets, tf->a4);
}

// The Linux fd table is fixed at NOFILE. As with max_fds in Linux select,
// higher nfds is clipped to allocated table capacity, not the soft rlimit.
uint64 sys_linux_pselect6(void)
{
  int nfds;uint64 timeaddr,maskarg,mask[2]={0},sets[3];
  argint(0,&nfds);argaddr(4,&timeaddr);argaddr(5,&maskarg);
  if(nfds<0)return -22;
  if(nfds>NOFILE)nfds=NOFILE;
  for(int i=0;i<3;i++)argaddr(i+1,&sets[i]);
  struct proc *p=myproc();
  if(!p->wait_restart.active && maskarg &&
     copyin(p->mm->root,p->mm->sz,(char *)mask,maskarg,sizeof(mask))<0)return -14;
  if (boot_info.cpu_count == 1 && nfds > 0 && nfds <= 64 &&
      !p->wait_restart.active && !mask[0]) {
    int ready = select_resident(p, nfds, sets, timeaddr);
    if (ready >= 0) return ready;
  }
  return poll_wait(0,nfds,timeaddr,mask[0],mask[1],sets);
}
