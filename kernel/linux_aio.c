#include "types.h"
#include "arch.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "fs.h"
#include "file.h"
#include "proc.h"
#include "mm.h"
#include "defs.h"
#include "page.h"
#include "boot/boot.h"
#include "linux_aio.h"
#include "linux_mmap.h"
#include "linux_poll.h"
#include "linux_signal.h"
#include "linux_system.h"
#include "syscall.h"

enum { AIO_PREAD = 0, AIO_PWRITE = 1, AIO_FSYNC = 2, AIO_FDSYNC = 3,
       AIO_RING_MAGIC = 0xa10a10a1U, AIO_GLOBAL_LIMIT = 8192 };

struct aio_event {
  uint64 data, object;
  long result, secondary;
};

struct aio_command {
  uint64 data;
  uint key, rw_flags;
  ushort opcode;
  short priority;
  uint fd;
  uint64 buffer, bytes;
  long offset;
  uint64 reserved;
  uint flags, eventfd;
};

struct aio_ring {
  uint id, count, head, tail, magic, compat, incompat, header_length;
  struct aio_event events[];
};

_Static_assert(sizeof(struct aio_event) == 32 && sizeof(struct aio_ring) == 32 &&
               sizeof(struct aio_command) == 64, "Linux LP64 AIO layouts");

enum { AIO_MAX_EVENTS = (PGSIZE - sizeof(struct aio_ring)) / sizeof(struct aio_event) - 1 };

struct aio_context {
  struct aio_context *next;
  struct sleeplock work;
  struct mm_context *mm;
  struct aio_ring *ring; // page pin, independent of the userspace mapping
  uint64 address;
  uint capacity, producer, consumer, refs;
  int closed;
};

static struct spinlock aio_lock = {.name = "aio contexts"};
static struct aio_context *contexts;
static uint allocated_events;

uint
linux_aio_max_events(void)
{
  return AIO_GLOBAL_LIMIT;
}

static int
ring_mapped(struct aio_context *ctx)
{
  struct mm_context *mm = ctx->mm;
  mm_pt_lock(mm);
  pte_t *pte = walk(mm->root, ctx->address, 0);
  int mapped = pte && (*pte & PTE_V) && pte_is_leaf(*pte) &&
               pte_is_user(*pte) && pa_to_kva(PTE2PA(*pte)) == (uint64)ctx->ring;
  mm_pt_unlock(mm);
  return mapped;
}

static void
context_free(struct aio_context *ctx)
{
  kfree(ctx->ring);
  kfree(ctx);
}

static void
context_put(struct aio_context *ctx)
{
  acquire(&aio_lock);
  int last = --ctx->refs == 0;
  release(&aio_lock);
  if (last) context_free(ctx);
}

static struct aio_context *
context_get(struct mm_context *mm, uint64 address)
{
  acquire(&aio_lock);
  struct aio_context *ctx = contexts;
  while (ctx && (ctx->mm != mm || ctx->address != address)) ctx = ctx->next;
  if (ctx) ctx->refs++;
  release(&aio_lock);
  return ctx;
}

void
linux_aio_release_mm(struct mm_context *mm)
{
  // The final live thread has left syscall execution. No new lookup can
  // start in this mm and the VM teardown owns its user mappings.
  acquire(&aio_lock);
  struct aio_context *closed = 0;
  struct aio_context **slot = &contexts;
  while (*slot) {
    struct aio_context *ctx = *slot;
    if (ctx->mm != mm) { slot = &ctx->next; continue; }
    if (ctx->refs != 1) panic("aio contexts still in use");
    *slot = ctx->next;
    allocated_events -= ctx->capacity;
    ctx->next = closed;
    closed = ctx;
  }
  release(&aio_lock);
  while (closed) {
    struct aio_context *next = closed->next;
    context_free(closed);
    closed = next;
  }
}

