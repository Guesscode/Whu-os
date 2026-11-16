#include "types.h"
#include "arch.h"
#include "boot/boot.h"
#include "defs.h"
#include "param.h"
#include "spinlock.h"
#include "proc.h"
#include "linux_poll.h"
#include "linux_signal.h"

struct linux_pollfd {
  int fd;
  short events, revents;
};

struct poll_time {
  long sec, nsec;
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

uint64
sys_linux_ppoll(void)
{
  uint64 address, count, timeaddr, maskaddr, masksize;
  argaddr(0, &address); argaddr(1, &count); argaddr(2, &timeaddr);
  argaddr(3, &maskaddr); argaddr(4, &masksize);
  // Check the complete register value before narrowing or multiplying.
  if (count > NOFILE) return -22;
  uint64 bytes = count * sizeof(struct linux_pollfd);
  if (bytes && address > ~0UL - bytes) return -14;

  struct proc *p = myproc();
  struct poll_time requested = {0}, left;
  if (timeaddr) {
    if (timeaddr > ~0UL - sizeof(requested) ||
        copyin(p->pagetable, p->mm->sz, (char *)&requested, timeaddr,
               sizeof(requested)) < 0) return -14;
    if (requested.sec < 0 || requested.nsec < 0 ||
        requested.nsec >= 1000000000L) return -22;
  }
  uint64 start = r_time();
  int result = linux_signal_mask_begin(p, maskaddr, masksize);
  if (result < 0) return result;

  struct linux_pollfd *fds = 0;
  if (bytes) {
    fds = kalloc();
    if (!fds) { result = -12; goto out; }
    if (copyin(p->pagetable, p->mm->sz, (char *)fds, address, bytes) < 0) {
      result = -14;
      goto out;
    }
  }

  for (;;) {
    result = poll_scan(p, fds, (uint)count);
    if (result || (timeaddr && !poll_time_left(start, &requested, &left)))
      break;
    if (linux_signal_pending(p)) { result = -4; break; }

    // Readiness is sampled without tickslock. Tick wakeups bound observation
    // latency to one existing tick; signals wake the interruptible channel
    // immediately. Registration under tickslock prevents a lost tick wakeup.
    acquire(&tickslock);
    if (timeaddr && !poll_time_left(start, &requested, &left)) {
      release(&tickslock);
      break;
    }
    int error = sleep_prepare_interruptible(&ticks);
    release(&tickslock);
    if (error < 0) { result = -4; break; }
    sleep();
  }

  // Preserve every input slot, including negative and duplicate descriptors.
  // Only revents is an output; a bad slot is POLLNVAL, a bad array is EFAULT.
  for (uint i = 0; i < count; i++) {
    uint64 dest = address + i * sizeof(*fds) +
                  __builtin_offsetof(struct linux_pollfd, revents);
    if (copyout(p->pagetable, p->mm->sz, dest, (char *)&fds[i].revents,
                sizeof(fds[i].revents)) < 0) {
      result = -14;
      break;
    }
  }

out:
  if (fds) kfree(fds);
  // Raw Linux ppoll updates nonzero timeouts; libc hides that with a copy.
  // As in Linux poll_select_finish(), this special writeback may fail without
  // replacing the syscall result (for example, a read-only timeout object).
  if (timeaddr && (requested.sec || requested.nsec)) {
    poll_time_left(start, &requested, &left);
    copyout(p->pagetable, p->mm->sz, timeaddr, (char *)&left, sizeof(left));
  }
  // EINTR retains the temporary mask until signal delivery selects a handler.
  // ppoll never returns the internal restart code, regardless of SA_RESTART.
  linux_signal_mask_end(p, result == -4);
  return result;
}
