#include "types.h"
#include "arch.h"
#include "param.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "fs.h"
#include "file.h"
#include "fcntl.h"
#include "proc.h"
#include "page.h"
#include "defs.h"
#include "boot/boot.h"
#include "linux_memfd.h"
#include "linux_system.h"

#define MEMFD_CHUNK_PAGES (PGSIZE / sizeof(uint64) - 3)
#define MEMFD_MAX_OFFSET 0x7fffffffffffffffUL
#define MEMFD_MAX_RW (0x7fffffffU & ~(PGSIZE - 1))
#define MEMFD_BLOCKS_PER_PAGE (PGSIZE / 512)
#define MEMFD_ALL_SEALS (LINUX_F_SEAL_SEAL | LINUX_F_SEAL_SHRINK | \
                         LINUX_F_SEAL_GROW | LINUX_F_SEAL_WRITE)

struct memfd_chunk {
  uint64 index;
  struct memfd_chunk *next;
  uint used;
  char *pages[MEMFD_CHUNK_PAGES];
};

struct linux_memfd {
  // Mutations serialize across open file descriptions. Copying to and
  // from user memory can fault, so it must never hold state_lock.
  struct sleeplock writer_lock;
  struct spinlock state_lock;
  struct linux_memfd_info info;
  uint refs;
  uint seals;
  uint writable_mappings;
  struct linux_memfd_mapping *mappings;
  uint64 invalidation;
  uint64 punched_offset;
  char *punched_page;
  struct memfd_chunk *chunks;
  char name[LINUX_MEMFD_NAME_MAX + 1];
};

struct memfd_iov_cursor {
  struct file_iovec **pages;
  int count, index;
  uint64 offset;
};

_Static_assert(sizeof(struct memfd_chunk) == PGSIZE, "memfd chunks fill one page");
_Static_assert(sizeof(struct linux_memfd) <= PGSIZE, "memfd object fits one page");

static uint64 next_memfd_ino;

static uint64
memfd_now(void)
{
  uint64 now;
  return boot_realtime_ns(&now) < 0 ? 0 : now;
}

struct linux_memfd *
linux_memfd_create(const char *name, uint flags, uint uid, uint gid)
{
  struct linux_memfd *object = kalloc();
  if (!object)
    return 0;
  memset(object, 0, sizeof(*object));
  initsleeplock(&object->writer_lock, "memfd writer");
  initlock(&object->state_lock, "memfd pages");
  object->refs = 1;
  safestrcpy(object->name, name, sizeof(object->name));
  if (!(flags & LINUX_MFD_ALLOW_SEALING))
    object->seals = LINUX_F_SEAL_SEAL;
  object->info.ino = __atomic_add_fetch(&next_memfd_ino, 1, __ATOMIC_RELAXED);
  object->info.uid = uid;
  object->info.gid = gid;
  object->info.mode = 0100777;
  uint64 now = memfd_now();
  object->info.atime_ns = object->info.mtime_ns = object->info.ctime_ns = now;
  return object;
}

static void
memfd_free_chunks(struct memfd_chunk *chunk)
{
  while (chunk) {
    struct memfd_chunk *next = chunk->next;
    for (uint i = 0; i < MEMFD_CHUNK_PAGES; ++i)
      if (chunk->pages[i])
        kfree(chunk->pages[i]);
    kfree(chunk);
    chunk = next;
  }
}

void
linux_memfd_get(struct linux_memfd *object)
{
  acquire(&object->state_lock);
  if (!object->refs || object->refs == ~(uint)0) panic("memfd get");
  object->refs++;
  release(&object->state_lock);
}

void
linux_memfd_put(struct linux_memfd *object)
{
  acquire(&object->state_lock);
  if (!object->refs) panic("memfd put");
  int last = --object->refs == 0;
  release(&object->state_lock);
  if (!last) return;
  if (object->mappings || object->writable_mappings || object->punched_page)
    panic("memfd free with mappings");
  memfd_free_chunks(object->chunks);
  kfree(object);
}

