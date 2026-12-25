// Public adapter for B's pinned backend. No user pointer enters lwext4.
#include "types.h"
#include "arch.h"
#include "param.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "proc.h"
#include "linux_dac.h"
#include "defs.h"
#include "fs.h"
#include "file.h"
#include "stat.h"
#include "boot/boot.h"
#include "disk.h"
#include "page.h"
#include "fcntl.h"
#include "linux_dac.h"
#include "linux_mount.h"
#include "linux_system.h"
#include "linux_signal.h"
#include "linux_inotify.h"
#include "linux_device.h"
#include "ext4_rw.h"
#include "lwext4/backend/alloc.h"
#include "lwext4/backend/volume.h"
#include "lwext4/backend/fileops.h"
#include "lwext4/backend/object.h"
#include "lwext4/backend/namespace.h"
#include <ext4_fs.h>
#include <ext4_inode.h>
#include <ext4_super.h>

struct ext4_rw_handle {
  struct whu_lwext4_open *file;
  struct whu_lwext4_dir *dir;
  struct ext4_rw_stat stat;
  uint refs;
  int exec_pin;
};
struct ext4_rw_mapping {
  struct ext4_rw_mount *owner;
  struct whu_lwext4_object *object;
  uint64 offset,length,size;
  struct ext4_rw_mapping *next;
  uint refs;
  uint writer_pins;
  int shared_writable;
};
// Bound speculative occupancy without taking any of the original demand
// capacity. The extra slots are metadata, not preallocated frames.
#define EXT4_RW_DEMAND_PAGES 1024U
#define P3_EXTRA_PAGES (EXT4_RW_DEMAND_PAGES / 8)
#define EXT4_RW_SHARED_PAGES (EXT4_RW_DEMAND_PAGES + P3_EXTRA_PAGES)
#define P3_FREE_RESERVE 1024U
struct ext4_rw_shared_page {
  struct whu_lwext4_object *object;
  uint64 offset;
  char *data;
  uint refs;
  // Retain the original range pin even after the last leaf is detached.
  // A post-commit exec or failed exit can leave writeback for the next sync.
  struct ext4_rw_mapping *writer;
  int synced_orphan;
};
struct ext4_rw_mount {
  struct ext4_create_slot slot;
  char slot_path[MAXPATH + 5];
  uint minor, refs, mkdir_mode, context_refs;
  uint create_mode; // Armed for one regular-file create while holding the gate.
  int detached, expiry_mark;
  int active, leased, ext2, nodev;
  int writeback_enabled;
  struct inode *covered;
  struct file *covered_file;
  char path[MAXPATH], source[MAXPATH];
  struct whu_lwext4_volume volume;
  struct ext4_rw_mapping *mappings;
  struct spinlock shared_lock;
  struct ext4_rw_shared_page shared[EXT4_RW_SHARED_PAGES];
  uint shared_pages;
  // One past the last occupied slot, including unreferenced writer pins.
  // Mutations and SMP readers require shared_lock. An IRQ-masked,
  // single-CPU cached read may inspect the bound and entries together.
  uint shared_end;
};

static struct ext4_rw_mount mounts[] = {
  {.minor = DISK_EXT4},
  {.minor = DISK_TEST},
};

#define EXT4_RW_LOOKUP_SLOTS 16U
struct ext4_rw_lookup_entry {
  char path[MAXPATH+5];
  uint32_t inode, type;
  struct ext4_mountpoint *read_mount;
};

// Only the p3 volume uses this cache. The mount gate owns all entries.
static struct ext4_rw_lookup_entry p3_lookup[EXT4_RW_LOOKUP_SLOTS];
static uint p3_lookup_valid;

static struct sleeplock mount_gate;
static uint lock_depth;
static struct spinlock read_window_lock;
static int read_window_open;

#define EXT4_RW_READ_SLOTS 2048U
struct ext4_rw_read_page {
  struct whu_lwext4_object_key key;
  uint64 index;
  uint64 stamp;
  uint valid_sectors;
  ushort written; // Contiguous bytes from the page start, never a read grant.
  ushort pattern; // Only used for a complete, validated page on UP.
  uint loaned;
  char *data; // One allocator reference, plus any installed shared frame.
};

_Static_assert(PGSIZE <= 65535, "page prefix fits a ushort");
enum { PAGE_UNCHECKED, PAGE_MIXED, PAGE_REPEATED };

// The gate excludes new shared lookups. Puts can only lower the count.
// A colliding fill must never overwrite a frame visible through a PTE.
// Cache storage is bounded as before, but allocated on first use only.
static int
read_cache_writable(struct ext4_rw_read_page *slot)
{
  if (slot->loaned) {
    if (page_refs(slot->data) != 1) return 0;
    slot->loaned = 0;
  }
  if (!slot->data) {
    void *page;
    if (!page_batch_alloc_above(&page, 1, 0, P3_FREE_RESERVE)) return 0;
    slot->data = page;
  }
  return 1;
}

// A classification describes exactly the current contents. Every mutation,
// including a partial or failed refill, must obtain its destination here.
static char *
read_cache_destination(struct ext4_rw_read_page *slot)
{
  slot->pattern = PAGE_UNCHECKED;
  return slot->data;
}

// Cache mutations hold the mount gate and close the disk read window.
static struct ext4_rw_read_page read_cache[EXT4_RW_READ_SLOTS];
// A bucket collision can only turn a hit into a miss. Every match
// still requires the complete mount, inode and page identity.
#define READ_INODE_BUCKETS 256U
static uint64 read_stamp, read_reset, read_drop[READ_INODE_BUCKETS];

static struct ext4_rw_read_page *
read_cache_slot(uint32_t inode, uint64 index)
{
  // Adjacent inodes tend to use the same low file offsets. Reverse the
  // low inode bits so their first pages spread across the cache. XOR keeps
  // aligned power-of-two ranges within a single block of slots.
  static const unsigned char reverse5[32] = {
     0, 16,  8, 24,  4, 20, 12, 28,  2, 18, 10, 26,  6, 22, 14, 30,
     1, 17,  9, 25,  5, 21, 13, 29,  3, 19, 11, 27,  7, 23, 15, 31,
  };
  _Static_assert(EXT4_RW_READ_SLOTS == 2048, "eleven cache index bits");
  uint color = (reverse5[inode & 31] << 6) | (reverse5[(inode >> 5) & 31] << 1);
  return &read_cache[((uint)index ^ color) % EXT4_RW_READ_SLOTS];
}

static int
read_cache_matches(const struct ext4_rw_read_page *slot,
                   const struct whu_lwext4_object_key *key, uint64 index)
{
  return (slot->valid_sectors || slot->written) && slot->key.inode == key->inode &&
         slot->key.mount_generation == key->mount_generation && slot->index == index &&
         slot->stamp >= read_reset && slot->stamp >= read_drop[key->inode % READ_INODE_BUCKETS];
}

static void
read_cache_invalidate_inode(const struct ext4_rw_mount *owner, uint32_t inode)
{
  if (owner->minor != DISK_EXT4) return;
  // A volume or inode invalidation does not walk every cache page.
  if (++read_stamp == 0) {
    for (uint i = 0; i < EXT4_RW_READ_SLOTS; ++i)
      read_cache[i].valid_sectors = read_cache[i].written = 0;
    memset(read_drop, 0, sizeof(read_drop));
    read_reset = 0;
  }
  if (inode) read_drop[inode % READ_INODE_BUCKETS] = read_stamp;
  else read_reset = read_stamp;
}

static void
read_cache_invalidate_object(const struct ext4_rw_mount *owner, struct whu_lwext4_open *open)
{
  if (owner->minor == DISK_EXT4 && open)
    read_cache_invalidate_inode(owner, whu_lwext4_object_inode(whu_lwext4_open_object(open)));
}

static void
read_cache_invalidate_write(const struct ext4_rw_mount *owner, struct whu_lwext4_object *object,
                            uint64 offset, uint n, int append)
{
  struct whu_lwext4_object_key key;
  if (owner->minor != DISK_EXT4 || !n || whu_lwext4_object_key(object, &key)) return;
  uint64 pages = 1 + ((uint64)(offset % PGSIZE) + n - 1) / PGSIZE;
  if (append || pages > EXT4_RW_READ_SLOTS || offset > ~0UL - n) {
    read_cache_invalidate_inode(owner, key.inode);
    return;
  }
  uint64 first = offset / PGSIZE;
  for (uint64 i = 0; i < pages; i++) {
    struct ext4_rw_read_page *slot = read_cache_slot(key.inode, first + i);
    if (!read_cache_matches(slot, &key, first + i)) continue;
    uint start = i == 0 ? offset % PGSIZE : 0;
    if (slot->written > start) slot->written = start;
    uint begin = start / DISK_SECTOR_SIZE;
    uint end = i == pages - 1 ? ((offset % PGSIZE + n - 1U) % PGSIZE) / DISK_SECTOR_SIZE + 1
                             : PGSIZE / DISK_SECTOR_SIZE;
    slot->valid_sectors &= ~((1U << end) - (1U << begin));
  }
}

// The mount gate serializes list changes. A reader can also inspect the list
// while it holds an open device-read window, which pins the gate owner.
static int
read_cache_mapped(const struct ext4_rw_mount *owner,
                  const struct whu_lwext4_object *object, int writable_only)
{
  for (const struct ext4_rw_mapping *m = owner->mappings; m; m = m->next)
    if (m->object == object && (!writable_only || m->shared_writable))
      return 1;
  return 0;
}

// UP, mount gate held. A range retained solely by dirty frames cannot
// create new writable PTEs. Its existing frames still take precedence in
// the shared table. A new writable pin invalidates the clean cache first.
static int
mapping_can_loan(struct ext4_rw_mapping *mapping)
{
  if (boot_info.cpu_count != 1 || mapping->shared_writable) return 0;
  for (struct ext4_rw_mapping *m = mapping->owner->mappings; m; m = m->next) {
    if (m->object != mapping->object || !m->shared_writable) continue;
    // Pins cannot be retired under our gate. Read them before refs so
    // a concurrent promotion can only make the check conservative.
    uint pins = __atomic_load_n(&m->writer_pins, __ATOMIC_ACQUIRE);
    if (pins != __atomic_load_n(&m->refs, __ATOMIC_ACQUIRE)) return 0;
  }
  return 1;
}

// Mount gate held. Only ordinary buffered p3 operations may coalesce
// fixed metadata. Sync and eviction keep the original full flush path.
static void
metadata_batch(struct ext4_rw_mount *owner, int enable)
{
  struct ext4_blockdev *dev = &owner->volume.blockdev.device;
  if (dev->bc)
    dev->bc->batch_metadata = enable && owner->writeback_enabled &&
      !dev->journal && !owner->ext2 &&
      owner->minor == DISK_EXT4 && owner->volume.block_size == PGSIZE &&
      !owner->volume.blockdev.write_error_sticky;
}

static int
read_cache_ready(const struct ext4_rw_mount *owner)
{
  return owner->minor == DISK_EXT4 && owner->active && owner->volume.block_size == PGSIZE &&
         !owner->volume.blockdev.write_error_sticky;
}

static int
read_cache_allowed(const struct ext4_rw_mount *owner, const struct whu_lwext4_object *object)
{
  return read_cache_ready(owner) && !read_cache_mapped(owner, object, 1);
}

static void
read_cache_fill(struct ext4_rw_read_page *slot, const struct whu_lwext4_object_key *key,
                uint64 index, uint inside, const char *data, uint n)
{
  uint first = (inside + DISK_SECTOR_SIZE - 1) / DISK_SECTOR_SIZE;
  uint end = (inside + n) / DISK_SECTOR_SIZE;
  if (first >= end || !read_cache_writable(slot)) return;
  if (!read_cache_matches(slot, key, index)) {
    slot->key = *key;
    slot->index = index;
    slot->valid_sectors = slot->written = 0;
  }
  uint start = first * DISK_SECTOR_SIZE;
  memmove(read_cache_destination(slot) + start, data + (start - inside), (end - first) * DISK_SECTOR_SIZE);
  slot->stamp = read_stamp;
  slot->valid_sectors |= (1U << end) - (1U << first);
}

// A short write can complete a sector started by a previous write.
// Invalidation already cut the prefix at the first possibly changed byte.
// Only committed bytes extend it. Gaps never make a sector readable.
static void
read_cache_commit(const struct whu_lwext4_object_key *key, uint64 index,
                  uint inside, const char *data, uint n)
{
  struct ext4_rw_read_page *slot = read_cache_slot(key->inode, index);
  if (!read_cache_writable(slot)) return;
  if (!read_cache_matches(slot, key, index)) {
    if (inside) {
      read_cache_fill(slot, key, index, inside, data, n);
      return;
    }
    slot->key = *key;
    slot->index = index;
    slot->valid_sectors = slot->written = 0;
  }
  if (inside != slot->written) {
    read_cache_fill(slot, key, index, inside, data, n);
    return;
  }
  memmove(read_cache_destination(slot) + inside, data, n);
  slot->written += n;
  slot->stamp = read_stamp;
  slot->valid_sectors |= (1U << (slot->written / DISK_SECTOR_SIZE)) - 1U;
}

static void
read_cache_after_write(const struct ext4_rw_mount *owner, struct whu_lwext4_object *object,
                       uint64 pos, const char *buffer, uint count, int append, long result)
{
  if (owner->minor != DISK_EXT4) return;
  if (owner->volume.blockdev.write_error_sticky) {
    read_cache_invalidate_inode(owner, 0);
    return;
  }

  struct whu_lwext4_object_key key;
  if (append || !count || count > PGSIZE || result != count ||
      !buffer || pos > ~0UL - count || !read_cache_allowed(owner, object) ||
      whu_lwext4_object_key(object, &key))
    return;
  uint64 index = pos / PGSIZE;
  uint inside = pos % PGSIZE;
  uint head = count < PGSIZE - inside ? count : PGSIZE - inside;
  read_cache_commit(&key, index, inside, buffer, head);
  if (head != count)
    read_cache_commit(&key, index + 1, 0, buffer + head, count - head);
}

static int
read_cache_request(const struct file *f, uint64 pos, const void *buffer, uint n)
{
  return f->readable && (f->rw_stat.mode & 0170000) == 0100000 &&
         buffer && n && n <= PGSIZE - pos % PGSIZE && pos <= ~0UL - n;
}

static int
read_cache_covers(const struct ext4_rw_read_page *slot, uint inside, uint n)
{
  uint first = inside / DISK_SECTOR_SIZE;
  uint end = (inside + n + DISK_SECTOR_SIZE - 1) / DISK_SECTOR_SIZE;
  uint mask = (1U << end) - (1U << first);
  return (slot->valid_sectors & mask) == mask;
}

// Called under the OFD offset lock. On one CPU an idle mount gate
// cannot acquire a new owner while IRQs are masked. Do not fault, wait,
// or publish a partial copy here. The usual path handles every miss.
// The byte-cache and writer frames never alias the user destination
// here. Use aligned word copies for whole cache lines and preserve the
// generic memmove path for unaligned buffers and partial fragments.
typedef uint64 cache_word __attribute__((__may_alias__));
static void
copy_cached_bytes(char *dst, const char *src, uint n)
{
  if (((uint64)dst | (uint64)src) & (sizeof(cache_word) - 1) ||
      n % (32 * sizeof(cache_word))) {
    memmove(dst, src, n);
    return;
  }
  cache_word *out = (cache_word *)dst;
  const cache_word *in = (const cache_word *)src;
  for (uint words = n / sizeof(cache_word); words; words -= 32) {
#pragma GCC unroll 32
    for (uint j = 0; j < 32; j++) out[j] = in[j];
    out += 32;
    in += 32;
  }
}

