#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "ext4_ro.h"
#include "virtio_ro.h"

// 仅验证第二设备和 superblock 连接；不代表目录或文件读取已可用。
void
ext4_ro_probe(void)
{
  struct ext4_ro_geometry geometry;
  char byte;
  uint64 capacity;

  if (!virtio_ro_available())
    return;
  capacity = virtio_ro_capacity();
  if (virtio_ro_read(0, capacity - 1, &byte, 2) != -1 ||
      ext4_ro_geometry_read(virtio_ro_read, 0, capacity, &geometry) != 0) {
    printk("ext4-ro: superblock 验证失败\n");
    return;
  }
  printk("ext4-ro: geometry block=%u blocks=%llu inode=%u desc=%u\n",
         geometry.block_size, geometry.blocks, geometry.inode_size,
         geometry.descriptor_size);
}