int
linux_memfd_readlink(const struct linux_memfd *object, char *out, uint capacity)
{
  const char *parts[] = {"/memfd:", object->name, " (deleted)"};
  uint copied = 0;
  for (uint i = 0; i < sizeof(parts) / sizeof(parts[0]) && copied < capacity; i++) {
    uint count = strlen(parts[i]);
    if (count > capacity - copied) count = capacity - copied;
    memmove(out + copied, parts[i], count);
    copied += count;
  }
  return copied;
}

void
linux_memfd_stat(struct linux_memfd *object, struct linux_memfd_info *info)
{
  acquire(&object->state_lock);
  *info = object->info;
  release(&object->state_lock);
}

int
linux_memfd_get_seals(struct linux_memfd *object)
{
  acquire(&object->state_lock);
  int seals = object->seals;
  release(&object->state_lock);
  return seals;
}

int
linux_memfd_add_seals(struct linux_memfd *object, uint seals, int writable)
{
  if (!writable)
    return -1;
  if (seals & ~MEMFD_ALL_SEALS)
    return -22;
  if (acquiresleep_interruptible(&object->writer_lock) < 0)
    return -LINUX_ERESTARTSYS;
  acquire(&object->state_lock);
  int error = 0;
  if (object->seals & LINUX_F_SEAL_SEAL)
    error = -1;
  else if ((seals & LINUX_F_SEAL_WRITE) && !(object->seals & LINUX_F_SEAL_WRITE) &&
           object->writable_mappings)
    error = -16;
  else
    object->seals |= seals;
  release(&object->state_lock);
  releasesleep(&object->writer_lock);
  return error;
}

// Chunks are sorted by file page index and own only their resident pages.
// Hold state_lock for directory lookups and changes.
static struct memfd_chunk **
memfd_chunk_link(struct linux_memfd *object, uint64 index)
{
  struct memfd_chunk **link = &object->chunks;
  while (*link && (*link)->index < index)
    link = &(*link)->next;
  return link;
}

static char *
memfd_page(struct linux_memfd *object, uint64 number, int allocate)
{
  uint64 index = number / MEMFD_CHUNK_PAGES;
  uint slot = number % MEMFD_CHUNK_PAGES;
  struct memfd_chunk **link = memfd_chunk_link(object, index);
  struct memfd_chunk *chunk = *link;
  if (chunk && chunk->index == index && chunk->pages[slot])
    return chunk->pages[slot];
  if (!allocate)
    return 0;

  char *page = kalloc();
  if (!page)
    return 0;
  if (!chunk || chunk->index != index) {
    chunk = kalloc();
    if (!chunk) {
      kfree(page);
      return 0;
    }
    memset(chunk, 0, sizeof(*chunk));
    chunk->index = index;
    chunk->next = *link;
    *link = chunk;
  }
  memset(page, 0, PGSIZE);
  chunk->pages[slot] = page;
  ++chunk->used;
  object->info.blocks += MEMFD_BLOCKS_PER_PAGE;
  return page;
}

// The writer has published the new EOF or detached the punched page.
// No object lock is held while taking another address space's PT lock.
static void
memfd_invalidate(struct linux_memfd *object, uint64 generation,
                 uint64 first, uint64 end, const char *page)
{
  for (;;) {
    acquire(&object->state_lock);
    struct linux_memfd_mapping *mapping = object->mappings;
    while (mapping && mapping->invalidated == generation)
      mapping = mapping->next;
    if (!mapping) {
      release(&object->state_lock);
      return;
    }

    struct mm_context *mm = mapping->mm;
    mm_get(mm);
    for (; mapping; mapping = mapping->next)
      if (mapping->mm == mm) mapping->invalidated = generation;
    release(&object->state_lock);
    linux_mmap_invalidate_memfd(mm, object, first, end, page);
    mm_put(mm);
  }
}