// UP after coverage and writer selection. User copies mask IRQs while
// the volume gate is idle. Filling a new mapping frame instead holds the
// gate, so no CPU can overwrite the slot before the copy is complete.
// Classify all words once, never a sample. A shared writer may change
// independently of the byte cache and always uses its current data.
static void
copy_cached_page(char *dst, const char *src, struct ext4_rw_read_page *slot)
{
  _Static_assert(PGSIZE % (32 * sizeof(cache_word)) == 0, "full word runs");
  if (src == slot->data) {
    const cache_word *words = (const cache_word *)src;
    cache_word value = words[0];
    if (slot->pattern == PAGE_UNCHECKED) {
      uint i = 1;
      while (i < PGSIZE / sizeof(*words) && words[i] == value) i++;
      slot->pattern = i == PGSIZE / sizeof(*words) ? PAGE_REPEATED : PAGE_MIXED;
    }
    if (slot->pattern == PAGE_REPEATED) {
      cache_word *out = (cache_word *)dst;
      for (uint i = 0; i < PGSIZE / sizeof(*out); i += 32) {
#pragma GCC unroll 32
        for (uint j = 0; j < 32; j++) out[i + j] = value;
      }
      return;
    }
  }
  copy_cached_bytes(dst, src, PGSIZE);
}

// A bulk read still owns the OFD position lock. Keep the interrupt-off
// work to 8 adjacent user pages, all in a single leaf table. The caller
// falls back to one page without advancing the offset on any lookup miss.
static int
read_cached_pages(struct file *f, struct proc *p, uint64 pos, uint64 address, uint n)
{
  struct mm_context *mm = p->mm;
  struct ext4_rw_mount *owner = f->rw_mount;
  const char *src[8];
  struct ext4_rw_read_page *slots[NELEM(src)];
  char *dst[NELEM(src)];
  uint count = n / PGSIZE;
  if (count > NELEM(src) || ((pos | address | n) & (PGSIZE - 1)) ||
      mm->used_p3_shared || proc_sched_rt_active() || !f->readable ||
      (f->rw_stat.mode & 0170000) != 0100000)
    return 0;
  struct whu_lwext4_object *object = whu_lwext4_open_object(f->rw_handle->file);
  struct whu_lwext4_object_key key;
  if (whu_lwext4_object_key(object, &key) ||
      !vm_resident_pages_irqoff(mm->root, address, count, 1, dst))
    return 0;
  for (uint i = 0; i < count; i++) {
    uint64 index = pos / PGSIZE + i;
    struct ext4_rw_read_page *slot = read_cache_slot(key.inode, index);
    if (!read_cache_matches(slot, &key, index) || !read_cache_covers(slot, 0, PGSIZE))
      return 0;
    slots[i] = slot;
    src[i] = slot->data;
  }
  // The only CPU has IRQs masked and the mount gate is idle. No
  // fault, writer or reaper can change this table or its frames before
  // the copy finishes. A sparse, high-water table still falls back.
  uint end = owner->shared_end;
  if (end > 16) return 0;
  for (uint i = 0; i < end; i++) {
    const struct ext4_rw_shared_page *page = &owner->shared[i];
    uint64 delta = page->offset - pos;
    if (delta < n && page->object == object && page->writer)
      src[delta / PGSIZE] = page->data;
  }
  for (uint i = 0; i < count; i++)
    copy_cached_page(dst[i], src[i], slots[i]);
  mm->copy_seq += count;
  return 1;
}

int
ext4_rw_read_cached_user(struct file *f, uint64 pos, uint64 address, uint n)
{
  if (boot_info.cpu_count != 1 || !f->rw_handle || !f->rw_handle->file ||
      (n <= PGSIZE && n > PGSIZE - address % PGSIZE) || pos > ~0UL - n)
    return 0;

  int enabled = arch_irq_save();
  int hit = 0;
  struct ext4_rw_mount *owner = f->rw_mount;
  struct proc *p = myproc();
  if (mount_gate.locked || !read_cache_ready(owner) ||
      linux_inotify_active() || killed(p))
    goto out;

  if (n > PGSIZE) {
    hit = read_cached_pages(f, p, pos, address, n);
    goto out;
  }

  struct mm_context *mm = p->mm;
  char *dst = vm_resident_span_irqoff(mm->root, address, n, 1);
  struct whu_lwext4_object_key key;
  uint64 index = pos / PGSIZE;
  uint inside = pos % PGSIZE;
  uint head = n < PGSIZE - inside ? n : PGSIZE - inside;
  struct whu_lwext4_object *object = whu_lwext4_open_object(f->rw_handle->file);
  if (!read_cache_request(f, pos, dst, head) || whu_lwext4_object_key(object, &key))
    goto out;
  struct ext4_rw_read_page *slot = read_cache_slot(key.inode, index);
  if (!read_cache_matches(slot, &key, index) || !read_cache_covers(slot, inside, head))
    goto out;
  // A single user page may straddle two file pages. Validate both
  // cached fragments before making any part visible to the user.
  struct ext4_rw_read_page *next = 0;
  if (head < n) {
    next = read_cache_slot(key.inode, index + 1);
    if (!read_cache_matches(next, &key, index + 1) || !read_cache_covers(next, 0, n - head))
      goto out;
  }
  const char *first = slot->data;
  const char *second = next ? next->data : 0;
  if (__atomic_load_n(&owner->shared_pages, __ATOMIC_ACQUIRE)) {
    // A shared destination may alias the writer. Stage it in the ordinary
    // path, and never scan a large or sparse table in IRQ-off entry.
    if (mm->used_p3_shared) goto out;
    acquire(&owner->shared_lock);
    if (owner->shared_end > 16) {
      release(&owner->shared_lock);
      goto out;
    }
    // Cache coverage proves the requested bytes are within EOF. A live
    // writer is authoritative, including a writer retained after munmap.
    for (uint i = 0; i < owner->shared_end; i++) {
      struct ext4_rw_shared_page *page = &owner->shared[i];
      if (page->object != object || !page->writer) continue;
      if (page->offset == pos - inside) first = page->data;
      if (next && page->offset == pos + head) second = page->data;
    }
    release(&owner->shared_lock);
    // No writer or reaper can run on the only CPU until IRQ restoration.
  }
  if (head == PGSIZE) copy_cached_page(dst, first, slot);
  else copy_cached_bytes(dst, first + inside, head);
  if (next) copy_cached_bytes(dst + head, second, n - head);
  mm->copy_seq++;
  hit = 1;
out:
  if (enabled) intr_on();
  return hit;
}

// While the current owner is in device read, it cannot change a published
// cache entry. Pin the window through the copy so it cannot resume mutation.
static int
read_cache_resident(struct file *f, struct whu_lwext4_open *open,
                    uint64 pos, void *buffer, uint n)
{
  struct ext4_rw_mount *owner = f->rw_mount;
  if (owner->minor != DISK_EXT4 ||
      !__atomic_load_n(&read_window_open, __ATOMIC_RELAXED) ||
      !read_cache_request(f, pos, buffer, n))
    return 0;
  acquire(&read_window_lock);
  int hit = 0;
  struct whu_lwext4_object_key key;
  struct whu_lwext4_object *object = whu_lwext4_open_object(open);
  if (__atomic_load_n(&read_window_open, __ATOMIC_RELAXED) &&
      !owner->volume.blockdev.write_error_sticky &&
      !whu_lwext4_object_key(object, &key) && !read_cache_mapped(owner, object, 0)) {
    uint64 index = pos / PGSIZE;
    uint inside = pos % PGSIZE;
    struct ext4_rw_read_page *slot = read_cache_slot(key.inode, index);
    if (read_cache_matches(slot, &key, index) && read_cache_covers(slot, inside, n)) {
      memmove(buffer, slot->data + inside, n);
      hit = 1;
    }
  }
  release(&read_window_lock);
  return hit;
}

static int
read_cache_device_read(uint minor, uint64 offset, void *buffer, uint n)
{
  acquire(&read_window_lock);
  __atomic_store_n(&read_window_open, 1, __ATOMIC_RELAXED);
  release(&read_window_lock);
  int rc = disk_read(minor, offset, buffer, n);
  acquire(&read_window_lock);
  __atomic_store_n(&read_window_open, 0, __ATOMIC_RELAXED);
  release(&read_window_lock);
  return rc;
}

static long
read_cache_backend_read(struct ext4_rw_mount *owner, struct whu_lwext4_open *open,
                        uint64 pos, void *buffer, uint n)
{
  // Mapped files and watch delivery still use the normal read path. Mappings
  // of other files do not change this file's cache or shared page state.
  if (linux_inotify_active() || read_cache_mapped(owner, whu_lwext4_open_object(open), 0))
    return whu_lwext4_read_at(open, pos, buffer, n);
  struct whu_lwext4_disk_bridge *bridge = &owner->volume.disk_bridge;
  bridge->read_override = read_cache_device_read;
  long rc = whu_lwext4_read_at(open, pos, buffer, n);
  bridge->read_override = 0;
  return rc;
}

static long
read_cache_read(struct file *f, struct whu_lwext4_open *open, uint64 pos, void *buffer, uint n)
{
  struct ext4_rw_mount *owner = f->rw_mount;
  struct whu_lwext4_object *object = whu_lwext4_open_object(open);
  struct whu_lwext4_object_key key;
  uint inside = pos % PGSIZE;
  // These are backing bytes, never a snapshot of the writer. Every
  // buffered caller overlays the live shared frames before delivery.
  // write_shared invalidates the slot before writing or retiring a frame.
  if (!read_cache_request(f, pos, buffer, n) || !read_cache_ready(owner) ||
      ((filegetflags(f) & LINUX_O_DIRECT) && read_cache_mapped(owner, object, 1)) ||
      whu_lwext4_object_key(object, &key))
    return whu_lwext4_read_at(open, pos, buffer, n);

  uint64 index = pos / PGSIZE;
  struct ext4_rw_read_page *slot = read_cache_slot(key.inode, index);
  int matches = read_cache_matches(slot, &key, index);
  if (matches && read_cache_covers(slot, inside, n)) {
    memmove(buffer, slot->data + inside, n);
    return n;
  }

  // A partial write can leave holes in the sector mask of a tagged page.
  // Refill on a miss at either page edge. Only return bytes covered by a
  // successful read. Otherwise retry exactly the original demand.
  if ((!inside || inside + n == PGSIZE) && n >= DISK_SECTOR_SIZE &&
      n < PGSIZE && pos - inside <= ~0UL - PGSIZE && !(filegetflags(f) & LINUX_O_DIRECT) &&
      read_cache_writable(slot)) {
    slot->valid_sectors = slot->written = 0;
    long filled = read_cache_backend_read(owner, open, pos - inside, read_cache_destination(slot), PGSIZE);
    if (filled >= inside + n && filled <= PGSIZE) {
      if (!owner->volume.blockdev.write_error_sticky) {
        slot->key = key;
        slot->index = index;
        slot->stamp = read_stamp;
        slot->valid_sectors = (1U << (filled / DISK_SECTOR_SIZE)) - 1U;
      }
      memmove(buffer, slot->data + inside, n);
      return n;
    }
  }

  long result = read_cache_backend_read(owner, open, pos, buffer, n);
  if (result > 0 && (uint64)result <= n && !owner->volume.blockdev.write_error_sticky)
    read_cache_fill(slot, &key, index, inside, buffer, result);
  return result;
}

// The handle is borrowed only until the next operation on either
// volume. Last close, namespace changes and all writers enter this gate.
static struct ext4_rw_handle *stat_handle;
static struct ext4_rw_stat last_stat;
// Only p3 participates. A path query and a handle query cannot both
// own last_stat. Every outer acquisition clears both lookup keys.
static char stat_path[MAXPATH];

// Reentry belongs to the current task, not the CPU. On a single hart
// a preempted task cannot gain or lose ownership while another task runs.
// Keep the guarded owner check when the mount can run on multiple CPUs.
static int
owns_mount_gate(void)
{
  if (boot_info.cpu_count != 1)
    return holdingsleep(&mount_gate);
  return mount_gate.locked && mount_gate.owner_cookie == myproc()->task_cookie;
}

static void lock(void *unused)
{
  (void)unused;
  if (owns_mount_gate()) {
    lock_depth++;
    return;
  }
  acquiresleep(&mount_gate);
  lock_depth = 1;
  stat_handle = 0;
  stat_path[0] = 0;
}

static void unlock(void *unused)
{
  (void)unused;
  if (!owns_mount_gate() || !lock_depth) panic("ext4 lock owner");
  if (!--lock_depth) releasesleep(&mount_gate);
}
static const struct whu_lwext4_sleep_lock_ops locks={lock,unlock};

static void
init_created_inode(const struct ext4_inode_ref *parent, struct ext4_inode_ref *child)
{
  struct ext4_sblock *sb = &child->fs->sb;
  uint parent_mode = ext4_inode_get_mode(sb, parent->inode);
  struct linux_dac_cred owner = linux_fs_dac_cred(myproc());
  uint gid = (parent_mode & 02000) ? ext4_inode_get_gid(parent->inode) : owner.gid;
  ext4_inode_set_uid(child->inode, owner.uid);
  ext4_inode_set_gid(child->inode, gid);
  uint64 now;
  if (!boot_realtime_ns(&now)) whu_lwext4_init_inode_times(child, now);
  uint mode = ext4_inode_get_mode(sb, child->inode);
  if ((mode & 0170000) == 0040000) {
    for (uint i = 0; i < NELEM(mounts); i++)
      if (mounts[i].volume.blockdev.device.fs == child->fs && mounts[i].mkdir_mode)
        mode = mounts[i].mkdir_mode;
    if (parent_mode & 02000) mode |= 02000;
    ext4_inode_set_mode(sb, child->inode, mode);
  } else if ((mode & 0170000) == 0100000) {
    // Install the masked permissions before linking this inode.
    // The file type distinguishes mode 0000 from an inactive request.
    for (uint i = 0; i < NELEM(mounts); i++) {
      struct ext4_rw_mount *owner = &mounts[i];
      if (owner->create_mode && owner->volume.blockdev.device.fs == child->fs) {
        ext4_inode_set_mode(sb, child->inode, owner->create_mode);
        owner->create_mode = 0;
        break;
      }
    }
  }
  child->dirty = true;
}

void ext4_rw_init(void)
{
  initsleeplock(&mount_gate,"ext4 mounts");
  initlock(&read_window_lock, "ext4 resident read");
  for (uint i = 0; i < NELEM(mounts); i++)
    initlock(&mounts[i].shared_lock,"ext4 shared pages");
  if(whu_lwext4_allocator_init())panic("ext4 allocator init");
  if(whu_lwext4_registry_init(&locks,0))panic("ext4 registry init");
}
static int prefix(const char *p,const char *root)
{ uint n=strlen(root);return !strncmp(p,root,n)&&(!p[n]||p[n]=='/'); }
static struct ext4_rw_mount *
find_mount_locked(const char *path)
{
  struct ext4_rw_mount *found = 0;
  for (uint i = 0; i < NELEM(mounts); i++)
    if (mounts[i].leased && !mounts[i].detached && prefix(path, mounts[i].path) &&
        (!found || strlen(mounts[i].path) > strlen(found->path)))
      found = &mounts[i];
  return found;
}

