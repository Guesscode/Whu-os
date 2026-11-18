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

// 独立于 xv6 原生盘：单队列、单请求，只提交读请求；不依赖设备宣告 RO。
#define RO_SECTOR_SIZE           512U
#define RO_AVAIL_NO_INTERRUPT    1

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
} ro;

// Bounded read-through cache for this permanently read-only disk.
// ro.lock serializes lookup, page allocation, fill, and publication.
#define RO_CACHE_BLOCKS 64
struct ro_cache_entry {
  char *data;
  uint64 block, touched;
  int valid;
};
static struct ro_cache_entry ro_cache[RO_CACHE_BLOCKS];
static uint64 ro_cache_clock;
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

void
virtio_ro_init(void)
{
  initsleeplock(&ro.lock,"virtio_ro");
  if(vt_open(&ro.transport,VT_TEST_DISK,1))return;
  ro.present = 1;
  memset(ro_queue,0,sizeof(ro_queue));
  ro.desc=(void *)ro_queue;
  ro.avail=(void *)(ro_queue+NUM*sizeof(struct virtq_desc));
  ro.used=(void *)(ro_queue+PGSIZE);
  ro.bounce=kalloc();
  if(!ro.bounce)goto fail;
  ro.avail->flags=RO_AVAIL_NO_INTERRUPT;
  if(vt_queue(&ro.transport,kva_to_pa((uint64)ro.desc),
     kva_to_pa((uint64)ro.avail),kva_to_pa((uint64)ro.used),NUM))goto fail;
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

// 锁已持有；单次只读一个扇区，错误或超时后永久停用设备。
static int
read_sector(uint64 sector)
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
  ro.desc[1].len = RO_SECTOR_SIZE;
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
  // Most QEMU completions arrive well before a scheduling tick. Yielding on
  // the first poll lets a CPU-bound sibling delay every 512-byte read by a
  // whole tick (100ms), even though the device has already completed it.
  // Poll for at most 1ms, then retain cooperative waits and the real timeout.
  uint64 poll = clock_frequency() / 1000;
  while (ro.used->idx == ro.used_idx) {
    uint64 elapsed = r_time() - start;
    if (elapsed >= clock_frequency()*2)
      goto fail;
    if (elapsed >= poll) yield();
    io_fence();
  }
  io_fence();
  uint32 id = ro.used->ring[ro.used_idx % NUM].id;
  uint32 len = ro.used->ring[ro.used_idx % NUM].len;
  unsigned char status = ro.status;
#ifdef XV6_RO_FAULT
  // 仅用于隔离构建的测试，模拟设备返回损坏的完成项。
  if (XV6_RO_FAULT == 1) len = RO_SECTOR_SIZE;
  if (XV6_RO_FAULT == 2) id = 1;
  if (XV6_RO_FAULT == 3) status = 1;
#endif
  // read 请求的可写描述符为 512 字节数据和 1 字节状态。
  if ((uint16)(ro.used->idx - ro.used_idx) != 1 || id != 0 ||
      len != RO_SECTOR_SIZE + 1 || status != 0)
    goto fail;
  ro.used_idx++;
  return 0;
fail:
  ro_cache_invalidate();
  __atomic_store_n(&ro.ready, 0, __ATOMIC_RELEASE);
  vt_reset(&ro.transport);
  io_fence();
  return -1;
}

// Returns 0 with a complete valid block, 1 to fall back when no cache page
// can be allocated, or -1 after a transport failure. Never publish a partial
// fill. The final physical block may be shorter than PGSIZE at device EOF.
static int
ro_cache_block(uint64 block, char **data)
{
  struct ro_cache_entry *victim = 0;
  for (uint i = 0; i < RO_CACHE_BLOCKS; i++) {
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
  if (!victim->data) {
    victim->data = kalloc();
    if (!victim->data) return 1;
    __atomic_add_fetch(&ro_cached_pages, 1, __ATOMIC_RELEASE);
  }
  victim->valid = 0;
  uint64 base = block * PGSIZE;
  uint64 length = ro.capacity - base;
  if (length > PGSIZE) length = PGSIZE;
  for (uint inside = 0; inside < length; inside += RO_SECTOR_SIZE) {
    if (read_sector((base + inside) / RO_SECTOR_SIZE) < 0) return -1;
    memmove(victim->data + inside, ro.bounce, RO_SECTOR_SIZE);
  }
  victim->block = block;
  victim->touched = ++ro_cache_clock;
  victim->valid = 1;
  *data = victim->data;
  return 0;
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
    if (read_sector(offset / RO_SECTOR_SIZE) < 0) {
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
