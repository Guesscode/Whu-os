#include "types.h"
#include "arch.h"
#include "defs.h"
#include "param.h"
#include "spinlock.h"
#include "proc.h"
#include "fs.h"
#include "sleeplock.h"
#include "file.h"
#include "fcntl.h"
#include "linux_poll.h"

#define PIPESIZE 512
#define PIPE_STREAM_DEFAULT (16 * PGSIZE)
#define PIPE_PACKET_DEFAULT (2 * PGSIZE)
#define PIPE_PACKET_SIZE 4096

_Static_assert(PIPE_PACKET_SIZE <= PGSIZE, "packet fits one page");

struct pipe_buffer {
  uint capacity;
  char *pages[LINUX_PIPE_MAX_SIZE / PGSIZE];
  uint packet_size[LINUX_PIPE_MAX_SIZE / PGSIZE];
};

_Static_assert(sizeof(struct pipe_buffer) <= PGSIZE, "pipe page table fits one page");

struct pipe {
  struct spinlock lock;
  char data[PIPESIZE];
  uint nread;    // bytes for streams, slots for packets
  uint nwrite;
  uint readers_waiting;
  uint writers_waiting;
  uint64 read_events, write_events;
  int readopen;  // read fd is still open
  int writeopen; // write fd is still open
  int packet_mode; // Set before either endpoint is published.
  uint default_capacity;
  char *stream_page;
  struct pipe_buffer *buffer; // Packets and explicitly resized streams.
};

static uint
pipe_capacity_locked(struct pipe *pi)
{
  return pi->buffer ? pi->buffer->capacity : pi->default_capacity;
}

static uint
pipe_queue_capacity(struct pipe *pi, uint capacity)
{
  return pi->packet_mode ? capacity / PGSIZE : capacity;
}

static char *
pipe_page_span(struct pipe_buffer *buffer, char *page, uint cursor, uint *len)
{
  uint capacity = buffer ? buffer->capacity : PGSIZE;
  uint offset = cursor & (capacity - 1);
  uint in_page = offset % PGSIZE;
  if (*len > PGSIZE - in_page) *len = PGSIZE - in_page;
  return (buffer ? buffer->pages[offset / PGSIZE] : page) + in_page;
}

static char *
pipe_stream_span(struct pipe *pi, uint cursor, uint *len)
{
  if (pi->buffer || pi->stream_page)
    return pipe_page_span(pi->buffer, pi->stream_page, cursor, len);
  uint offset = cursor % PIPESIZE;
  if (*len > PIPESIZE - offset) *len = PIPESIZE - offset;
  return pi->data + offset;
}

static void
pipe_buffer_free(struct pipe_buffer *buffer)
{
  if (!buffer) return;
  for (uint i = 0; i < buffer->capacity / PGSIZE; i++)
    kfree(buffer->pages[i]);
  kfree(buffer);
}

static struct pipe_buffer *
pipe_buffer_alloc(uint capacity)
{
  struct pipe_buffer *buffer = kalloc();
  if (!buffer) return 0;
  for (uint i = 0; i < capacity / PGSIZE; i++) {
    if (!(buffer->pages[i] = kalloc())) {
      buffer->capacity = i * PGSIZE;
      pipe_buffer_free(buffer);
      return 0;
    }
  }
  buffer->capacity = capacity;
  return buffer;
}

static void
pipe_wake(uint waiters, void *channel)
{
  if (waiters)
    wakeup(channel);
}

int
pipe_get_capacity(struct pipe *pi)
{
  acquire(&pi->lock);
  uint capacity = pipe_capacity_locked(pi);
  release(&pi->lock);
  return capacity;
}

int
pipe_unread_bytes(struct pipe *pi)
{
  acquire(&pi->lock);
  uint count = pi->nwrite - pi->nread;
  if (pi->packet_mode) {
    uint mask = pi->buffer->capacity / PGSIZE - 1;
    count = 0;
    for (uint slot = pi->nread; slot != pi->nwrite; slot++)
      count += pi->buffer->packet_size[slot & mask];
  }
  release(&pi->lock);
  return count;
}

// Returns zero only when a replacement is useful and can hold the unread data.
static int
pipe_resize_check_locked(struct pipe *pi, uint capacity)
{
  if (capacity == pipe_capacity_locked(pi)) return capacity;
  if (pi->nwrite - pi->nread > pipe_queue_capacity(pi, capacity)) return -16;
  return 0;
}