static uint mount_device_id(const struct ext4_rw_mount *owner)
{
  return owner->minor == DISK_EXT4 ? 5 : 6;
}

// The library prefixes are distinct and independent of the user mountpoints.
static int path_locked(struct ext4_rw_mount *owner,const char *path,char *out)
{
  if(!owner || !owner->leased || !prefix(path,owner->path))return 1;
  if(!owner->active)return -5;
  const char *tail=path+strlen(owner->path);while(*tail=='/')tail++;
  safestrcpy(out,owner->volume.mount_path,MAXPATH+5);
  safestrcpy(out+4,tail,MAXPATH+1);
  return 0;
}
uint ext4_rw_mount_id(const char *path)
{
  if (boot_info.cpu_count == 1) {
    int enabled = arch_irq_save();
    if (!mount_gate.locked) {
      struct ext4_rw_mount *m = find_mount_locked(path);
      uint id = m ? mount_device_id(m) : 0;
      if (enabled) intr_on();
      return id;
    }
    if (enabled) intr_on();
  }
  lock(0);
  struct ext4_rw_mount *owner = find_mount_locked(path);
  uint id = owner ? mount_device_id(owner) : 0;
  unlock(0);
  return id;
}
uint ext4_rw_file_dev(const struct file *f)
{
  return mount_device_id(f->rw_mount);
}
uint ext4_rw_file_block_size(const struct file *f)
{
  return f->rw_mount->volume.block_size;
}
int ext4_rw_file_readonly(const struct file *f)
{
  lock(0);
  int readonly = f->rw_mount->volume.blockdev.device.fs->read_only;
  unlock(0);
  return readonly;
}
int
ext4_rw_file_inode_flags(const struct file *f)
{
  // The ext2 compatibility mount retains its original ioctl contract.
  return f->rw_mount && !f->rw_mount->ext2;
}

int ext4_rw_file_nodev(const struct file *f)
{
  // The mount is pinned by this reference and nodev is immutable while mounted.
  return f->rw_mount->nodev;
}
int ext4_rw_is_root_inode(uint64 inode)
{
  return inode == EXT4_ROOT_INO;
}
int ext4_rw_covered(const char *p)
{ return ext4_rw_mount_id(p) != 0; }
int ext4_rw_protected(const char *p)
{
  lock(0);
  int result = 0;
  for (uint i = 0; i < NELEM(mounts); i++)
    if (mounts[i].leased && !mounts[i].detached && prefix(mounts[i].path, p)) {
      result = -16;
      break;
    }
  unlock(0);
  return result;
}
static void convert(struct ext4_rw_stat *out,const struct whu_lwext4_stat *s)
{
  *out=(struct ext4_rw_stat){s->inode,s->size,s->blocks,s->atime,s->mtime,s->ctime,
    s->mode,s->nlink,s->uid,s->gid,s->atime_nsec,s->mtime_nsec,s->ctime_nsec,s->rdev,s->flags};
}
// B lookup addresses a named directory entry; the mounted root has no final
// component. Its actual inode metadata comes from the directory stat API.
static int lookup_uncached(struct ext4_rw_mount *owner,const char *path,uint32_t *inode,uint32_t *mode)
{
  if(!strncmp(path,owner->volume.mount_path,5)) {
    struct whu_lwext4_stat s;int rc=whu_lwext4_stat_path(&owner->volume,path,&s);
    if(!rc){*inode=s.inode;*mode=s.mode;}return rc;
  }
  char name[MAXPATH+5];safestrcpy(name,path,sizeof(name));uint n=strlen(name);
  while(n>4 && name[n-1]=='/')name[--n]=0;
  return whu_lwext4_lookup(&owner->volume,name,inode,mode);
}
static void
lookup_invalidate(const struct ext4_rw_mount *owner)
{
  if (owner->minor == DISK_EXT4)
    p3_lookup_valid = 0;
}

// Creating or unlinking a regular file leaves directory identities intact.
// Metadata and access decisions are always fetched separately.
static void
lookup_invalidate_files(const struct ext4_rw_mount *owner)
{
  if (owner->minor != DISK_EXT4) return;
  for (uint slot = 0; slot < EXT4_RW_LOOKUP_SLOTS; slot++) {
    if (p3_lookup[slot].type != 0040000) p3_lookup_valid &= ~(1U << slot);
  }
}

static int
lookup_slot(const struct ext4_rw_mount *owner, const char *path)
{
  if (owner->minor != DISK_EXT4 || owner->detached ||
      owner->volume.state != WHU_LWEXT4_VOLUME_MOUNTED ||
      owner->volume.blockdev.write_error_sticky)
    return -1;

  uint32_t hash = 2166136261U;
  for (const uchar *p = (const uchar *)path; *p; p++)
    hash = (hash ^ *p) * 16777619U;
  return hash % EXT4_RW_LOOKUP_SLOTS;
}

static struct ext4_rw_lookup_entry *
lookup_hit(const char *path, uint slot)
{
  struct ext4_rw_lookup_entry *entry = &p3_lookup[slot];
  return (p3_lookup_valid & (1U << slot)) && !strncmp(entry->path, path, sizeof(entry->path)) ?
         entry : 0;
}

// Use only a positive directory identity on the leased p3 mount.
// The mount gate serializes cache invalidation with this entire walk.
static uint32_t
cached_parent(struct ext4_fs *fs, const char *path, uint32_t *offset)
{
  uint end = strlen(path);
  if (end >= MAXPATH + 5 || end <= *offset || path[end - 1] == '/') return 0;
  while (end > *offset && path[end - 1] != '/') end--;
  if (end <= *offset || path[end] == '.') return 0;
  char parent[MAXPATH + 5];
  memmove(parent, path, end - 1);
  parent[end - 1] = 0;
  for (uint i = 0; i < NELEM(mounts); i++) {
    struct ext4_rw_mount *m = &mounts[i];
    if (!m->leased || m->volume.blockdev.device.fs != fs) continue;
    int slot = lookup_slot(m, parent);
    if (slot < 0) return 0;
    struct ext4_rw_lookup_entry *entry = lookup_hit(parent, slot);
    if (!entry || entry->type != 0040000) return 0;
    *offset = end;
    return entry->inode;
  }
  return 0;
}

// Return the named inode and its file type. Permissions and other metadata
// are fetched by the caller when needed and never enter the identity cache.
// Hidden-path recovery can restore an absent name but cannot replace an
// existing one. A root entry also requires a successful stat on first
// use. Unmount invalidates it together with the other names.
static int
lookup_record_locked(struct ext4_rw_mount *owner, const char *path,
                     uint32_t *inode, uint32_t *type, struct ext4_rw_lookup_entry **record)
{
  if (record) *record = 0;
  int slot = lookup_slot(owner, path);
  if (slot < 0) return lookup_uncached(owner, path, inode, type);
  struct ext4_rw_lookup_entry *hit = lookup_hit(path, slot);
  if (hit) {
    if (record) *record = hit;
    *inode = hit->inode;
    *type = hit->type;
    return 0;
  }
  int rc = lookup_uncached(owner, path, inode, type);
  if (!rc) {
    *type &= 0170000;
    struct ext4_rw_lookup_entry *entry = &p3_lookup[slot];
    safestrcpy(entry->path, path, sizeof(entry->path));
    entry->inode = *inode;
    entry->type = *type;
    entry->read_mount = 0;
    p3_lookup_valid |= 1U << slot;
    if (record) *record = entry;
  }
  return rc;
}

static int
lookup_locked(struct ext4_rw_mount *owner, const char *path, uint32_t *inode, uint32_t *type)
{
  return lookup_record_locked(owner, path, inode, type, 0);
}

// The mount gate keeps the exact cached name attached to its inode.
static int
stat_cached_name(struct ext4_rw_mount *owner, const char *path, struct whu_lwext4_stat *stat)
{
  int slot = lookup_slot(owner, path);
  if (slot >= 0 && path[strlen(path) - 1] != '/') {
    const struct ext4_rw_lookup_entry *hit = lookup_hit(path, slot);
    if (hit && !whu_lwext4_stat_inode(&owner->volume, hit->inode, hit->type, stat))
      return 0;
  }
  return whu_lwext4_stat_path(&owner->volume, path, stat);
}

// The ext4 gate serializes delivery with watch installation and inode reuse.
// Watches retain the mount generation and inode number without pinning either.
static void
inotify_inode_event(uint64 generation, uint inode, enum whu_lwext4_inode_event event)
{
  if (event == WHU_LWEXT4_INODE_LINK_COUNT)
    linux_inotify_event(generation, inode, LINUX_IN_ATTRIB, 0, 0);
  else
    linux_inotify_forget(generation, inode, LINUX_IN_DELETE_SELF);
}

static void
inotify_volume_unmounted(uint64 generation)
{
  linux_inotify_forget(generation, 0, LINUX_IN_UNMOUNT);
}

int
ext4_rw_inotify_watch(const struct file *metadata, struct linux_inotify *queue, uint mask)
{
  lock(0);
  struct ext4_rw_mount *owner = metadata->rw_mount;
  int rc = owner->active ? linux_inotify_watch(queue, owner->volume.generation,
                                              metadata->rw_stat.ino, ext4_rw_file_dev(metadata), mask) : -116;
  unlock(0);
  return rc;
}

struct inotify_name {
  uint parent;
  char name[MAXPATH];
};

static struct inotify_name
inotify_parent_lookup(struct ext4_rw_mount *owner, const char *path)
{
  struct inotify_name result = {0};
  char parent[MAXPATH+5];
  if (path_locked(owner, path, parent)) return result;
  int end = strlen(parent);
  while (end > 0 && parent[end-1] == '/') parent[--end] = 0;
  int slash = end;
  while (slash > 0 && parent[slash-1] != '/') slash--;
  if (slash < (int)strlen(owner->volume.mount_path) || slash == end) return result;
  safestrcpy(result.name, parent + slash, sizeof(result.name));
  parent[slash] = 0;
  uint mode;
  if (lookup_locked(owner, parent, &result.parent, &mode)) result.parent = 0;
  return result;
}

static struct inotify_name
inotify_parent(struct ext4_rw_mount *owner, const char *path)
{
  return linux_inotify_active() ? inotify_parent_lookup(owner, path) : (struct inotify_name){0};
}

static uint
inotify_dir_mask(uint mode)
{
  return (mode & 0170000) == 0040000 ? LINUX_IN_ISDIR : 0;
}

static void
inotify_child(struct ext4_rw_mount *owner, struct inotify_name *entry, uint mask, uint cookie)
{
  if (entry->parent)
    linux_inotify_event(owner->volume.generation, entry->parent, mask, cookie, entry->name);
}

static void
inotify_file(struct file *f, uint mask)
{
  if (!linux_inotify_active()) return;
  struct ext4_rw_mount *owner = f->rw_mount;
  uint inode = f->rw_stat.ino;
  char internal[MAXPATH+5];
  uint named, mode;
  mask |= inotify_dir_mask(f->rw_stat.mode);
  if (f->ext4_unlinked_parent) {
    if (f->ext4_unlinked_parent != EXT4_UNLINKED_PARENT_GONE) {
      const char *name = f->linux_path + strlen(f->linux_path);
      while (name > f->linux_path && name[-1] != '/') name--;
      linux_inotify_unlinked_event(owner->volume.generation, f->ext4_unlinked_parent,
                                   mask, name);
    }
  } else if (!path_locked(owner, f->linux_path, internal) &&
      !lookup_locked(owner, internal, &named, &mode) && named == inode) {
    struct inotify_name entry = inotify_parent(owner, f->linux_path);
    inotify_child(owner, &entry, mask, 0);
  }
  linux_inotify_event(owner->volume.generation, inode, mask, 0, 0);
}

static int
publish_metadata(struct ext4_rw_mount *owner, struct file *f, const char *path,
                 const struct ext4_rw_stat *result)
{
  if (owner->refs == UINT32_MAX) return -24;
  f->type = FD_EXT4_RW;
  f->rw_handle = 0;
  f->rw_mount = owner;
  f->ext4_unlinked_parent = 0;
  f->rw_stat = *result;
  owner->refs++;
  safestrcpy(f->linux_path, path, MAXPATH);
  return 0;
}

int ext4_rw_metadata(const char *path,struct file *f)
{
  char internal[MAXPATH+5];struct whu_lwext4_stat s;
  if (boot_info.cpu_count == 1) {
    int enabled = arch_irq_save();
    if (!mount_gate.locked && stat_path[0] && !strncmp(stat_path, path, MAXPATH)) {
      struct ext4_rw_mount *m = find_mount_locked(path);
      if (m && read_cache_ready(m)) {
        int rc = publish_metadata(m, f, path, &last_stat);
        if (enabled) intr_on();
        return rc;
      }
    }
    if (enabled) intr_on();
  }
  lock(0);
  struct ext4_rw_mount *owner = find_mount_locked(path);
  int rc=path_locked(owner,path,internal);
  if(!rc)rc=stat_cached_name(owner,internal,&s);
  if (!rc) {
    struct ext4_rw_stat result;
    convert(&result, &s);
    rc = publish_metadata(owner, f, path, &result);
    if (!rc && boot_info.cpu_count == 1 && lock_depth == 1 &&
        read_cache_ready(owner) && strlen(path) < MAXPATH) {
      last_stat = result;
      safestrcpy(stat_path, path, MAXPATH);
    }
  }
  unlock(0);return rc;
}

// On the sole hart an idle mount gate stays idle while IRQs are off.
// Only an exact cached type can be returned here, never a symlink
// target or a negative directory entry. The caller still checks DAC.
static int
lookup_resident(const char *path, int *type, int follow, int keep_expiry)
{
  int enabled = arch_irq_save();
  int rc = -1;
  if (!mount_gate.locked) {
    struct ext4_rw_mount *owner = find_mount_locked(path);
    if (!owner) {
      rc = 1;
    } else if (owner->active && owner->minor == DISK_EXT4) {
      char internal[MAXPATH + 5];
      if (!path_locked(owner, path, internal)) {
        int slot = lookup_slot(owner, internal);
        const struct ext4_rw_lookup_entry *hit = slot < 0 ? 0 : lookup_hit(internal, slot);
        if (hit && (!follow || hit->type != 0120000)) {
          if (!keep_expiry) owner->expiry_mark = 0;
          *type = hit->type == 0040000 ? T_DIR : hit->type == 0120000 ? T_SYMLINK :
                  hit->type == 0100000 ? T_FILE : hit->type == 0010000 ? T_FIFO : T_DEVICE;
          rc = 0;
        }
      }
    }
  }
  if (enabled) intr_on();
  return rc;
}

