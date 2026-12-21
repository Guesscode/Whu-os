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
#include "linux_mmap.h"
#include "boot/boot.h"

#define PIPESIZE 512
#define PIPE_STREAM_DEFAULT (16 * PGSIZE)
#define PIPE_PACKET_DEFAULT (2 * PGSIZE)
#define PIPE_PACKET_SIZE 4096
#define PIPE_SLOT_LENGTH_MASK (2 * PGSIZE - 1)
#define PIPE_SLOT_OFFSET_SHIFT 13
#define PIPE_SLOT_NOMERGE (1U << 31)

_Static_assert(PIPE_PACKET_SIZE <= PGSIZE, "packet fits one page");
_Static_assert((1U << PIPE_SLOT_OFFSET_SHIFT) == 2 * PGSIZE, "pipe slot length bits");

struct pipe_buffer {
  uint capacity;
  // A full stream slot can borrow a read-only page until consumption.
  // Keep its own writable page for the next short write or splice.
  void *snapshot[PIPE_STREAM_DEFAULT / PGSIZE];
  char *pages[LINUX_PIPE_MAX_SIZE / PGSIZE];
  uint end[LINUX_PIPE_MAX_SIZE / PGSIZE];
};

struct pipe_waiter {
  struct proc *proc;
  struct pipe_waiter *next;
};

_Static_assert(sizeof(struct pipe_buffer) <= PGSIZE, "pipe page table fits one page");

struct pipe {
  struct spinlock lock;
  uint nread;    // Bytes for native pipes, page slots for Linux pipes.
  uint nwrite;
  struct pipe_waiter *readers_waiting;
  struct pipe_waiter *writers_waiting;
  uint64 read_events, write_events;
  int readopen;  // read fd is still open
  int writeopen; // write fd is still open
  int packet_mode; // Set before either endpoint is published.
  int linux_stream;
  uint default_capacity;
  uint head_offset;
  uint stream_end;
  int splice_reading;
  char *stream_page;
  struct pipe_buffer *buffer;
  struct pipe *fifo_next;
  uint64 fifo_key;
  uint64 readers_opened, writers_opened;
  struct pipe_waiter *open_waiters;
  // Owned by one registered waiter, even after a signal has cleared
  // its channel. pipe_new zeros this field with the rest of the header.
  struct pipe_waiter first_waiter;
  char data[PIPESIZE];
};
_Static_assert(sizeof(struct pipe) <= PGSIZE, "pipe header and data fit one page");

static struct spinlock fifo_lock;
static struct pipe *fifo_pipes;
static uint pipe_max_size = LINUX_PIPE_MAX_SIZE;

uint
pipe_get_max_size(void)
{
  return __atomic_load_n(&pipe_max_size, __ATOMIC_ACQUIRE);
}

static uint
pipe_round_size(uint requested)
{
  uint capacity = PGSIZE;
  while (capacity < requested) capacity *= 2;
  return capacity;
}

int
pipe_set_max_size(uint requested)
{
  // The slot arrays impose a hard limit on the largest supported pipe.
  if (requested > LINUX_PIPE_MAX_SIZE) return -22;
  __atomic_store_n(&pipe_max_size, pipe_round_size(requested), __ATOMIC_RELEASE);
  return 0;
}

static int
pipe_can_exceed_max_size(void)
{
  return !!(myproc()->caps.effective & LINUX_CAP_SYS_RESOURCE);
}

static uint
pipe_capacity_locked(struct pipe *pi)
{
  return pi->buffer ? pi->buffer->capacity : pi->default_capacity;
}

static uint
pipe_queue_capacity(struct pipe *pi, uint capacity)
{
  return pi->packet_mode || pi->linux_stream ? capacity / PGSIZE : capacity;
}

static char *
pipe_page_span(struct pipe_buffer *buffer, uint cursor, uint *len)
{
  uint offset = cursor & (buffer->capacity - 1);
  uint in_page = offset % PGSIZE;
  if (*len > PGSIZE - in_page) *len = PGSIZE - in_page;
  return buffer->pages[offset / PGSIZE] + in_page;
}

static char *
pipe_stream_span(struct pipe *pi, uint cursor, uint *len)
{
  if (pi->buffer)
    return pipe_page_span(pi->buffer, cursor, len);
  uint offset = cursor % PIPESIZE;
  if (*len > PIPESIZE - offset) *len = PIPESIZE - offset;
  return pi->data + offset;
}

