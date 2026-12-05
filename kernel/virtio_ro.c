#include "types.h"
#include "param.h"
#include "arch.h"
#include "memlayout.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "defs.h"
#include "virtio.h"
#include "virtio_ro.h"
#include "platform/virtio_transport.h"
#include "boot/boot.h"
#include "irq.h"
#include "page.h"

// 独立于 xv6 原生盘：单队列、单请求，只提交读请求；不依赖设备宣告 RO。
#define RO_SECTOR_SIZE           512U
#define RO_AVAIL_NO_INTERRUPT    1
#define RO_STATUS_OK             0
#define RO_STATUS_IOERR          1
#define RO_STATUS_UNSUPP         2

static struct {
  struct virtio_transport transport;
  struct sleeplock lock;
  struct virtq_desc *desc;
  struct virtq_avail *avail;
  struct virtq_used *used;
  char *bounce;
  struct virtio_blk_req request;
  unsigned char status;
  uint16 used_idx;
  uint64 capacity;
  int ready;
  int present;
  int error_reported;
} ro;

// Bounded read-through cache for this permanently read-only disk.
// ro.lock serializes lookup, page allocation, fill, and publication.
#define RO_CACHE_WAYS 8
#define RO_CACHE_SETS 128
#define RO_CACHE_BLOCKS (RO_CACHE_WAYS * RO_CACHE_SETS)
struct ro_cache_entry {
  char *data;
  uint64 block, touched;
  int valid;
};
static struct ro_cache_entry ro_cache[RO_CACHE_BLOCKS];
static uint64 ro_cache_clock;
// Retain the original 64-page floor on small guests. Larger guests can
// use at most 1/128 of managed pages, capped at 4 MiB.
static uint ro_cache_sets = 64 / RO_CACHE_WAYS;
static uint ro_cached_pages;

uint
virtio_ro_cache_pages(void)
{
  return __atomic_load_n(&ro_cached_pages, __ATOMIC_ACQUIRE);
}

static void
ro_cache_invalidate(void)
{
  for (uint i = 0; i < RO_CACHE_BLOCKS; i++) ro_cache[i].valid = 0;
}

static void ro_irq(void *context) {(void)context;vt_ack(&ro.transport);}

static char ro_queue[2*PGSIZE] __attribute__((aligned(PGSIZE)));
_Static_assert(NUM && !(NUM&(NUM-1)), "virtqueue size must be a power of two");
_Static_assert(NUM*sizeof(struct virtq_desc)+sizeof(struct virtq_avail)<=PGSIZE &&
               sizeof(struct virtq_used)<=PGSIZE, "virtqueue exceeds two pages");

// At boot or after an acknowledged device reset, no old DMA can use the ring.
static int
ro_setup_queue(void)
{
  memset(ro_queue, 0, sizeof(ro_queue));
  ro.used_idx = 0;
  ro.avail->flags = RO_AVAIL_NO_INTERRUPT;
  return vt_queue(&ro.transport, kva_to_pa((uint64)ro.desc),
                  kva_to_pa((uint64)ro.avail), kva_to_pa((uint64)ro.used), NUM);
}

void
virtio_ro_init(void)
{
  initsleeplock(&ro.lock,"virtio_ro");
  if(vt_open(&ro.transport,VT_TEST_DISK,1))return;
  ro.present = 1;
  struct page_stats memory;
  page_get_stats(&memory);
  while (ro_cache_sets < RO_CACHE_SETS &&
         2 * ro_cache_sets * RO_CACHE_WAYS * 128 <= memory.managed_pages)
    ro_cache_sets *= 2;
  ro.desc=(void *)ro_queue;
  ro.avail=(void *)(ro_queue+NUM*sizeof(struct virtq_desc));
  ro.used=(void *)(ro_queue+PGSIZE);
  ro.bounce=kalloc();
  if(!ro.bounce)goto fail;
  if(ro_setup_queue())goto fail;
  ro.capacity=ro.transport.capacity;vt_ready(&ro.transport);
  if(irq_register(ro.transport.irq,ro_irq,0))goto fail;
  __atomic_store_n(&ro.ready,1,__ATOMIC_RELEASE);
  printk("virtio-ro: read-only test disk ready, capacity %lu bytes\n",ro.capacity);
  return;
fail:
  vt_reset(&ro.transport);
  if (ro.bounce) kfree(ro.bounce);
  ro.desc=0;ro.avail=0;ro.used=0;ro.bounce=0;
  printk("virtio-ro: initialization failed\n");
}