int
linux_memfd_truncate(struct linux_memfd *object, uint64 size)
{
  if (size > MEMFD_MAX_OFFSET)
    return -22;
  uint64 limit = linux_fsize_current();
  if (acquiresleep_interruptible(&object->writer_lock) < 0)
    return -LINUX_ERESTARTSYS;
  uint64 now = memfd_now();
  struct memfd_chunk *discard = 0;
  uint64 generation = 0, first = 0;
  int error = 0;
  acquire(&object->state_lock);
  uint64 old_size = object->info.size;
  error = linux_fsize_grow(limit, old_size, size);
  if (error) goto out;
  if ((size < old_size && (object->seals & LINUX_F_SEAL_SHRINK)) ||
      (size > old_size && (object->seals & LINUX_F_SEAL_GROW))) {
    error = -1;
    goto out;
  }
  if (size == old_size)
    goto out;
  if (size < old_size) {
    if (object->mappings)
      generation = ++object->invalidation;
    uint tail = size % PGSIZE;
    if (tail) {
      char *page = memfd_page(object, size / PGSIZE, 0);
      if (page)
        memset(page + tail, 0, PGSIZE - tail);
    }
    first = size / PGSIZE + (tail != 0);
    uint64 index = first / MEMFD_CHUNK_PAGES;
    uint slot = first % MEMFD_CHUNK_PAGES;
    struct memfd_chunk **link = memfd_chunk_link(object, index);
    struct memfd_chunk *chunk = *link;
    if (slot && chunk && chunk->index == index) {
      for (uint i = slot; i < MEMFD_CHUNK_PAGES; ++i) {
        if (!chunk->pages[i])
          continue;
        kfree(chunk->pages[i]);
        chunk->pages[i] = 0;
        --chunk->used;
        object->info.blocks -= MEMFD_BLOCKS_PER_PAGE;
      }
      if (chunk->used)
        link = &chunk->next;
    }
    discard = *link;
    *link = 0;
    for (chunk = discard; chunk; chunk = chunk->next)
      object->info.blocks -= (uint64)chunk->used * MEMFD_BLOCKS_PER_PAGE;
  }
  object->info.size = size;
  if (now)
    object->info.mtime_ns = object->info.ctime_ns = now;
out:
  release(&object->state_lock);
  if (generation)
    memfd_invalidate(object, generation, first * PGSIZE, MEMFD_MAX_OFFSET, 0);
  memfd_free_chunks(discard);
  releasesleep(&object->writer_lock);
  return error;
}

// The writer lock covers reservation and commit. The staged pages are never
// published to readers until the entire allocation has succeeded.
static void
memfd_commit_reserved(struct linux_memfd *object, struct linux_memfd *pending)
{
  struct memfd_chunk **link = &object->chunks;
  for (struct memfd_chunk *added = pending->chunks; added;) {
    struct memfd_chunk *next = added->next;
    while (*link && (*link)->index < added->index) link = &(*link)->next;
    struct memfd_chunk *existing = *link;
    if (!existing || existing->index != added->index) {
      added->next = existing;
      *link = added;
    } else {
      for (uint i = 0; i < MEMFD_CHUNK_PAGES; ++i) {
        if (!added->pages[i]) continue;
        // A mapping may have faulted this offset during allocation.
        if (existing->pages[i]) {
          kfree(added->pages[i]);
          pending->info.blocks -= MEMFD_BLOCKS_PER_PAGE;
        } else {
          existing->pages[i] = added->pages[i];
          ++existing->used;
        }
      }
      kfree(added);
    }
    link = &(*link)->next;
    added = next;
  }
  object->info.blocks += pending->info.blocks;
}

static int
memfd_reserve_range(struct linux_memfd *object, uint64 offset, uint64 end, int keep_size)
{
  struct linux_memfd pending = {0};
  uint64 end_page = (end + PGSIZE - 1) / PGSIZE;
  for (uint64 page = offset / PGSIZE; page < end_page; ++page) {
    if (killed(myproc())) {
      memfd_free_chunks(pending.chunks);
      return -4;
    }
    acquire(&object->state_lock);
    int exists = memfd_page(object, page, 0) != 0;
    release(&object->state_lock);
    if (!exists && !memfd_page(&pending, page, 1)) {
      memfd_free_chunks(pending.chunks);
      return -12;
    }
  }
  uint64 now = memfd_now();
  acquire(&object->state_lock);
  memfd_commit_reserved(object, &pending);
  if (!keep_size && end > object->info.size) object->info.size = end;
  if (now) object->info.mtime_ns = object->info.ctime_ns = now;
  release(&object->state_lock);
  return 0;
}

