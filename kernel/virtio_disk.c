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
#include "fs.h"
#include "buf.h"
#include "virtio.h"
#include "platform/virtio_transport.h"
#include "irq.h"
#include "disk.h"

struct disk_completion {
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
  // Raw partial-sector writes and native buffer writes share this lock.
  // Interrupt completion never acquires it.
  struct sleeplock io_lock;
  struct disk_slice slice[4];
  uint claimed;
  int ready;
  int partitions_ready;

} disk;

static void disk_irq(void *context) {(void)context;virtio_disk_intr();}

// Legacy MMIO derives avail/used from desc: descriptors and avail share the
// first page, used begins on the second. Modern MMIO/PCI accept this layout too.
static char disk_queue[2*PGSIZE] __attribute__((aligned(PGSIZE)));
static uchar disk_bounce[PGSIZE] __attribute__((aligned(PGSIZE)));
_Static_assert(NUM && !(NUM&(NUM-1)), "virtqueue size must be a power of two");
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
  wakeup(&disk.free[0]);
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

// allocate three descriptors (they need not be contiguous).
// disk transfers always use three descriptors.
static int
alloc3_desc(int *idx)
{
  for (int i = 0; i < 3; i++) {
    idx[i] = alloc_desc();
    if (idx[i] < 0) {
      for (int j = 0; j < i; j++)
        free_desc(idx[j]);
      return -1;
    }
  }
  return 0;
}

// io_lock is held. DMA buffers must be physically contiguous kernel memory.
static int
disk_request(uint64 sector, void *data, uint length, int write)
{
  if (!length || length % DISK_SECTOR_SIZE ||
      sector >= disk.transport.capacity / DISK_SECTOR_SIZE ||
      length > disk.transport.capacity - sector * DISK_SECTOR_SIZE)
    return -22;
  if (write && disk.transport.readonly) return -30;
  struct disk_completion completion = {0, 0};

  acquire(&disk.vdisk_lock);

  // the spec's Section 5.2 says that legacy block operations use
  // three descriptors: one for type/reserved/sector, one for the
  // data, one for a 1-byte status result.

  // allocate the three descriptors.
  int idx[3];
  while (1) {
    if (alloc3_desc(idx) == 0) {
      break;
    }
    sleep_prepare(&disk.free[0]);
    release(&disk.vdisk_lock);
    sleep();
    acquire(&disk.vdisk_lock);
  }

  // format the three descriptors.
  // qemu's virtio-blk.c reads them.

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

  disk.desc[idx[1]].addr = kva_to_pa((uint64)data);
  disk.desc[idx[1]].len = length;
  if (write)
    disk.desc[idx[1]].flags = 0; // device reads b->data
  else
    disk.desc[idx[1]].flags = VRING_DESC_F_WRITE; // device writes b->data
  disk.desc[idx[1]].flags |= VRING_DESC_F_NEXT;
  disk.desc[idx[1]].next = idx[2];

  disk.info[idx[0]].status = 0xff; // device writes 0 on success
  disk.desc[idx[2]].addr = kva_to_pa((uint64)&disk.info[idx[0]].status);
  disk.desc[idx[2]].len = 1;
  disk.desc[idx[2]].flags = VRING_DESC_F_WRITE; // device writes the status
  disk.desc[idx[2]].next = 0;

  disk.info[idx[0]].completion = &completion;
  disk.info[idx[0]].expected_length = write ? 1 : length + 1;

  // tell the device the first index in our chain of descriptors.
  disk.avail->ring[disk.avail->idx % NUM] = idx[0];

  io_fence();

  // tell the device another avail ring entry is available.
  disk.avail->idx += 1; // not % NUM ...

  io_fence();

  vt_notify(&disk.transport); // value is queue number


  // Wait for virtio_disk_intr() to say request has finished.
  while (!completion.done) {
    sleep_prepare(&completion);
    release(&disk.vdisk_lock);
    sleep();
    acquire(&disk.vdisk_lock);
  }

  disk.info[idx[0]].completion = 0;
  free_chain(idx[0]);

  release(&disk.vdisk_lock);
  return completion.error;
}

// Submit the virtio-blk FLUSH command. It has no data descriptor, only a
// request header and the device-written status byte.
static int
disk_flush_request(void)
{
  if (!disk.transport.flush) return -95;
  struct disk_completion completion = {0, 0};
  acquire(&disk.vdisk_lock);
  int idx[2];
  while (1) {
    idx[0] = alloc_desc();
    if (idx[0] >= 0) {
      idx[1] = alloc_desc();
      if (idx[1] >= 0) break;
      free_desc(idx[0]);
    }
    sleep_prepare(&disk.free[0]);
    release(&disk.vdisk_lock);
    sleep();
    acquire(&disk.vdisk_lock);
  }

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
  disk.info[idx[0]].completion = &completion;
  disk.info[idx[0]].expected_length = 1;

  disk.avail->ring[disk.avail->idx % NUM] = idx[0];
  io_fence();
  disk.avail->idx++;
  io_fence();
  vt_notify(&disk.transport);
  while (!completion.done) {
    sleep_prepare(&completion);
    release(&disk.vdisk_lock);
    sleep();
    acquire(&disk.vdisk_lock);
  }
  disk.info[idx[0]].completion = 0;
  free_chain(idx[0]);
  release(&disk.vdisk_lock);
  return completion.error;
}

