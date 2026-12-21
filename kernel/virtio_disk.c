//
// driver for qemu's virtio disk device.
// uses qemu's mmio interface to virtio.
//
// qemu ... -drive file=fs.img,if=none,format=raw,id=x0 -device virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0
//

#include "types.h"
#include "arch.h"
#include "defs.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "proc.h"
#include "fs.h"
#include "buf.h"
#include "virtio.h"
#include "platform/virtio_transport.h"
#include "irq.h"
#include "disk.h"

struct disk_completion {
  struct proc *waiter;
  int done;
  int error;
};

struct disk_slice {
  uint64 start; // byte offset in the physical auxiliary disk
  uint64 size;
};

static struct disk {
  struct virtio_transport transport;
  // a set (not a ring) of DMA descriptors, with which the
  // driver tells the device where to read and write individual
  // disk operations. there are NUM descriptors.
  // most commands consist of a "chain" (a linked list) of a couple of
  // these descriptors.
  struct virtq_desc *desc;

  // a ring in which the driver writes descriptor numbers
  // that the driver would like the device to process.  it only
  // includes the head descriptor of each chain. the ring has
  // NUM elements.
  struct virtq_avail *avail;

  // a ring in which the device writes descriptor numbers that
  // the device has finished processing (just the head of each chain).
  // there are NUM used ring entries.
  struct virtq_used *used;

  // our own book-keeping.
  char free[NUM];  // is a descriptor free?
  uint16 used_idx; // we've looked this far in used[2..NUM].

  // track info about in-flight operations,
  // for use when completion interrupt arrives.
  // indexed by first descriptor index of chain.
  struct {
    struct disk_completion *completion;
    uint expected_length;
    char status;
  } info[NUM];

  // disk command headers.
  // one-for-one with descriptors, for convenience.
  struct virtio_blk_req ops[NUM];

  struct spinlock vdisk_lock;
  // Serialize data and flush requests through descriptor reclamation. Raw
  // partial-sector writes also hold this lock across read-modify-write.
  struct sleeplock io_lock;
  struct disk_slice slice[DISK_TEST + 1];
  uint claimed;
  uint readonly_slices;
  uint64 readahead_pages;
  uint64 readahead_next[DISK_TEST + 1];
  struct disk_io_stats test_reads, test_writes;
  int ready;
  int partitions_ready;

} disk;

static void disk_irq(void *context) {(void)context;virtio_disk_intr();}

// Legacy MMIO derives avail/used from desc: descriptors and avail share the
// first page, used begins on the second. Modern MMIO/PCI accept this layout too.
static char disk_queue[2*PGSIZE] __attribute__((aligned(PGSIZE)));
static uchar disk_bounce[PGSIZE] __attribute__((aligned(PGSIZE)));
#define DISK_WRITE_BATCH_BYTES (64U * 1024)
static uchar disk_write_bounce[DISK_WRITE_BATCH_BYTES] __attribute__((aligned(PGSIZE)));
_Static_assert(NUM && !(NUM&(NUM-1)), "virtqueue size must be a power of two");
_Static_assert(NUM >= 3, "virtqueue must hold a data descriptor chain");
_Static_assert(NUM*sizeof(struct virtq_desc)+sizeof(struct virtq_avail)<=PGSIZE &&
               sizeof(struct virtq_used)<=PGSIZE, "virtqueue exceeds two pages");

void
virtio_disk_init(void)
{
  initlock(&disk.vdisk_lock,"virtio_disk");
  initsleeplock(&disk.io_lock, "auxiliary disk I/O");
  int error=vt_open(&disk.transport,VT_NATIVE_DISK,0);
  if(error){printk("virtio primary transport error=%d\n",error);panic("could not negotiate primary virtio disk");}
  memset(disk_queue,0,sizeof(disk_queue));
  disk.desc=(void *)disk_queue;
  disk.avail=(void *)(disk_queue+NUM*sizeof(struct virtq_desc));
  disk.used=(void *)(disk_queue+PGSIZE);
  if(vt_queue(&disk.transport,kva_to_pa((uint64)disk.desc),
     kva_to_pa((uint64)disk.avail),kva_to_pa((uint64)disk.used),NUM))panic("virtio queue setup");
  for(int i=0;i<NUM;i++)disk.free[i]=1;
  vt_ready(&disk.transport);
  if(irq_register(disk.transport.irq,disk_irq,0))panic("virtio IRQ owner");
  disk.slice[DISK_WHOLE].size = disk.transport.capacity;
  disk.ready = 1;
}

// find a free descriptor, mark it non-free, return its index.
static int
alloc_desc()
{
  for (int i = 0; i < NUM; i++) {
    if (disk.free[i]) {
      disk.free[i] = 0;
      return i;
    }
  }
  return -1;
}

// mark a descriptor as free.
static void
free_desc(int i)
{
  if (i >= NUM)
    panic("free_desc 1");
  if (disk.free[i])
    panic("free_desc 2");
  disk.desc[i].addr = 0;
  disk.desc[i].len = 0;
  disk.desc[i].flags = 0;
  disk.desc[i].next = 0;
  disk.free[i] = 1;
}

