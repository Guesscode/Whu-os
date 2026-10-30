#define _XOPEN_SOURCE 700
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "kernel/ext4_ro.h"

struct source {
  int fd;
  unsigned char sb[1024];
  int fail;
};

static int
read_super(void *ctx, unsigned long long off, void *buf, unsigned int n)
{
  struct source *s = ctx;
  if (s->fail || off != 1024 || n != sizeof(s->sb))
    return -1;
  memcpy(buf, s->sb, n);
  return 0;
}

static void
reject(struct source *s, unsigned long long size, const char *name)
{
  struct ext4_ro_geometry g = {0};
  g.block_size = 777;
  if (ext4_ro_geometry_read(read_super, s, size, &g) == 0 || g.block_size != 777) {
    fprintf(stderr, "FAIL %s\n", name);
    exit(1);
  }
}

int
main(int argc, char **argv)
{
  struct source s;
  struct stat st;
  struct ext4_ro_geometry g;
  unsigned char original[1024];
  if (argc != 2 || (s.fd = open(argv[1], O_RDONLY)) < 0 ||
      fstat(s.fd, &st) < 0 || pread(s.fd, s.sb, sizeof(s.sb), 1024) != sizeof(s.sb)) {
    fprintf(stderr, "无法只读打开镜像或读取 superblock\n");
    return 1;
  }
  s.fail = 0;
  memcpy(original, s.sb, sizeof(original));
  if (ext4_ro_geometry_read(read_super, &s, st.st_size, &g) ||
      g.block_size != 4096 || g.inode_size != 256 || g.descriptor_size != 64 ||
      g.blocks != 1048576 || !(g.incompat & 0x80)) {
    fprintf(stderr, "FAIL 初赛镜像几何\n");
    return 1;
  }
  s.sb[0x38] = 0;
  reject(&s, st.st_size, "magic");
  memcpy(s.sb, original, sizeof(original));
  s.sb[0x60] |= 0x04;
  reject(&s, st.st_size, "journal recovery");
  memcpy(s.sb, original, sizeof(original));
  s.sb[0x60] |= 0x10;
  reject(&s, st.st_size, "unsupported incompat");
  memcpy(s.sb, original, sizeof(original));
  s.sb[0x3a] = 2;
  reject(&s, st.st_size, "dirty");
  memcpy(s.sb, original, sizeof(original));
  s.sb[0x58] = s.sb[0x59] = 0;
  reject(&s, st.st_size, "inode size");
  memcpy(s.sb, original, sizeof(original));
  s.sb[0xfe] = 1;
  s.sb[0xff] = 0;
  reject(&s, st.st_size, "descriptor size");
  memcpy(s.sb, original, sizeof(original));
  reject(&s, 2048, "capacity");
  s.fail = 1;
  reject(&s, st.st_size, "I/O");
  close(s.fd);
  printf("PASS ext4 几何与损坏输入（未验证元数据校验和或文件读取）\n");
  return 0;
}