static uint
pipe_slot_index(struct pipe_buffer *buffer, uint cursor)
{
  return cursor & (buffer->capacity / PGSIZE - 1);
}

static uint *
pipe_slot_end(struct pipe *pi, uint cursor)
{
  return pi->buffer ? &pi->buffer->end[pipe_slot_index(pi->buffer, cursor)] : &pi->stream_end;
}

static uint
pipe_slot_length(struct pipe *pi, uint cursor)
{
  return *pipe_slot_end(pi, cursor) & PIPE_SLOT_LENGTH_MASK;
}

static char *
pipe_slot_data(struct pipe *pi, uint cursor)
{
  if (pi->buffer) {
    uint i = pipe_slot_index(pi->buffer, cursor);
    if (i < NELEM(pi->buffer->snapshot) && pi->buffer->snapshot[i])
      return pi->buffer->snapshot[i];
    return pi->buffer->pages[i];
  }
  return pi->stream_page ? pi->stream_page : pi->data;
}

static void
pipe_pop_slot(struct pipe *pi)
{
  struct pipe_buffer *b = pi->buffer;
  if (b) {
    uint i = pipe_slot_index(b, pi->nread);
    if (i < NELEM(b->snapshot) && b->snapshot[i]) {
      kfree(b->snapshot[i]);
      b->snapshot[i] = 0;
    }
  }
  pi->nread++;
  pi->head_offset = 0;
}

static void
pipe_buffer_free(struct pipe_buffer *buffer)
{
  if (!buffer) return;
  for (uint i = 0; i < NELEM(buffer->snapshot); i++)
    if (buffer->snapshot[i]) kfree(buffer->snapshot[i]);
  for (uint i = 0; i < buffer->capacity / PGSIZE; i++)
    kfree(buffer->pages[i]);
  kfree(buffer);
}