int ext4_rw_lookup(const char *path,int *type,char *target,int keep_expiry,int *missing)
{
  *missing = 0;
  char internal[MAXPATH+5];uint32_t inode,mode;
  if (boot_info.cpu_count == 1) {
    int rc = lookup_resident(path, type, target != 0, keep_expiry);
    if (rc >= 0) return rc;
  }
  lock(0);
  struct ext4_rw_mount *owner = find_mount_locked(path);
  int rc=path_locked(owner,path,internal);
  if (owner && owner->expiry_mark && !keep_expiry)
    owner->expiry_mark = 0;
  if (!rc) {
    struct ext4_fs *fs = owner->volume.blockdev.device.fs;
    int probe = owner->minor == DISK_EXT4 && fs && lock_depth == 1 &&
                internal[strlen(internal)-1] != '/';
    owner->slot.parent = 0;
    if (probe) {
      fs->probe = &owner->slot;
    }
    rc = lookup_locked(owner, internal, &inode, &mode);
    if (probe) {
      fs->probe = 0;
      if (rc == -2 && owner->slot.parent)
        safestrcpy(owner->slot_path, internal, sizeof(owner->slot_path));
      else
        owner->slot.parent = 0;
    }
    if (rc == -2 && owner->leased && read_cache_ready(owner) && !owner->ext2)
      *missing = 1;
  }
  if(!rc) {
    mode&=0170000;
    *type=mode==0040000?T_DIR:mode==0120000?T_SYMLINK:mode==0100000?T_FILE:
          mode==0010000?T_FIFO:T_DEVICE;
    if(target && *type==T_SYMLINK) {
      // Following a link will release this mount before the final lookup.
      owner->expiry_mark = 0;
      size_t n=0;rc=whu_lwext4_readlink(&owner->volume,internal,target,MAXPATH,&n);
      if(!rc){if(n>=MAXPATH)rc=-36;else if(!n)rc=-2;else {target[n]=0;if(strlen(target)!=n)rc=-5;}}
    }
  }
  unlock(0);return rc;
}
int
ext4_rw_setattr(struct file *metadata, int mode, uint uid, uint gid, uint64 now_ns)
{
  if (!metadata || (metadata->type != FD_EXT4_RW &&
                    !(metadata->type == FD_PIPE && metadata->rw_handle))) return -9;
  struct ext4_rw_mount *owner = metadata->rw_mount;
  lock(0);
  // Namespace callers keep the lookup locked; an OFD pins its own inode.
  uint64 ino = metadata->rw_handle ? metadata->rw_handle->stat.ino : metadata->rw_stat.ino;
  int rc = -116;
  if (owner->active && owner->leased && ino && ino <= UINT32_MAX) {
    if (mode >= 0)
      rc = whu_lwext4_chmod_inode(&owner->volume, ino, mode, now_ns);
    else
      rc = whu_lwext4_chown_inode(&owner->volume, ino, uid, gid, now_ns);
  }
  if (!rc) inotify_file(metadata, LINUX_IN_ATTRIB);
  unlock(0);
  return rc;
}

int
ext4_rw_set_times(struct file *metadata, const struct ext4_rw_stat *times, uint fields)
{
  struct ext4_rw_mount *owner = metadata->rw_mount;
  struct whu_lwext4_stat change = {
    .atime = times->atime, .atime_nsec = times->atime_ns,
    .mtime = times->mtime, .mtime_nsec = times->mtime_ns,
    .ctime = times->ctime, .ctime_nsec = times->ctime_ns,
    .valid = (fields & INODE_TIME_ATIME ? WHU_LWEXT4_STAT_ATIME : 0) |
             (fields & INODE_TIME_MTIME ? WHU_LWEXT4_STAT_MTIME : 0),
  };
  lock(0);
  // An open handle retains the inode across rename or last unlink.
  uint64 ino = metadata->rw_handle ? metadata->rw_handle->stat.ino : metadata->rw_stat.ino;
  int rc = -116;
  if (owner->active && owner->leased && ino && ino <= UINT32_MAX)
    rc = whu_lwext4_set_times_inode(&owner->volume, ino, &change);
  if (!rc) inotify_file(metadata, LINUX_IN_ATTRIB);
  unlock(0);
  return rc;
}

int
ext4_rw_open_access(const char *path, int flags, uint permissions, struct file *f,
                     const struct linux_dac_cred *cred)
{
  return ext4_rw_open_resolved(path, flags, permissions, f, cred, 0);
}

int
ext4_rw_open_resolved(const char *path, int flags, uint permissions, struct file *f,
                       const struct linux_dac_cred *cred, int missing_final)
{
  const int create = 0x40, truncate = 0x200;
  char internal[MAXPATH+5];struct whu_lwext4_stat s;
  lock(0);
  struct ext4_rw_mount *owner = find_mount_locked(path);
  int rc=path_locked(owner,path,internal),missing=0;
  int applied = 0;
  if(rc){unlock(0);return rc;}
  if (flags & LINUX_O_PATH) {
    rc = whu_lwext4_stat_path(&owner->volume, internal, &s);
    if (!rc && (flags & 0x10000) && (s.mode & 0170000) != 0040000) rc = -20;
    if (rc) goto done;
    struct ext4_rw_handle *handle = (void *)kalloc();
    if (!handle) { rc = -12; goto done; }
    memset(handle, 0, sizeof(*handle));
    rc = whu_lwext4_open_path(&owner->volume, internal, &handle->file);
    if (rc) { kfree(handle); goto done; }
    handle->refs = 1;
    convert(&handle->stat, &s);
    f->rw_stat = handle->stat;
    f->rw_handle = handle;
    f->rw_mount = owner;
    f->type = FD_EXT4_RW;
    safestrcpy(f->linux_path, path, MAXPATH);
    owner->refs++;
    goto done;
  }
  // This open holds the volume gate through publication. Borrow the
  // exact lookup result only for this call. Stat still reads live inode
  // metadata and a trailing slash still requires a full path check.
  uint32_t inode, mode;
  struct ext4_rw_lookup_entry *record = 0;
  if (missing_final && (flags & create) && owner->leased &&
      read_cache_ready(owner) && !owner->ext2)
    rc = -2;
  else
    rc = lookup_record_locked(owner, internal, &inode, &mode, &record);
  if(!rc && (mode&0170000)==0120000){rc=(flags&0xc0)==0xc0?-17:-40;goto done;}
  if (!rc) {
    if (record && (!read_cache_ready(owner) || internal[strlen(internal) - 1] == '/'))
      record = 0;
    if (!record || whu_lwext4_stat_inode(&owner->volume, inode, mode, &s)) {
      record = 0;
      rc = whu_lwext4_stat_path(&owner->volume, internal, &s);
    }
  }
  if(rc==-2){missing=1;if(!(flags&0x40))goto done;}
  else if(rc)goto done;
  else if((flags&0xc0)==0xc0){rc=-17;goto done;}
  if(!missing && (s.mode&0170000)==0120000){rc=-40;goto done;}
  if((flags&0x10000) && (missing || (s.mode&0170000)!=0040000)){rc=-20;goto done;}
  int directory=!missing && (s.mode&0170000)==0040000;
  int fifo=!missing && (s.mode&0170000)==0010000;
  int character=!missing && (s.mode&0170000)==0020000;
  int device = 0;
  if(directory && ((flags&3)||(flags&0x40))){rc=-21;goto done;}
  if(!missing && (s.mode&0170000)==0140000){rc=-6;goto done;}
  if(!missing && !directory && !fifo && !character && (s.mode&0170000)!=0100000){rc=-95;goto done;}
  // Only the uncached auxiliary volume supports direct data transfer.
  if ((flags & LINUX_O_DIRECT) &&
      (owner->minor != DISK_TEST || directory || fifo || character)) { rc = -22; goto done; }
  if (!directory && !fifo && !character && owner->volume.blockdev.device.fs->read_only) {
    if (missing || (flags & (3 | truncate))) { rc = -30; goto done; }
    flags &= ~create; // An existing inode can be opened read-only with O_CREAT.
  }
  if (!missing && cred) {
    rc = linux_dac_open(cred, s.uid, s.gid, s.mode, flags);
    if (rc) goto done;
  }
  if (character) {
    if (owner->nodev) { rc = -13; goto done; }
    device = linux_device_from_rdev(s.rdev);
    if (device < 0) { rc = device; goto done; }
    rc = linux_device_check(device, 0, flags & 3, flags);
    if (rc) goto done;
  }
  struct ext4_rw_handle *h=kalloc();
  if(!h){rc=-12;goto done;}
  memset(h,0,sizeof(*h));h->refs=1;
  if(directory)rc=whu_lwext4_dir_open(&owner->volume,internal,&h->dir);
  else if(fifo || character)rc=whu_lwext4_open_path(&owner->volume,internal,&h->file);
  // B refreshes size via an internal read even for WriteAt/truncate/append.
  // Keep that capability on the private handle; the public OFD still rejects
  // reads on O_WRONLY before reaching the backend.
  else {
    if (missing) lookup_invalidate_files(owner);
    else if (flags & truncate) read_cache_invalidate_inode(owner, s.inode);
    // Only an ordinary create can consume this request. Keep the
    // original chmod path on other mounts, nested calls and errors.
    int set_mode = missing && lock_depth == 1 && !owner->create_mode &&
                   read_cache_ready(owner) && owner->leased && !owner->ext2 &&
                   !(permissions & ~07777U) && !(flags & (LINUX_O_SYNC | LINUX_O_DIRECT));
    if (set_mode) owner->create_mode = 0100000 | permissions;
    int access = ((flags & 3) == 1 ? (flags & ~3) | 2 : flags) & 0x6c3;
    if (!missing && !access && boot_info.cpu_count == 1 && read_cache_ready(owner) &&
        record && record->type == 0100000 && record->inode == s.inode)
      rc = whu_lwext4_open_read_cached(&owner->volume, internal, &s, &record->read_mount,
                                        &h->file);
    else {
      int batch=set_mode && owner->minor==DISK_EXT4 && !owner->volume.disk_bridge.buffered_write;
      if (batch) {
        owner->volume.disk_bridge.buffered_write = disk_buffered_write;
        metadata_batch(owner, 1);
      }
      if (batch) {
        // Only the namespace-locked final ENOENT authorizes skipping lookup.
        struct ext4_fs *fs = owner->volume.blockdev.device.fs;
        if (missing_final && owner->slot.parent &&
            !strncmp(owner->slot_path, internal, sizeof(owner->slot_path)))
          fs->insert = &owner->slot;
        rc = whu_lwext4_create_missing(&owner->volume, internal, access, &h->file);
        fs->insert = 0;
        owner->slot.parent = 0;
      }
      else
        rc = whu_lwext4_open(&owner->volume, internal, access, &h->file);
      if (batch) {
        metadata_batch(owner, 0);
        owner->volume.disk_bridge.buffered_write = 0;
      }
    }
    if (set_mode) {
      applied = !owner->create_mode && !owner->volume.blockdev.write_error_sticky;
      owner->create_mode = 0;
    }
  }
  if (missing && owner->minor == DISK_EXT4) {
    // The gate has excluded cache readers since lookup. Before the new
    // handle is published, discard any previous lifetime of its inode,
    // without evicting unrelated files. On an uncertain result retain
    // the whole-volume invalidation.
    if (!rc && h->file && read_cache_ready(owner))
      read_cache_invalidate_object(owner, h->file);
    else
      read_cache_invalidate_inode(owner, 0);
  }
  if(rc){kfree(h);goto done;}
  if(missing) {
    if (!applied) rc = whu_lwext4_chmod(&owner->volume, internal, permissions);
    if (!rc) rc = whu_lwext4_stat_open(h->file, &s);
    if (!rc && applied && s.mode != (0100000 | permissions)) {
      rc = whu_lwext4_chmod(&owner->volume, internal, permissions);
      if (!rc) rc = whu_lwext4_stat_open(h->file, &s);
    }
    if(rc){int e=whu_lwext4_open_put(h->file);kfree(h);if(e)rc=e;goto done;}
  }
  convert(&h->stat,&s);f->rw_stat=h->stat;f->rw_handle=h;f->rw_mount=owner;
  f->type = character ? FD_DEVICE : FD_EXT4_RW;
  if (character) f->major = device;
  f->readable=(flags&3)!=1;f->writable=(flags&3)!=0;owner->refs++;
  safestrcpy(f->linux_path,path,MAXPATH);
  if (missing && linux_inotify_active()) {
    struct inotify_name entry = inotify_parent(owner, path);
    inotify_child(owner, &entry, LINUX_IN_CREATE, 0);
  }
  if (!fifo) {
    inotify_file(f, LINUX_IN_OPEN);
    if (!missing && (flags & truncate)) inotify_file(f, LINUX_IN_MODIFY);
  }
done:
  unlock(0);return rc;
}

int
ext4_rw_open_path(const char *path, int flags, uint permissions, struct file *f)
{
  return ext4_rw_open_access(path, flags, permissions, f, 0);
}

void ext4_rw_get(struct file *f)
{ lock(0);if(f->rw_handle)f->rw_handle->refs++;f->rw_mount->refs++;unlock(0); }
int ext4_rw_put(struct file *f)
{
  struct ext4_rw_mount *owner = f->rw_mount;
  // A detached metadata snapshot has no open handle to close.
  if (!f->rw_handle && boot_info.cpu_count == 1) {
    int enabled = arch_irq_save();
    if (!mount_gate.locked && owner->minor == DISK_EXT4 && owner->refs) {
      owner->expiry_mark = 0;
      owner->refs--;
      if (enabled) intr_on();
      return 0;
    }
    if (enabled) intr_on();
  }
  lock(0);int rc=0;struct ext4_rw_handle *h=f->rw_handle;
  if(!owner->refs)panic("ext4 reference");
  if(h && !--h->refs){
    if (f->type == FD_EXT4_RW && (f->readable || f->writable))
      inotify_file(f, f->writable ? LINUX_IN_CLOSE_WRITE : LINUX_IN_CLOSE_NOWRITE);
    if (owner->minor == DISK_EXT4 && h->file) {
      struct whu_lwext4_object *object = whu_lwext4_open_object(h->file);
      char name;
      if (whu_lwext4_object_get_orphan(object, &name, sizeof(name)) != -2)
        read_cache_invalidate_inode(owner, whu_lwext4_object_inode(object));
    }
    if(h->exec_pin)rc=whu_lwext4_object_exec_unpin(whu_lwext4_open_object(h->file));
    int e=h->file?whu_lwext4_open_put(h->file):whu_lwext4_dir_close(h->dir);
    if(!rc)rc=e;
    kfree(h);
  }
  owner->expiry_mark = 0;
  owner->refs--;unlock(0);return rc;
}
// Reuse the last handle snapshot under UP IRQ exclusion only.
int
ext4_rw_stat_ready(struct file *f, struct ext4_rw_stat *out)
{
  if (mount_gate.locked || !f->rw_handle || stat_handle != f->rw_handle ||
      !read_cache_ready(f->rw_mount)) return 0;
  *out = last_stat;
  return 1;
}

