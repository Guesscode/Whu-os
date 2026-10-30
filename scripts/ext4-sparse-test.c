#define _XOPEN_SOURCE 700
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "kernel/ext4_ro.h"

static int diskread(void *ctx, unsigned long long off, void *buf, unsigned len)
{
  return pread(*(int *)ctx, buf, len, off) == (ssize_t)len ? 0 : -1;
}

int main(int argc, char **argv)
{
  if (argc != 3) return 2;
  int disk = open(argv[1], O_RDONLY), ref = open(argv[2], O_RDONLY);
  struct stat st, refst;
  if (disk < 0 || ref < 0 || fstat(disk, &st) || fstat(ref, &refst)) return 2;
  struct ext4_ro_volume volume = { .read = diskread, .ctx = &disk, .capacity = st.st_size };
  struct ext4_ro_inode inode;
  unsigned char scratch[4096], got[1700], expected[1700];
  if (ext4_ro_geometry_read_scratch(diskread, &disk, st.st_size, &volume.geometry, scratch) ||
      ext4_ro_open(&volume, "/lib/ld-linux-riscv64-lp64d.so.1", scratch, &inode) ||
      inode.size != (unsigned long long)refst.st_size) return 1;
  for (unsigned long long pos = 0; pos < inode.size;) {
    unsigned n;
    if (ext4_ro_pread(&volume, &inode, pos, got, sizeof(got), scratch, &n) || !n ||
        pread(ref, expected, n, pos) != (ssize_t)n || memcmp(got, expected, n)) return 1;
    pos += n;
  }
  if (ext4_ro_open(&volume, "/lib", scratch, &inode)) return 1;
  unsigned long long offset = 0;
  struct ext4_ro_dirent entry;
  int seen = 0, rc;
  while ((rc = ext4_ro_readdir(&volume, &inode, &offset, scratch, &entry)) == 0)
    if (!strcmp(entry.name, "ld-linux-riscv64-lp64d.so.1")) seen++;
  if (rc != 1 || seen != 1) return 1;
  close(ref); close(disk);
  puts("PASS sparse ext4 file bytes and directory enumeration");
  return 0;
}