uint64
sys_linux_io_setup(void)
{
  uint64 requested, address;
  argaddr(0, &requested);
  argaddr(1, &address);
  struct proc *p = myproc();
  struct mm_context *mm = p->mm;
  if ((int)(uint)requested <= 0) return -22;
  uint limit = requested;
  linux_mmap_prepare_user(p, address, sizeof(uint64), 2);
  uint64 existing;
  if (copyin(mm->root, mm->sz, (char *)&existing, address, sizeof(existing))) return -14;
  if (existing) return -22;
  if (limit > AIO_MAX_EVENTS) return -11;
  struct aio_context *ctx = kalloc();
  if (!ctx) return -12;
  memset(ctx, 0, sizeof(*ctx));
  initsleeplock(&ctx->work, "aio requests");
  ctx->mm = mm;
  ctx->capacity = limit;
  ctx->refs = 1;
  acquire(&aio_lock);
  if (limit > AIO_GLOBAL_LIMIT - allocated_events) {
    release(&aio_lock);
    kfree(ctx);
    return -11;
  }
  allocated_events += limit;
  release(&aio_lock);

  mm_vm_lock(mm);
  long result = linux_mmap(p, 0, PGSIZE, 3, LINUX_MAP_ANONYMOUS | LINUX_MAP_SHARED, 0, 0);
  if (result < 0) goto rollback;
  ctx->address = result;
  // A user may have unmapped an earlier ring without destroying it.
  struct aio_context *stale = context_get(mm, ctx->address);
  if (stale) {
    context_put(stale);
    result = -11;
    goto unmap;
  }
  result = linux_madvise(p, ctx->address, PGSIZE, 10); // MADV_DONTFORK
  if (result) goto unmap;
  mm_pt_lock(mm);
  pte_t *pte = walk(mm->root, ctx->address, 0);
  if (pte && (*pte & PTE_V) && pte_is_leaf(*pte) && pte_is_user(*pte)) {
    ctx->ring = (void *)pa_to_kva(PTE2PA(*pte));
    page_get(ctx->ring);
  }
  mm_pt_unlock(mm);
  if (!ctx->ring) { result = -12; goto unmap; }

  ctx->ring->count = limit + 1;
  ctx->ring->magic = AIO_RING_MAGIC;
  ctx->ring->compat = 1;
  ctx->ring->header_length = sizeof(*ctx->ring);
  if (copyout(mm->root, mm->sz, address, (char *)&ctx->address, sizeof(ctx->address))) {
    result = -14;
    goto unmap;
  }
  acquire(&aio_lock);
  ctx->next = contexts;
  contexts = ctx;
  __atomic_store_n(&mm->aio_used, 1, __ATOMIC_RELEASE);
  release(&aio_lock);
  mm_vm_unlock(mm);
  return 0;
unmap:
  (void)linux_munmap(p, ctx->address, PGSIZE);
rollback:
  mm_vm_unlock(mm);
  acquire(&aio_lock);
  allocated_events -= limit;
  release(&aio_lock);
  if (ctx->ring) context_free(ctx);
  else kfree(ctx);
  return result;
}

uint64
sys_linux_io_destroy(void)
{
  uint64 address;
  argaddr(0, &address);
  struct proc *p = myproc();
  struct mm_context *mm = p->mm;
  struct aio_context *ctx = context_get(mm, address);
  if (!ctx) return -22;
  acquiresleep(&ctx->work);
  int closed = ctx->closed;
  if (!closed) {
    ctx->closed = 1;
    acquire(&aio_lock);
    struct aio_context **link = &contexts;
    while (*link != ctx) link = &(*link)->next;
    *link = ctx->next;
    allocated_events -= ctx->capacity;
    ctx->refs--; // table reference
    release(&aio_lock);
  }
  releasesleep(&ctx->work);
  if (!closed) {
    linux_poll_notify();
    mm_vm_lock(mm);
    if (ring_mapped(ctx)) (void)linux_munmap(p, address, PGSIZE);
    mm_vm_unlock(mm);
  }
  context_put(ctx);
  return closed ? -22 : 0;
}