int ext4_rw_stat(struct file *f,struct ext4_rw_stat *out)
{
  struct ext4_rw_mount *owner = f->rw_mount;
  if (!f->rw_handle && boot_info.cpu_count == 1 && owner->minor == DISK_EXT4) {
    // The resolving caller owns this immutable snapshot.
    *out = f->rw_stat;
    return 0;
  }
  // An idle gate and masked interrupts pin the snapshot on UP. Even a
  // recursive query inside a mutator must still consult the live inode.
  int reusable = boot_info.cpu_count == 1 && owner->minor == DISK_EXT4 &&
                 f->rw_handle && f->rw_handle->file;
  if (reusable) {
    int enabled = arch_irq_save();
    int hit = ext4_rw_stat_ready(f, out);
    if (enabled) intr_on();
    if (hit) return 0;
  }
  lock(0);int rc=0;struct whu_lwext4_stat s;
  if(f->rw_handle && f->rw_handle->file) {
    rc=whu_lwext4_stat_open(f->rw_handle->file,&s);if(!rc)convert(out,&s);
    if (!rc && reusable && lock_depth == 1 && read_cache_ready(owner)) {
      last_stat = *out;
      stat_handle = f->rw_handle;
    }
  } else if(f->rw_handle) {
    rc = whu_lwext4_dir_stat_removed(f->rw_handle->dir, &s);
    if (rc == 1) {
      char internal[MAXPATH + 5];
      rc = path_locked(owner,f->linux_path, internal);
      if (!rc) rc = whu_lwext4_stat_path(&owner->volume, internal, &s);
      if (!rc && s.inode != f->rw_handle->stat.ino) rc = -116;
    }
    if (!rc) convert(out, &s);
  } else *out=f->rw_stat;
  unlock(0);return rc;
}
int
ext4_rw_get_user_xattr(struct file *f, const char *name, void *buffer, uint size)
{
  struct ext4_rw_mount *owner = f->rw_mount;
  lock(0);
  uint64 inode = f->rw_handle ? f->rw_handle->stat.ino : f->rw_stat.ino;
  int rc = !owner->active || !owner->leased || !inode || inode > UINT32_MAX ? -116 :
    whu_lwext4_get_user_xattr(&owner->volume, inode, name, buffer, size);
  unlock(0);
  return rc;
}
int
ext4_rw_list_xattr(struct file *f, char *buffer, uint size, int show_trusted)
{
  struct ext4_rw_mount *owner = f->rw_mount;
  lock(0);
  uint64 inode = f->rw_handle ? f->rw_handle->stat.ino : f->rw_stat.ino;
  int rc = !owner->active || !owner->leased || !inode || inode > UINT32_MAX ? -116 :
    whu_lwext4_list_xattr(&owner->volume, inode, buffer, size, show_trusted);
  unlock(0);
  return rc;
}
int
ext4_rw_change_user_xattr(struct file *f, const char *name, const void *value,
                        uint size, int flags, int remove, uint64 now_ns)
{
  struct ext4_rw_mount *owner = f->rw_mount;
  lock(0);
  uint64 inode = f->rw_handle ? f->rw_handle->stat.ino : f->rw_stat.ino;
  int rc = !owner->active || !owner->leased || !inode || inode > UINT32_MAX ? -116 :
    whu_lwext4_change_user_xattr(&owner->volume, inode, name, value, size, flags, remove, now_ns);
  unlock(0);
  return rc;
}

int
ext4_rw_exec_pin(struct file *f, const struct linux_dac_cred *cred)
{
  lock(0);struct ext4_rw_handle *h=f->rw_handle;
  struct whu_lwext4_stat st;
  int rc=!h || !h->file?-13:whu_lwext4_stat_open(h->file,&st);
  if (!rc) rc = linux_dac_exec_permission(cred, st.uid, st.gid, st.mode);
  if(!rc && !h->exec_pin) {
    rc=whu_lwext4_object_exec_pin(whu_lwext4_open_object(h->file));
    if(!rc)h->exec_pin=1;
  }
  unlock(0);return rc;
}
// Give this exec attempt its own pin and lifetime while retaining the
// descriptor's inode identity. Neither its pathname nor its offset is reopened.
int
ext4_rw_exec_from_fd(struct file *source, struct file *f, const struct linux_dac_cred *cred)
{
  struct ext4_rw_mount *owner = source->rw_mount;
  struct ext4_rw_handle *held = source->rw_handle;
  if (!held || !held->file) return -13;
  if ((source->rw_stat.mode & 0170000) == 0120000) return -40;
  struct ext4_rw_handle *h = kalloc();
  if (!h) return -12;
  memset(h, 0, sizeof(*h));
  filegetpath(source, f->linux_path);
  lock(0);
  int rc = whu_lwext4_open_get(held->file);
  if (rc) {
    unlock(0);
    kfree(h);
    return rc;
  }
  h->file = held->file;
  h->stat = held->stat;
  h->refs = 1;
  f->rw_handle = h;
  f->rw_mount = owner;
  f->rw_stat = h->stat;
  f->type = FD_EXT4_RW;
  f->readable = 1;
  owner->refs++;
  unlock(0);
  return ext4_rw_exec_pin(f, cred);
}

int ext4_rw_mapping_pin(struct file *f,uint64 offset,uint64 length,int writable,
                        struct ext4_rw_mapping **out)
{
  struct ext4_rw_mount *owner = f->rw_mount;
  *out=0;
  struct ext4_rw_mapping *m=(void *)kalloc();if(!m)return -12;
  lock(0);struct ext4_rw_handle *h=f->rw_handle;struct whu_lwext4_stat st;
  int rc=!h || !h->file?-19:whu_lwext4_stat_open(h->file,&st);
  if(!rc && (!length || offset>~0UL-length))rc=-22;
  if(!rc)rc=whu_lwext4_mapping_pin(h->file,offset,length,writable);
  if(!rc){
    *m=(struct ext4_rw_mapping){.owner=owner,.object=whu_lwext4_open_object(h->file),.offset=offset,
      .length=length,.size=st.size,.next=owner->mappings,.refs=1,.shared_writable=writable};
    if (writable) read_cache_invalidate_object(owner, h->file);
    owner->mappings=m;*out=m;
  }
  unlock(0);if(rc)kfree(m);return rc;
}
void ext4_rw_mapping_get(struct ext4_rw_mapping *m)
{if(!__atomic_fetch_add(&m->refs,1,__ATOMIC_RELAXED))panic("dead ext4 mapping");}
void ext4_rw_mapping_put(struct ext4_rw_mapping *m)
{
  struct ext4_rw_mount *owner = m->owner;
  uint old=__atomic_fetch_sub(&m->refs,1,__ATOMIC_ACQ_REL);
  if(!old)panic("ext4 mapping underflow");
  if(old==1){
    lock(0);struct ext4_rw_mapping **link=&owner->mappings;
    while(*link && *link!=m)link=&(*link)->next;
    if(!*link)panic("ext4 mapping list");
    *link=m->next;
    int rc=whu_lwext4_object_mapping_unpin(m->object,m->offset,m->length,m->shared_writable);
    if(rc)panic("ext4 mapping unpin");
    unlock(0);kfree(m);
  }
}
static void shared_bytes(struct ext4_rw_mount *owner,struct whu_lwext4_object *,uint64,const char *,char *,uint);
static int sync_shared(struct ext4_rw_mount *owner,struct whu_lwext4_object *,uint64,uint64,int);
static int finish_unmount(struct ext4_rw_mount *);
// The volume gate orders cache lookups with writes and invalidation.
// The mapping pins the inode and blocks truncation into its range.
static struct ext4_rw_read_page *
mapping_cache_slot(struct ext4_rw_mapping *m, uint64 offset, struct whu_lwext4_object_key *key,
                   int shared_lookup)
{
  // Shared lookups always prefer the live frame at this offset. A writer
  // on a different page need not prevent caching a read-only shared fill.
  // Private mappings still bypass the cache for writers. Buffered reads
  // overlay shared data after looking up the backing bytes.
  int frame_first = shared_lookup && !m->shared_writable;
  if (offset % PGSIZE || offset < m->offset || m->length < PGSIZE ||
      offset - m->offset > m->length - PGSIZE || m->size < PGSIZE ||
      offset > m->size - PGSIZE || !read_cache_ready(m->owner) ||
      (!frame_first && read_cache_mapped(m->owner, m->object, 1)) ||
      whu_lwext4_object_key(m->object, key))
    return 0;
  return read_cache_slot(key->inode, offset / PGSIZE);
}

// Source is a complete validated cache page, after the live shared
// frame lookup missed. The destination is a new, unpublished page.
// The existing mount gate covers the whole fill; keep IRQs enabled.
static inline void
mapping_copy_cached(char *dst, struct ext4_rw_read_page *slot)
{
  if (boot_info.cpu_count == 1)
    copy_cached_page(dst, slot->data, slot);
  else
    memmove(dst, slot->data, PGSIZE);
}

static int
mapping_read(struct ext4_rw_mapping *m, uint64 offset, void *page, int shared_lookup)
{
  struct ext4_rw_mount *owner = m->owner;
  lock(0);
  struct whu_lwext4_object_key key;
  struct ext4_rw_read_page *slot = mapping_cache_slot(m, offset, &key, shared_lookup);
  uint64 index = offset / PGSIZE;
  if (slot) {
    if (read_cache_matches(slot, &key, index) && read_cache_covers(slot, 0, PGSIZE)) {
      if (shared_lookup)
        mapping_copy_cached(page, slot);
      else
        memmove(page, slot->data, PGSIZE);
      unlock(0);
      return 0;
    }
  }

  size_t valid;
  int rc = whu_lwext4_mapping_page_read(m->object, offset, page, PGSIZE, &valid);
  if (!rc) {
    shared_bytes(owner, m->object, offset, 0, page, valid);
    if (slot && valid == PGSIZE && !owner->volume.blockdev.write_error_sticky)
      read_cache_fill(slot, &key, index, 0, page, PGSIZE);
  }
  unlock(0);
  return rc;
}

int
ext4_rw_mapping_read(struct ext4_rw_mapping *m, uint64 offset, void *page)
{
  return mapping_read(m, offset, page, 0);
}

void
ext4_rw_mapping_prefetch(struct ext4_rw_mapping *m, uint64 offset, uint64 length)
{
  char *page = kalloc();
  if (!page) return;
  struct whu_lwext4_disk_bridge *bridge = &m->owner->volume.disk_bridge;
  lock(0);
  bridge->read_override = disk_prefetch_read;
  for (uint64 done = 0; done < length; done += PGSIZE) {
    size_t valid;
    if (linux_signal_wait_interrupt(myproc()) ||
        whu_lwext4_mapping_page_read(m->object, offset + done, page, PGSIZE, &valid) ||
        valid < PGSIZE)
      break;
  }
  bridge->read_override = 0;
  unlock(0);
  kfree(page);
}

uint64 ext4_rw_mapping_size(struct ext4_rw_mapping *m){return m->size;}

static void
retain_writer(struct ext4_rw_shared_page *page, struct ext4_rw_mapping *m)
{
  if(!m->shared_writable)panic("ext4 missing writable mapping pin");
  if(!page->writer) {
    ext4_rw_mapping_get(m);
    __atomic_add_fetch(&m->writer_pins, 1, __ATOMIC_RELEASE);
    page->writer=m;
  }
}

void
ext4_rw_shared_mark_writable(struct ext4_rw_mapping *m,uint64 offset)
{
  struct ext4_rw_mount *owner = m->owner;
  acquire(&owner->shared_lock);
  for(uint i=0;i<EXT4_RW_SHARED_PAGES;i++) {
    struct ext4_rw_shared_page *page=&owner->shared[i];
    if(page->object==m->object && page->offset==offset) {
      retain_writer(page,m);
      break;
    }
  }
  release(&owner->shared_lock);
}

// The range pin keeps the object key live. Each prepared or installed PTE
// takes one page reference. The recursive volume lock orders source reads,
// ordinary file writes, and publication of the shared frame. Callers
// hold it through lookup, allocation and publication.
static char *
share_clean_page(struct ext4_rw_read_page *slot)
{
  page_get(slot->data);
  slot->loaned = 1;
  return slot->data;
}

static char *
shared_get_page_locked(struct ext4_rw_mapping *m, uint64 offset, int *error)
{
  struct ext4_rw_mount *owner = m->owner;
  struct ext4_rw_shared_page *empty = 0;
  char *data = 0;
  int reclaimed = 0;
  uint limit = owner->minor == DISK_EXT4 ? EXT4_RW_SHARED_PAGES : EXT4_RW_DEMAND_PAGES;
find:
  acquire(&owner->shared_lock);
  for (uint i = 0; i < owner->shared_end; i++) {
    struct ext4_rw_shared_page *page = &owner->shared[i];
    if (page->object == m->object && page->offset == offset) {
      if ((!page->refs && !page->writer) || !page->data) panic("ext4 shared reference");
      page->refs++;
      data = page->data;
      release(&owner->shared_lock);
      goto done;
    }
    if (!page->object && !empty) empty = page;
  }
  if (!empty && owner->shared_end < limit)
    empty = &owner->shared[owner->shared_end];
  release(&owner->shared_lock);
  if (!empty && !reclaimed) {
    reclaimed=1;
    *error=sync_shared(owner,0,0,~0UL,1);
    if(*error)goto done;
    goto find;
  }
  if (!empty) {
    *error = -12;
    goto done;
  }
  if (mapping_can_loan(m)) {
    struct whu_lwext4_object_key key;
    struct ext4_rw_read_page *slot = mapping_cache_slot(m, offset, &key, 1);
    if (slot && read_cache_matches(slot, &key, offset / PGSIZE) &&
        read_cache_covers(slot, 0, PGSIZE)) {
      data = share_clean_page(slot);
      *error = 0;
    }
  }
  if (!data) {
    data = kalloc();
    if (!data) {
      *error = -12;
      goto done;
    }
    *error = mapping_read(m, offset, data, 1);
    if (*error) {
      kfree(data);
      data = 0;
      goto done;
    }
  }
  // The volume lock excludes a competing fill. Concurrent puts may empty
  // another slot but cannot claim the slot chosen above.
  acquire(&owner->shared_lock);
  *empty = (struct ext4_rw_shared_page){.object=m->object,.offset=offset,.data=data,.refs=1};
  // A concurrent put may have shortened the occupied range during I/O.
  uint end = (uint)(empty - owner->shared) + 1;
  if (owner->shared_end < end) owner->shared_end = end;
  __atomic_add_fetch(&owner->shared_pages, 1, __ATOMIC_RELEASE);
  release(&owner->shared_lock);
done:
  return data;
}

char *
ext4_rw_shared_get(struct ext4_rw_mapping *m, uint64 offset, int *error)
{
  lock(0);
  char *data = shared_get_page_locked(m, offset, error);
  unlock(0);
  return data;
}

int
ext4_rw_mapping_is_p3(const struct ext4_rw_mapping *m)
{
  return m->owner->minor == DISK_EXT4;
}