// free a chain of descriptors.
static void
free_chain(int i)
{
  while (1) {
    int flag = disk.desc[i].flags;
    int nxt = disk.desc[i].next;
    free_desc(i);
    if (flag & VRING_DESC_F_NEXT)
      i = nxt;
    else
      break;
  }
}

// Each io_lock owner reclaims its chain before the next submission.
static void
alloc_descs(int *idx, int count)
{
  for (int i = 0; i < count; i++) {
    idx[i] = alloc_desc();
    if (idx[i] < 0)
      panic("virtio descriptor exhaustion");
  }
}

// io_lock permits only one outstanding synchronous request.
static uint waiting;
int
disk_waiting(void)
{
  return __atomic_load_n(&waiting, __ATOMIC_ACQUIRE);
}

// The synchronous caller holds io_lock and vdisk_lock. Publishing the
// completion and preparing to sleep under vdisk_lock prevents a missed IRQ.
static int
disk_submit_wait(int head, uint expected_length)
{
  struct disk_completion completion = {.waiter = myproc()};
  if (!completion.waiter)
    panic("virtio request without task");
  disk.info[head].completion = &completion;
  disk.info[head].expected_length = expected_length;

  disk.avail->ring[disk.avail->idx % NUM] = head;
  io_fence();
  disk.avail->idx++;
  io_fence();
  vt_notify(&disk.transport);

  __atomic_store_n(&waiting, 1, __ATOMIC_RELEASE);
  while (!completion.done) {
    sleep_prepare(&completion);
    release(&disk.vdisk_lock);
    sleep();
    acquire(&disk.vdisk_lock);
  }
  __atomic_store_n(&waiting, 0, __ATOMIC_RELEASE);
  disk.info[head].completion = 0;
  free_chain(head);
  return completion.error;
}

// io_lock pins all DMA segments through completion. The header and
// status consume two descriptors, with the remaining slots for payloads.
struct disk_segment {
  void *data;
  uint length;
};

static int
disk_requestv(uint64 sector, const struct disk_segment *segments, uint count, int write)
{
  if (!count || count > NUM - 2) return -22;
  uint length = 0;
  for (uint i = 0; i < count; i++) {
    uint n = segments[i].length;
    if (!n || n % DISK_SECTOR_SIZE || n >= ~0U - length)
      return -22;
    length += n;
  }
  if (sector >= disk.transport.capacity / DISK_SECTOR_SIZE ||
      length > disk.transport.capacity - sector * DISK_SECTOR_SIZE)
    return -22;
  if (write && disk.transport.readonly) return -30;
  acquire(&disk.vdisk_lock);
  int idx[NUM];
  alloc_descs(idx, count + 2);

  struct virtio_blk_req *buf0 = &disk.ops[idx[0]];

  if (write)
    buf0->type = VIRTIO_BLK_T_OUT; // write the disk
  else
    buf0->type = VIRTIO_BLK_T_IN; // read the disk
  buf0->reserved = 0;
  buf0->sector = sector;

  disk.desc[idx[0]].addr = kva_to_pa((uint64)buf0);
  disk.desc[idx[0]].len = sizeof(struct virtio_blk_req);
  disk.desc[idx[0]].flags = VRING_DESC_F_NEXT;
  disk.desc[idx[0]].next = idx[1];

  for (uint i = 0; i < count; i++) {
    struct virtq_desc *desc = &disk.desc[idx[i + 1]];
    desc->addr = kva_to_pa((uint64)segments[i].data);
    desc->len = segments[i].length;
    desc->flags = VRING_DESC_F_NEXT | (write ? 0 : VRING_DESC_F_WRITE);
    desc->next = idx[i + 2];
  }
  int tail = idx[count + 1];
  disk.info[idx[0]].status = 0xff;
  disk.desc[tail].addr = kva_to_pa((uint64)&disk.info[idx[0]].status);
  disk.desc[tail].len = 1;
  disk.desc[tail].flags = VRING_DESC_F_WRITE;
  disk.desc[tail].next = 0;

  int rc = disk_submit_wait(idx[0], write ? 1 : length + 1);
  release(&disk.vdisk_lock);
  return rc;
}

static int
disk_request(uint64 sector, void *data, uint length, int write)
{
  const struct disk_segment segment = {data, length};
  return disk_requestv(sector, &segment, 1, write);
}

// Submit the virtio-blk FLUSH command. It has no data descriptor, only a
// request header and the device-written status byte.
static int
disk_flush_request(void)
{
  if (!disk.transport.flush) return -95;
  acquire(&disk.vdisk_lock);
  int idx[2];
  alloc_descs(idx, 2);

  struct virtio_blk_req *req = &disk.ops[idx[0]];
  req->type = VIRTIO_BLK_T_FLUSH;
  req->reserved = 0;
  req->sector = 0;
  disk.desc[idx[0]].addr = kva_to_pa((uint64)req);
  disk.desc[idx[0]].len = sizeof(*req);
  disk.desc[idx[0]].flags = VRING_DESC_F_NEXT;
  disk.desc[idx[0]].next = idx[1];
  disk.info[idx[0]].status = 0xff;
  disk.desc[idx[1]].addr = kva_to_pa((uint64)&disk.info[idx[0]].status);
  disk.desc[idx[1]].len = 1;
  disk.desc[idx[1]].flags = VRING_DESC_F_WRITE;
  disk.desc[idx[1]].next = 0;
  int rc = disk_submit_wait(idx[0], 1);
  release(&disk.vdisk_lock);
  return rc;
}

