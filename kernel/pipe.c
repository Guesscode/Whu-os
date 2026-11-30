#include "types.h"
#include "arch.h"
#include "defs.h"
#include "param.h"
#include "spinlock.h"
#include "proc.h"
#include "fs.h"
#include "sleeplock.h"
#include "file.h"
#include "linux_poll.h"

#define PIPESIZE 512

struct pipe {
  struct spinlock lock;
  char data[PIPESIZE];
  uint nread;    // number of bytes read
  uint nwrite;   // number of bytes written
  uint readers_waiting;
  uint writers_waiting;
  int readopen;  // read fd is still open
  int writeopen; // write fd is still open
};

static void
pipe_wake(uint waiters, void *channel)
{
  if (waiters)
    wakeup(channel);
}

// The pipe lock covers registration as well as readiness. A waiter is
// counted before releasing it, even if woken before actually sleeping.
static int
pipe_wait(struct pipe *pi, uint *waiters, void *channel)
{
  int rc = sleep_prepare_interruptible(channel);
  if (rc < 0)
    return rc;
  (*waiters)++;
  release(&pi->lock);
  sleep();
  acquire(&pi->lock);
  (*waiters)--;
  return 0;
}

int
pipepoll(struct pipe *pi, int readable, int writable)
{
  int ready = 0;
  acquire(&pi->lock);
  if (readable) {
    if (pi->nread != pi->nwrite) ready |= LINUX_POLLIN | LINUX_POLLRDNORM;
    if (!pi->writeopen) ready |= LINUX_POLLHUP;
  }
  if (writable) {
    if (pi->nwrite - pi->nread < PIPESIZE) ready |= LINUX_POLLOUT | LINUX_POLLWRNORM;
    if (!pi->readopen) ready |= LINUX_POLLERR;
  }
  release(&pi->lock);
  return ready;
}

int
pipealloc(struct file **f0, struct file **f1)
{
  struct pipe *pi;
  int error = -23; // ENFILE: global file table exhausted

  pi = 0;
  *f0 = *f1 = 0;
  if ((*f0 = filealloc()) == 0 || (*f1 = filealloc()) == 0)
    goto bad;
  if ((pi = (struct pipe *)kalloc()) == 0) {
    error = -12; // ENOMEM
    goto bad;
  }
  pi->readopen = 1;
  pi->writeopen = 1;
  pi->nwrite = 0;
  pi->nread = 0;
  pi->readers_waiting = 0;
  pi->writers_waiting = 0;
  initlock(&pi->lock, "pipe");
  (*f0)->type = FD_PIPE;
  (*f0)->readable = 1;
  (*f0)->writable = 0;
  (*f0)->status_flags = 0; // O_RDONLY
  (*f0)->pipe = pi;
  (*f1)->type = FD_PIPE;
  (*f1)->readable = 0;
  (*f1)->writable = 1;
  (*f1)->status_flags = 1; // O_WRONLY
  (*f1)->pipe = pi;
  return 0;

bad:
  if (pi)
    kfree((char *)pi);
  if (*f0)
    fileclose(*f0);
  if (*f1)
    fileclose(*f1);
  return error;
}

void
pipeclose(struct pipe *pi, int writable)
{
  acquire(&pi->lock);
  if (writable) {
    pi->writeopen = 0;
    pipe_wake(pi->readers_waiting, &pi->nread);
  } else {
    pi->readopen = 0;
    pipe_wake(pi->writers_waiting, &pi->nwrite);
  }
  if (pi->readopen == 0 && pi->writeopen == 0) {
    release(&pi->lock);
    kfree((char *)pi);
  } else
    release(&pi->lock);
}