// The caller supplies empty PTEs in a single fault window. Bit zero is
// the demand page and already has its own reference. Only bits returned
// to the caller own a reference and have a corresponding output pointer.
uint
ext4_rw_shared_get_cached(struct ext4_rw_mapping *m, uint64 offset,
                          uint candidates, char **pages)
{
  struct ext4_rw_mount *owner = m->owner;
  if (!candidates || owner->minor != DISK_EXT4) return 0;
  uint acquired = 0, pending = 0, need = 0;
  struct ext4_rw_read_page *source[EXT4_RW_FAULT_PAGES];

  // Keep the volume gate throughout lookup, allocation and publication.
  // Only puts can remove frames while we drop the shared lock. Nothing
  // can occupy an empty slot or invalidate a cache page behind our back.
  lock(0);
  uint used = __atomic_load_n(&owner->shared_pages, __ATOMIC_ACQUIRE);
  if (used >= P3_EXTRA_PAGES) goto done;
  // The volume gate pins cache generation and writer state for this
  // window. Validate the object once, then check every slot independently.
  struct whu_lwext4_object_key key;
  if (!mapping_cache_slot(m, offset, &key, 1)) goto done;
  uint64 remaining = m->length - (offset - m->offset);
  if (remaining > m->size - offset) remaining = m->size - offset;
  for (uint i = 1; i < EXT4_RW_FAULT_PAGES && i < remaining / PGSIZE; ++i) {
    if (!(candidates & (1U << i))) continue;
    uint64 index = offset / PGSIZE + i;
    struct ext4_rw_read_page *slot = read_cache_slot(key.inode, index);
    if (!read_cache_matches(slot, &key, index) ||
        !read_cache_covers(slot, 0, PGSIZE))
      continue;
    source[i] = slot;
    pending |= 1U << i;
    ++need;
  }
  if (!pending) goto done;

  // Scan once for the whole window. Even an unreferenced writer takes
  // precedence over the cached bytes. Pin hits before dropping the lock.
  uint empty[EXT4_RW_FAULT_PAGES], available = 0;
  acquire(&owner->shared_lock);
  for (uint j = 0; j < owner->shared_end && pending; ++j) {
    struct ext4_rw_shared_page *page = &owner->shared[j];
    if (!page->object && available < need) empty[available++] = j;
    if (page->object != m->object) continue;
    uint64 delta = page->offset - offset;
    if (delta >= EXT4_RW_FAULT_PAGES * PGSIZE || delta % PGSIZE) continue;
    uint i = delta / PGSIZE;
    if (!(pending & (1U << i))) continue;
    if ((!page->refs && !page->writer) || !page->data) panic("ext4 shared reference");
    ++page->refs;
    pages[i] = page->data;
    acquired |= 1U << i;
    pending &= ~(1U << i);
    --need;
  }
  if (need > P3_EXTRA_PAGES - used) need = P3_EXTRA_PAGES - used;
  for (uint j = owner->shared_end; available < need && j < EXT4_RW_SHARED_PAGES; ++j)
    empty[available++] = j;
  release(&owner->shared_lock);
  if (need > available) need = available;
  if (!need) goto done;

  // The allocator can grant a prefix or nothing. Publish exactly those
  // initialized frames and leave the remaining PTEs for demand faults.
  void *frames[EXT4_RW_FAULT_PAGES];
  uint got = 0, k = 0;
  // Only whole, valid pages can be exposed. A new writable range
  // invalidates the inode before publication, and existing writers
  // must never alias a reusable clean cache page.
  if (mapping_can_loan(m)) {
    for (uint i = 1; i < EXT4_RW_FAULT_PAGES && got < need; ++i) {
      if (!(pending & (1U << i))) continue;
      frames[got++] = share_clean_page(source[i]);
    }
  } else {
    got = page_batch_alloc_above(frames, need, 0, P3_FREE_RESERVE);
    if (!got) goto done;
    for (uint i = 1; i < EXT4_RW_FAULT_PAGES && k < got; ++i)
      if (pending & (1U << i)) mapping_copy_cached(frames[k++], source[i]);
  }

  acquire(&owner->shared_lock);
  k = 0;
  for (uint i = 1; i < EXT4_RW_FAULT_PAGES && k < got; ++i) {
    if (!(pending & (1U << i))) continue;
    uint j = empty[k];
    pages[i] = frames[k++];
    owner->shared[j] = (struct ext4_rw_shared_page){
        .object=m->object, .offset=offset + (uint64)i * PGSIZE, .data=pages[i], .refs=1};
    if (owner->shared_end <= j) owner->shared_end = j + 1;
    acquired |= 1U << i;
  }
  __atomic_add_fetch(&owner->shared_pages, got, __ATOMIC_RELEASE);
  release(&owner->shared_lock);
done:
  unlock(0);
  return acquired;
}

// The caller has detached the last PTE and any retained writer.
static void
clear_shared_page(struct ext4_rw_mount *owner, struct ext4_rw_shared_page *page)
{
  memset(page, 0, sizeof(*page));
  while (owner->shared_end && !owner->shared[owner->shared_end - 1].object)
    owner->shared_end--;
  __atomic_sub_fetch(&owner->shared_pages, 1, __ATOMIC_RELEASE);
}

void
ext4_rw_shared_put(struct ext4_rw_mapping *m, uint64 offset)
{
  struct ext4_rw_mount *owner = m->owner;
  char *data = 0;
  acquire(&owner->shared_lock);
  for (uint i = 0; i < EXT4_RW_SHARED_PAGES; i++) {
    struct ext4_rw_shared_page *page = &owner->shared[i];
    if (page->object != m->object || page->offset != offset) continue;
    if (!page->refs || !page->data) panic("ext4 shared reference");
    if (!--page->refs && !page->writer) {
      data = page->data;
      clear_shared_page(owner, page);
    }
    release(&owner->shared_lock);
    if (data) kfree(data);
    return;
  }
  panic("ext4 shared put");
}

// Each bit represents one detached leaf after its TLB invalidation.
// Bound both the IRQ-off metadata work and the stack of retired frames.
// As with a single put, writer pins survive the last PTE and frame frees
// happen outside shared_lock.
void
ext4_rw_shared_put_mask(struct ext4_rw_mapping *m, uint64 offset, uint64 present)
{
  struct ext4_rw_mount *owner = m->owner;
  enum { group = EXT4_RW_FAULT_PAGES };
  while (present) {
    uint mask = present & ((1UL << group) - 1);
    if (mask) {
      void *retired[group];
      uint n = 0;
      acquire(&owner->shared_lock);
      for (uint j = 0; mask && j < owner->shared_end; ++j) {
        struct ext4_rw_shared_page *page = &owner->shared[j];
        if (page->object != m->object) continue;
        uint64 delta = page->offset - offset;
        if (delta >= group * PGSIZE || delta % PGSIZE) continue;
        uint bit = 1U << (delta / PGSIZE);
        if (!(mask & bit)) continue;
        if (!page->refs || !page->data) panic("ext4 shared reference");
        if (!--page->refs && !page->writer) {
          retired[n++] = page->data;
          clear_shared_page(owner, page);
        }
        mask &= ~bit;
      }
      if (mask) panic("ext4 shared put");
      release(&owner->shared_lock);
      page_put_batch(retired, n);
    }
    present >>= group;
    offset += group * PGSIZE;
  }
}

uint
ext4_rw_shared_pages(void)
{
  uint total = 0;
  for (uint i = 0; i < NELEM(mounts); i++)
    total += __atomic_load_n(&mounts[i].shared_pages, __ATOMIC_ACQUIRE);
  return total;
}

static void
shared_bytes(struct ext4_rw_mount *owner,struct whu_lwext4_object *object, uint64 offset,
             const char *input, char *output, uint count)
{
  if (!count || !__atomic_load_n(&owner->shared_pages, __ATOMIC_ACQUIRE)) return;
  uint64 end = offset + count;
  acquire(&owner->shared_lock);
  for (uint i = 0; i < owner->shared_end; i++) {
    struct ext4_rw_shared_page *page = &owner->shared[i];
    if (page->object != object || page->offset >= end ||
        offset >= page->offset + PGSIZE) continue;
    uint64 lo = offset > page->offset ? offset : page->offset;
    uint64 hi = end < page->offset + PGSIZE ? end : page->offset + PGSIZE;
    char *cached=page->data+lo-page->offset;
    if(input)memmove(cached,input+lo-offset,hi-lo);
    else if(page->writer)memmove(output+lo-offset,cached,hi-lo);
  }
  release(&owner->shared_lock);
}

// The volume gate stabilizes the source through the direct block callback.
// Metadata, partial transfers and retries always use ordinary disk_write.
static const void *mapped_source;
static int
write_mapped_data(uint minor, uint64 offset, const void *data, uint length)
{
  if (data != mapped_source || length != PGSIZE)
    return disk_write(minor, offset, data, length);
  mapped_source = 0;
  return disk_mapped_write(minor, offset, data, length);
}

// A writer pin prevents puts from removing a frame while the volume lock is
// held across I/O. Only untouched orphans can be reclaimed after durability.
static int
write_shared(struct ext4_rw_mount *owner,struct whu_lwext4_object *object,uint64 start,uint64 end,int orphans,int reap)
{
  for(uint i=0;i<EXT4_RW_SHARED_PAGES;i++) {
    struct ext4_rw_shared_page *page=&owner->shared[i];
    acquire(&owner->shared_lock);
    if (i >= owner->shared_end) {
      release(&owner->shared_lock);
      break;
    }
    struct ext4_rw_mapping *writer=page->writer;
    if(!writer || (object && page->object!=object) || page->offset<start ||
       page->offset>=end || (orphans && page->refs)) {
      release(&owner->shared_lock);
      continue;
    }
    uint64 offset=page->offset;
    char *data=page->data;
    if(reap && !page->refs)page->synced_orphan=1;
    release(&owner->shared_lock);
    uint64 n=writer->size-offset;
    if(n>PGSIZE)n=PGSIZE;
    // A read-only alias may have filled this slot before the first store.
    // Retire the cached copy before the writer frame can be synced and reaped.
    read_cache_invalidate_write(owner, writer->object, offset, PGSIZE, 0);
    // Sync and reclamation always submit the final contents unconditionally.
    struct whu_lwext4_disk_bridge *bridge = &owner->volume.disk_bridge;
    int combine = !reap && n == PGSIZE && read_cache_ready(owner) &&
                  !bridge->buffered_write;
    if (combine) {
      mapped_source = data;
      bridge->buffered_write = write_mapped_data;
    }
    long rc=whu_lwext4_mapping_page_writeback(writer->object,offset,data,PGSIZE);
    if (combine) {
      bridge->buffered_write = 0;
      mapped_source = 0;
    }
    if(rc!=(long)n)return rc<0?rc:-5;
  }
  return 0;
}

int
ext4_rw_shared_flush(struct ext4_rw_mapping *m,uint64 start,uint64 end)
{
  struct ext4_rw_mount *owner = m->owner;
  lock(0);
  int rc=write_shared(owner,m->object,start,end,0,0);
  unlock(0);
  return rc;
}

static int
sync_shared(struct ext4_rw_mount *owner,struct whu_lwext4_object *object,uint64 start,uint64 end,int orphans)
{
  int rc=write_shared(owner,object,start,end,orphans,1);
  if(!rc)rc=whu_lwext4_volume_sync(&owner->volume);
  if (rc) read_cache_invalidate_inode(owner, 0);
  for(uint i=0;i<EXT4_RW_SHARED_PAGES;i++) {
    struct ext4_rw_shared_page *page=&owner->shared[i];
    struct ext4_rw_mapping *writer=0;
    char *data=0;
    acquire(&owner->shared_lock);
    if (i >= owner->shared_end) {
      release(&owner->shared_lock);
      break;
    }
    if(page->synced_orphan) {
      page->synced_orphan=0;
      if(!rc && !page->refs) {
        writer=page->writer;
        data=page->data;
        clear_shared_page(owner, page);
      }
    }
    release(&owner->shared_lock);
    if(writer) {
      kfree(data);
      __atomic_sub_fetch(&writer->writer_pins, 1, __ATOMIC_RELEASE);
      ext4_rw_mapping_put(writer);
    }
  }
  return rc;
}
int
ext4_rw_shared_sync(struct ext4_rw_mapping *m,uint64 start,uint64 end)
{
  struct ext4_rw_mount *owner = m->owner;
  lock(0);
  int rc=sync_shared(owner,m->object,start,end,0);
  unlock(0);
  return rc;
}

// Pins prevent truncation through backed ranges. Freeze the size if a mapping
// reserves whole pages beyond EOF or has a writable partial tail. Growing
// the latter could expose bytes stored beyond EOF. Check all open
// aliases under the same volume lock used to publish/remove mapping pins.
static int size_frozen(struct ext4_rw_mount *owner,struct whu_lwext4_open *f,uint64 *size)
{
  struct whu_lwext4_object *object=whu_lwext4_open_object(f);
  for(struct ext4_rw_mapping *m=owner->mappings;m;m=m->next)
    if(m->object==object && m->offset+m->length>
       (m->shared_writable?m->size:PGROUNDUP(m->size))){
      *size=m->size;return 1;
    }
  return 0;
}
long ext4_rw_read_at(struct file *f,uint64 pos,void *buffer,uint n)
{
  struct ext4_rw_mount *owner = f->rw_mount;
  if(!f->rw_handle||!f->rw_handle->file)return -21;
  struct whu_lwext4_open *open=f->rw_handle->file;
  if (read_cache_resident(f, open, pos, buffer, n)) return n;
  lock(0);
  // A buffered read may begin in the final sector of a page. Keep the
  // mount gate across both pieces so the next page can use the ordinary
  // page-aligned fill. A short first read ends the request, even at EOF.
  uint head = PGSIZE - pos % PGSIZE;
  long rc;
  if (n > head && n <= PGSIZE && pos <= ~0UL - n &&
      read_cache_request(f, pos, buffer, head) && read_cache_ready(owner) &&
      !(filegetflags(f) & LINUX_O_DIRECT) && !linux_inotify_active() &&
      !read_cache_mapped(owner, whu_lwext4_open_object(open), 0)) {
    rc = read_cache_read(f, open, pos, buffer, head);
    if (rc == head) {
      long tail = read_cache_read(f, open, pos + head, (char *)buffer + head, n - head);
      if (tail > 0) rc += tail;
    }
  } else {
    rc = read_cache_read(f, open, pos, buffer, n);
  }
  if (rc > 0) {
    shared_bytes(owner, whu_lwext4_open_object(open), pos, 0, buffer, (uint)rc);
    inotify_file(f, LINUX_IN_ACCESS);
  }
  unlock(0);
  return rc;
}
// This is the same mount gate lwext4 uses to choose append's actual EOF.
// The call that commits bytes keeps the gate held across the limit check.
static int
ext4_rw_write_count_locked(struct ext4_rw_mount *owner, struct whu_lwext4_open *open,
                           uint64 position, uint count, int append, uint64 limit)
{
  if (!count || limit == ~0UL) return count;
  if (owner->volume.blockdev.device.fs->read_only) return -30;
  if (append) {
    struct whu_lwext4_stat stat;
    int rc = whu_lwext4_stat_open(open, &stat);
    if (rc) return rc;
    position = stat.size;
  }
  return linux_fsize_write_count(limit, position, count);
}

// A failed user copy has no data to commit. Recheck EOF with the mount gate
// held so an append at the limit can report the filesystem error.
int
ext4_rw_write_error(struct file *f, uint64 position, int append, uint64 limit, int fallback)
{
  if (!f->rw_handle || !f->rw_handle->file) return -21;
  lock(0);
  int allowed = ext4_rw_write_count_locked(f->rw_mount, f->rw_handle->file,
                                           position, 1, append, limit);
  unlock(0);
  return allowed < 0 ? allowed : fallback;
}