static void
pipe_migrate_stream_locked(struct pipe *pi, struct pipe_buffer *next, char *page, uint occupied)
{
  for (uint copied = 0; copied < occupied;) {
    uint len = occupied - copied;
    char *from = pipe_stream_span(pi, pi->nread + copied, &len);
    char *to = pipe_page_span(next, page, copied, &len);
    memmove(to, from, len);
    copied += len;
  }
}

static void
pipe_migrate_packets_locked(struct pipe *pi, struct pipe_buffer *next, uint occupied)
{
  struct pipe_buffer *old = pi->buffer;
  uint slots = old->capacity / PGSIZE;
  for (uint i = 0; i < occupied; i++) {
    uint slot = (pi->nread + i) & (slots - 1);
    char *empty = next->pages[i];
    next->pages[i] = old->pages[slot];
    next->packet_size[i] = old->packet_size[slot];
    old->pages[slot] = empty;
  }
}

// Keep short streams in the inline ring or one page. Allocate the full
// stream ring only when a write needs more than can fit in one page.
static int
pipe_promote_stream_locked(struct pipe *pi, uint bytes)
{
  uint capacity = pi->stream_page ? pi->default_capacity : PGSIZE;
  release(&pi->lock);
  struct pipe_buffer *buffer = capacity > PGSIZE ? pipe_buffer_alloc(capacity) : 0;
  char *page = capacity == PGSIZE ? kalloc() : 0;
  acquire(&pi->lock);
  uint occupied = pi->nwrite - pi->nread;
  uint storage = pi->stream_page ? PGSIZE : PIPESIZE;
  char *old_page = 0;
  if (pi->readopen && !pi->buffer && capacity > storage && bytes > storage - occupied) {
    if (!buffer && !page) return -12;
    pipe_migrate_stream_locked(pi, buffer, page, occupied);
    old_page = pi->stream_page;
    pi->stream_page = page;
    pi->buffer = buffer;
    pi->nread = 0;
    pi->nwrite = occupied;
    page = 0;
    buffer = 0;
  }
  if (buffer || page || old_page) {
    release(&pi->lock);
    pipe_buffer_free(buffer);
    if (page) kfree(page);
    if (old_page) kfree(old_page);
    acquire(&pi->lock);
  }
  return 0;
}

int
pipe_set_capacity(struct pipe *pi, uint requested)
{
  if (requested > (1U << 31)) return -22;
  if (requested > LINUX_PIPE_MAX_SIZE) return -1;
  uint capacity = PGSIZE;
  while (capacity < requested) capacity *= 2;

  acquire(&pi->lock);
  int result = pipe_resize_check_locked(pi, capacity);
  release(&pi->lock);
  if (result) return result;

  // Neither the allocator nor releasing pages needs to hold the pipe lock.
  // Readers and writers can progress while allocating the next ring.
  struct pipe_buffer *next = pipe_buffer_alloc(capacity);
  if (!next) return -12;
  char *old_page = 0;
  acquire(&pi->lock);
  result = pipe_resize_check_locked(pi, capacity);
  if (!result) {
    struct pipe_buffer *old = pi->buffer;
    uint old_capacity = pipe_capacity_locked(pi);
    uint occupied = pi->nwrite - pi->nread;
    if (pi->packet_mode) pipe_migrate_packets_locked(pi, next, occupied);
    else pipe_migrate_stream_locked(pi, next, 0, occupied);
    old_page = pi->stream_page;
    pi->stream_page = 0;
    pi->buffer = next;
    pi->nread = 0;
    pi->nwrite = occupied;
    next = old;
    result = capacity;
    if (capacity > old_capacity) {
      if (occupied == pipe_queue_capacity(pi, old_capacity)) pi->write_events++;
      pipe_wake(pi->writers_waiting, &pi->nwrite);
    }
  }
  release(&pi->lock);
  pipe_buffer_free(next);
  if (old_page) kfree(old_page);
  return result;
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
pipepoll_sequence(struct pipe *pi, int readable, int writable, uint64 *sequence)
{
  int ready = 0;
  acquire(&pi->lock);
  if (readable) {
    if (pi->nread != pi->nwrite) ready |= LINUX_POLLIN | LINUX_POLLRDNORM;
    if (!pi->writeopen) ready |= LINUX_POLLHUP;
  }
  if (writable) {
    uint capacity = pipe_queue_capacity(pi, pipe_capacity_locked(pi));
    if (pi->nwrite - pi->nread < capacity) ready |= LINUX_POLLOUT | LINUX_POLLWRNORM;
    if (!pi->readopen) ready |= LINUX_POLLERR;
  }
  if (sequence) *sequence = readable ? pi->read_events : pi->write_events;
  release(&pi->lock);
  return ready;
}

int
pipepoll(struct pipe *pi, int readable, int writable)
{
  return pipepoll_sequence(pi, readable, writable, 0);
}

int
pipealloc(struct file **f0, struct file **f1, uint status_flags, int linux_stream)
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
  pi->packet_mode = !!(status_flags & LINUX_O_DIRECT);
  pi->default_capacity = linux_stream ? PIPE_STREAM_DEFAULT : PIPESIZE;
  pi->stream_page = 0;
  pi->buffer = pi->packet_mode ? pipe_buffer_alloc(PIPE_PACKET_DEFAULT) : 0;
  if (pi->packet_mode && !pi->buffer) {
    error = -12;
    goto bad;
  }
  pi->readopen = 1;
  pi->writeopen = 1;
  pi->nwrite = 0;
  pi->nread = 0;
  pi->read_events = pi->write_events = 0;
  pi->readers_waiting = 0;
  pi->writers_waiting = 0;
  initlock(&pi->lock, "pipe");
  (*f0)->type = FD_PIPE;
  (*f0)->readable = 1;
  (*f0)->writable = 0;
  (*f0)->status_flags = O_RDONLY | (status_flags & LINUX_O_NONBLOCK);
  (*f0)->pipe = pi;
  (*f1)->type = FD_PIPE;
  (*f1)->readable = 0;
  (*f1)->writable = 1;
  (*f1)->status_flags = O_WRONLY | status_flags;
  (*f1)->pipe = pi;
  return 0;

bad:
  if (pi) {
    pipe_buffer_free(pi->buffer);
    kfree((char *)pi);
  }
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
    pi->read_events++;
    pipe_wake(pi->readers_waiting, &pi->nread);
  } else {
    pi->readopen = 0;
    pi->write_events++;
    pipe_wake(pi->writers_waiting, &pi->nwrite);
  }
  if (pi->readopen == 0 && pi->writeopen == 0) {
    release(&pi->lock);
    pipe_buffer_free(pi->buffer);
    if (pi->stream_page) kfree(pi->stream_page);
    kfree((char *)pi);
  } else
    release(&pi->lock);
}

