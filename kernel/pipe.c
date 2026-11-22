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
  int readopen;  // read fd is still open
  int writeopen; // write fd is still open
};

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
    wakeup(&pi->nread);
  } else {
    pi->readopen = 0;
    wakeup(&pi->nwrite);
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
  // Keep small writes atomic. File-backed input may need sleeping I/O, so
  // prepare it before holding the pipe lock across the complete write.
  if (writing && total <= PIPESIZE && pr->syscall_abi == ABI_LINUX) {
    uint left = total;
    for (int i = 0; i < count && left; i++) {
      struct file_iovec *v = file_iov_at(pages, i);
      uint n = v->len < left ? v->len : left;
      if (!n) continue;
      if (v->base > ~0UL - n) break;
      linux_mmap_file_fault(pr, v->base, 1);
      if (PGROUNDDOWN(v->base) != PGROUNDDOWN(v->base + n - 1))
        linux_mmap_file_fault(pr, v->base + n - 1, 1);
      left -= n;
    }
  }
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

    if (writing) {
      if (!pi->readopen) { broken = 1; error = -32; break; }
      if (killed(pr)) { error = -1; break; }
      if (pr->syscall_abi == ABI_LINUX && linux_signal_pending(pr)) {
        error = -LINUX_ERESTARTSYS;
        break;
      }
      uint free = PIPESIZE - (pi->nwrite - pi->nread);
      // A small write (including all its iovecs) waits for room for the whole
      // request, then copies without releasing the pipe lock. Large writes
      // may return a prefix or sleep between chunks, as before.
      uint need = !done && total <= PIPESIZE ? total : 1;
      if (free < need) {
        if (nonblock) { error = -11; break; }
        wakeup(&pi->nread);
        if (sleep_prepare_interruptible(&pi->nwrite) < 0) {
          error = pr->syscall_abi == ABI_LINUX ? -LINUX_ERESTARTSYS : -1;
          break;
        }
        release(&pi->lock);
        sleep();
        acquire(&pi->lock);
        continue;
      }
      char ch;
      if (copyin(pr->mm->root, pr->mm->sz, &ch, v->base + position, 1) < 0) {
        if (total > PIPESIZE && pr->syscall_abi == ABI_LINUX) {
          if (done) wakeup(&pi->nread);
          release(&pi->lock);
          int resolved = linux_mmap_file_fault(pr, v->base + position, 1);
          acquire(&pi->lock);
          if (resolved > 0) continue;
        }
        error = -14;
        break;
      }
      pi->data[pi->nwrite++ % PIPESIZE] = ch;
    } else {
      if (pi->nread == pi->nwrite) {
        if (done || !pi->writeopen) break;
        if (nonblock) { error = -11; break; }
        if (killed(pr)) { error = -1; break; }
        if (sleep_prepare_interruptible(&pi->nread) < 0) {
          error = pr->syscall_abi == ABI_LINUX ? -LINUX_ERESTARTSYS : -1;
          break;
        }
        release(&pi->lock);
        sleep();
        acquire(&pi->lock);
        continue;
      }
      char ch = pi->data[pi->nread % PIPESIZE];
      if (copyout(pr->mm->root, pr->mm->sz, v->base + position, &ch, 1) < 0) {
        if (pr->syscall_abi == ABI_LINUX) {
          if (done) wakeup(&pi->nwrite);
          release(&pi->lock);
          int resolved = linux_mmap_file_fault(pr, v->base + position, 2);
          acquire(&pi->lock);
          if (resolved > 0) continue;
        }
        error = -14;
        break;
      }
      pi->nread++;
    }
    done++;
    position++;
  }
  // Even an interrupted/partial operation must publish its progress to peers.
  if (done) wakeup(writing ? &pi->nread : &pi->nwrite);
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
