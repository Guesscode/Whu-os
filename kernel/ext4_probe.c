#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "ext4_ro.h"
#include "virtio_ro.h"

// 仅测试指定目录与小文件；不代表 ext4 全特性或官方测试已可用。
void
ext4_ro_probe(void)
{
  struct ext4_ro_geometry geometry;
  char byte;
  uint64 capacity;

  if (!virtio_ro_available())
    return;
  capacity = virtio_ro_capacity();
#ifdef XV6_RO_FAULT
  // 注入第一个完成项：不得复制残缺数据，设备下线后重试必须失败。
  char sample[4] = {1, 2, 3, 4};
  if (virtio_ro_read(0, 0, sample, sizeof(sample)) == -1 &&
      sample[0] == 1 && sample[1] == 2 && sample[2] == 3 && sample[3] == 4 &&
      !virtio_ro_available() && virtio_ro_read(0, 0, sample, sizeof(sample)) == -1)
    printk("virtio-ro-test: PASS fault=%d\n", XV6_RO_FAULT);
  else
    printk("virtio-ro-test: FAIL fault=%d\n", XV6_RO_FAULT);
  return;
#endif
  if (virtio_ro_read(0, capacity - 1, &byte, 2) != -1 ||
      ext4_ro_geometry_read(virtio_ro_read, 0, capacity, &geometry) != 0) {
    printk("ext4-ro: superblock 验证失败\n");
    return;
  }
  printk("ext4-ro: geometry block=%u blocks=%llu inode=%u desc=%u\n",
         geometry.block_size, geometry.blocks, geometry.inode_size,
         geometry.descriptor_size);
  unsigned char *scratch = kalloc();
  if (!scratch) {
    printk("ext4-ro: probe 内存不足\n");
    return;
  }
  struct ext4_ro_volume volume = {virtio_ro_read, 0, capacity, geometry};
  struct ext4_ro_inode inode;
  unsigned char data[128];
  unsigned int n;
  char hex[sizeof(data) * 2 + 1];
  const char digits[] = "0123456789abcdef";
  int rc = ext4_ro_open(&volume, "/musl", scratch, &inode);
  if (!rc && (inode.mode & 0xf000U) != 0x4000U) rc = EXT4_RO_FORMAT;
  if (!rc) rc = ext4_ro_open(&volume, "/glibc", scratch, &inode);
  if (!rc && (inode.mode & 0xf000U) != 0x4000U) rc = EXT4_RO_FORMAT;
  if (!rc) printk("ext4-ro: root entries musl glibc\n");
  if (!rc) rc = ext4_ro_open(&volume, "/musl/date.lua", scratch, &inode);
  if (!rc && inode.size > sizeof(data)) rc = EXT4_RO_UNSUPPORTED;
  if (!rc) rc = ext4_ro_pread(&volume, &inode, 0, data, sizeof(data), scratch, &n);
  if (!rc && n != inode.size) rc = EXT4_RO_FORMAT;
  if (!rc) {
    for (unsigned int i = 0; i < n; i++) {
      hex[2 * i] = digits[data[i] >> 4];
      hex[2 * i + 1] = digits[data[i] & 15];
    }
    hex[2 * n] = 0;
    printk("ext4-ro: file /musl/date.lua size=%u hex=%s\n", n, hex);
    if (ext4_ro_open(&volume, "/musl/", scratch, &inode) == 0 &&
        (inode.mode & 0xf000U) == 0x4000U &&
        ext4_ro_open(&volume, "/musl/date.lua/", scratch, &inode) == EXT4_RO_NOT_DIR &&
        ext4_ro_open(&volume, "/musl/date.lua/child", scratch, &inode) == EXT4_RO_NOT_DIR)
      printk("ext4-ro: path semantics PASS\n");
    else
      printk("ext4-ro: path semantics FAIL\n");
  } else {
    printk("ext4-ro: 目录或文件读取失败 rc=%d\n", rc);
  }
  kfree(scratch);
}