int
virtio_ro_available(void)
{
  return __atomic_load_n(&ro.ready, __ATOMIC_ACQUIRE);
}

int
virtio_ro_present(void)
{
  return ro.present;
}

unsigned long long
virtio_ro_capacity(void)
{
  return virtio_ro_available() ? ro.capacity : 0;
}

static void
ro_disable(void)
{
  ro_cache_invalidate();
  __atomic_store_n(&ro.ready, 0, __ATOMIC_RELEASE);
  vt_reset(&ro.transport);
  io_fence();
}

// Caller holds ro.lock; the transfer is sector-aligned and fits the bounce page.
static int
ro_submit(uint64 sector, uint length)
{
  ro.request.type = VIRTIO_BLK_T_IN;
  ro.request.reserved = 0;
  ro.request.sector = sector;
  ro.status = 0xff;
  ro.desc[0].addr = kva_to_pa((uint64)&ro.request);
  ro.desc[0].len = sizeof(ro.request);
  ro.desc[0].flags = VRING_DESC_F_NEXT;
  ro.desc[0].next = 1;
  ro.desc[1].addr = kva_to_pa((uint64)ro.bounce);
  ro.desc[1].len = length;
  ro.desc[1].flags = VRING_DESC_F_NEXT | VRING_DESC_F_WRITE;
  ro.desc[1].next = 2;
  ro.desc[2].addr = kva_to_pa((uint64)&ro.status);
  ro.desc[2].len = 1;
  ro.desc[2].flags = VRING_DESC_F_WRITE;
  ro.desc[2].next = 0;
  ro.avail->ring[ro.avail->idx % NUM] = 0;
  io_fence();
  ro.avail->idx++;
  io_fence();
  vt_notify(&ro.transport);
  uint64 start = r_time();
  uint64 hz = clock_frequency();
  // Poll briefly, then yield until the device completes or the real deadline.
  uint64 poll = hz / 1000;
  uint16 used;
  uint32 id = ~0U, len = 0;
  unsigned char status = 0xff;
  const char *failure = "timeout";
  int keep_queue = 0, timed_out = 0;
  while ((used = ro.used->idx) == ro.used_idx) {
    uint64 elapsed = r_time() - start;
    if (elapsed >= hz * 2) {
      // A completion may arrive between the index sample and the clock read.
      io_fence();
      used = ro.used->idx;
      if (used == ro.used_idx) {
        status = ro.status;
        timed_out = 1;
        goto fail;
      }
      break;
    }
    if (elapsed >= poll) yield();
    io_fence();
  }
  io_fence();
  id = ro.used->ring[ro.used_idx % NUM].id;
  len = ro.used->ring[ro.used_idx % NUM].len;
  status = ro.status;
#ifdef XV6_RO_FAULT
  // 仅用于隔离构建的测试，模拟设备返回损坏的完成项。
  if (XV6_RO_FAULT == 1) len = length;
  if (XV6_RO_FAULT == 2) id = 1;
  if (XV6_RO_FAULT == 3) status = 0xfe;
#endif
  failure = "completion";
  if ((uint16)(used - ro.used_idx) != 1 || id != 0 ||
      !len || len > length + 1)
    goto fail;
  if (status == RO_STATUS_OK && len == length + 1) {
    ro.used_idx = used;
    return 0;
  }
  if (status == RO_STATUS_IOERR || status == RO_STATUS_UNSUPP) {
    failure = "device";
    keep_queue = 1;
  }

fail:
  if (!ro.error_reported || !keep_queue) {
    printk("virtio-ro: %s sector=%lu bytes=%u avail=%u seen=%u used=%u id=%u len=%u status=%u elapsed_ticks=%lu hz=%lu\n",
           failure, sector, length, (uint)ro.avail->idx, (uint)ro.used_idx,
           (uint)used, id, len, (uint)status, r_time() - start, hz);
    ro.error_reported = 1;
  }
  if (keep_queue) {
    // A valid error completion consumed this request. The caller discards the
    // failed fill and the next request can use the queue and the other pages.
    ro.used_idx = used;
    return -1;
  }
  if (timed_out) return -110;
  ro_disable();
  return -1;
}