long
ext4_rw_write_at(struct file *f, uint64 pos, const void *buffer, uint n, int append,
                 uint64 *start, uint64 limit)
{
  struct ext4_rw_mount *owner = f->rw_mount;
  if (!f->rw_handle || !f->rw_handle->file) return -21;
  struct whu_lwext4_open *open = f->rw_handle->file;
  lock(0);
  uint64 size;
  int frozen_size = n && size_frozen(owner, open, &size);
  int allowed = ext4_rw_write_count_locked(owner, open, pos, n, append, limit);
  if (allowed < 0 || (frozen_size && (append || pos > size || (uint)allowed > size - pos))) {
    unlock(0);
    return allowed < 0 ? allowed : -16;
  }
  if (filegetflags(f) & LINUX_O_DIRECT) {
    if (append) {
      struct whu_lwext4_stat stat;
      int rc = whu_lwext4_stat_open(open, &stat);
      if (rc) { unlock(0); return rc; }
      pos = stat.size;
    }
    if ((pos | (uint)allowed) & (DISK_SECTOR_SIZE - 1)) { unlock(0); return -22; }
  }
  struct whu_lwext4_object *object = whu_lwext4_open_object(open);
  read_cache_invalidate_write(owner, object, pos, allowed, append);
  int buffered = owner->minor == DISK_EXT4 ||
                 (owner->minor == DISK_TEST && !owner->ext2 &&
                  !(filegetflags(f) & (LINUX_O_DIRECT | LINUX_O_SYNC)));
  if (buffered && !append && !frozen_size)
    owner->volume.disk_bridge.buffered_write = disk_buffered_write;
  int batch = buffered && !append && !frozen_size && lock_depth == 1 &&
              owner->minor == DISK_EXT4 && !(filegetflags(f) & (LINUX_O_SYNC | LINUX_O_DIRECT));
  if (batch) metadata_batch(owner, 1);
  long rc = append ? whu_lwext4_append(open, buffer, allowed, start) :
                     whu_lwext4_write_at_locked(&owner->volume, open, pos, buffer, allowed);
  if (batch) metadata_batch(owner, 0);
  owner->volume.disk_bridge.buffered_write = 0;
  read_cache_after_write(owner, object, pos, buffer, allowed, append, rc);
  if (rc > 0) {
    shared_bytes(owner, whu_lwext4_open_object(open), append ? *start : pos, buffer, 0, (uint)rc);
    inotify_file(f, LINUX_IN_MODIFY);
  }
  // Preserve deferred fsync errors from positive prefixes, and report the
  // real device error for a failed write even if its retry succeeded.
  if (rc < 0 && whu_lwext4_blockdev_check_write_error(&owner->volume.blockdev)) rc = -5;
  unlock(0);
  return rc;
}
int
ext4_rw_file_limit(struct file *f, uint64 *result)
{
  struct ext4_rw_mount *owner = f->rw_mount;
  lock(0);
  int rc = -116;
  if (owner->active && owner->leased) {
    uint64 addressable = (uint64)UINT32_MAX * owner->volume.block_size;
    uint64 partition = owner->volume.blockdev.device.part_size;
    *result = addressable < partition ? addressable : partition;
    rc = 0;
  }
  unlock(0);
  return rc;
}

static int
ext4_rw_check_growth_locked(struct ext4_rw_mount *owner, struct whu_lwext4_open *open,
                            uint64 size, uint64 limit)
{
  if (size <= limit) return 0;
  if (owner->volume.blockdev.device.fs->read_only) return -30;
  struct whu_lwext4_stat stat;
  int rc = whu_lwext4_stat_open(open, &stat);
  return rc ? rc : linux_fsize_grow(limit, stat.size, size);
}

static int
ext4_rw_truncate_locked(struct ext4_rw_mount *owner, struct whu_lwext4_open *open,
                        uint64 size, uint64 limit)
{
  if (!open) return -21;
  int rc = ext4_rw_check_growth_locked(owner, open, size, limit);
  if (rc) return rc;
  uint64 frozen;
  if (size_frozen(owner, open, &frozen) && size != frozen) return -16;
  read_cache_invalidate_object(owner, open);
  return whu_lwext4_truncate(open, size);
}

int
ext4_rw_truncate(struct file *f, uint64 size, uint64 limit)
{
  struct ext4_rw_mount *owner = f->rw_mount;
  lock(0);
  if (f->rw_handle) {
    int rc = ext4_rw_truncate_locked(owner, f->rw_handle->file, size, limit);
    unlock(0);
    return rc;
  }

  char internal[MAXPATH + 5];
  struct whu_lwext4_open *open;
  int rc = path_locked(owner, f->linux_path, internal);
  if (!rc) rc = whu_lwext4_open(&owner->volume, internal, 2, &open);
  if (!rc) {
    rc = ext4_rw_truncate_locked(owner, open, size, limit);
    int error = whu_lwext4_open_put(open);
    if (!rc) rc = error;
  }
  unlock(0);
  return rc;
}
int ext4_rw_data_offset(struct file *f, uint64 offset, int data, uint64 *result)
{
  if (!f->rw_handle || !f->rw_handle->file) return -22;
  lock(0);
  int error = whu_lwext4_data_offset(f->rw_handle->file, offset, data, result);
  unlock(0);
  return error;
}
int
ext4_rw_fallocate(struct file *f, uint64 offset, uint64 length, int keep_size, uint64 limit)
{
  struct ext4_rw_mount *owner = f->rw_mount;
  if (!f->rw_handle || !f->rw_handle->file) return -21;
  struct whu_lwext4_open *open = f->rw_handle->file;
  lock(0);
  int rc = 0;
  if (!keep_size) rc = ext4_rw_check_growth_locked(owner, open, offset + length, limit);
  struct ext4_rw_space space;
  if (!rc) rc = ext4_rw_space(f, &space);
  if (!rc) {
    // Preserve early ENOSPC for reservations larger than the whole volume.
    if (!space.block_size) {
      rc = -5;
    } else {
      uint64 blocks = length / space.block_size + !!(length % space.block_size);
      uint64 frozen;
      if (blocks > space.blocks)
        rc = -28;
      else if (!keep_size && size_frozen(owner, open, &frozen) && offset + length > frozen)
        rc = -16;
      else {
        read_cache_invalidate_object(owner, open);
        rc = whu_lwext4_fallocate(open, offset, length, keep_size);
        if (rc < 0 && whu_lwext4_blockdev_check_write_error(&owner->volume.blockdev)) rc = -5;
      }
    }
  }
  unlock(0);
  return rc;
}
int ext4_rw_sync(struct file *f)
{
  struct ext4_rw_mount *owner = f->rw_mount;
  lock(0);
  struct whu_lwext4_object *object=f->rw_handle&&f->rw_handle->file?
    whu_lwext4_open_object(f->rw_handle->file):0;
  int rc=sync_shared(owner,object,0,~0UL,0);
  unlock(0);
  return rc;
}

int
ext4_rw_sync_volume(struct file *f)
{
  lock(0);
  int result = sync_shared(f->rw_mount, 0, 0, ~0UL, 0);
  unlock(0);
  return result;
}

int
ext4_rw_sync_range(struct file *f, uint64 start, uint64 end, int write,
                  int wait_before)
{
  struct ext4_rw_mount *owner = f->rw_mount;
  lock(0);
  struct whu_lwext4_object *object = f->rw_handle && f->rw_handle->file ?
    whu_lwext4_open_object(f->rw_handle->file) : 0;
  // The buffered block queue has volume identity only. Waiting drains it
  // and reports deferred I/O errors without submitting dirty mmap pages.
  int rc = (wait_before || !write || !object) ? whu_lwext4_volume_sync(&owner->volume) : 0;
  if (rc) read_cache_invalidate_inode(owner, 0);
  if (!rc && write && object)
    rc = sync_shared(owner,object, start, end, 0);
  unlock(0);
  return rc;
}

int ext4_rw_sync_all(void)
{
  lock(0);
  int result = 0;
  for (uint i = 0; i < NELEM(mounts); i++) {
    struct ext4_rw_mount *owner = &mounts[i];
    int error;
    if (owner->detached && !owner->context_refs && !owner->refs) error = finish_unmount(owner);
    else error = owner->active ? sync_shared(owner,0,0,~0UL,0) : owner->leased ? -5 : 0;
    if (!result) result = error;
  }
  unlock(0);return result;
}
int ext4_rw_space(const struct file *f,struct ext4_rw_space *out)
{
  struct ext4_rw_mount *owner = f->rw_mount;
  struct whu_lwext4_statfs s;lock(0);
  int rc=whu_lwext4_statfs(&owner->volume,&s);
  if(!rc)*out=(struct ext4_rw_space){s.blocks,s.blocks_free,s.files,s.files_free,s.block_size};
  unlock(0);return rc;
}
int ext4_rw_readdir(struct file *f,uint64 cookie,struct ext4_rw_dirent *out)
{
  if(!f->rw_handle || !f->rw_handle->dir)return -20;
  struct whu_lwext4_dirent d;
  int rc=whu_lwext4_dir_read(f->rw_handle->dir,&cookie,&d);
  if(rc==1){out->ino=d.inode;const uchar types[]={0,8,4,2,6,1,12,10};out->type=d.type<NELEM(types)?types[d.type]:0;out->next=cookie;safestrcpy(out->name,d.name,sizeof(out->name));}
  return rc;
}
int ext4_rw_mkdir(const char *path,uint mode)
{
  char internal[MAXPATH+5];
  struct whu_lwext4_stat stat;
  lock(0);
  struct ext4_rw_mount *owner = find_mount_locked(path);

  int rc = path_locked(owner,path, internal);
  if (!rc) {
    rc = whu_lwext4_stat_path(&owner->volume, internal, &stat);
    if (rc == -2) {
      read_cache_invalidate_inode(owner, 0);
      lookup_invalidate(owner);
      owner->mkdir_mode = 0040000 | mode;
      rc = whu_lwext4_mkdir(&owner->volume, internal);
      owner->mkdir_mode = 0;
      if (!rc) {
        struct inotify_name entry = inotify_parent(owner, path);
        inotify_child(owner, &entry, LINUX_IN_CREATE | LINUX_IN_ISDIR, 0);
      }
    } else if (!rc) {
      rc = -17;
    }
  }
  unlock(0);
  return rc;
}
int
ext4_rw_create_node(const char *path, uint mode, uint dev)
{
  char internal[MAXPATH+5];
  lock(0);
  struct ext4_rw_mount *owner = find_mount_locked(path);

  int rc = path_locked(owner,path, internal);
  if (!rc) {
    read_cache_invalidate_inode(owner, 0);
    lookup_invalidate(owner);
    uint type = mode & 0170000;
    if (type == 0010000)
      rc = whu_lwext4_create_fifo(&owner->volume, internal, mode & 07777);
    else if (!type || type == 0100000)
      rc = whu_lwext4_create_file(&owner->volume, internal, mode & 07777);
    else
      rc = whu_lwext4_create_special(&owner->volume, internal, mode, dev);
  }
  if (!rc) {
    struct inotify_name entry = inotify_parent(owner, path);
    inotify_child(owner, &entry, LINUX_IN_CREATE, 0);
  }
  unlock(0);
  return rc;
}
int ext4_rw_unlink(const char *path,int directory)
{
  char internal[MAXPATH+5];lock(0);
  struct ext4_rw_mount *owner = find_mount_locked(path);
  int rc=path_locked(owner,path,internal);
  if(!rc && !strncmp(path,owner->path,MAXPATH))rc=-16;
  uint32_t inode,mode;
  if(!rc)rc=lookup_locked(owner,internal,&inode,&mode);
  if(!rc && directory && (mode&0170000)!=0040000)rc=-20;
  if (!rc) {
    if (directory || (mode & 0170000) != 0100000) lookup_invalidate(owner);
    else lookup_invalidate_files(owner);
    read_cache_invalidate_inode(owner, inode);
  }
  int open_handles = 0;
  if (!rc) {
    int batch=!directory && owner->minor==DISK_EXT4 && owner->leased && !owner->ext2 &&
       lock_depth==1 && !owner->volume.disk_bridge.buffered_write && read_cache_ready(owner);
    if (batch) {
      owner->volume.disk_bridge.buffered_write = disk_buffered_write;
      metadata_batch(owner, 1);
    }
    if (directory)
      rc = whu_lwext4_rmdir(&owner->volume, internal);
    else if (batch && (mode & 0170000) == 0100000 && !owner->volume.live_objects)
      rc = whu_lwext4_unlink_regular(&owner->volume, internal, inode, &open_handles);
    else
      rc = whu_lwext4_unlink_open(&owner->volume, internal, &open_handles);
    if (batch) {
      metadata_batch(owner, 0);
      owner->volume.disk_bridge.buffered_write = 0;
    }
  }
  if (!rc) {
    if (directory) {
      linux_cwd_ext4_removed(owner, inode, owner->path);
      file_ext4_forget_parent(owner, inode);
    }
    struct inotify_name entry = open_handles ? inotify_parent_lookup(owner, path) :
                                               inotify_parent(owner, path);
    if (open_handles)
      file_ext4_unlinked(owner, inode, path,
                         entry.parent ? entry.parent : EXT4_UNLINKED_PARENT_GONE);
    inotify_child(owner, &entry, LINUX_IN_DELETE | inotify_dir_mask(mode), 0);
  }
  unlock(0);return rc;
}
int
ext4_rw_link(const char *old, const char *new)
{
  char source[MAXPATH+5], target[MAXPATH+5];
  lock(0);
  struct ext4_rw_mount *owner = find_mount_locked(old);
  struct ext4_rw_mount *destination = find_mount_locked(new);
  int from = path_locked(owner,old,source), to = path_locked(destination,new,target);
  int rc = from < 0 ? from : to < 0 ? to : owner == destination ? from : -18;
  if (!rc) {
    uint32_t inode, mode;
    rc = lookup_locked(owner,source, &inode, &mode);
    if (!rc && (mode & 0170000) == 0040000)
      rc = -1;
    if (!rc) {
      lookup_invalidate(owner);
      rc = whu_lwext4_link(&owner->volume, source, target);
    }
    if (!rc && linux_inotify_active()) {
      linux_inotify_event(owner->volume.generation, inode, LINUX_IN_ATTRIB, 0, 0);
      struct inotify_name entry = inotify_parent(owner, new);
      inotify_child(owner, &entry, LINUX_IN_CREATE, 0);
    }
  }
  unlock(0);
  return rc;
}