static void
memfd_punch_range(struct linux_memfd *object, uint64 offset, uint64 end, uint64 now)
{
  uint64 next = offset / PGSIZE;
  uint64 last = (end - 1) / PGSIZE;
  acquire(&object->state_lock);
  struct memfd_chunk **link = memfd_chunk_link(object, next / MEMFD_CHUNK_PAGES);

  while (*link && next <= last) {
    struct memfd_chunk *chunk = *link;
    uint64 first = chunk->index * MEMFD_CHUNK_PAGES;
    if (first > last) break;
    if (next < first) next = first;

    for (; next <= last && next - first < MEMFD_CHUNK_PAGES; ++next) {
      uint slot = next - first;
      char *page = chunk->pages[slot];
      if (!page) continue;
      uint64 page_offset = next * PGSIZE;
      uint begin = offset > page_offset ? offset - page_offset : 0;
      uint finish = end - page_offset < PGSIZE ? end - page_offset : PGSIZE;
      if (begin || finish != PGSIZE) {
        memset(page + begin, 0, finish - begin);
        continue;
      }

      chunk->pages[slot] = 0;
      --chunk->used;
      object->info.blocks -= MEMFD_BLOCKS_PER_PAGE;
      if (!object->mappings) {
        kfree(page);
        continue;
      }

      // Keep the retired page pinned so fork can distinguish it from a
      // private COW page and a fault can safely install a zero replacement.
      uint64 generation = ++object->invalidation;
      object->punched_offset = page_offset;
      object->punched_page = page;
      release(&object->state_lock);
      memfd_invalidate(object, generation, page_offset, page_offset + PGSIZE, page);
      acquire(&object->state_lock);
      object->punched_page = 0;
      kfree(page);
    }

    // A fault may have inserted an earlier chunk while invalidation ran.
    // Recheck the predecessor before unlinking this now-empty chunk.
    link = memfd_chunk_link(object, chunk->index);
    if (chunk->used) {
      link = &chunk->next;
    } else {
      *link = chunk->next;
      kfree(chunk);
    }
  }
  if (now) object->info.mtime_ns = object->info.ctime_ns = now;
  release(&object->state_lock);
}

int
linux_memfd_fallocate(struct linux_memfd *object, int mode, uint64 offset, uint64 length)
{
  enum { KEEP_SIZE = 1, PUNCH_HOLE = 2 };
  if (mode != 0 && mode != KEEP_SIZE && mode != (KEEP_SIZE | PUNCH_HOLE)) return -95;
  if (offset > MEMFD_MAX_OFFSET || !length || length > MEMFD_MAX_OFFSET) return -22;
  if (length > MEMFD_MAX_OFFSET - offset) return -27;
  uint64 limit = linux_fsize_current();
  if (acquiresleep_interruptible(&object->writer_lock) < 0) return -LINUX_ERESTARTSYS;
  uint64 end = offset + length;
  uint64 now = mode & PUNCH_HOLE ? memfd_now() : 0;
  int error = 0;
  acquire(&object->state_lock);
  if (mode & PUNCH_HOLE) {
    if (object->seals & LINUX_F_SEAL_WRITE)
      error = -1;
  } else {
    // Like Linux shmem, KEEP_SIZE also checks the requested allocation end.
    // Punching a hole never allocates or grows the file.
    error = linux_fsize_grow(limit, object->info.size, end);
    if (!error && (object->seals & LINUX_F_SEAL_GROW) && end > object->info.size)
      error = -1;
  }
  release(&object->state_lock);
  if (!error) {
    if (mode & PUNCH_HOLE)
      memfd_punch_range(object, offset, end, now);
    else
      error = memfd_reserve_range(object, offset, end, mode & KEEP_SIZE);
  }
  releasesleep(&object->writer_lock);
  return error;
}