static int
pipe_write_error(struct pipe *pi, struct proc *pr)
{
  if (!pi->readopen) return -32;
  if (killed(pr)) return -1;
  if (pr->syscall_abi == ABI_LINUX && linux_signal_pending(pr))
    return -LINUX_ERESTARTSYS;
  return 0;
}

// A partial or interrupted operation must publish its progress before unlocking.
static int
pipe_complete(struct pipe *pi, struct proc *pr, int writing, int done, int error)
{
  if (done) {
    if (writing) pipe_wake(pi->readers_waiting, &pi->nread);
    else pipe_wake(pi->writers_waiting, &pi->nwrite);
  }
  release(&pi->lock);
  if (error == -32) {
    if (pr->syscall_abi != ABI_LINUX) return -1;
    proc_signal_lock();
    acquire(&pr->lock);
    linux_signal_queue_locked(pr, LINUX_SIGPIPE, proc_tgid(pr), 0, 0);
    release(&pr->lock);
    proc_signal_unlock();
  }
  if (done) return done;
  return error < 0 && pr->syscall_abi != ABI_LINUX ? -1 : error;
}

struct pipe_iov_cursor {
  int index;
  uint64 offset;
};

static int
pipe_copy_packet(struct proc *pr, struct file_iovec **pages, int count,
                 struct pipe_iov_cursor *cursor, char *data, uint size, int writing)
{
  while (size) {
    if (cursor->index == count) return -14;
    struct file_iovec *v = file_iov_at(pages, cursor->index);
    uint64 available = v->len - cursor->offset;
    if (!available) {
      cursor->index++;
      cursor->offset = 0;
      continue;
    }
    uint chunk = available < size ? available : size;
    if (v->base > ~0UL - cursor->offset || v->base + cursor->offset > ~0UL - chunk)
      return -14;
    uint64 addr = v->base + cursor->offset;
    int rc = writing ? copyin(pr->mm->root, pr->mm->sz, data, addr, chunk)
                     : copyout(pr->mm->root, pr->mm->sz, addr, data, chunk);
    if (rc < 0) return -14;
    cursor->offset += chunk;
    data += chunk;
    size -= chunk;
  }
  return 0;
}