static int
slice_valid(uint minor)
{
  if (minor > DISK_TEST) return -22;
  if (!disk.ready || (minor && !disk.partitions_ready)) return -5;
  if (!disk.slice[minor].size) return -19;
  return 0;
}

int
disk_capacity(uint minor, uint64 *bytes)
{
  if (!bytes) return -22;
  acquiresleep(&disk.io_lock);
  int rc = slice_valid(minor);
  if (!rc) *bytes = disk.slice[minor].size;
  releasesleep(&disk.io_lock);
  return rc;
}

int
disk_test_stats(struct disk_io_stats *reads, struct disk_io_stats *writes)
{
  acquiresleep(&disk.io_lock);
  int rc = slice_valid(DISK_TEST);
  if (!rc) {
    *reads = disk.test_reads;
    *writes = disk.test_writes;
  }
  releasesleep(&disk.io_lock);
  return rc;
}

// The caller holds io_lock and has validated the slice.
static int
slice_readonly(uint minor)
{
  return disk.transport.readonly || (disk.readonly_slices & (1U << minor));
}

int
disk_readonly(uint minor)
{
  acquiresleep(&disk.io_lock);
  int rc = slice_valid(minor);
  if (!rc) rc = slice_readonly(minor);
  releasesleep(&disk.io_lock);
  return rc;
}

int
disk_set_readonly(uint minor, int readonly)
{
  acquiresleep(&disk.io_lock);
  int rc = slice_valid(minor);
  if (!rc) {
    uint bit = 1U << minor;
    int current = !!(disk.readonly_slices & bit);
    if (current != !!readonly) {
      // Keep the write contract of an active filesystem lease. The whole
      // device and native slice also contain the live native filesystem.
      if (minor <= DISK_NATIVE || (disk.claimed & bit))
        rc = -16;
      else if (readonly)
        disk.readonly_slices |= bit;
      else
        disk.readonly_slices &= ~bit;
    }
  }
  releasesleep(&disk.io_lock);
  return rc;
}

int
disk_get_readahead(uint minor, uint64 *sectors)
{
  acquiresleep(&disk.io_lock);
  int rc = slice_valid(minor);
  if (!rc) *sectors = disk.readahead_pages * (PGSIZE / DISK_SECTOR_SIZE);
  releasesleep(&disk.io_lock);
  return rc;
}

int
disk_set_readahead(uint minor, uint64 sectors)
{
  acquiresleep(&disk.io_lock);
  int rc = slice_valid(minor);
  if (!rc) {
    disk.readahead_pages = sectors / (PGSIZE / DISK_SECTOR_SIZE);
    memset(disk.readahead_next, 0, sizeof(disk.readahead_next));
  }
  releasesleep(&disk.io_lock);
  return rc;
}

// The two writeback windows share the DMA buffer and disk.io_lock.
// Blocks are indexed relative to their slice's MBR start.
#define WRITEBACK_P3_SLOTS 320U
#define WRITEBACK_P4_SLOTS 64U
_Static_assert(WRITEBACK_P3_SLOTS < 65536U && WRITEBACK_P4_SLOTS <= WRITEBACK_P3_SLOTS,
               "writeback slot index fits in 16 bits");
#define WRITEBACK_SECTORS (PGSIZE / DISK_SECTOR_SIZE)
_Static_assert(WRITEBACK_SECTORS == 8, "writeback dirty mask represents one 4 KiB block");

struct writeback_page {
  uint64 block;
  ushort next;
  uchar mask;
};

// Payloads live in a physically contiguous array, separate from the index.
// Adjacent slice blocks can share a request even across disjoint slots.
static uchar data_p3[WRITEBACK_P3_SLOTS][PGSIZE] __attribute__((aligned(PGSIZE)));
static uchar data_p4[WRITEBACK_P4_SLOTS][PGSIZE] __attribute__((aligned(PGSIZE)));

struct writeback_cache {
  int enabled;
  uint used;
  uint slots;
  ushort *order;
  ushort buckets[512]; // one-based slot numbers, zero ends a chain
  int unsorted;
  struct writeback_page *pages;
  uchar (*data)[PGSIZE];
};
static ushort order_p3[WRITEBACK_P3_SLOTS], order_p4[WRITEBACK_P4_SLOTS];
static struct writeback_page pages_p3[WRITEBACK_P3_SLOTS], pages_p4[WRITEBACK_P4_SLOTS];

