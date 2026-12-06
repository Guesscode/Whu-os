#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <assert.h>
#include <signal.h>
#include <sys/stat.h>

#define stat xv6_stat // avoid clash with host struct stat
#include "kernel/types.h"
#include "kernel/fs.h"
#include "kernel/stat.h"
#include "kernel/param.h"
#undef stat

#ifndef static_assert
#define static_assert(a, b)                                                    \
  do {                                                                         \
    switch (0)                                                                 \
    case 0:                                                                    \
    case (a):;                                                                 \
  } while (0)
#endif

#define NINODES 200

// Disk layout:
// [ boot block | sb block | log | inode blocks | free bit map | data blocks ]

int nbitmap = FSSIZE / BPB + 1;
int ninodeblocks = NINODES / IPB + 1;
int nlog = LOGBLOCKS + 1; // Header followed by LOGBLOCKS data blocks.
int nmeta;   // Number of meta blocks (boot, sb, nlog, inode, bitmap)
int nblocks; // Number of data blocks

int fsfd;
static char *tmppath;
static volatile sig_atomic_t temp_created;

static void
cleanup_temp(void)
{
  if (temp_created)
    unlink(tmppath);
}

static void
cleanup_signal(int sig)
{
  if (temp_created)
    unlink(tmppath);
  _exit(128 + sig);
}

struct superblock sb;
char zeroes[BSIZE];
uint freeinode = 1;
uint freeblock;

void balloc(int);
void wsect(uint, void *);
void winode(uint, struct dinode *);
void rinode(uint inum, struct dinode *ip);
void rsect(uint sec, void *buf);
uint ialloc(ushort type);
void iappend(uint inum, const void *p, int n);
void die(const char *);

// convert to riscv byte order
ushort
xshort(ushort x)
{
  ushort y;
  uchar *a = (uchar *)&y;
  a[0] = x;
  a[1] = x >> 8;
  return y;
}

uint
xint(uint x)
{
  uint y;
  uchar *a = (uchar *)&y;
  a[0] = x;
  a[1] = x >> 8;
  a[2] = x >> 16;
  a[3] = x >> 24;
  return y;
}

static void
append_dirent(uint directory, const char *name, uint inum)
{
  struct dirent entry;
  size_t len = strlen(name);
  assert(len <= DIRSIZ);
  memset(&entry, 0, sizeof(entry));
  entry.inum = xshort(inum);
  memcpy(entry.name, name, len);
  iappend(directory, &entry, sizeof(entry));
}

static void
append_account_file(uint directory, const char *name, const char *contents)
{
  struct dinode inode;
  uint inum = ialloc(T_FILE);
  rinode(inum, &inode);
  inode.mode = xshort(0644);
  winode(inum, &inode);
  iappend(inum, contents, strlen(contents));
  append_dirent(directory, name, inum);
}

static uint
append_system_dir(uint root, const char *name)
{
  struct dinode inode;
  uint directory = ialloc(T_DIR);
  append_dirent(directory, ".", directory);
  append_dirent(directory, "..", root);
  append_dirent(root, name, directory);
  rinode(root, &inode);
  inode.nlink = xshort(xshort(inode.nlink) + 1);
  winode(root, &inode);
  return directory;
}

static void
append_account_database(uint root)
{
  uint etc = append_system_dir(root, "etc");

  // Native image system accounts. Password authentication is disabled.
  append_account_file(etc, "passwd",
                      "root:*:0:0:root:/:/sh\n"
                      "nobody:*:65534:65534:Unprivileged account:/nonexistent:/usr/sbin/nologin\n");
  append_account_file(etc, "group",
                      "root:*:0:\n"
                      "daemon:*:1:\n"
                      "users:*:100:\n"
                      "nogroup:*:65534:\n");
}