// Keep each copy within one user page, so a fault preserves the completed
// prefix even when user iovecs and file pages have different alignments.
static uint
memfd_copy_user(struct memfd_iov_cursor *cursor, char *data, uint size, int writing)
{
  struct mm_context *mm = myproc()->mm;
  uint done = 0;
  while (done < size && cursor->index < cursor->count) {
    const struct file_iovec *span = file_iov_at(cursor->pages, cursor->index);
    if (cursor->offset == span->len) {
      ++cursor->index;
      cursor->offset = 0;
      continue;
    }
    if (cursor->offset > ~0UL - span->base)
      break;
    uint64 address = span->base + cursor->offset;
    uint take = PGSIZE - (address % PGSIZE);
    if (take > size - done)
      take = size - done;
    if (take > span->len - cursor->offset)
      take = span->len - cursor->offset;
    int rc = writing ? copyin(mm->root, mm->sz, data + done, address, take) :
                       copyout(mm->root, mm->sz, address, data + done, take);
    if (rc < 0)
      break;
    cursor->offset += take;
    done += take;
  }
  return done;
}

static long
memfd_read(struct linux_memfd *object, struct memfd_iov_cursor *cursor,
           char *scratch, uint total, uint64 position, int noatime)
{
  uint done = 0;
  int error = 0;
  while (done < total) {
    uint inside = position % PGSIZE;
    uint take = PGSIZE - inside;
    if (take > total - done)
      take = total - done;

    acquire(&object->state_lock);
    if (position >= object->info.size) {
      release(&object->state_lock);
      break;
    }
    uint64 available = object->info.size - position;
    if (take > available)
      take = available;
    char *page = memfd_page(object, position / PGSIZE, 0);
    if (page)
      memmove(scratch, page + inside, take);
    else
      memset(scratch, 0, take);
    release(&object->state_lock);

    uint copied = memfd_copy_user(cursor, scratch, take, 0);
    position += copied;
    done += copied;
    if (copied != take) {
      error = -14;
      break;
    }
  }
  if (done && !noatime) {
    uint64 now = memfd_now();
    acquire(&object->state_lock);
    if (now)
      object->info.atime_ns = now;
    release(&object->state_lock);
  }
  return done ? (long)done : error;
}

static long
memfd_write(struct linux_memfd *object, struct memfd_iov_cursor *cursor,
            char *scratch, uint total, uint64 *position, int append)
{
  uint64 limit = linux_fsize_current();
  if (acquiresleep_interruptible(&object->writer_lock) < 0)
    return -LINUX_ERESTARTSYS;
  acquire(&object->state_lock);
  if (append)
    *position = object->info.size;
  uint64 size = object->info.size;
  int seals = object->seals;
  uint64 offset = *position;
  int allowed = linux_fsize_write_count(limit, offset, total);
  release(&object->state_lock);
  if (allowed < 0) {
    releasesleep(&object->writer_lock);
    return allowed;
  }
  total = allowed;
  if ((uint64)total > MEMFD_MAX_OFFSET - offset)
    total = MEMFD_MAX_OFFSET - offset;

  uint64 now = memfd_now();
  uint done = 0;
  int error = total ? 0 : -27;
  while (done < total) {
    uint inside = offset % PGSIZE;
    uint take = PGSIZE - inside;
    if (take > total - done)
      take = total - done;

    // Like Linux, prepare the source first, then check seals at write-begin
    // for each file page. A later failure preserves earlier completed pages.
    uint copied = memfd_copy_user(cursor, scratch, take, 1);
    if (!copied) {
      error = -14;
      break;
    }
    if ((seals & LINUX_F_SEAL_WRITE) ||
        ((seals & LINUX_F_SEAL_GROW) && offset + take > size)) {
      error = -1;
      break;
    }

    acquire(&object->state_lock);
    char *page = memfd_page(object, offset / PGSIZE, 1);
    if (!page) {
      release(&object->state_lock);
      error = -12;
      break;
    }
    memmove(page + inside, scratch, copied);
    offset += copied;
    done += copied;
    if (offset > object->info.size)
      object->info.size = offset;
    if (now)
      object->info.mtime_ns = object->info.ctime_ns = now;
    release(&object->state_lock);

    if (copied != take) {
      error = -14;
      break;
    }
  }
  releasesleep(&object->writer_lock);
  return done ? (long)done : error;
}