// While the drain buffer is idle it can hold copies of completed p3 writes.
// io_lock covers both uses. These are not dirty pages or a source for reads.
static uint64 completed_sector[sizeof(disk_write_bounce) / PGSIZE];
static uint completed_valid;
_Static_assert(NELEM(completed_sector) <= 32, "completed page mask");
static struct writeback_cache writeback_p3 = {
  .slots = WRITEBACK_P3_SLOTS, .order = order_p3, .pages = pages_p3, .data = data_p3,
};
static struct writeback_cache writeback_p4 = {
  .slots = WRITEBACK_P4_SLOTS, .order = order_p4, .pages = pages_p4, .data = data_p4,
};

static struct writeback_cache *
writeback_for(uint minor)
{
  return minor == DISK_EXT4 ? &writeback_p3 :
         minor == DISK_TEST ? &writeback_p4 : 0;
}

static int disk_test_request(uint64, uchar *, uint, int);

static int
writeback_request(uint minor, uint64 sector, uchar *buffer, uint length, int write)
{
  return minor == DISK_TEST ? disk_test_request(sector, buffer, length, write) :
                             disk_request(sector, buffer, length, write);
}

// The hash index is independent of physical drain order. A full block
// comparison disambiguates collisions, including across partial writes.
static struct writeback_page *
writeback_lookup(struct writeback_cache *cache, uint64 block)
{
  uint entry = cache->buckets[block % NELEM(cache->buckets)];
  while (entry) {
    struct writeback_page *page = &cache->pages[entry - 1];
    if (page->block == block) return page;
    entry = page->next;
  }
  return 0;
}

// Both volumes serialize on disk.io_lock. Sort only the slot indices,
// never payloads, and skip equal key bytes and already ordered runs.
static void
writeback_sort(struct writeback_cache *cache)
{
  static ushort scratch[WRITEBACK_P3_SLOTS];
  static ushort histogram[256];
  if (!cache->unsorted) return;
  uint64 different = 0, first = cache->pages[0].block;
  for (uint i = 1; i < cache->used; i++)
    different |= first ^ cache->pages[i].block;
  ushort *src = cache->order, *dst = scratch;
  for (uint shift = 0; different; shift += 8, different >>= 8) {
    if (!(different & 255)) continue;
    memset(histogram, 0, sizeof(histogram));
    for (uint i = 0; i < cache->used; ++i)
      histogram[(cache->pages[i].block >> shift) & 255]++;
    uint sum = 0;
    for (uint i = 0; i < NELEM(histogram); ++i) {
      uint count = histogram[i];
      histogram[i] = sum;
      sum += count;
    }
    for (uint i = 0; i < cache->used; ++i) {
      uint digit = (cache->pages[src[i]].block >> shift) & 255;
      dst[histogram[digit]++] = src[i];
    }
    ushort *swap = src;
    src = dst;
    dst = swap;
  }
  if (src != cache->order)
    memmove(cache->order, src, cache->used * sizeof(*src));
  cache->unsorted = 0;
}

static int
writeback_drain(uint minor, struct writeback_cache *cache)
{
  if (!cache->used)
    return 0;
  writeback_sort(cache);
  completed_valid = 0; // Both p3 and p4 drains overwrite disk_write_bounce.

  uint64 base = disk.slice[minor].start / DISK_SECTOR_SIZE;
  uint64 first = 0;
  uint bytes = 0;
  for (uint i = 0; i < cache->used; ++i) {
    const struct writeback_page *page = &cache->pages[cache->order[i]];
    // io_lock pins the slots until synchronous completion. Preserve the
    // complete dirty window on *any* failure, including a completed prefix.
    if (minor == DISK_EXT4 && page->mask == 0xff) {
      // Adjacent disk blocks need not occupy adjacent RAM. Merge
      // consecutive slots first, then chain up to NUM-2 DMA segments.
      struct disk_segment spans[NUM - 2];
      uint count = 0, run = 0;
      while (run < 64 && i + run < cache->used) {
        uint slot = cache->order[i + run];
        if (cache->pages[slot].block != page->block + run ||
            cache->pages[slot].mask != 0xff)
          break;
        if (run && cache->order[i + run - 1] + 1U == slot) {
          spans[count - 1].length += PGSIZE;
        } else {
          if (count == NELEM(spans)) break;
          spans[count++] = (struct disk_segment){cache->data[slot], PGSIZE};
        }
        run++;
      }
      if (run >= 4) {
        if (bytes) {
          int rc = writeback_request(minor, first, disk_write_bounce, bytes, 1);
          if (rc) return rc;
          bytes = 0;
        }
        int rc = disk_requestv(base + page->block * WRITEBACK_SECTORS, spans, count, 1);
        if (rc) return rc;
        i += run - 1;
        continue;
      }
    }
    for (uint j = 0; j < WRITEBACK_SECTORS; ++j) {
      if (!(page->mask & (1U << j)))
        continue;
      uint64 sector = base + page->block * WRITEBACK_SECTORS + j;
      if (bytes && (sector != first + bytes / DISK_SECTOR_SIZE ||
                    bytes == sizeof(disk_write_bounce))) {
        int rc = writeback_request(minor, first, disk_write_bounce, bytes, 1);
        if (rc)
          return rc;
        bytes = 0;
      }
      if (!bytes)
        first = sector;
      // Copy a run of adjacent dirty sectors without crossing an
      // unmodified sector or the end of the existing DMA buffer.
      uint run = 1;
      while (j + run < WRITEBACK_SECTORS && (page->mask & (1U << (j + run))) &&
             bytes + run * DISK_SECTOR_SIZE < sizeof(disk_write_bounce))
        run++;
      memmove(disk_write_bounce + bytes, cache->data[cache->order[i]] + j * DISK_SECTOR_SIZE,
              run * DISK_SECTOR_SIZE);
      bytes += run * DISK_SECTOR_SIZE;
      j += run - 1;
    }
  }
  // A failed DMA may have changed a prefix. Keep every source sector until
  // the whole window succeeds, so the next drain can replay it idempotently.
  int rc = bytes ? writeback_request(minor, first, disk_write_bounce, bytes, 1) : 0;
  if (!rc) {
    memset(cache->buckets, 0, sizeof(cache->buckets));
    cache->used = 0;
  }
  return rc;
}