int ext4_rw_rename(const char *old,const char *new,uint flags)
{
  char a[MAXPATH+5],b[MAXPATH+5];lock(0);
  struct ext4_rw_mount *owner = find_mount_locked(old);
  struct ext4_rw_mount *destination = find_mount_locked(new);
  int x=path_locked(owner,old,a),y=path_locked(destination,new,b),rc=1;
  if(x!=1 || y!=1) {
    rc=owner!=destination?-18:x<0?x:y<0?y:0;
    if(!rc && (!strncmp(old,owner->path,MAXPATH)||!strncmp(new,owner->path,MAXPATH)))rc=-16;
    if(!rc)rc=linux_cwd_rebase(old,new,0);
    if(!rc)rc=filerebasepaths(old,new,0);
    struct whu_lwext4_rename_result result={0};
    if (!rc) {
      lookup_invalidate(owner);
      read_cache_invalidate_inode(owner, 0);
    }
    if(!rc)rc=whu_lwext4_rename2(&owner->volume,a,b,flags,&result);
    if (result.removed_dir) {
      linux_cwd_ext4_removed(owner, result.removed_dir, owner->path);
      file_ext4_forget_parent(owner, result.removed_dir);
    }
    if (result.moved) {
      if (result.replaced_open_inode) {
        struct inotify_name entry = inotify_parent_lookup(owner, new);
        file_ext4_unlinked(owner, result.replaced_open_inode, new,
                           entry.parent ? entry.parent : EXT4_UNLINKED_PARENT_GONE);
      }
      if (linux_inotify_active()) {
        uint inode, mode;
        if (!lookup_locked(owner, b, &inode, &mode)) {
          struct inotify_name from = inotify_parent(owner, old);
          struct inotify_name to = inotify_parent(owner, new);
          uint cookie = linux_inotify_cookie(), dir = inotify_dir_mask(mode);
          inotify_child(owner, &from, LINUX_IN_MOVED_FROM | dir, cookie);
          inotify_child(owner, &to, LINUX_IN_MOVED_TO | dir, cookie);
          linux_inotify_event(owner->volume.generation, inode, LINUX_IN_MOVE_SELF, 0, 0);
        }
      }
      linux_cwd_rebase(old, new, 1);
      filerebasepaths(old, new, 1);
    }
  }
  unlock(0);return rc;
}
int ext4_rw_symlink(const char *target, const char *path)
{
  char internal[MAXPATH+5];
  lock(0);
  struct ext4_rw_mount *owner = find_mount_locked(path);

  int rc = path_locked(owner,path, internal);
  if (!rc && path[strlen(path)-1] == '/') rc = -2;
  if (!rc) {
    lookup_invalidate(owner);
    read_cache_invalidate_inode(owner, 0);
  }
  if (!rc) rc = whu_lwext4_symlink(&owner->volume, target, internal);
  if (!rc) {
    struct inotify_name entry = inotify_parent(owner, path);
    inotify_child(owner, &entry, LINUX_IN_CREATE, 0);
  }
  unlock(0);
  return rc;
}

int ext4_rw_readlink(const char *path,char *buffer,uint n)
{
  char internal[MAXPATH+5];size_t actual=0;lock(0);
  struct ext4_rw_mount *owner = find_mount_locked(path);
  int rc=path_locked(owner,path,internal);
  if(!rc)rc=whu_lwext4_readlink(&owner->volume,internal,buffer,n,&actual);
  unlock(0);return rc?rc:(int)actual;
}
int ext4_rw_readlink_file(struct file *f, char *buffer, uint n)
{
  if (!f->rw_handle || (f->rw_stat.mode & 0170000) != 0120000) return -22;
  return whu_lwext4_read_at(f->rw_handle->file, 0, buffer, n);
}
static void drop_covered(struct ext4_rw_mount *owner)
{
  if (owner->covered) {
    begin_op();
    iput(owner->covered);
    end_op();
    owner->covered = 0;
  }
  if (owner->covered_file) {
    fileclose(owner->covered_file);
    owner->covered_file = 0;
  }
}

static int
check_mount_target(const char *path)
{
  if(!strncmp(path,"/",2)||(!strncmp(path,"/proc",5)&&(!path[5]||path[5]=='/')))return -16;
  if(linux_mount_protected(path)||linux_fat_covered(path)||
     linux_mount_cover_busy(path)||linux_cwd_under(path))return -16;
  return 0;
}

// The caller holds the namespace lock and mount gate.
static int
pin_covered(struct ext4_rw_mount *owner, const char *path)
{
  if (find_mount_locked(path)) {
    struct file *covered = filealloc();
    if (!covered) return -23;
    int rc = ext4_rw_open_path(path, LINUX_O_PATH | 0x10000, 0, covered);
    if (rc) { fileclose(covered); return rc; }
    owner->covered_file = covered;
    return 0;
  }
  int rc = 0;
  begin_op();
  owner->covered = namei((char *)path);
  if (!owner->covered) rc = -2;
  else {
    ilock(owner->covered);
    if (owner->covered->type != T_DIR) rc = -20;
    iunlock(owner->covered);
  }
  end_op();
  if (rc) drop_covered(owner);
  return rc;
}

static int
mount_volume(const char *source, const char *path, int ext2, uint64 flags,
             struct ext4_rw_mount **created)
{
  if (flags & ~(LINUX_MS_NODEV | LINUX_MS_RDONLY)) return -95;
  int readonly = !!(flags & LINUX_MS_RDONLY);
  char device[MAXPATH];
  int rc = path ? check_mount_target(path) : 0;
  if (!rc) rc = linux_abspath(source, device);
  if (rc) return rc;

  lock(0);
  begin_op();
  struct inode *ip = namei(device);
  int minor = -1;
  if (!ip) rc = -2;
  else {
    ilock(ip);
    if (ip->type != T_BLOCK || ip->major != LINUX_BLOCK_MAJOR) rc = -15;
    else minor = ip->minor;
    iunlockput(ip);
  }
  end_op();
  if (rc) goto done;
  if (ext2 && minor != DISK_TEST) {
    rc = -19;
    goto done;
  }

  struct ext4_rw_mount *owner = 0;
  for (uint i = 0; i < NELEM(mounts); i++)
    if (mounts[i].minor == minor) owner = &mounts[i];
  if (!owner) { rc = -22; goto done; }
  if (owner->leased) { rc = -16; goto done; }

  if (path && (rc = pin_covered(owner, path))) goto done;
  rc = disk_claim(minor, !readonly);
  if (rc) goto unpin;
  if (ext2) {
    struct ext4_sblock sb;
    rc = disk_read(minor, 1024, &sb, sizeof(sb));
    if (!rc && ext4_sb_feature_incom(&sb, EXT4_FINCOM_EXTENTS)) rc = -95;
    if (rc) { disk_release(minor); goto unpin; }
  }

  read_cache_invalidate_inode(owner, 0);
  lookup_invalidate(owner);
  owner->leased = 1;
  owner->detached = !path;
  owner->expiry_mark = 0;
  owner->ext2 = ext2;
  owner->nodev = !!(flags & LINUX_MS_NODEV);
  safestrcpy(owner->path, path ? path : "", MAXPATH);
  safestrcpy(owner->source,device,MAXPATH);
  rc = whu_lwext4_volume_mount_disk_mode(&owner->volume, minor,
      minor == DISK_EXT4 ? "aux-ext4" : "aux-p4",
      minor == DISK_EXT4 ? "/rw/" : "/r4/", readonly);
  if (!rc) {
    // With a volume lease, keep the directory chain, inodes and both
    // allocation bitmaps in the same bounded working set. lwext4 checks
    // for eviction before probing a block, so also allow a spare slot.
    // Only the lazy LRU limit changes. Dirty release and sync are unchanged.
    struct ext4_bcache *cache = owner->volume.blockdev.device.bc;
    if (minor == DISK_EXT4 && !readonly && cache &&
        cache->itemsize == PGSIZE && cache->cnt < 16)
      cache->cnt = 16;
    owner->volume.blockdev.device.fs->init_created_inode = init_created_inode;
    if (minor == DISK_EXT4)
      owner->volume.blockdev.device.fs->cached_parent = cached_parent;
    owner->volume.has_inode_listener = linux_inotify_active;
    owner->volume.inode_event = inotify_inode_event;
    owner->volume.unmounted = inotify_volume_unmounted;
    owner->writeback_enabled = !readonly && (minor == DISK_EXT4 || !ext2) &&
      owner->volume.block_size == PGSIZE && disk_enable_writeback(minor);
    owner->active = 1;
    if (created) {
      owner->context_refs = 1;
      *created = owner;
    }
  } else if (owner->volume.state == WHU_LWEXT4_VOLUME_EMPTY) {
    disk_release(minor);
    owner->leased = owner->detached = 0;
    goto unpin;
  } else if (created) {
    // The unmount retry path retains a faulted lease if cleanup fails.
    (void)finish_unmount(owner);
  }
  goto done;
unpin:
  drop_covered(owner);
done:
  unlock(0);
  return rc;
}

int
ext4_rw_mount(const char *source, const char *path, int ext2, uint64 flags)
{
  return mount_volume(source, path, ext2, flags, 0);
}

int
ext4_rw_create_context(const char *source, int ext2, int readonly,
                       struct ext4_rw_mount **created)
{
  return mount_volume(source, 0, ext2, readonly ? LINUX_MS_RDONLY : 0, created);
}

static int remount_readonly(struct ext4_rw_mount *);

int
ext4_rw_stage_mount(struct ext4_rw_mount *owner, int readonly, int nodev)
{
  lock(0);
  int rc = !owner->active || !owner->detached ? -16 : 0;
  if (!rc && readonly)
    rc = remount_readonly(owner);
  if (!rc) {
    owner->nodev = nodev;
    owner->refs++;
  }
  unlock(0);
  return rc;
}

// Resolve relative members of an unattached root without publishing a route.
int
ext4_rw_mount_member(struct ext4_rw_mount *owner, const char *name)
{
  char internal[MAXPATH + 5];
  if (strlen(name) >= MAXPATH) return -36;
  lock(0);
  int rc = -16;
  if (owner->active && owner->detached && !owner->path[0]) {
    struct whu_lwext4_stat st;
    safestrcpy(internal, owner->volume.mount_path, sizeof(internal));
    safestrcpy(internal + strlen(internal), name, MAXPATH);
    rc = whu_lwext4_stat_path(&owner->volume, internal, &st);
  }
  unlock(0);
  return rc;
}

int
ext4_rw_attach_mount(struct ext4_rw_mount *owner, const char *path)
{
  int rc = check_mount_target(path);
  if (rc) return rc;
  lock(0);
  rc = owner->active && owner->detached && !owner->path[0] ? pin_covered(owner, path) : -16;
  if (!rc) {
    safestrcpy(owner->path, path, sizeof(owner->path));
    owner->detached = 0;
  }
  unlock(0);
  return rc;
}

int
ext4_rw_mount_stat(struct ext4_rw_mount *owner, struct ext4_rw_stat *out,
                   uint *dev, uint *block_size)
{
  lock(0);
  struct whu_lwext4_stat st;
  int rc = owner->active ?
    whu_lwext4_stat_path(&owner->volume, owner->volume.mount_path, &st) : -5;
  if (!rc) {
    convert(out, &st);
    *dev = mount_device_id(owner);
    *block_size = owner->volume.block_size;
  }
  unlock(0);
  return rc;
}

// The volume pin survives removal of the mountpoint. It holds no open file
// or directory description and does not make an ordinary umount busy.
int
ext4_rw_pick_root(const struct file *root, struct ext4_rw_mount **out)
{
  if (root->rw_stat.ino != 2) return -22;
  lock(0);
  struct ext4_rw_mount *owner = root->rw_mount;
  owner->context_refs++;
  *out = owner;
  unlock(0);
  return 0;
}

static int
finish_unmount(struct ext4_rw_mount *owner)
{
  lookup_invalidate(owner);
  read_cache_invalidate_inode(owner, 0);
  int rc = whu_lwext4_volume_unmount(&owner->volume);
  owner->active = owner->volume.state == WHU_LWEXT4_VOLUME_MOUNTED;
  if (!rc) {
    owner->active = owner->leased = owner->detached = 0;
    disk_release(owner->minor);
    drop_covered(owner);
  }
  return rc;
}

void
ext4_rw_mount_get(struct ext4_rw_mount *owner)
{
  lock(0);
  owner->refs++;
  unlock(0);
}

static int
release_detached(struct ext4_rw_mount *owner)
{
  return owner->detached && !owner->context_refs && !owner->refs ? finish_unmount(owner) : 0;
}

int
ext4_rw_mount_put(struct ext4_rw_mount *owner)
{
  lock(0);
  if (!owner->refs) panic("ext4 mount reference");
  owner->refs--;
  int rc = release_detached(owner);
  unlock(0);
  return rc;
}

int
ext4_rw_context_put(struct ext4_rw_mount *owner)
{
  lock(0);
  if (!owner->context_refs) panic("ext4 context reference");
  owner->context_refs--;
  int rc = release_detached(owner);
  unlock(0);
  return rc;
}

static int
remount_readonly(struct ext4_rw_mount *owner)
{
  int rc = 0;
  if (__atomic_load_n(&owner->shared_pages, __ATOMIC_ACQUIRE))
    rc = sync_shared(owner, 0, 0, ~0UL, 1);
  lookup_invalidate(owner);
  read_cache_invalidate_inode(owner, 0);
  return rc ? rc : whu_lwext4_volume_remount_readonly(&owner->volume);
}

int
ext4_rw_reconfigure(struct ext4_rw_mount *owner, int readonly)
{
  lock(0);
  if (!readonly) lookup_invalidate(owner);
  int rc = readonly ? remount_readonly(owner) : whu_lwext4_volume_restore_writable(&owner->volume);
  unlock(0);
  return rc;
}

int
ext4_rw_remount_readonly(const char *path)
{
  lock(0);
  struct ext4_rw_mount *owner = find_mount_locked(path);
  int rc = owner && owner->active && !strncmp(path, owner->path, MAXPATH) ?
           remount_readonly(owner) : -22;
  unlock(0);
  return rc;
}

int ext4_rw_umount(const char *path, int expire)
{
  lock(0);
  struct ext4_rw_mount *owner = find_mount_locked(path);
  int rc = 1;
  if (owner && !strncmp(path,owner->path,MAXPATH)) {
    rc = owner->refs || linux_cwd_under(path) ? -16 : 0;
    if (!rc && expire) {
      if (!owner->active) rc = -22;
      else if (owner->context_refs) rc = -16;
      else if (!owner->expiry_mark) {
        owner->expiry_mark = 1;
        rc = -11;
      }
    }
    if (!rc && owner->active && __atomic_load_n(&owner->shared_pages, __ATOMIC_ACQUIRE))
      rc = sync_shared(owner,0,0,~0UL,1);
    if (!rc && owner->context_refs) {
      lookup_invalidate(owner);
      rc = whu_lwext4_volume_sync(&owner->volume);
      if (!rc) {
        owner->detached = 1;
        drop_covered(owner);
      }
    } else if (!rc) rc = finish_unmount(owner);
  }
  unlock(0);return rc;
}
int ext4_rw_mount_text(char *out,uint capacity)
{
  lock(0);uint n=0;
  for (uint mount = 0; mount < NELEM(mounts); mount++) {
    struct ext4_rw_mount *owner = &mounts[mount];
    if (!owner->active || owner->detached) continue;
    const char *parts[]={owner->source," ",owner->path,owner->ext2?" ext2 ":" ext4 ",
                         owner->volume.blockdev.device.fs->read_only?"ro":"rw",
                         owner->nodev?",nodev":""," 0 0\n"};
    for(uint i=0;i<NELEM(parts);i++)for(const uchar *p=(void *)parts[i];*p;p++) {
      int escape=(i==0||i==2)&&(*p==' '||*p=='\t'||*p=='\n'||*p=='\\');
      if(capacity-n<=(uint)(escape?4:1)){unlock(0);return -75;}
      if(escape){out[n++]='\\';out[n++]='0'+(*p>>6);out[n++]='0'+((*p>>3)&7);out[n++]='0'+(*p&7);}else out[n++]=*p;
    }
  }
  if(!capacity){unlock(0);return -75;}out[n]=0;unlock(0);return n;
}
