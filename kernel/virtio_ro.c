#include "types.h"
#include "param.h"
#include "riscv.h"
#include "memlayout.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "defs.h"
#include "virtio.h"
#include "virtio_ro.h"

// 独立于 xv6 原生盘：单队列、单请求，只向已协商 RO 的设备提交读请求。
#define RO_REG(r) ((volatile uint32 *)(VIRTIO1 + (r)))
#define VIRTIO_CONFIG_GENERATION 0xfc
#define VIRTIO_BLK_CAPACITY      0x100
#define RO_SECTOR_SIZE           512U
#define RO_AVAIL_NO_INTERRUPT    1
#define RO_TIMEOUT_TICKS         20000000ULL // QEMU virt 的 timebase 为 10 MHz

static struct {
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
} ro;

void
virtio_ro_init(void)
{
  uint32 status, features, generation, low, high;
  initsleeplock(&ro.lock, "virtio_ro");
  if (*RO_REG(VIRTIO_MMIO_MAGIC_VALUE) != 0x74726976 ||
      *RO_REG(VIRTIO_MMIO_DEVICE_ID) == 0)
    return; // 没有第二盘时不影响 xv6 原生启动。
  if (*RO_REG(VIRTIO_MMIO_VERSION) != 2 ||
      *RO_REG(VIRTIO_MMIO_DEVICE_ID) != 2 ||
      *RO_REG(VIRTIO_MMIO_VENDOR_ID) != 0x554d4551) {
    printk("virtio-ro: 非预期设备，拒绝接入\n");
    return;
  }

  *RO_REG(VIRTIO_MMIO_STATUS) = 0;
  status = VIRTIO_CONFIG_S_ACKNOWLEDGE;
  *RO_REG(VIRTIO_MMIO_STATUS) = status;
  status |= VIRTIO_CONFIG_S_DRIVER;
  *RO_REG(VIRTIO_MMIO_STATUS) = status;
  *RO_REG(VIRTIO_MMIO_DEVICE_FEATURES_SEL) = 0;
  features = *RO_REG(VIRTIO_MMIO_DEVICE_FEATURES);
  if (!(features & (1U << VIRTIO_BLK_F_RO))) {
    printk("virtio-ro: 设备未声明只读，拒绝接入\n");
    *RO_REG(VIRTIO_MMIO_STATUS) = 0;
    return;
  }
  // VirtIO 1.x 的 VERSION_1 位于特性高 32 位，必须显式协商。
  *RO_REG(VIRTIO_MMIO_DEVICE_FEATURES_SEL) = 1;
  features = *RO_REG(VIRTIO_MMIO_DEVICE_FEATURES);
  if (!(features & (1U << (VIRTIO_F_VERSION_1 - 32)))) {
    printk("virtio-ro: 设备不支持 VERSION_1，拒绝接入\n");
    *RO_REG(VIRTIO_MMIO_STATUS) = 0;
    return;
  }
  *RO_REG(VIRTIO_MMIO_DRIVER_FEATURES_SEL) = 0;
  *RO_REG(VIRTIO_MMIO_DRIVER_FEATURES) = 1U << VIRTIO_BLK_F_RO;
  *RO_REG(VIRTIO_MMIO_DRIVER_FEATURES_SEL) = 1;
  *RO_REG(VIRTIO_MMIO_DRIVER_FEATURES) = 1U << (VIRTIO_F_VERSION_1 - 32);
  status |= VIRTIO_CONFIG_S_FEATURES_OK;
  *RO_REG(VIRTIO_MMIO_STATUS) = status;
  if (!(*RO_REG(VIRTIO_MMIO_STATUS) & VIRTIO_CONFIG_S_FEATURES_OK))
    goto fail;

  *RO_REG(VIRTIO_MMIO_QUEUE_SEL) = 0;
  if (*RO_REG(VIRTIO_MMIO_QUEUE_READY) || *RO_REG(VIRTIO_MMIO_QUEUE_NUM_MAX) < NUM)
    goto fail;
  ro.desc = kalloc();
  ro.avail = kalloc();
  ro.used = kalloc();
  ro.bounce = kalloc();
  if (!ro.desc || !ro.avail || !ro.used || !ro.bounce)
    goto fail;
  memset(ro.desc, 0, PGSIZE);
  memset(ro.avail, 0, PGSIZE);
  memset(ro.used, 0, PGSIZE);
  ro.avail->flags = RO_AVAIL_NO_INTERRUPT;
  *RO_REG(VIRTIO_MMIO_QUEUE_NUM) = NUM;
  *RO_REG(VIRTIO_MMIO_QUEUE_DESC_LOW) = (uint64)ro.desc;
  *RO_REG(VIRTIO_MMIO_QUEUE_DESC_HIGH) = (uint64)ro.desc >> 32;
  *RO_REG(VIRTIO_MMIO_DRIVER_DESC_LOW) = (uint64)ro.avail;
  *RO_REG(VIRTIO_MMIO_DRIVER_DESC_HIGH) = (uint64)ro.avail >> 32;
  *RO_REG(VIRTIO_MMIO_DEVICE_DESC_LOW) = (uint64)ro.used;
  *RO_REG(VIRTIO_MMIO_DEVICE_DESC_HIGH) = (uint64)ro.used >> 32;
  *RO_REG(VIRTIO_MMIO_QUEUE_READY) = 1;
  // config generation 确保容量高低字来自同一份设备配置。
  for (int i = 0; i < 8; i++) {
    generation = *RO_REG(VIRTIO_CONFIG_GENERATION);
    io_fence();
    low = *RO_REG(VIRTIO_BLK_CAPACITY);
    high = *RO_REG(VIRTIO_BLK_CAPACITY + 4);
    io_fence();
    if (generation == *RO_REG(VIRTIO_CONFIG_GENERATION)) {
      uint64 sectors = ((uint64)high << 32) | low;
      if (!sectors || sectors > (~(uint64)0 / RO_SECTOR_SIZE))
        goto fail;
      ro.capacity = sectors * RO_SECTOR_SIZE;
      *RO_REG(VIRTIO_MMIO_STATUS) = status | VIRTIO_CONFIG_S_DRIVER_OK;
      __atomic_store_n(&ro.ready, 1, __ATOMIC_RELEASE);
      printk("virtio-ro: 只读第二盘就绪，容量 %lu 字节\n", ro.capacity);
      return;
    }
  }
fail:
  // 先复位以结束设备 DMA，再回收尚未对外暴露的队列内存。
  *RO_REG(VIRTIO_MMIO_STATUS) = 0;
  io_fence();
  if (ro.desc) kfree(ro.desc);
  if (ro.avail) kfree(ro.avail);
  if (ro.used) kfree(ro.used);
  if (ro.bounce) kfree(ro.bounce);
  ro.desc = 0;
  ro.avail = 0;
  ro.used = 0;
  ro.bounce = 0;
  printk("virtio-ro: 初始化失败\n");
}