static int
writeback_record(uint minor, struct writeback_cache *cache, uint64 offset,
                 const uchar *data, uint length)
{
  uint64 first = offset / PGSIZE, last = (offset + length - 1) / PGSIZE;
  struct writeback_page *initial = writeback_lookup(cache, first);
  uint needed = !initial;
  for (uint64 block = first + 1; block <= last; ++block)
    needed += !writeback_lookup(cache, block);
  if (needed > cache->slots - cache->used) {
    int rc = writeback_drain(minor, cache);
    if (rc) return rc;
    initial = 0;
  }

  // Reserve space for this complete adapter request before changing its
  // logical bytes. A failed pressure drain leaves the new request untouched.
  while (length) {
    uint64 block = offset / PGSIZE;
    uint inside = offset % PGSIZE;
    uint copied = PGSIZE - inside;
    if (copied > length)
      copied = length;

    struct writeback_page *page = block == first ? initial : writeback_lookup(cache, block);
    if (!page) {
      uint pos = cache->used;
      if (pos && cache->pages[cache->order[pos - 1]].block > block)
        cache->unsorted = 1;
      cache->order[pos] = pos;
      page = &cache->pages[pos];
      ushort *head = &cache->buckets[block % NELEM(cache->buckets)];
      page->next = *head;
      *head = ++cache->used;
      page->block = block;
      page->mask = 0;
    }

    memmove(cache->data[page - cache->pages] + inside, data, copied);
    uint mask = (1U << (copied / DISK_SECTOR_SIZE)) - 1;
    page->mask |= mask << (inside / DISK_SECTOR_SIZE);
    data += copied;
    offset += copied;
    length -= copied;
  }
  return 0;
}

static int
sector_slice(uint minor, uint64 sector, uint count)
{
  uint64 base = disk.slice[minor].start / DISK_SECTOR_SIZE;
  uint64 sectors = disk.slice[minor].size / DISK_SECTOR_SIZE;
  return sector >= base && sector - base < sectors && count <= sectors - (sector - base);
}

static int
disk_read_sectors(uint minor, uint64 sector, uchar *data, uint length)
{
  uint count = length / DISK_SECTOR_SIZE;
  uint owner = minor;
  struct writeback_cache *cache = writeback_for(minor);
  if (!cache && minor == DISK_WHOLE) {
    if (writeback_p3.used && sector_slice(DISK_EXT4, sector, count)) owner = DISK_EXT4;
    else if (writeback_p4.used && sector_slice(DISK_TEST, sector, count)) owner = DISK_TEST;
    cache = writeback_for(owner);
  }
  if (!cache || !cache->used) return writeback_request(minor, sector, data, length, 0);
  uint64 base = disk.slice[owner].start / DISK_SECTOR_SIZE;

  const uchar *overlays[WRITEBACK_SECTORS] = {0};
  uint hits = 0;
  for (uint i = 0; i < count; ++i) {
    uint64 relative = sector - base + i;
    uint64 block = relative / WRITEBACK_SECTORS;
    uint index = relative % WRITEBACK_SECTORS;
    struct writeback_page *page = writeback_lookup(cache, block);
    if (page && (page->mask & (1U << index))) {
      overlays[i] = cache->data[page - cache->pages] + index * DISK_SECTOR_SIZE;
      ++hits;
    }
  }
  if (hits != count) {
    int rc = writeback_request(minor, sector, data, length, 0);
    if (rc)
      return rc;
  }
  for (uint i = 0; i < count; ++i)
    if (overlays[i])
      memmove(data + i * DISK_SECTOR_SIZE, overlays[i], DISK_SECTOR_SIZE);
  return 0;
}

// p4 requests bypass p3 cache-> Account only completed media transfers,
// including read-modify-write and readahead, never clean cache hits.
static int
disk_test_request(uint64 sector, uchar *data, uint length, int write)
{
  uint64 started = r_time();
  int rc = disk_request(sector, data, length, write);
  if (!rc) {
    struct disk_io_stats *stats = write ? &disk.test_writes : &disk.test_reads;
    stats->requests++;
    stats->sectors += length / DISK_SECTOR_SIZE;
    stats->ticks += r_time() - started;
  }
  return rc;
}