static uint
advance(const struct aio_context *ctx, uint index)
{
  return index == ctx->capacity ? 0 : index + 1;
}

static uint
distance(const struct aio_context *ctx, uint from, uint to)
{
  return to >= from ? to - from : ctx->capacity + 1 - (from - to);
}

static void
sync_consumer(struct aio_context *ctx)
{
  uint head = __atomic_load_n(&ctx->ring->head, __ATOMIC_ACQUIRE);
  if (head <= ctx->capacity &&
      distance(ctx, ctx->consumer, head) <= distance(ctx, ctx->consumer, ctx->producer))
    ctx->consumer = head;
}

static int
execute_request(struct proc *p, uint64 address, struct aio_event *event)
{
  struct aio_command cmd;
  if (copyin(p->mm->root, p->mm->sz, (char *)&cmd, address, sizeof(cmd))) return -14;
  if (cmd.reserved || cmd.flags || cmd.rw_flags || cmd.priority || cmd.offset < 0 ||
      cmd.bytes > 0x7ffff000) return -22;
  if (cmd.fd > 0x7fffffff) return -9;
  struct file *f = proc_fdget(p, cmd.fd);
  if (!f) return -9;
  int writing = cmd.opcode == AIO_PWRITE;
  int fsync = cmd.opcode == AIO_FSYNC || cmd.opcode == AIO_FDSYNC;
  long ret = -95;
  if (!(writing || fsync || cmd.opcode == AIO_PREAD)) ret = -22;
  else if (!fsync && (writing ? !f->writable : !f->readable)) ret = -9;
  else if (fileseekable(f) && f->type != FD_PROC) {
    if (fsync) ret = filesync(f);
    else {
      linux_mmap_prepare_user(p, cmd.buffer, cmd.bytes, writing ? 1 : 2);
      ret = writing ? linux_fsize_result(filepwrite(f, cmd.buffer, cmd.bytes, cmd.offset)) :
                      filepread(f, cmd.buffer, cmd.bytes, cmd.offset);
    }
    if (ret != -LINUX_EQUIESCE) {
      if (ret == -LINUX_ERESTARTSYS) ret = -4;
      *event = (struct aio_event){.data = cmd.data, .object = address, .result = ret};
      ret = 0;
    }
  }
  fileclose(f);
  return ret;
}

uint64
sys_linux_io_submit(void)
{
  uint64 address, raw, commands;
  argaddr(0, &address);
  argaddr(1, &raw);
  argaddr(2, &commands);
  if ((long)raw < 0) return -22;
  struct proc *p = myproc();
  struct aio_context *ctx = context_get(p->mm, address);
  if (!ctx) return -22;
  int error = acquiresleep_interruptible(&ctx->work);
  int done = 0;
  if (error) goto release_ref;
  if (ctx->closed || !ring_mapped(ctx)) { error = -22; goto unlock; }
  sync_consumer(ctx);
  uint64 count = raw > ctx->capacity ? ctx->capacity : raw;
  while ((uint64)done < count) {
    uint next = advance(ctx, ctx->producer);
    if (next == ctx->consumer) { error = -11; break; }
    uint64 item;
    uint64 offset = (uint64)done * sizeof(item);
    if (commands > ~0UL - offset ||
        copyin(p->mm->root, p->mm->sz, (char *)&item, commands + offset, sizeof(item))) {
      error = -14;
      break;
    }
    struct aio_event event;
    error = execute_request(p, item, &event);
    if (error) break;
    ctx->ring->events[ctx->producer] = event;
    ctx->producer = next;
    __atomic_store_n(&ctx->ring->tail, next, __ATOMIC_RELEASE);
    done++;
  }
unlock:
  releasesleep(&ctx->work);
release_ref:
  if (done) linux_poll_notify();
  context_put(ctx);
  return done ? done : error;
}