static int
read_sectors(uint64 sector, uint length)
{
  int rc = ro_submit(sector, length);
  if (rc != -110) return rc;

  // The serialized request is read-only and the failed bounce buffer has not
  // been published. Reuse the ring only after confirming the device reset.
  rc = vt_restart_readonly(&ro.transport);
  if (!rc && ro.transport.capacity != ro.capacity) rc = -5;
  if (!rc) rc = ro_setup_queue();
  if (rc) {
    printk("virtio-ro: restart failed sector=%lu rc=%d\n", sector, rc);
    ro_disable();
    return -1;
  }
  vt_ready(&ro.transport);
  rc = ro_submit(sector, length);
  if (!rc) printk("virtio-ro: read recovered sector=%lu bytes=%u\n", sector, length);
  if (rc == -110) {
    ro_disable();
    return -1;
  }
  return rc;
}

// Returns 0 with a complete valid block, 1 to fall back when no cache page
// can be allocated, or -1 after a transport failure. Never publish a partial
// fill. The final physical block may be shorter than PGSIZE at device EOF.
static int
ro_cache_block(uint64 block, char **data)
{
  struct ro_cache_entry *victim = 0;
  uint first = (block & (ro_cache_sets - 1)) * RO_CACHE_WAYS;
  for (uint i = first; i < first + RO_CACHE_WAYS; i++) {
    struct ro_cache_entry *entry = &ro_cache[i];
    if (entry->valid && entry->block == block) {
      entry->touched = ++ro_cache_clock;
      *data = entry->data;
      return 0;
    }
    if (!victim || (!entry->valid && victim->valid) ||
        (entry->valid && victim->valid && entry->touched < victim->touched))
      victim = entry;
  }
  if (!victim->data || page_refs(victim->data) > 1) {
    char *replacement = kalloc();
    if (!replacement) return 1;
    if (victim->data)
      kfree(victim->data);
    else
      __atomic_add_fetch(&ro_cached_pages, 1, __ATOMIC_RELEASE);
    victim->data = replacement;
  }
  victim->valid = 0;
  uint64 base = block * PGSIZE;
  uint64 length = ro.capacity - base;
  if (length > PGSIZE) length = PGSIZE;
  if (read_sectors(base / RO_SECTOR_SIZE, length) < 0) return -1;
  memmove(victim->data, ro.bounce, length);
  victim->block = block;
  victim->touched = ++ro_cache_clock;
  victim->valid = 1;
  *data = victim->data;
  return 0;
}

int
virtio_ro_get_page(unsigned long long offset, void **page)
{
  if (!virtio_ro_available() || offset > ro.capacity ||
      PGSIZE > ro.capacity - offset || offset % PGSIZE)
    return -1;
  acquiresleep(&ro.lock);
  char *cached;
  int rc = virtio_ro_available() ? ro_cache_block(offset / PGSIZE, &cached) : -1;
  if (!rc) {
    page_get(cached);
    *page = cached;
  }
  releasesleep(&ro.lock);
  return rc;
}

int
virtio_ro_read(void *ctx, unsigned long long offset, void *data, unsigned int length)
{
  (void)ctx;
  if (!virtio_ro_available() || (!data && length) || offset > ro.capacity ||
      length > ro.capacity - offset)
    return -1;
  acquiresleep(&ro.lock);
  if (!virtio_ro_available()) {
    releasesleep(&ro.lock);
    return -1;
  }
  char *out = data;
  while (length) {
    char *cached;
    int hit = ro_cache_block(offset / PGSIZE, &cached);
    if (hit < 0) {
      releasesleep(&ro.lock);
      return -1;
    }
    if (!hit) {
      uint inside = offset % PGSIZE;
      uint count = PGSIZE - inside;
      if (count > length) count = length;
      memmove(out, cached + inside, count);
      out += count; offset += count; length -= count;
      continue;
    }
    unsigned int in_sector = offset % RO_SECTOR_SIZE;
    unsigned int count = RO_SECTOR_SIZE - in_sector;
    if (count > length)
      count = length;
    if (read_sectors(offset / RO_SECTOR_SIZE, RO_SECTOR_SIZE) < 0) {
      releasesleep(&ro.lock);
      return -1;
    }
    memmove(out, ro.bounce + in_sector, count);
    out += count;
    offset += count;
    length -= count;
  }
  releasesleep(&ro.lock);
  return 0;
}