static int
disk_hint_fetch(uint minor, uint64 sector, uchar *data, uint length)
{
  return disk_read_sectors(minor, sector, data, length);
}

// Keep prefetched clean pages separate from writeback. Drop them before a
// conflicting write or drive release.
enum { DISK_READ_HINT_PAGES = 16 };
static struct {
  uint64 sector;
  uchar data[PGSIZE];
} read_hint[DISK_READ_HINT_PAGES];
static uint read_hint_valid; // Protected by disk.io_lock.

static int
disk_read_hint(uint minor, uint64 sector, uchar *data, uint length, int prefetch)
{
  if ((!prefetch && !read_hint_valid) || (minor != DISK_EXT4 && minor != DISK_TEST) ||
      length != PGSIZE || sector % (PGSIZE / DISK_SECTOR_SIZE))
    return disk_hint_fetch(minor, sector, data, length);
  uint slot = (sector / (PGSIZE / DISK_SECTOR_SIZE)) % DISK_READ_HINT_PAGES;
  uint bit = 1U << slot;
  if ((read_hint_valid & bit) && read_hint[slot].sector == sector) {
    memmove(data, read_hint[slot].data, length);
    return 0;
  }
  int rc = disk_hint_fetch(minor, sector, data, length);
  if (!rc && prefetch) {
    read_hint[slot].sector = sector;
    memmove(read_hint[slot].data, data, length);
    read_hint_valid |= bit;
  }
  return rc;
}

// Both buffers are page aligned. Equality needs no byte ordering.
static int
same_disk_page(const uchar *saved)
{
  typedef uint64 word __attribute__((__may_alias__));
  const word *left = (const word *)saved;
  const word *right = (const word *)disk_bounce;
  _Static_assert(PGSIZE % sizeof(word) == 0, "whole DMA words");
  for (uint i = 0; i < PGSIZE / sizeof(word); i++)
    if (left[i] != right[i]) return 0;
  return 1;
}

// Compare the exact DMA snapshot, never the original mutable user page.
// A new or changed page always waits for the normal completion and status.
static int
disk_write_mapped_page(uint64 sector)
{
  uint slot = (sector / WRITEBACK_SECTORS) % NELEM(completed_sector);
  uint bit = 1U << slot;
  uchar *saved = disk_write_bounce + slot * PGSIZE;
  if ((completed_valid & bit) && completed_sector[slot] == sector &&
      same_disk_page(saved))
    return 0;
  int rc = disk_request(sector, disk_bounce, PGSIZE, 1);
  if (rc) {
    completed_valid = 0;
    return rc;
  }
  memmove(saved, disk_bounce, PGSIZE);
  completed_sector[slot] = sector;
  completed_valid |= bit;
  return 0;
}

enum disk_hint { DISK_NORMAL, DISK_PREFETCH, DISK_MAPPED };

// io_lock is held throughout the operation, including read-modify-write.
static int
disk_bytes(uint minor, uint64 offset, void *data, uint length, int write, enum disk_hint hint)
{
  int rc = slice_valid(minor);
  if (rc) return rc;
  if ((!data && length) || offset > disk.slice[minor].size ||
      length > disk.slice[minor].size - offset)
    return -22;
  if (!length) return 0;
  if (write && slice_readonly(minor)) return -30;
  int combine = write && hint == DISK_MAPPED && minor == DISK_EXT4 &&
                (disk.claimed & (1U << minor)) && writeback_p3.enabled &&
                !writeback_p3.used && offset >= PGSIZE && !(offset % PGSIZE) &&
                !(disk.slice[minor].start % PGSIZE) && length == PGSIZE;
  if (write && !combine) completed_valid = 0;
  if (write && (minor == DISK_EXT4 || minor == DISK_TEST)) read_hint_valid = 0;
  struct writeback_cache *cache = write ? writeback_for(minor) : 0;
  if (cache) {
    rc = writeback_drain(minor, cache);
    if (rc) return rc;
  }
  offset += disk.slice[minor].start;
  uchar *bytes = data;
  while (length) {
    uint inside = offset % DISK_SECTOR_SIZE;
    uint n = DISK_SECTOR_SIZE - inside;
    if (n > length) n = length;
    uint transfer = DISK_SECTOR_SIZE;
    // The writable ext4 and test slices use whole-sector transfers when
    // aligned. Partial sectors retain read-modify-write.
    if ((minor == DISK_EXT4 || minor == DISK_TEST) && !inside &&
        length >= DISK_SECTOR_SIZE) {
      transfer = length - length % DISK_SECTOR_SIZE;
      if (transfer > sizeof(disk_bounce)) transfer = sizeof(disk_bounce);
      n = transfer;
    }
    uint64 sector = offset / DISK_SECTOR_SIZE;
    if (!write || inside || n != transfer) {
      rc = disk_read_hint(minor, sector, disk_bounce, transfer, hint == DISK_PREFETCH);
      if (rc) return rc;
    }
    if (write) {
      memmove(disk_bounce + inside, bytes, n);
      if (combine)
        rc = disk_write_mapped_page(sector);
      else
        rc = minor == DISK_TEST ? disk_test_request(sector, disk_bounce, transfer, 1)
                                : disk_request(sector, disk_bounce, transfer, 1);
      if (rc) return rc;
    } else memmove(bytes, disk_bounce + inside, n);
    bytes += n;
    offset += n;
    length -= n;
  }
  return 0;
}