int
main(int argc, char *argv[])
{
  int i, cc, fd;
  uint rootino, inum, off;
  char buf[BSIZE];
  struct dinode din;
  int accounts = argc > 1 && strcmp(argv[1], "--accounts") == 0;
  if (accounts) {
    argc--;
    argv++;
  }

  static_assert(sizeof(int) == 4, "Integers must be 4 bytes!");

  if (argc < 2) {
    fprintf(stderr, "Usage: mkfs [--accounts] fs.img files...\n");
    exit(1);
  }

  assert((BSIZE % sizeof(struct dinode)) == 0);
  assert((BSIZE % sizeof(struct dirent)) == 0);

  // 临时文件与目标同目录；完整写入后以 link 原子发布且不覆盖。
  tmppath = malloc(strlen(argv[1]) + sizeof(".tmp.XXXXXX"));
  if (!tmppath)
    die("malloc");
  sprintf(tmppath, "%s.tmp.XXXXXX", argv[1]);
  if (atexit(cleanup_temp) != 0) {
    fprintf(stderr, "atexit failed\n");
    exit(1);
  }
  fsfd = mkstemp(tmppath);
  if (fsfd < 0)
    die("mkstemp");
  temp_created = 1;
  signal(SIGINT, cleanup_signal);
  signal(SIGTERM, cleanup_signal);
  signal(SIGABRT, cleanup_signal);

  // 1 fs block = 1 disk sector
  nmeta = 2 + nlog + ninodeblocks + nbitmap;
  nblocks = FSSIZE - nmeta;

  sb.magic = xint(FSMAGIC);
  sb.size = xint(FSSIZE);
  sb.nblocks = xint(nblocks);
  sb.ninodes = xint(NINODES);
  sb.nlog = xint(nlog);
  sb.logstart = xint(2);
  sb.inodestart = xint(2 + nlog);
  sb.bmapstart = xint(2 + nlog + ninodeblocks);

  printf(
    "nmeta %d (boot, super, log blocks %u, inode blocks %u, bitmap blocks %u) blocks %d total %d\n",
    nmeta, nlog, ninodeblocks, nbitmap, nblocks, FSSIZE);

  freeblock = nmeta; // the first free block that we can allocate

  for (i = 0; i < FSSIZE; i++)
    wsect(i, zeroes);

  memset(buf, 0, sizeof(buf));
  memmove(buf, &sb, sizeof(sb));
  wsect(1, buf);

  rootino = ialloc(T_DIR);
  assert(rootino == ROOTINO);

  append_dirent(rootino, ".", rootino);
  append_dirent(rootino, "..", rootino);

  for (i = 2; i < argc; i++) {
    // get rid of "user/"
    char *shortname = strrchr(argv[i], '/');
    shortname = shortname ? shortname + 1 : argv[i];

    assert(index(shortname, '/') == 0);

    // Skip leading _ in name when writing to file system.
    // The binaries are named _rm, _cat, etc. to keep the
    // build operating system from trying to execute them
    // in place of system binaries like rm and cat.
    if (shortname[0] == '_')
      shortname += 1;

    if (accounts && (!strcmp(shortname, "etc") || !strcmp(shortname, "dev"))) {
      fprintf(stderr, "mkfs: --accounts reserves the root names etc and dev\n");
      exit(1);
    }
    if ((fd = open(argv[i], 0)) < 0)
      die(argv[i]);

    inum = ialloc(T_FILE);
    struct stat host_stat;
    if (fstat(fd, &host_stat) < 0)
      die("stat input");
    rinode(inum, &din);
    din.mode = xshort(0644 | (host_stat.st_mode & 0111));
    winode(inum, &din);
    append_dirent(rootino, shortname, inum);

    while ((cc = read(fd, buf, sizeof(buf))) > 0)
      iappend(inum, buf, cc);
    if (cc < 0)
      die(argv[i]);
    if (close(fd) < 0)
      die("close input");
  }

  if (accounts) {
    append_account_database(rootino);
    append_system_dir(rootino, "dev");
  }

  // fix size of root inode dir
  rinode(rootino, &din);
  off = xint(din.size);
  off = ((off / BSIZE) + 1) * BSIZE;
  din.size = xint(off);
  winode(rootino, &din);

  balloc(freeblock);

  if (fsync(fsfd) < 0 || close(fsfd) < 0)
    die("sync image");
  if (link(tmppath, argv[1]) < 0)
    die("publish image");
  // 发布后即使清理失败，目标也已是完整镜像。
  if (unlink(tmppath) < 0)
    die("unlink temporary image");
  temp_created = 0;
  exit(0);
}

