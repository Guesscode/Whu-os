#define _XOPEN_SOURCE 700
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "kernel/ext4_ro.h"

struct source { int fd, fail, corrupt_dir, corrupt_extent, corrupt_group; };

static int
read_disk(void *ctx, unsigned long long off, void *data, unsigned int len)
{
  struct source *s = ctx;
  if (s->fail || pread(s->fd, data, len, off) != (ssize_t)len)
    return -1;
  unsigned char *p = data;
  if (s->corrupt_group && off == 4096 && len == 64)
    p[8] ^= 1;
  if (s->corrupt_dir && len == 4096 && p[6] == 1 && p[8] == '.')
    p[4] = p[5] = 0;
  if (s->corrupt_extent && len == 128 && (p[1] & 0xf0) == 0x40)
    p[40] = 0;
  return 0;
}

int
main(int argc, char **argv)
{
  struct source s = {0};
  struct stat st;
  struct ext4_ro_volume v;
  struct ext4_ro_inode file;
  unsigned char scratch[4096], data[128];
  unsigned int n;
  if (argc != 2 || (s.fd = open(argv[1], O_RDONLY)) < 0 || fstat(s.fd, &st))
    return 1;
  v.read = read_disk; v.ctx = &s; v.capacity = st.st_size;
  if (ext4_ro_geometry_read(v.read, v.ctx, v.capacity, &v.geometry) ||
      ext4_ro_open(&v, "/musl/date.lua", scratch, &file) ||
      ext4_ro_pread(&v, &file, 0, data, sizeof(data), scratch, &n) || n != 99) {
    fprintf(stderr, "FAIL 原始文件读取\n");
    return 1;
  }
  printf("FILE_HEX=");
  for (unsigned int i = 0; i < n; i++) printf("%02x", data[i]);
  printf("\n");
  if (ext4_ro_pread(&v, &file, file.size, data, sizeof(data), scratch, &n) || n != 0 ||
      ext4_ro_pread(&v, &file, file.size - 3, data, sizeof(data), scratch, &n) || n != 3 ||
      ext4_ro_open(&v, "/not-found", scratch, &file) != EXT4_RO_NOT_FOUND) {
    fprintf(stderr, "FAIL EOF 或不存在路径\n");
    return 1;
  }
  if (ext4_ro_open(&v, "/", scratch, &file) || (file.mode & 0xf000U) != 0x4000U ||
      ext4_ro_open(&v, "/musl/", scratch, &file) || (file.mode & 0xf000U) != 0x4000U ||
      ext4_ro_open(&v, "//musl///", scratch, &file) ||
      ext4_ro_open(&v, "/musl/date.lua/", scratch, &file) != EXT4_RO_NOT_DIR ||
      ext4_ro_open(&v, "/musl/date.lua/child", scratch, &file) != EXT4_RO_NOT_DIR ||
      ext4_ro_open(&v, "/musl/date.lua//child", scratch, &file) != EXT4_RO_NOT_DIR) {
    fprintf(stderr, "FAIL 尾随斜杠或中间非目录\n");
    return 1;
  }
  s.corrupt_group = 1;
  if (ext4_ro_open(&v, "/musl/date.lua", scratch, &file) != EXT4_RO_CHECKSUM) {
    fprintf(stderr, "FAIL 损坏组描述符 checksum 未拒绝\n");
    return 1;
  }
  s.corrupt_group = 0; s.corrupt_dir = 1;
  if (ext4_ro_open(&v, "/musl/date.lua", scratch, &file) != EXT4_RO_FORMAT) {
    fprintf(stderr, "FAIL 损坏目录未拒绝\n");
    return 1;
  }
  s.corrupt_dir = 0; s.corrupt_extent = 1;
  if (ext4_ro_open(&v, "/musl/date.lua", scratch, &file) != EXT4_RO_FORMAT) {
    fprintf(stderr, "FAIL 损坏 extent 未拒绝\n");
    return 1;
  }
  s.corrupt_extent = 0;
  if (ext4_ro_open(&v, "/musl/date.lua", scratch, &file))
    return 1;
  s.fail = 1;
  if (ext4_ro_pread(&v, &file, 0, data, sizeof(data), scratch, &n) != EXT4_RO_IO || n != 0 ||
      ext4_ro_open(&v, "/musl/date.lua", scratch, &file) != EXT4_RO_IO) {
    fprintf(stderr, "FAIL I/O 错误未传播\n");
    return 1;
  }
  close(s.fd);
  puts("PASS ext4 文件、组描述符校验、路径语义及损坏输入");
  return 0;
}