// Use the existing physical-page hint cache for sequential reads on the
// ext4-capable slices. A hint never overruns the slice or changes read status.
static void
disk_readahead(uint minor, uint64 offset, uint length)
{
  if ((minor != DISK_EXT4 && minor != DISK_TEST) || !length ||
      offset % PGSIZE || length % PGSIZE)
    return;
  uint64 end = offset + length;
  int sequential = offset && disk.readahead_next[minor] == offset;
  disk.readahead_next[minor] = end;
  if (!sequential) return;
  uint64 pages = (disk.slice[minor].size - end) / PGSIZE;
  if (pages > disk.readahead_pages) pages = disk.readahead_pages;
  if (pages > DISK_READ_HINT_PAGES) pages = DISK_READ_HINT_PAGES;
  uint64 sector = (disk.slice[minor].start + end) / DISK_SECTOR_SIZE;
  while (pages--) {
    if (disk_read_hint(minor, sector, disk_bounce, PGSIZE, 1)) break;
    sector += PGSIZE / DISK_SECTOR_SIZE;
  }
}

int
disk_read(uint minor, uint64 offset, void *data, uint length)
{
  acquiresleep(&disk.io_lock);
  int rc = disk_bytes(minor, offset, data, length, 0, DISK_NORMAL);
  if (!rc && disk.readahead_pages) disk_readahead(minor, offset, length);
  releasesleep(&disk.io_lock);
  return rc;
}

int
disk_prefetch_read(uint minor, uint64 offset, void *data, uint length)
{
  acquiresleep(&disk.io_lock);
  int rc = disk_bytes(minor, offset, data, length, 0, DISK_PREFETCH);
  releasesleep(&disk.io_lock);
  return rc;
}

int
disk_write(uint minor, uint64 offset, const void *data, uint length)
{
  acquiresleep(&disk.io_lock);
  int rc = disk_bytes(minor, offset, (void *)data, length, 1, DISK_NORMAL);
  releasesleep(&disk.io_lock);
  return rc;
}

int
disk_mapped_write(uint minor, uint64 offset, const void *data, uint length)
{
  acquiresleep(&disk.io_lock);
  int rc = disk_bytes(minor, offset, (void *)data, length, 1, DISK_MAPPED);
  releasesleep(&disk.io_lock);
  return rc;
}

// Called after lwext4 writes the dirty superblock, before the mount is visible.
int
disk_enable_writeback(uint minor)
{
  acquiresleep(&disk.io_lock);
  completed_valid = 0;
  struct writeback_cache *cache = writeback_for(minor);
  if (cache && (disk.claimed & (1U << minor)) && !slice_readonly(minor) &&
      !cache->enabled && disk_flush_request() == 0)
    cache->enabled = 1;
  int enabled = cache && cache->enabled;
  releasesleep(&disk.io_lock);
  return enabled;
}

int
disk_buffered_write(uint minor, uint64 offset, const void *data, uint length)
{
  acquiresleep(&disk.io_lock);
  completed_valid = 0;
  int rc;
  struct writeback_cache *cache = writeback_for(minor);
  if (cache && !slice_readonly(minor) && cache->enabled && data &&
      length && length <= PGSIZE && offset >= PGSIZE &&
      !(offset % DISK_SECTOR_SIZE) && !(length % DISK_SECTOR_SIZE) &&
      offset <= disk.slice[minor].size && length <= disk.slice[minor].size - offset) {
    read_hint_valid = 0;
    rc = writeback_record(minor, cache, offset, data, length);
  } else
    rc = disk_bytes(minor, offset, (void *)data, length, 1, DISK_NORMAL);
  releasesleep(&disk.io_lock);
  return rc;
}

int disk_claim(uint minor, int writable)
{
  acquiresleep(&disk.io_lock);
  int rc=slice_valid(minor);
  if (!rc && minor < DISK_FAT) rc = -22;
  if(!rc && (disk.claimed&(1U<<minor)))rc=-16;
  if (!rc && writable && slice_readonly(minor)) rc = -13;
  if(!rc)disk.claimed|=1U<<minor;
  releasesleep(&disk.io_lock);return rc;
}
void disk_release(uint minor)
{
  acquiresleep(&disk.io_lock);
  completed_valid = 0;
  if (minor < DISK_FAT || minor > DISK_TEST || !(disk.claimed & (1U << minor)))
    panic("disk lease");
  struct writeback_cache *cache = writeback_for(minor);
  if (cache) {
    if (cache->used) panic("release dirty ext writeback");
    cache->enabled = 0;
  }
  disk.claimed&=~(1U<<minor);
  read_hint_valid = 0;
  disk.readahead_next[minor] = 0;
  releasesleep(&disk.io_lock);
}
int disk_raw_write(uint minor,uint64 offset,const void *data,uint length)
{
  acquiresleep(&disk.io_lock);
  int rc=slice_valid(minor);
  if(!rc && (minor==DISK_WHOLE || minor==DISK_NATIVE || (disk.claimed&(1U<<minor))))rc=-16;
  if(!rc)rc=disk_bytes(minor,offset,(void *)data,length,1,DISK_NORMAL);
  releasesleep(&disk.io_lock);return rc;
}