void
wsect(uint sec, void *buf)
{
  if (lseek(fsfd, sec * BSIZE, 0) != sec * BSIZE)
    die("lseek");
  if (write(fsfd, buf, BSIZE) != BSIZE)
    die("write");
}

void
winode(uint inum, struct dinode *ip)
{
  char buf[BSIZE];
  uint bn;
  struct dinode *dip;

  bn = IBLOCK(inum, sb);
  rsect(bn, buf);
  dip = ((struct dinode *)buf) + (inum % IPB);
  *dip = *ip;
  wsect(bn, buf);
}

void
rinode(uint inum, struct dinode *ip)
{
  char buf[BSIZE];
  uint bn;
  struct dinode *dip;

  bn = IBLOCK(inum, sb);
  rsect(bn, buf);
  dip = ((struct dinode *)buf) + (inum % IPB);
  *ip = *dip;
}

void
rsect(uint sec, void *buf)
{
  if (lseek(fsfd, sec * BSIZE, 0) != sec * BSIZE)
    die("lseek");
  if (read(fsfd, buf, BSIZE) != BSIZE)
    die("read");
}

uint
ialloc(ushort type)
{
  uint inum = freeinode++;
  struct dinode din;

  bzero(&din, sizeof(din));
  din.type = xshort(type);
  din.nlink = xshort(1);
  // Reproducible source images use Epoch 0, independent of host file mtimes.
  din.mode = xshort(type == T_DIR ? 0755 : 0644);
  din.time_valid = xshort(INODE_TIME_ATIME | INODE_TIME_MTIME | INODE_TIME_CTIME);
  din.size = xint(0);
  winode(inum, &din);
  return inum;
}

void
balloc(int used)
{
  uchar buf[BSIZE];
  int i;

  printf("balloc: first %d blocks have been allocated\n", used);
  assert(used < BPB);
  bzero(buf, BSIZE);
  for (i = 0; i < used; i++) {
    buf[i / 8] = buf[i / 8] | (0x1 << (i % 8));
  }
  printf("balloc: write bitmap block at sector %d\n", sb.bmapstart);
  wsect(sb.bmapstart, buf);
}

#define min(a, b) ((a) < (b) ? (a) : (b))

void
iappend(uint inum, const void *xp, int n)
{
  const char *p = xp;
  uint fbn, off, n1;
  struct dinode din;
  char buf[BSIZE];
  uint indirect[NINDIRECT];
  uint x;

  rinode(inum, &din);
  off = xint(din.size);
  // printf("append inum %d at off %d sz %d\n", inum, off, n);
  while (n > 0) {
    fbn = off / BSIZE;
    assert(fbn < MAXFILE);
    if (fbn < NDIRECT) {
      if (xint(din.addrs[fbn]) == 0) {
        din.addrs[fbn] = xint(freeblock++);
      }
      x = xint(din.addrs[fbn]);
    } else {
      if (xint(din.addrs[NDIRECT]) == 0) {
        din.addrs[NDIRECT] = xint(freeblock++);
      }
      rsect(xint(din.addrs[NDIRECT]), (char *)indirect);
      if (indirect[fbn - NDIRECT] == 0) {
        indirect[fbn - NDIRECT] = xint(freeblock++);
        wsect(xint(din.addrs[NDIRECT]), (char *)indirect);
      }
      x = xint(indirect[fbn - NDIRECT]);
    }
    n1 = min(n, (fbn + 1) * BSIZE - off);
    rsect(x, buf);
    bcopy(p, buf + off - (fbn * BSIZE), n1);
    wsect(x, buf);
    n -= n1;
    off += n1;
    p += n1;
  }
  din.size = xint(off);
  winode(inum, &din);
}

void
die(const char *s)
{
  perror(s);
  exit(1);
}