uint64
sys_linux_io_cancel(void)
{
  uint64 address, command;
  argaddr(0, &address);
  argaddr(1, &command);
  struct proc *p = myproc();
  uint key;
  if (command > ~0UL - __builtin_offsetof(struct aio_command, key) ||
      copyin(p->mm->root, p->mm->sz, (char *)&key,
             command + __builtin_offsetof(struct aio_command, key), sizeof(key)))
    return -14;
  struct aio_context *ctx = context_get(p->mm, address);
  if (!ctx) return -22;
  // Regular file requests in this implementation have no cancellation callback.
  context_put(ctx);
  return -22;
}

struct aio_timespec {
  long seconds, nanoseconds;
};

uint64
sys_linux_io_getevents(void)
{
  uint64 address, min, max, events, timeout;
  argaddr(0, &address);
  argaddr(1, &min);
  argaddr(2, &max);
  argaddr(3, &events);
  argaddr(4, &timeout);
  if ((long)max < 0 || min > max) return -22;
  struct proc *p = myproc();
  struct aio_context *ctx = context_get(p->mm, address);
  if (!ctx) return -22;
  struct linux_wait_restart *saved = &p->wait_restart;
  uint64 deadline = saved->active ? saved->wanted : 0;
  int error = 0;
  if (!saved->active && timeout) {
    struct aio_timespec time;
    if (copyin(p->mm->root, p->mm->sz, (char *)&time, timeout, sizeof(time))) {
      error = -14;
      goto release_ref;
    }
    if (time.seconds < 0 || time.nanoseconds < 0 || time.nanoseconds >= 1000000000L) {
      error = -22;
      goto release_ref;
    }
    uint64 ns = (uint64)time.seconds > (~0UL - time.nanoseconds) / 1000000000UL
                    ? ~0UL : (uint64)time.seconds * 1000000000UL + time.nanoseconds;
    uint64 now = r_time(), ticks = clock_ns_to_ticks(ns);
    deadline = ticks > ~0UL - now ? ~0UL : now + ticks;
    if (!deadline) deadline = 1;
    saved->active = 1;
    saved->nr = LINUX_SYS_io_getevents;
    saved->wanted = deadline;
  }

  uint count = max > ctx->capacity ? ctx->capacity : max;
  uint64 bytes = (uint64)count * sizeof(struct aio_event);
  if (events > ~0UL - bytes) { error = -14; goto release_ref; }
  linux_mmap_prepare_user(p, events, bytes, 2);

  for (;;) {
    struct poll_generation generation = linux_poll_sample(p);
    error = acquiresleep_interruptible(&ctx->work);
    if (error) break;
    if (ctx->closed || !ring_mapped(ctx)) {
      releasesleep(&ctx->work);
      error = -22;
      break;
    }
    sync_consumer(ctx);
    uint available = distance(ctx, ctx->consumer, ctx->producer);
    int expired = deadline && r_time() >= deadline;
    if (available >= min || expired || available == count) {
      uint take = available < count ? available : count;
      int done = 0;
      for (uint i = 0; i < take; i++) {
        struct aio_event event = ctx->ring->events[ctx->consumer];
        if (copyout(p->mm->root, p->mm->sz, events + i * sizeof(event),
                    (char *)&event, sizeof(event))) {
          error = -14;
          break;
        }
        ctx->consumer = advance(ctx, ctx->consumer);
        __atomic_store_n(&ctx->ring->head, ctx->consumer, __ATOMIC_RELEASE);
        done++;
      }
      if (done) error = done;
      releasesleep(&ctx->work);
      break;
    }
    releasesleep(&ctx->work);
    error = linux_poll_wait(p, generation, deadline);
    if (error) break;
  }
release_ref:
  context_put(ctx);
  return error == -LINUX_ERESTARTSYS ? -4 : error;
}