// One pipe operation spans the whole vector. In particular, a read must not
// sleep on a later iovec after consuming the bytes that were initially ready.
int
pipevector(struct pipe *pi, struct file_iovec **pages, int count, int total,
           int writing, int nonblock)
{
  struct proc *pr = myproc();
  int done = 0, error = 0, index = 0, broken = 0;
  uint64 position = 0;
  if (!total) return 0;
  acquire(&pi->lock);
  while (done < total) {
    while (index < count && position == file_iov_at(pages, index)->len) {
      index++;
      position = 0;
    }
    if (index == count) break;
    struct file_iovec *v = file_iov_at(pages, index);
    uint64 len = v->len < (uint)(total - done) ? v->len : total - done;
    if (!position && v->base > ~0UL - len) { error = -14; break; }
    uint64 available = v->len - position;
    uint chunk = total - done;
    if (chunk > available) chunk = available;
    uint64 addr = v->base + position;
    uint page_left = PGSIZE - (addr % PGSIZE);
    if (chunk > page_left) chunk = page_left;
    uint ring_offset;
    uint occupied = pi->nwrite - pi->nread;

    if (writing) {
      if (!pi->readopen) { broken = 1; error = -32; break; }
      if (killed(pr)) { error = -1; break; }
      if (pr->syscall_abi == ABI_LINUX && linux_signal_pending(pr)) {
        error = -LINUX_ERESTARTSYS;
        break;
      }
      uint free = PIPESIZE - occupied;
      // A small write (including all its iovecs) waits for room for the whole
      // request, then copies without releasing the pipe lock. Large writes
      // may return a prefix or sleep between chunks, as before.
      uint need = !done && total <= PIPESIZE ? total : 1;
      if (free < need) {
        if (nonblock) { error = -11; break; }
        pipe_wake(pi->readers_waiting, &pi->nread);
        if (pipe_wait(pi, &pi->writers_waiting, &pi->nwrite) < 0) {
          error = pr->syscall_abi == ABI_LINUX ? -LINUX_ERESTARTSYS : -1;
          break;
        }
        continue;
      }
      if (chunk > free) chunk = free;
      ring_offset = pi->nwrite % PIPESIZE;
    } else {
      if (pi->nread == pi->nwrite) {
        if (done || !pi->writeopen) break;
        if (nonblock) { error = -11; break; }
        if (killed(pr)) { error = -1; break; }
        if (pipe_wait(pi, &pi->readers_waiting, &pi->nread) < 0) {
          error = pr->syscall_abi == ABI_LINUX ? -LINUX_ERESTARTSYS : -1;
          break;
        }
        continue;
      }
      if (chunk > occupied) chunk = occupied;
      ring_offset = pi->nread % PIPESIZE;
    }

    // A chunk stays within one iovec, one user page and one ring span.
    // A fault on a later page therefore preserves the transferred prefix.
    if (chunk > PIPESIZE - ring_offset) chunk = PIPESIZE - ring_offset;
    char *span = pi->data + ring_offset;
    int rc = writing ? copyin(pr->mm->root, pr->mm->sz, span, addr, chunk)
                     : copyout(pr->mm->root, pr->mm->sz, addr, span, chunk);
    if (rc < 0) { error = -14; break; }
    if (writing) pi->nwrite += chunk;
    else pi->nread += chunk;
    done += chunk;
    position += chunk;
  }
  // Even an interrupted/partial operation must publish its progress to peers.
  if (done) {
    if (writing) pipe_wake(pi->readers_waiting, &pi->nread);
    else pipe_wake(pi->writers_waiting, &pi->nwrite);
  }
  release(&pi->lock);
  if (broken && pr->syscall_abi == ABI_LINUX) {
    proc_signal_lock();
    acquire(&pr->lock);
    linux_signal_queue_locked(pr, LINUX_SIGPIPE, proc_tgid(pr), 0, 0);
    release(&pr->lock);
    proc_signal_unlock();
  }
  if (broken && pr->syscall_abi != ABI_LINUX) return -1;
  if (done) return done;
  return error < 0 && pr->syscall_abi != ABI_LINUX ? -1 : error;
}

int
pipewrite(struct pipe *pi, uint64 addr, int n)
{
  if (n < 0) return -1;
  struct file_iovec v = {addr, n}, *pages[] = {&v};
  return pipevector(pi, pages, 1, n, 1, 0);
}

int
piperead(struct pipe *pi, uint64 addr, int n)
{
  if (n < 0) return -1;
  struct file_iovec v = {addr, n}, *pages[] = {&v};
  return pipevector(pi, pages, 1, n, 0, 0);
}