int
virtio_ro_available(void)
{
  return __atomic_load_n(&ro.ready, __ATOMIC_ACQUIRE);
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
  ro.desc[0].addr = (uint64)&ro.request;
  ro.desc[0].len = sizeof(ro.request);
  ro.desc[0].flags = VRING_DESC_F_NEXT;
  ro.desc[0].next = 1;
  ro.desc[1].addr = (uint64)ro.bounce;
  ro.desc[1].len = RO_SECTOR_SIZE;
  ro.desc[1].flags = VRING_DESC_F_NEXT | VRING_DESC_F_WRITE;
  ro.desc[1].next = 2;
  ro.desc[2].addr = (uint64)&ro.status;
  ro.desc[2].len = 1;
  ro.desc[2].flags = VRING_DESC_F_WRITE;
  ro.desc[2].next = 0;
  ro.avail->ring[ro.avail->idx % NUM] = 0;
  io_fence();
  ro.avail->idx++;
  io_fence();
  *RO_REG(VIRTIO_MMIO_QUEUE_NOTIFY) = 0;
  uint64 start = r_time();
  while (ro.used->idx == ro.used_idx) {
    if (r_time() - start >= RO_TIMEOUT_TICKS)
      goto fail;
    yield();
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
  __atomic_store_n(&ro.ready, 0, __ATOMIC_RELEASE);
  *RO_REG(VIRTIO_MMIO_STATUS) = 0;
  io_fence();
  return -1;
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
