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
#include "linux_signal.h"
#include "linux_socket.h"
#include "syscall.h"

struct linux_pollfd {
  int fd;
  short events, revents;
};

struct poll_time {
  long sec, nsec;
};

#define SELECT_WORDS ((NOFILE + 63) / 64)
enum { SELECT_SOCKET_WATCHES = 8 };
struct select_bits {
  uint64 input[3][SELECT_WORDS];
  uint64 output[3][SELECT_WORDS];
};
_Static_assert(sizeof(struct select_bits) <= PGSIZE, "select sets fit one scratch page");

static const int select_masks[] = {
  LINUX_POLLIN | LINUX_POLLRDNORM | LINUX_POLLRDBAND | LINUX_POLLHUP | LINUX_POLLERR,
  LINUX_POLLOUT | LINUX_POLLWRNORM | LINUX_POLLWRBAND | LINUX_POLLERR,
  LINUX_POLLPRI,
};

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
poll_scan(struct proc *p, struct linux_pollfd *fds, uint nfds)
{
  int ready = 0;
  for (uint i = 0; i < nfds; i++) {
    int fd = fds[i].fd;
    fds[i].revents = 0;
    if (fd < 0) continue;
    struct file *f = proc_fdget(p, fd);
    if (!f) {
      fds[i].revents = LINUX_POLLNVAL;
    } else {
      // A close may remove the slot while readiness is sampled. Keep the
      // open file alive without holding a spinlock across backend probes.
      int mask = (ushort)fds[i].events |
                 LINUX_POLLERR | LINUX_POLLHUP | LINUX_POLLNVAL;
      fds[i].revents = filepoll(f) & mask;
      fileclose(f);
    }
    if (fds[i].revents) ready++;
  }
  return ready;
}

static int
select_scan(struct proc *p, struct select_bits *sets, uint nfds, int *has_socket)
{
  if (!nfds) return 0;
  memset(sets->output, 0, sizeof(sets->output));
  int ready = 0;
  for (uint fd = 0; fd < nfds; fd++) {
    uint slot = fd / 64;
    uint64 bit = 1UL << (fd % 64);
    if (!((sets->input[0][slot] | sets->input[1][slot] |
           sets->input[2][slot]) & bit)) continue;
    // Like ppoll, pin only the object being sampled. No file reference
    // survives a sleep or internal exec pause; wait_reset remains pure kfree.
    struct file *f = proc_fdget_any(p, fd);
    if (!f) return -9;
    if (!f->path_only && f->type == FD_SOCKET) *has_socket = 1;
    // select reports every requested set for a valid path-only descriptor;
    // ppoll samples through the ordinary lookup and returns POLLNVAL.
    int events = f->path_only ? LINUX_POLLIN | LINUX_POLLOUT | LINUX_POLLPRI : filepoll(f);
    fileclose(f);
    if (events & LINUX_POLLNVAL) return -9;
    for (int i = 0; i < 3; i++) {
      if ((sets->input[i][slot] & bit) && (events & select_masks[i])) {
        sets->output[i][slot] |= bit;
        ready++;
      }
    }
  }
  return ready;
}

static uint
select_socket_watches(struct proc *p, const struct select_bits *sets, uint nfds,
                   struct linux_socket_poll_watch watches[SELECT_SOCKET_WATCHES])
{
  uint count = 0;
  for (uint fd = 0; fd < nfds && count < SELECT_SOCKET_WATCHES; fd++) {
    uint slot = fd / 64;
    uint64 bit = 1UL << (fd % 64);
    int events = 0;
    for (int i = 0; i < 3; i++)
      if (sets->input[i][slot] & bit) events |= select_masks[i];
    if (!events) continue;

    struct file *file = proc_fdget(p, fd);
    if (!file) continue;
    if (linux_socket_poll_watchable(file))
      watches[count++] = (struct linux_socket_poll_watch){.file = file, .events = events};
    else
      fileclose(file);
  }
  return count;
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
      saved->buffer = kalloc();
      if (!saved->buffer) { result = -12; goto out; }
      if (setaddr) {
        struct select_bits *sets = saved->buffer;
        memset(sets, 0, sizeof(*sets));
        for (int i = 0; i < 3; i++)
          if (setaddr[i] && copyin(p->mm->root, p->mm->sz, (char *)sets->input[i],
                                  setaddr[i], bytes) < 0) {
            result = -14;
            goto out;
          }
      } else if (copyin(p->mm->root, p->mm->sz, saved->buffer, address, bytes) < 0) {
        result = -14;
        goto out;
      }
    }
  }
  start = saved->start;
  requested = (struct poll_time){saved->sec, saved->nsec};
  fds = saved->buffer;

  for (;;) {
    int has_socket = 0;
    result = setaddr ? select_scan(p, saved->buffer, (uint)count, &has_socket) :
                       poll_scan(p, fds, (uint)count);
    if (result || (timeaddr && !poll_time_left(start, &requested, &left)))
      break;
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

    // Pin IPv4 socket files before preparing to sleep. The socket side rechecks their
    // readiness and uses the same channel as the fallback tick.
    struct linux_socket_poll_watch watches[SELECT_SOCKET_WATCHES];
    uint watched = has_socket ? select_socket_watches(p, saved->buffer, (uint)count, watches) : 0;
    acquire(&tickslock);
    int expired = timeaddr && !poll_time_left(start, &requested, &left);
    int error = expired ? 0 : sleep_prepare_interruptible(&ticks);
    release(&tickslock);
    int block = !expired && !error;
    if (watched) linux_socket_poll_wait(watches, watched, block);
    else if (block) sleep();
    if (expired) break;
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
    struct select_bits *sets = saved->buffer;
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
  if (timeaddr && (requested.sec || requested.nsec) &&
      !(p->personality & LINUX_STICKY_TIMEOUTS)) {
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
  return poll_wait(0,nfds,timeaddr,mask[0],mask[1],sets);
}