static int
slice_valid(uint minor)
{
  if (minor > DISK_EXT4) return -22;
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
disk_readonly(uint minor)
{
  acquiresleep(&disk.io_lock);
  int rc = slice_valid(minor);
  if (!rc) rc = !!disk.transport.readonly;
  releasesleep(&disk.io_lock);
  return rc;
}

// io_lock is held throughout the operation, including read-modify-write.
static int
disk_bytes(uint minor, uint64 offset, void *data, uint length, int write)
{
  int rc = slice_valid(minor);
  if (rc) return rc;
  if ((!data && length) || offset > disk.slice[minor].size ||
      length > disk.slice[minor].size - offset)
    return -22;
  if (!length) return 0;
  if (write && disk.transport.readonly) return -30;
  offset += disk.slice[minor].start;
  uchar *bytes = data;
  while (length) {
    uint inside = offset % DISK_SECTOR_SIZE;
    uint n = DISK_SECTOR_SIZE - inside;
    if (n > length) n = length;
    uint transfer = DISK_SECTOR_SIZE;
    // A p3 block is typically 4 KiB. Transfer whole sectors together, while
    // preserving the single-sector read-modify-write for partial sectors.
    if (minor == DISK_EXT4 && !inside && length >= DISK_SECTOR_SIZE) {
      transfer = length - length % DISK_SECTOR_SIZE;
      if (transfer > sizeof(disk_bounce)) transfer = sizeof(disk_bounce);
      n = transfer;
    }
    uint64 sector = offset / DISK_SECTOR_SIZE;
    if (!write || inside || n != transfer) {
      rc = disk_request(sector, disk_bounce, transfer, 0);
      if (rc) return rc;
    }
    if (write) {
      memmove(disk_bounce + inside, bytes, n);
      rc = disk_request(sector, disk_bounce, transfer, 1);
      if (rc) return rc;
    } else memmove(bytes, disk_bounce + inside, n);
    bytes += n;
    offset += n;
    length -= n;
  }
  return 0;
}

int
disk_read(uint minor, uint64 offset, void *data, uint length)
{
  acquiresleep(&disk.io_lock);
  int rc = disk_bytes(minor, offset, data, length, 0);
  releasesleep(&disk.io_lock);
  return rc;
}

int
disk_write(uint minor, uint64 offset, const void *data, uint length)
{
  acquiresleep(&disk.io_lock);
  int rc = disk_bytes(minor, offset, (void *)data, length, 1);
  releasesleep(&disk.io_lock);
  return rc;
}

int disk_claim(uint minor)
{
  acquiresleep(&disk.io_lock);
  int rc=slice_valid(minor);
  if(!rc && minor!=DISK_EXT4)rc=-22;
  if(!rc && (disk.claimed&(1U<<minor)))rc=-16;
  if(!rc)disk.claimed|=1U<<minor;
  releasesleep(&disk.io_lock);return rc;
}
void disk_release(uint minor)
{
  acquiresleep(&disk.io_lock);
  if(minor!=DISK_EXT4 || !(disk.claimed&(1U<<minor)))panic("disk lease");
  disk.claimed&=~(1U<<minor);
  releasesleep(&disk.io_lock);
}
int disk_raw_write(uint minor,uint64 offset,const void *data,uint length)
{
  acquiresleep(&disk.io_lock);
  int rc=slice_valid(minor);
  if(!rc && (minor==DISK_WHOLE || minor==DISK_NATIVE || (disk.claimed&(1U<<minor))))rc=-16;
  if(!rc)rc=disk_bytes(minor,offset,(void *)data,length,1);
  releasesleep(&disk.io_lock);return rc;
}

int
disk_flush(uint minor)
{
  acquiresleep(&disk.io_lock);
  int rc = slice_valid(minor);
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
  struct disk_slice parsed[3];
  memset(parsed,0,sizeof(parsed));
  for (uint i = 0; i < 4; i++) {
    const uchar *entry = disk_bounce + 446 + 16 * i;
    uint64 start = partition_u32(entry + 8);
    uint64 count = partition_u32(entry + 12);
    if (i >= 3 || (i==2 && !entry[4] && !start && !count)) {
      // Older two-partition images remain readable; absent p3 has no device.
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
  for(uint i=0;i<3;i++)for(uint j=i+1;j<3;j++)
    if(parsed[i].size && parsed[j].size && parsed[i].start<parsed[j].start+parsed[j].size &&
       parsed[j].start<parsed[i].start+parsed[i].size) {rc=-22;goto out;}
  disk.slice[DISK_NATIVE] = parsed[0];
  disk.slice[DISK_FAT] = parsed[1];
  disk.slice[DISK_EXT4] = parsed[2];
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
    wakeup(completion);

    disk.used_idx += 1;
  }

  release(&disk.vdisk_lock);
}