long
linux_memfd_io(struct linux_memfd *object, struct file_iovec **pages, int count, int total,
               int writing, uint64 offset, uint flags, uint64 *next_offset)
{
  if (count < 0 || count > FILE_IOV_MAX || total < 0 || offset > MEMFD_MAX_OFFSET)
    return -22;
  if ((uint)total > MEMFD_MAX_RW)
    total = MEMFD_MAX_RW;
  if ((uint64)total > MEMFD_MAX_OFFSET - offset)
    return -22;
  if (!total)
    return 0;
  if (!writing) {
    acquire(&object->state_lock);
    int at_eof = offset >= object->info.size;
    release(&object->state_lock);
    if (at_eof)
      return 0;
  }

  char *scratch = kalloc();
  if (!scratch)
    return -12;
  struct memfd_iov_cursor cursor = {.pages = pages, .count = count};
  long result = writing ? memfd_write(object, &cursor, scratch, total, &offset, flags & LINUX_O_APPEND) :
                          memfd_read(object, &cursor, scratch, total, offset, flags & LINUX_O_NOATIME);
  kfree(scratch);
  if (result > 0 && next_offset)
    *next_offset = offset + (uint64)result;
  return result;
}

int
linux_memfd_map_open(struct linux_memfd *object, struct linux_memfd_mapping *mapping,
                     struct mm_context *mm, int shared, int fd_writable, int prot_write)
{
  if (shared && prot_write && !fd_writable)
    return -13;
  int writable = shared && fd_writable;
  int error = 0;
  acquire(&object->state_lock);
  if (writable && (object->seals & LINUX_F_SEAL_WRITE))
    error = -1;
  else {
    mm_get(mm);
    *mapping = (struct linux_memfd_mapping){
      .next = object->mappings, .object = object, .mm = mm,
      .invalidated = object->invalidation, .refs = 1, .may_write = writable,
    };
    object->mappings = mapping;
    object->writable_mappings += writable;
  }
  release(&object->state_lock);
  return error;
}

void
linux_memfd_map_close(struct linux_memfd_mapping *mapping)
{
  struct linux_memfd *object = mapping->object;
  acquire(&object->state_lock);
  struct linux_memfd_mapping **link = &object->mappings;
  while (*link && *link != mapping)
    link = &(*link)->next;
  if (!*link || (mapping->may_write && !object->writable_mappings))
    panic("memfd mapping reference");
  *link = mapping->next;
  object->writable_mappings -= mapping->may_write;
  release(&object->state_lock);
  mm_put(mapping->mm);
}

int
linux_memfd_fork_copy(struct linux_memfd *object, uint64 offset, const char *page)
{
  acquire(&object->state_lock);
  int copy = offset < object->info.size &&
    page != memfd_page(object, offset / PGSIZE, 0) &&
    !(page == object->punched_page && offset == object->punched_offset);
  release(&object->state_lock);
  return copy;
}

int
linux_memfd_map_page(struct linux_memfd *object, uint64 offset, char **page)
{
  if (offset % PGSIZE)
    return -22;
  int error = 0;
  acquire(&object->state_lock);
  *page = 0;
  if (offset < object->info.size) {
    *page = memfd_page(object, offset / PGSIZE, 1);
    if (*page)
      page_get(*page);
    else
      error = -12;
  }
  release(&object->state_lock);
  return error;
}

int
linux_memfd_map_eof(struct linux_memfd *object, uint64 offset)
{
  acquire(&object->state_lock);
  int eof = offset >= object->info.size;
  release(&object->state_lock);
  return eof;
}