int
disk_flush(uint minor)
{
  acquiresleep(&disk.io_lock);
  completed_valid = 0;
  int rc = slice_valid(minor);
  struct writeback_cache *cache = writeback_for(minor);
  if (!rc && cache) rc = writeback_drain(minor, cache);
  if (!rc) rc = disk_flush_request();
  releasesleep(&disk.io_lock);
  return rc;
}

static uint
partition_u32(const uchar *p)
{
  return p[0] | (uint)p[1] << 8 | (uint)p[2] << 16 | (uint)p[3] << 24;
}

int
disk_partitions_init(void)
{
  acquiresleep(&disk.io_lock);
  if (disk.partitions_ready) {
    releasesleep(&disk.io_lock);
    return 0;
  }
  int rc = slice_valid(DISK_WHOLE);
  if (!rc) rc = disk_request(0, disk_bounce, DISK_SECTOR_SIZE, 0);
  if (rc) goto out;
  if (disk_bounce[510] != 0x55 || disk_bounce[511] != 0xaa) {
    rc = -22;
    goto out;
  }
  struct disk_slice parsed[DISK_TEST];
  memset(parsed,0,sizeof(parsed));
  for (uint i = 0; i < NELEM(parsed); i++) {
    const uchar *entry = disk_bounce + 446 + 16 * i;
    uint64 start = partition_u32(entry + 8);
    uint64 count = partition_u32(entry + 12);
    if (i >= 2 && !entry[4] && !start && !count) {
      // Absent optional entries are fully zero in older auxiliary images.
      for (uint j = 0; j < 16; j++)
        if (entry[j]) { rc = -22; goto out; }
      continue;
    }
    if ((entry[0] != 0 && entry[0] != 0x80) ||
        entry[4] != (i==0 ? 0x7f : i==1 ? 0x0e : 0x83) || !start || !count ||
        start >= disk.transport.capacity / DISK_SECTOR_SIZE ||
        count > disk.transport.capacity / DISK_SECTOR_SIZE - start) {
      rc = -22;
      goto out;
    }
    parsed[i].start = start * DISK_SECTOR_SIZE;
    parsed[i].size = count * DISK_SECTOR_SIZE;
  }
  if (parsed[0].size < (uint64)FSSIZE * BSIZE) {rc=-22;goto out;}
  for(uint i=0;i<NELEM(parsed);i++)for(uint j=i+1;j<NELEM(parsed);j++)
    if(parsed[i].size && parsed[j].size && parsed[i].start<parsed[j].start+parsed[j].size &&
       parsed[j].start<parsed[i].start+parsed[i].size) {rc=-22;goto out;}
  for (uint i = 0; i < NELEM(parsed); i++)
    disk.slice[DISK_NATIVE + i] = parsed[i];
  disk.partitions_ready = 1;
out:
  releasesleep(&disk.io_lock);
  return rc;
}

void
virtio_disk_rw(struct buf *b, int write)
{
  acquiresleep(&disk.io_lock);
  uint64 offset = (uint64)b->blockno * BSIZE;
  int rc = slice_valid(DISK_NATIVE);
  if (!rc && (b->dev != ROOTDEV || offset > disk.slice[DISK_NATIVE].size ||
               BSIZE > disk.slice[DISK_NATIVE].size - offset))
    rc = -22;
  if (!rc) {
    b->disk = 1;
    rc = disk_request((disk.slice[DISK_NATIVE].start + offset) / DISK_SECTOR_SIZE,
                       b->data, BSIZE, write);
    b->disk = 0;
  }
  releasesleep(&disk.io_lock);
  if (rc) panic("native disk I/O");
}

void
virtio_disk_intr()
{
  acquire(&disk.vdisk_lock);

  // the device won't raise another interrupt until we tell it
  // we've seen this interrupt, which the following line does.
  // this may race with the device writing new entries to
  // the "used" ring, in which case we may process the new
  // completion entries in this interrupt, and have nothing to do
  // in the next interrupt, which is harmless.
  vt_ack(&disk.transport);

  io_fence();

  // the device increments disk.used->idx when it
  // adds an entry to the used ring.

  while (disk.used_idx != disk.used->idx) {
    io_fence();
    uint id = disk.used->ring[disk.used_idx % NUM].id;
    if (id >= NUM || !disk.info[id].completion)
      panic("virtio completion id");
    struct disk_completion *completion = disk.info[id].completion;
    completion->error = disk.info[id].status != 0 ||
      disk.used->ring[disk.used_idx % NUM].len != disk.info[id].expected_length ? -5 : 0;
    completion->done = 1;
    proc_wake_on(completion->waiter, completion);

    disk.used_idx += 1;
  }

  release(&disk.vdisk_lock);
}