static struct pipe_buffer *
pipe_buffer_alloc(uint capacity)
{
  struct pipe_buffer *buffer = kalloc();
  if (!buffer) return 0;
  memset(buffer->snapshot, 0, sizeof(buffer->snapshot));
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
pipe_wake(struct pipe_waiter *waiters, void *channel)
{
  for (struct pipe_waiter *w = waiters; w; w = w->next)
    proc_wake_on(w->proc, channel);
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
  if (pi->packet_mode || pi->linux_stream) {
    count = 0;
    for (uint slot = pi->nread; slot != pi->nwrite; slot++)
      count += pipe_slot_length(pi, slot);
    count -= pi->head_offset;
  }
  release(&pi->lock);
  return count;
}

// Returns zero only when a replacement is useful and can hold the unread data.
static int
pipe_resize_check_locked(struct pipe *pi, uint capacity)
{
  uint current = pipe_capacity_locked(pi);
  if (capacity == current) return capacity;
  if (capacity > current && capacity > pipe_get_max_size() && !pipe_can_exceed_max_size())
    return -1;
  if (pi->nwrite - pi->nread > pipe_queue_capacity(pi, capacity)) return -16;
  return 0;
}

static void
pipe_migrate_bytes_locked(struct pipe *pi, struct pipe_buffer *next, uint occupied)
{
  for (uint copied = 0; copied < occupied;) {
    uint len = occupied - copied;
    char *from = pipe_stream_span(pi, pi->nread + copied, &len);
    char *to = pipe_page_span(next, copied, &len);
    memmove(to, from, len);
    copied += len;
  }
}

static void
pipe_migrate_slots_locked(struct pipe *pi, struct pipe_buffer *next, uint occupied)
{
  struct pipe_buffer *old = pi->buffer;
  if (!old) {
    if (occupied) {
      next->end[0] = pi->stream_end;
      memmove(next->pages[0] + pi->head_offset, pipe_slot_data(pi, pi->nread) + pi->head_offset,
              pipe_slot_length(pi, pi->nread) - pi->head_offset);
    }
    return;
  }
  for (uint i = 0; i < occupied; i++) {
    uint slot = pipe_slot_index(old, pi->nread + i);
    if (slot < NELEM(old->snapshot) && old->snapshot[slot]) {
      // A resize may exceed the snapshot array. Materialize before
      // releasing the old ring and its outstanding references.
      memmove(next->pages[i], old->snapshot[slot], PGSIZE);
      next->end[i] = old->end[slot];
      continue;
    }
    char *empty = next->pages[i];
    next->pages[i] = old->pages[slot];
    next->end[i] = old->end[slot];
    old->pages[slot] = empty;
  }
}

// Keep short streams inline or in one page. The full ring is required
// only when a writer needs a second occupied slot.
static int
pipe_promote_stream_locked(struct pipe *pi, int ring)
{
  release(&pi->lock);
  struct pipe_buffer *buffer = ring ? pipe_buffer_alloc(pi->default_capacity) : 0;
  char *page = ring ? 0 : kalloc();
  acquire(&pi->lock);
  uint occupied = pi->nwrite - pi->nread;
  char *old_page = 0;
  if (pi->readopen && !pi->buffer) {
    if (ring) {
      if (!buffer) return -12;
      pipe_migrate_slots_locked(pi, buffer, occupied);
      old_page = pi->stream_page;
      pi->stream_page = 0;
      pi->buffer = buffer;
      pi->nread = 0;
      pi->nwrite = occupied;
      buffer = 0;
    } else if (!pi->stream_page) {
      if (!page) return -12;
      if (occupied)
        memmove(page + pi->head_offset, pi->data + pi->head_offset,
                pipe_slot_length(pi, pi->nread) - pi->head_offset);
      pi->stream_page = page;
      page = 0;
    }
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
  uint capacity = pipe_round_size(requested);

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
    if (pi->packet_mode || pi->linux_stream) pipe_migrate_slots_locked(pi, next, occupied);
    else pipe_migrate_bytes_locked(pi, next, occupied);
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

// Keep the first UP registration on the pipe's own page, so a waker
// need not touch another task's stack. A waiting operation retains its
// endpoint. Only the owner unlinks its node, always under the pipe lock.
static int
pipe_wait(struct pipe *pi, struct pipe_waiter **waiters, void *channel)
{
  struct pipe_waiter local, *waiter = &local;
  if (boot_info.cpu_count == 1 && !pi->first_waiter.proc)
    waiter = &pi->first_waiter;
  *waiter = (struct pipe_waiter){ .proc = myproc(), .next = *waiters };
  *waiters = waiter;
  int rc = sleep_interruptible_on(channel, &pi->lock);
  struct pipe_waiter **link = waiters;
  while (*link != waiter) link = &(*link)->next;
  *link = waiter->next;
  if (waiter != &local) *waiter = (struct pipe_waiter){0};
  return rc;
}

int
pipepoll_sequence(struct file *file, uint64 *sequence)
{
  struct pipe *pi = file->pipe;
  int ready = 0;
  acquire(&pi->lock);
  if (file->readable) {
    if (pi->nread != pi->nwrite && !pi->splice_reading) ready |= LINUX_POLLIN | LINUX_POLLRDNORM;
    if (!pi->writeopen && file->fifo_hup_generation != pi->writers_opened)
      ready |= LINUX_POLLHUP;
  }
  if (file->writable) {
    uint capacity = pipe_queue_capacity(pi, pipe_capacity_locked(pi));
    if (pi->nwrite - pi->nread < capacity) ready |= LINUX_POLLOUT | LINUX_POLLWRNORM;
    if (!pi->readopen) ready |= LINUX_POLLERR;
  }
  if (sequence)
    *sequence = (file->readable ? pi->read_events : 0) +
                (file->writable ? pi->write_events : 0);
  release(&pi->lock);
  return ready;
}

int
pipepoll(struct file *file)
{
  return pipepoll_sequence(file, 0);
}

static struct pipe *
pipe_new(uint status_flags, int linux_stream)
{
  struct pipe *pi = (struct pipe *)kalloc();
  if (!pi) return 0;
  memset(pi, 0, __builtin_offsetof(struct pipe, data));
  pi->packet_mode = !!(status_flags & LINUX_O_DIRECT);
  pi->linux_stream = linux_stream;
  uint capacity = linux_stream ? PIPE_STREAM_DEFAULT : PIPESIZE;
  if (pi->packet_mode) capacity = PIPE_PACKET_DEFAULT;
  if (linux_stream && !pipe_can_exceed_max_size()) {
    uint maximum = pipe_get_max_size();
    if (capacity > maximum) capacity = maximum;
  }
  pi->default_capacity = capacity;
  pi->writers_opened = 1;
  if (pi->packet_mode && !(pi->buffer = pipe_buffer_alloc(capacity))) {
    kfree((char *)pi);
    return 0;
  }
  initlock(&pi->lock, "pipe");
  return pi;
}

static void
pipe_free(struct pipe *pi)
{
  pipe_buffer_free(pi->buffer);
  if (pi->stream_page) kfree(pi->stream_page);
  kfree((char *)pi);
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
  if (!(pi = pipe_new(status_flags, linux_stream))) {
    error = -12; // ENOMEM
    goto bad;
  }
  pi->readopen = 1;
  pi->writeopen = 1;
  (*f0)->type = FD_PIPE;
  (*f0)->synthetic_gid = myproc()->gids.filesystem;
  (*f0)->readable = 1;
  (*f0)->writable = 0;
  (*f0)->status_flags = O_RDONLY | (status_flags & LINUX_O_NONBLOCK);
  (*f0)->pipe = pi;
  (*f1)->type = FD_PIPE;
  (*f1)->synthetic_gid = (*f0)->synthetic_gid;
  (*f1)->readable = 0;
  (*f1)->writable = 1;
  (*f1)->status_flags = O_WRONLY | status_flags;
  (*f1)->pipe = pi;
  return 0;

bad:
  if (*f0)
    fileclose(*f0);
  if (*f1)
    fileclose(*f1);
  return error;
}

static void
pipe_drop_ends_locked(struct pipe *pi, int readable, int writable)
{
  if (writable && !--pi->writeopen) {
    pi->read_events++;
    pipe_wake(pi->readers_waiting, &pi->nread);
  }
  if (readable && !--pi->readopen) {
    pi->write_events++;
    pipe_wake(pi->writers_waiting, &pi->nwrite);
  }
}

void
pipeclose(struct pipe *pi, int writable)
{
  acquire(&pi->lock);
  pipe_drop_ends_locked(pi, !writable, writable);
  int last = !pi->readopen && !pi->writeopen;
  release(&pi->lock);
  if (last) pipe_free(pi);
}

void
pipe_fifo_init(void)
{
  initlock(&fifo_lock, "named pipes");
}

// The backing file holds the inode reference through teardown. No namespace,
// mount or registry lock may remain held while an opener waits for its peer.
int
pipe_fifo_open(struct file *file)
{
  uint64 key = file->rw_handle ? (1UL << 63) | ((uint64)ext4_rw_file_dev(file) << 32) | file->rw_stat.ino
                             : ((uint64)file->ip->dev << 32) | file->ip->inum;
  int nonblock = !!(file->status_flags & LINUX_O_NONBLOCK);
  acquire(&fifo_lock);
  struct pipe *pi;
  for (pi = fifo_pipes; pi && pi->fifo_key != key; pi = pi->fifo_next) {}
  if (!pi && file->writable && !file->readable && nonblock) {
    release(&fifo_lock);
    return -6;
  }
  if (!pi) {
    pi = pipe_new(0, 1);
    if (!pi) {
      release(&fifo_lock);
      return -12;
    }
    pi->fifo_key = key;
    pi->fifo_next = fifo_pipes;
    fifo_pipes = pi;
  }
  acquire(&pi->lock);
  release(&fifo_lock);
  if (file->writable && !file->readable && nonblock && !pi->readopen) {
    release(&pi->lock);
    return -6;
  }
  if (file->readable) {
    pi->readers_opened++;
    if (!pi->readopen++) pi->write_events++;
  }
  if (file->writable) {
    pi->writers_opened++;
    pi->writeopen++;
  }
  file->pipe = pi;
  file->type = FD_PIPE;
  pipe_wake(pi->open_waiters, &pi->fifo_key);

  int rc = 0;
  uint64 *peer = file->readable ? &pi->writers_opened : &pi->readers_opened;
  if (!(file->readable ? pi->writeopen : pi->readopen)) {
    if (nonblock) {
      file->fifo_hup_generation = *peer;
    } else {
      uint64 initial = *peer;
      while (*peer == initial) {
        rc = pipe_wait(pi, &pi->open_waiters, &pi->fifo_key);
        if (rc < 0) break;
      }
    }
  }
  release(&pi->lock);
  return rc == -4 ? -LINUX_ERESTARTSYS : rc;
}

void
pipe_fifo_close(struct file *file)
{
  struct pipe *pi = file->pipe;
  acquire(&fifo_lock);
  acquire(&pi->lock);
  pipe_drop_ends_locked(pi, file->readable, file->writable);
  int last = !pi->readopen && !pi->writeopen;
  if (last) {
    struct pipe **entry = &fifo_pipes;
    while (*entry != pi) entry = &(*entry)->fifo_next;
    *entry = pi->fifo_next;
  }
  release(&pi->lock);
  release(&fifo_lock);
  if (last) pipe_free(pi);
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

// An admitted UP trap pins the file and page tables with IRQs off.
// This excludes all pipe lock holders until return. Neither resident
// copy can sleep. The channel wake uses the same IRQ exclusion on UP.
// Serve an empty inline stream with zero or one sleeping reader.
// A miss must leave all bytes, counters and wait channels untouched.
int
pipe_write_ready(struct proc *p, struct pipe *pi, uint64 addr, uint n)
{
  if (!n || n > PIPESIZE ||
      (pi->readers_waiting && pi->readers_waiting != &pi->first_waiter) ||
      p->signals.mask_active || p->signals.pending || p->group->pending ||
      proc_sched_rt_active())
    return -1;

  struct proc *reader = pi->first_waiter.proc;
  if ((pi->readers_waiting && (pi->first_waiter.next || !reader ||
       reader->state != SLEEPING || reader->chan != &pi->nread)) ||
      pi->writers_waiting || !pi->readopen || !pi->linux_stream ||
      pi->fifo_key || pi->packet_mode || pi->splice_reading || pi->buffer ||
      pi->stream_page || pi->head_offset || pi->nread != pi->nwrite ||
      !pipe_queue_capacity(pi, pipe_capacity_locked(pi))) {
    return -1;
  }
  const char *src = vm_resident_span_irqoff(p->mm->root, addr, n, 0);
  if (!src) {
    return -1;
  }

  // Publish the usual slot before the normal channel wake. The reader
  // still competes for the CPU and rechecks its own destination on resume.
  memmove(pi->data, src, n);
  pi->stream_end = n;
  pi->nwrite++;
  pi->read_events++;
  pipe_wake(pi->readers_waiting, &pi->nread);
  return n;
}

// Consume only a complete, unencoded inline slot. Leave partial reads,
// splice offsets, faults and waiting peers to the ordinary vector path.
int
pipe_read_ready(struct proc *p, struct pipe *pi, uint64 addr, uint n)
{
  if (!n || pi->nwrite == pi->nread || p->signals.mask_active ||
      p->signals.pending || p->group->pending || proc_sched_rt_active())
    return -1;

  uint size = pi->stream_end;
  if (!pi->linux_stream || pi->fifo_key || pi->packet_mode ||
      pi->splice_reading || pi->buffer || pi->stream_page || pi->head_offset ||
      pi->readers_waiting || pi->writers_waiting || pi->nwrite - pi->nread != 1 ||
      !size || size > PIPESIZE || size > n) {
    return -1;
  }
  char *dst = vm_resident_span_irqoff(p->mm->root, addr, size, 1);
  if (!dst) {
    return -1;
  }
  memmove(dst, pi->data, size);
  p->mm->copy_seq++;
  pi->nread++;
  if (pipe_queue_capacity(pi, pipe_capacity_locked(pi)) == 1)
    pi->write_events++;
  return size; // Admission excluded waiting writers.
}

static int
pipe_splice_room(struct pipe *pi)
{
  return pi->nwrite - pi->nread < pipe_queue_capacity(pi, pipe_capacity_locked(pi));
}

static void
pipe_splice_put(struct pipe *pi, const char *data, uint size, uint flags)
{
  memmove(pipe_slot_data(pi, pi->nwrite), data, size);
  *pipe_slot_end(pi, pi->nwrite++) = size | flags;
  pi->read_events++;
}

static void
pipe_splice_consume(struct pipe *pi, uint size)
{
  while (size) {
    uint unread = pipe_slot_length(pi, pi->nread) - pi->head_offset;
    if (size < unread) {
      pi->head_offset += size;
      break;
    }
    size -= unread;
    if (!pipe_splice_room(pi)) pi->write_events++;
    pipe_pop_slot(pi);
  }
}

int
pipe_splice_supported(struct pipe *pi)
{
  return pi->linux_stream && !pi->packet_mode;
}

// Returns one for a ready endpoint, zero for EOF, or an error. Callers wait
// before acquiring an OFD lock or another pipe lock and recheck on entry.
int
pipe_splice_wait(struct pipe *pi, int writing, int nonblock)
{
  struct proc *pr = myproc();
  int result;
  acquire(&pi->lock);
  for (;;) {
    result = writing ? pipe_write_error(pi, pr) : 0;
    if (result) break;
    if (writing ? pipe_splice_room(pi) : pi->nread != pi->nwrite && !pi->splice_reading) {
      result = 1;
      break;
    }
    if (!writing && pi->nread == pi->nwrite && !pi->writeopen) break;
    if (nonblock) { result = -11; break; }
    result = writing ? pipe_wait(pi, &pi->writers_waiting, &pi->nwrite)
                     : pipe_wait(pi, &pi->readers_waiting, &pi->nread);
    if (result) {
      if (result == -4) result = -LINUX_ERESTARTSYS;
      break;
    }
  }
  return pipe_complete(pi, pr, writing, 0, result);
}

int
pipe_splice_write(struct pipe *pi, const char *data, uint size)
{
  struct proc *pr = myproc();
  int error, done = 0;
  acquire(&pi->lock);
  for (;;) {
    error = pipe_write_error(pi, pr);
    if (error) break;
    if (!pipe_splice_room(pi)) { error = -11; break; }
    int next_slot = pi->nread != pi->nwrite;
    if (!pi->buffer && (next_slot || (!pi->stream_page && size > PIPESIZE))) {
      error = pipe_promote_stream_locked(pi, next_slot);
      if (error) break;
      continue;
    }
    pipe_splice_put(pi, data, size, PIPE_SLOT_NOMERGE);
    done = size;
    break;
  }
  return pipe_complete(pi, pr, 1, done, error);
}

// Copy a prefix before calling a filesystem that may sleep. Readers wait for
// the reservation, but writers and resize can continue. Commit only bytes
// accepted by the destination, including after a short write or error.
int
pipe_splice_peek(struct pipe *pi, char *data, uint size)
{
  uint done = 0;
  acquire(&pi->lock);
  if (pi->splice_reading || pi->nread == pi->nwrite) {
    int error = pi->splice_reading || pi->writeopen ? -11 : 0;
    release(&pi->lock);
    return error;
  }
  pi->splice_reading = 1;
  uint offset = pi->head_offset;
  for (uint slot = pi->nread; slot != pi->nwrite && done < size; slot++) {
    uint chunk = pipe_slot_length(pi, slot) - offset;
    if (chunk > size - done) chunk = size - done;
    memmove(data + done, pipe_slot_data(pi, slot) + offset, chunk);
    done += chunk;
    offset = 0;
  }
  release(&pi->lock);
  return done;
}

void
pipe_splice_finish(struct pipe *pi, uint size)
{
  acquire(&pi->lock);
  pipe_splice_consume(pi, size);
  pi->splice_reading = 0;
  if (pi->nread != pi->nwrite) pi->read_events++;
  pipe_wake(pi->readers_waiting, &pi->nread);
  if (size) pipe_wake(pi->writers_waiting, &pi->nwrite);
  release(&pi->lock);
}

int
pipe_splice_pair(struct pipe *in, struct pipe *out, uint size, int nonblock, int duplicate)
{
  struct proc *pr = myproc();
  struct pipe *first = (uint64)in < (uint64)out ? in : out;
  struct pipe *second = first == in ? out : in;
  for (;;) {
    int ready = pipe_splice_wait(in, 0, nonblock);
    if (ready <= 0) return ready;
    ready = pipe_splice_wait(out, 1, nonblock);
    if (ready < 0) return ready;

    acquire(&out->lock);
    int error = !out->buffer ? pipe_promote_stream_locked(out, 1) : 0;
    release(&out->lock);
    if (error) return error;
    acquire(&first->lock);
    acquire(&second->lock);
    error = pipe_write_error(out, pr);
    uint done = 0;
    if (!error && out->buffer && !in->splice_reading) {
      uint offset = in->head_offset;
      for (uint slot = in->nread; slot != in->nwrite && done < size; slot++) {
        if (!pipe_splice_room(out)) break;
        uint chunk = pipe_slot_length(in, slot) - offset;
        uint flags = PIPE_SLOT_NOMERGE;
        uint source_word = *pipe_slot_end(in, slot);
        if (chunk > size - done) {
          chunk = size - done;
        } else if (!duplicate && !(source_word & PIPE_SLOT_NOMERGE)) {
          // Keep the original page's merge space even though its unread
          // payload is copied to the start of the new slot.
          flags = (source_word & ~PIPE_SLOT_LENGTH_MASK) + (offset << PIPE_SLOT_OFFSET_SHIFT);
        }
        pipe_splice_put(out, pipe_slot_data(in, slot) + offset, chunk, flags);
        done += chunk;
        offset = 0;
      }
      if (done && !duplicate) {
        pipe_splice_consume(in, done);
        pipe_wake(in->writers_waiting, &in->nwrite);
      }
    }
    release(&in->lock);
    int result = pipe_complete(out, pr, 1, done, error);
    if (result) return result;
  }
}

struct pipe_iov_cursor {
  int index;
  uint64 offset;
};

static uint
pipe_copy_slot(struct proc *pr, struct file_iovec **pages, int count,
               struct pipe_iov_cursor *cursor, char *data, uint size, int writing)
{
  uint copied = 0;
  while (copied < size) {
    if (cursor->index == count) break;
    struct file_iovec *v = file_iov_at(pages, cursor->index);
    uint64 available = v->len - cursor->offset;
    if (!available) {
      cursor->index++;
      cursor->offset = 0;
      continue;
    }
    uint chunk = size - copied;
    if (chunk > available) chunk = available;
    if (v->base > ~0UL - cursor->offset) break;
    uint64 addr = v->base + cursor->offset;
    // Account for completed user pages before a later page faults.
    uint page_left = PGSIZE - addr % PGSIZE;
    if (chunk > page_left) chunk = page_left;
    if (addr > ~0UL - chunk) break;
    int rc = writing ? copyin(pr->mm->root, pr->mm->sz, data, addr, chunk)
                     : copyout(pr->mm->root, pr->mm->sz, addr, data, chunk);
    if (rc < 0) break;
    cursor->offset += chunk;
    data += chunk;
    copied += chunk;
  }
  return copied;
}

// The pipe lock pins the empty ring. A complete page cannot be
// appended to, even after a prefix read. No shared slot is writable.
static uint
pipe_snapshot_write(struct pipe *pi, struct proc *pr, struct file_iovec *v,
                    uint64 offset, uint left)
{
  struct pipe_buffer *b = pi->buffer;
  if (!b || pi->packet_mode || pi->fifo_key || boot_info.cpu_count != 1 ||
      b->capacity > PIPE_STREAM_DEFAULT || offset > v->len ||
      left > v->len - offset || v->base + offset < v->base) return 0;
  uint n = (left < b->capacity ? left : b->capacity) / PGSIZE;
  if (n < 4 || (v->base + offset) % PGSIZE) return 0;
  void *refs[PIPE_STREAM_DEFAULT / PGSIZE];
  if (linux_mmap_snapshot_pages(pr, v->base + offset, refs, n * PGSIZE, 0, 0)
      != SNAPSHOT_NEW) return 0;
  for (uint j = 0; j < n; j++) {
    uint i = pipe_slot_index(b, pi->nwrite++);
    b->snapshot[i] = refs[j];
    b->end[i] = PGSIZE;
  }
  pi->read_events += n;
  return n * PGSIZE;
}

static int
pipe_slot_vector(struct pipe *pi, struct file_iovec **pages, int count, int total,
                 int writing, int nonblock)
{
  struct proc *pr = myproc();
  struct pipe_iov_cursor cursor = {0};
  int done = 0, error = 0;
  uint merge = pi->packet_mode ? 0 : total % PGSIZE;
  acquire(&pi->lock);
  while (done < total) {
    uint slots = pipe_queue_capacity(pi, pipe_capacity_locked(pi));
    uint queued = pi->nwrite - pi->nread;
    if (writing) {
      error = pipe_write_error(pi, pr);
      if (error) break;
      if (!queued && count == 1 && total - done >= 4 * PGSIZE) {
        uint sent = pipe_snapshot_write(pi, pr, file_iov_at(pages, 0),
                                        cursor.offset, total - done);
        if (sent) {
          cursor.offset += sent;
          done += sent;
          merge = 0;
          continue;
        }
      }
      // Linux can merge the non-page-aligned prefix into the last slot.
      // Reading part of that slot never makes its consumed prefix writable.
      uint last = queued && merge ? *pipe_slot_end(pi, pi->nwrite - 1) : 0;
      uint end = last & PIPE_SLOT_LENGTH_MASK;
      int append = end && !(last & PIPE_SLOT_NOMERGE) &&
                   merge <= PGSIZE - end - (last >> PIPE_SLOT_OFFSET_SHIFT);
      if (append || queued < slots) {
        uint slot = pi->nwrite - append;
        uint max = pi->packet_mode ? PIPE_PACKET_SIZE : PGSIZE;
        uint size = append ? merge : total - done;
        if (size > max) size = max;
        if (!pi->buffer) {
          int second_slot = queued && !append;
          if (second_slot || (!pi->stream_page && (append ? end : 0) + size > PIPESIZE)) {
            error = pipe_promote_stream_locked(pi, second_slot);
            if (error) break;
            continue;
          }
        }
        uint offset = append ? end : 0;
        if (pipe_copy_slot(pr, pages, count, &cursor, pipe_slot_data(pi, slot) + offset, size, 1) != size) {
          error = -14;
          break;
        }
        uint flags = append ? last & ~PIPE_SLOT_LENGTH_MASK : 0;
        *pipe_slot_end(pi, slot) = flags | (offset + size);
        if (!append) pi->nwrite++;
        pi->read_events++;
        done += size;
        merge = 0;
        continue;
      }
      merge = 0;
      if (nonblock) { error = -11; break; }
      pipe_wake(pi->readers_waiting, &pi->nread);
      error = pipe_wait(pi, &pi->writers_waiting, &pi->nwrite);
    } else {
      if (queued && !pi->splice_reading) {
        uint slot = pi->nread;
        uint unread = pipe_slot_length(pi, slot) - pi->head_offset;
        uint size = total - done;
        if (size > unread) size = unread;
        uint copied = pipe_copy_slot(pr, pages, count, &cursor,
                                     pipe_slot_data(pi, slot) + pi->head_offset, size, 0);
        if (!copied || (pi->packet_mode && copied != size)) { error = -14; break; }
        if (pi->packet_mode || copied == unread) {
          pipe_pop_slot(pi);
          if (pi->packet_mode || queued == slots) pi->write_events++;
        } else {
          pi->head_offset += copied;
        }
        done += copied;
        if (pi->packet_mode || copied < size) break;
        continue;
      }
      if (done || (!queued && !pi->writeopen)) break;
      if (nonblock) { error = -11; break; }
      if (killed(pr)) { error = -1; break; }
      error = pipe_wait(pi, &pi->readers_waiting, &pi->nread);
      // No bytes have been read yet. A wake may leave one ordinary
      // inline slot for this reader. Recheck all state after sleeping,
      // including capacity, since a concurrent resize can replace the ring.
      if (!error && boot_info.cpu_count == 1 && count == 1 &&
          !pi->packet_mode && !pi->splice_reading && !pi->buffer &&
          !pi->stream_page && !pi->head_offset && pi->nwrite - pi->nread == 1) {
        // An encoded splice offset or NOMERGE flag also exceeds PIPESIZE.
        uint n = pi->stream_end;
        struct file_iovec *v = file_iov_at(pages, 0);
        if (n && n <= PIPESIZE && n <= (uint)total && n <= v->len) {
          char *dst = vm_resident_span_irqoff(pr->mm->root, v->base, n, 1);
          if (dst) {
            memmove(dst, pi->data, n);
            pr->mm->copy_seq++;
            pi->nread++;
            if (pipe_queue_capacity(pi, pipe_capacity_locked(pi)) == 1)
              pi->write_events++;
            return pipe_complete(pi, pr, 0, n, 0);
          }
        }
      }
      // A miss has committed nothing. The loop retains page faults,
      // short reads, EOF, signal rechecks and another reader winning.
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
  if (pi->packet_mode || pi->linux_stream)
    return pipe_slot_vector(pi, pages, count, total, writing, nonblock);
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