static int
pipe_packet_vector(struct pipe *pi, struct file_iovec **pages, int count, int total,
                   int writing, int nonblock)
{
  struct proc *pr = myproc();
  struct pipe_iov_cursor cursor = {0};
  int done = 0, error = 0;
  acquire(&pi->lock);
  while (done < total) {
    struct pipe_buffer *buffer = pi->buffer;
    uint slots = buffer->capacity / PGSIZE;
    uint queued = pi->nwrite - pi->nread;
    if (writing) {
      error = pipe_write_error(pi, pr);
      if (error) break;
      if (queued < slots) {
        uint slot = pi->nwrite & (slots - 1);
        uint size = total - done;
        if (size > PIPE_PACKET_SIZE) size = PIPE_PACKET_SIZE;
        error = pipe_copy_packet(pr, pages, count, &cursor, buffer->pages[slot], size, 1);
        if (error) break;
        buffer->packet_size[slot] = size;
        pi->nwrite++;
        pi->read_events++;
        done += size;
        continue;
      }
      if (nonblock) { error = -11; break; }
      pipe_wake(pi->readers_waiting, &pi->nread);
      error = pipe_wait(pi, &pi->writers_waiting, &pi->nwrite);
    } else {
      if (queued) {
        uint slot = pi->nread & (slots - 1);
        uint queued_size = buffer->packet_size[slot];
        uint size = queued_size < (uint)total ? queued_size : (uint)total;
        error = pipe_copy_packet(pr, pages, count, &cursor, buffer->pages[slot], size, 0);
        if (!error) {
          // A successful read consumes exactly one packet, including any tail.
          pi->nread++;
          pi->write_events++;
          done = size;
        }
        break;
      }
      if (!pi->writeopen) break;
      if (nonblock) { error = -11; break; }
      if (killed(pr)) { error = -1; break; }
      error = pipe_wait(pi, &pi->readers_waiting, &pi->nread);
    }
    if (error < 0) {
      error = pr->syscall_abi == ABI_LINUX ? -LINUX_ERESTARTSYS : -1;
      break;
    }
  }
  return pipe_complete(pi, pr, writing, done, error);
}

// One pipe operation spans the whole vector. In particular, a read must not
// sleep on a later iovec after consuming the bytes that were initially ready.
int
pipevector(struct pipe *pi, struct file_iovec **pages, int count, int total,
           int writing, int nonblock)
{
  struct proc *pr = myproc();
  int done = 0, error = 0, index = 0;
  uint64 position = 0;
  if (!total) return 0;
  if (pi->packet_mode)
    return pipe_packet_vector(pi, pages, count, total, writing, nonblock);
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
    uint cursor;
    uint occupied = pi->nwrite - pi->nread;

    if (writing) {
      error = pipe_write_error(pi, pr);
      if (error) break;
      uint capacity = pipe_capacity_locked(pi);
      uint free = capacity - occupied;
      // A small write (including all its iovecs) waits for room for the whole
      // request, then copies without releasing the pipe lock. Large writes
      // may return a prefix or sleep between chunks, as before.
      uint atomic = capacity < PGSIZE ? capacity : PGSIZE;
      uint need = !done && total <= atomic ? total : 1;
      if (free < need) {
        if (nonblock) { error = -11; break; }
        pipe_wake(pi->readers_waiting, &pi->nread);
        if (pipe_wait(pi, &pi->writers_waiting, &pi->nwrite) < 0) {
          error = pr->syscall_abi == ABI_LINUX ? -LINUX_ERESTARTSYS : -1;
          break;
        }
        continue;
      }
      uint pending = total - done;
      if (pending > free) pending = free;
      uint storage = pi->stream_page ? PGSIZE : PIPESIZE;
      // Keep a large-write prefix if expansion subsequently fails.
      if (!pi->buffer && pi->stream_page && (uint)total > atomic && occupied < storage) {
        if (chunk > storage - occupied) chunk = storage - occupied;
        pending = chunk;
      }
      if (!pi->buffer && pending > storage - occupied) {
        error = pipe_promote_stream_locked(pi, pending);
        if (error) break;
        continue;
      }
      if (chunk > free) chunk = free;
      cursor = pi->nwrite;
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
      cursor = pi->nread;
    }

    // A chunk stays within one iovec, one user page and one ring span.
    // A fault on a later page therefore preserves the transferred prefix.
    char *span = pipe_stream_span(pi, cursor, &chunk);
    int rc = writing ? copyin(pr->mm->root, pr->mm->sz, span, addr, chunk)
                     : copyout(pr->mm->root, pr->mm->sz, addr, span, chunk);
    if (rc < 0) { error = -14; break; }
    if (writing) {
      pi->nwrite += chunk;
      pi->read_events++;
    } else {
      pi->nread += chunk;
      pi->write_events++;
    }
    done += chunk;
    position += chunk;
  }
  return pipe_complete(pi, pr, writing, done, error);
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
