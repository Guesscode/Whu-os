// Lease an empty auxiliary p3 and run the unchanged official script.
#include "syscall_arch.h"
#include "kernel/param.h"

typedef unsigned long word;
#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0,$sp\n b entry\n");
#else
__asm__(".global _start\n_start:\n .option push\n .option norelax\n lla gp,__global_pointer$\n .option pop\n mv a0,sp\n tail entry\n");
#endif

#define VOLUME "/var/tmp"
#define WORK VOLUME "/lmbench-run"
#define HELLO "/lmbench_hello"
#define AT_FDCWD -100
#define DIRECTORY 0040000
#define REGULAR 0100000
#define TYPE 0170000

static long
call(word nr, word x, word y, word z, word w, word v)
{
  register word a0 asm(UREG("a0")) = x, a1 asm(UREG("a1")) = y;
  register word a2 asm(UREG("a2")) = z, a3 asm(UREG("a3")) = w;
  register word a4 asm(UREG("a4")) = v, a5 asm(UREG("a5")) = 0;
  register word a7 asm(UREG("a7")) = nr;
  asm volatile(USER_SYSCALL : "+r"(a0) : "r"(a1), "r"(a2), "r"(a3),
               "r"(a4), "r"(a5), "r"(a7) : "memory");
  return a0;
}

static int
equal(const char *a, const char *b)
{
  while (*a && *a == *b) { a++; b++; }
  return *a == *b;
}

static char *
copy(char *to, const char *from)
{
  while ((*to = *from++)) to++;
  return to;
}

static char *
number(char *out, long value)
{
  char digits[24];
  int n = 0;
  word v = value;
  if (value < 0) { *out++ = '-'; v = 0 - v; }
  do { digits[n++] = '0' + v % 10; v /= 10; } while (v);
  while (n) *out++ = digits[--n];
  *out = 0;
  return out;
}

static void __attribute__((noreturn))
finish(int status)
{
  call(94, status, 0, 0, 0, 0);
  for (;;) {}
}

static const char *libc;

static void
record(const char *stage, long status)
{
  char line[128];
  char *end = number(copy(copy(copy(copy(line, "linux-lmbench: "), libc), " "), stage), status);
  *end++ = '\n';
  for (char *p = line; p < end;) {
    long rc = call(64, 1, (word)p, end - p, 0, 0);
    if (rc == -4) continue;
    if (rc <= 0) return;
    p += rc;
  }
}

static int
error(const char *stage, long status)
{
  record(stage, status);
  return -1;
}

#include "linux_runner_lifecycle.h"

struct stat64 {
  word dev, ino;
  unsigned mode, nlink, uid, gid;
  word rdev, pad;
  long size;
  int blksize, pad2;
  long blocks, atime, atime_ns, mtime, mtime_ns, ctime, ctime_ns;
  unsigned unused[2];
};
_Static_assert(sizeof(struct stat64) == 128, "Linux stat64");

struct owned {
  const char *path;
  struct stat64 id;
  int made;
};
static struct owned var = { .path = "/var" }, bin = { .path = "/bin" };
static struct owned mountpoint = { .path = VOLUME }, work = { .path = WORK };
static struct owned tmp = { .path = "/tmp" };
static struct owned shell = { .path = "/bin/sh" }, cp = { .path = "/bin/cp" };
static struct owned links[] = {
  { .path = WORK "/lmbench_all" }, { .path = WORK "/busybox" }, { .path = WORK "/lat_sig" },
};
static struct owned local_hello = { .path = WORK "/hello" }, tmp_hello = { .path = VOLUME "/hello" };
static struct stat64 volume;
static int mounted, leased;
static unsigned char contents[8192], buffer[4096];
static long hello_size;

static long
statpath(const char *path, struct stat64 *s)
{
  return call(79, AT_FDCWD, (word)path, (word)s, 0x100, 0);
}

static int
same(const struct stat64 *a, const struct stat64 *b)
{
  return a->dev == b->dev && a->ino == b->ino && (a->mode & TYPE) == (b->mode & TYPE);
}

static int
closefd(long fd)
{
  long rc = call(57, fd, 0, 0, 0, 0);
  return rc < 0 ? error("close=", rc) : 0;
}

static int
remember(struct owned *o, unsigned type)
{
  long rc = statpath(o->path, &o->id);
  if (rc < 0 || (o->id.mode & TYPE) != type)
    return error(o->path, rc < 0 ? rc : -22);
  o->made = 1;
  return 0;
}

static int
directory(struct owned *o, int exclusive)
{
  long rc = call(34, AT_FDCWD, (word)o->path, 0755, 0, 0);
  if (!rc) return remember(o, DIRECTORY);
  if (rc != -17 || exclusive) return error(o->path, rc);
  struct stat64 s;
  rc = statpath(o->path, &s);
  return rc < 0 || (s.mode & TYPE) != DIRECTORY ? error(o->path, rc < 0 ? rc : -20) : 0;
}

static int
link_at(struct owned *o, const char *target)
{
  long rc = call(36, (word)target, AT_FDCWD, (word)o->path, 0, 0);
  return rc < 0 ? error(o->path, rc) : remember(o, 0120000);
}

static int
remove_owned(struct owned *o)
{
  if (!o->made) return 0;
  struct stat64 s;
  long rc = statpath(o->path, &s);
  if (rc < 0 || !same(&s, &o->id)) return error(o->path, rc < 0 ? rc : -17);
  rc = call(35, AT_FDCWD, (word)o->path, (s.mode & TYPE) == DIRECTORY ? 0x200 : 0, 0, 0);
  if (rc < 0) return error(o->path, rc);
  o->made = 0;
  return 0;
}

static int
volume_empty(void)
{
  long fd = call(56, AT_FDCWD, (word)VOLUME, 0x90000, 0, 0);
  if (fd < 0) return error("volume-open=", fd);
  int bad = 0;
  while (!bad) {
    long n = call(61, fd, (word)buffer, sizeof(buffer), 0, 0);
    if (n == -4) continue;
    if (n < 0 || n > sizeof(buffer)) { bad = error("volume-read=", n); break; }
    if (!n) break;
    for (long off = 0; off < n;) {
      unsigned char *e = buffer + off;
      if (n - off < 24) { bad = error("volume-dirent=", -5); break; }
      unsigned size = e[16] | ((unsigned)e[17] << 8);
      if (size < 24 || size % 8 || size > n - off) { bad = error("volume-dirent=", -5); break; }
      char *name = (char *)e + 19;
      unsigned i = 19;
      while (i < size && e[i]) i++;
      if (i == size || (!equal(name, ".") && !equal(name, "..") && !equal(name, "lost+found"))) {
        bad = error("volume-not-empty=", -17);
        break;
      }
      off += size;
    }
  }
  if (closefd(fd)) bad = -1;
  return bad;
}

static int
read_hello(const char *path, unsigned char *data, long capacity)
{
  long fd = call(56, AT_FDCWD, (word)path, 0xa0000, 0, 0);
  if (fd < 0) return error(path, fd);
  struct stat64 s;
  long rc = call(80, fd, (word)&s, 0, 0, 0);
  long total = 0;
  if (rc < 0 || (s.mode & TYPE) != REGULAR || !(s.mode & 0111) || s.size <= 0 || s.size > capacity)
    total = error(path, rc < 0 ? rc : -8);
  while (total >= 0 && total < s.size) {
    rc = call(63, fd, (word)(data + total), s.size - total, 0, 0);
    if (rc == -4) continue;
    if (rc <= 0) { total = error(path, rc < 0 ? rc : -5); break; }
    total += rc;
  }
  return closefd(fd) ? -1 : total;
}

static int
verify_hello(const struct owned *o)
{
  struct stat64 s;
  long rc = statpath(o->path, &s);
  if (rc < 0 || !same(&s, &o->id)) return error(o->path, rc < 0 ? rc : -17);
  long n = read_hello(o->path, buffer, sizeof(buffer));
  if (n != hello_size) return error(o->path, -5);
  for (long i = 0; i < n; i++)
    if (buffer[i] != contents[i]) return error(o->path, -5);
  return 0;
}

static int
create_hello(struct owned *o)
{
  long fd = call(56, AT_FDCWD, (word)o->path, 0x800c1, 0755, 0);
  if (fd < 0) return error(o->path, fd);
  int failed = remember(o, REGULAR);
  for (long done = 0; !failed && done < hello_size;) {
    long n = call(64, fd, (word)(contents + done), hello_size - done, 0, 0);
    if (n == -4) continue;
    if (n <= 0) failed = error(o->path, n < 0 ? n : -5);
    else done += n;
  }
  if (closefd(fd)) failed = -1;
  return failed ? failed : verify_hello(o);
}

static int
prepare(const char *root, const char *busybox)
{
  hello_size = read_hello(HELLO, contents, sizeof(buffer));
  if (hello_size < 20 || contents[0] != 0x7f || contents[1] != 'E' ||
      contents[2] != 'L' || contents[3] != 'F' || contents[4] != 2 ||
      contents[5] != 1 || contents[16] != 2 || contents[17] ||
#if defined(__loongarch__)
      contents[18] != 2 || contents[19] != 1)
#else
      contents[18] != 243 || contents[19])
#endif
    return error("hello-elf=", -8);
  if (directory(&var, 0) || directory(&mountpoint, 1)) return -1;
  long rc = call(40, (word)"/dev/vda3", (word)VOLUME, (word)"ext4", 0, 0);
  if (rc < 0) return error("mount=", rc);
  mounted = 1;
  rc = statpath(VOLUME, &volume);
  if (rc < 0 || same(&volume, &mountpoint.id)) return error("mount-root=", rc < 0 ? rc : -5);
  if (volume_empty()) return -1;
  leased = 1;
  if (directory(&work, 1) || directory(&bin, 0) || link_at(&tmp, VOLUME) ||
      link_at(&shell, busybox) || link_at(&cp, busybox)) return -1;
  const char *names[] = { "/lmbench_all", "/busybox", "/lat_sig" };
  for (unsigned i = 0; i < sizeof(links) / sizeof(links[0]); i++) {
    char target[32];
    copy(copy(target, root), names[i]);
    if (link_at(&links[i], target)) return -1;
  }
  if (create_hello(&local_hello) || create_hello(&tmp_hello)) return -1;
  if (same(&local_hello.id, &tmp_hello.id)) return error("hello-shared-inode=", -17);
  return 0;
}

static int
remove_output(const char *name)
{
  struct stat64 s;
  long rc = statpath(name, &s);
  if (rc == -2) return 0;
  if (rc < 0 || s.dev != volume.dev || (s.mode & TYPE) != REGULAR)
    return error(name, rc < 0 ? rc : -17);
  struct owned file = { .path = name, .id = s, .made = 1 };
  return remove_owned(&file);
}

static int
cleanup(int started)
{
  if (mounted) {
    struct stat64 s;
    long rc = statpath(VOLUME, &s);
    if (rc < 0 || !same(&s, &volume)) return error("unmount-identity=", rc < 0 ? rc : -17);
    if (leased) {
      if (started && (remove_output(VOLUME "/lmbench") || remove_output(VOLUME "/XXX"))) return -1;
      if (remove_owned(&tmp_hello) || remove_owned(&local_hello)) return -1;
      for (unsigned i = 0; i < sizeof(links) / sizeof(links[0]); i++)
        if (remove_owned(&links[i])) return -1;
      if (remove_owned(&work) || volume_empty()) return -1;
    }
    rc = call(39, (word)VOLUME, 0, 0, 0, 0);
    if (rc < 0) return error("unmount=", rc);
  }
  return remove_owned(&cp) || remove_owned(&shell) || remove_owned(&tmp) ||
         remove_owned(&bin) || remove_owned(&mountpoint) || remove_owned(&var) ? -1 : 0;
}

void __attribute__((noreturn))
entry(word *stack)
{
  if (stack[0] != 2) finish(2);
  libc = (const char *)stack[2];
  int musl = equal(libc, "musl");
  if (!musl && !equal(libc, "glibc")) finish(2);
  const char *root = musl ? "/musl" : "/glibc";
  const char *busybox = musl ? "/musl/busybox" : "/glibc/busybox";
  record("begin=", 0);
  int failed = prepare(root, busybox);
  int before[PID_SNAPSHOT_CAPACITY], count = 0;
  if (!failed && process_snapshot(before, &count)) failed = error("process-snapshot=", -5);
  record("prepare=", failed != 0);

  long child = -1, waited = -1;
  int raw = -1;
  if (!failed) {
    child = call(220, 17, 0, 0, 0, 0);
    if (!child) {
      long rc = call(49, (word)WORK, 0, 0, 0, 0);
      if (rc < 0) { error("chdir=", rc); finish(126); }
      char *args[] = {"busybox", "ash", musl ? "/musl/lmbench_testcode.sh" : "/glibc/lmbench_testcode.sh", 0};
      char *env[] = {musl ? "PATH=/musl:/bin" : "PATH=/glibc:/bin", "LC_ALL=C", 0};
      rc = call(221, (word)busybox, (word)args, (word)env, 0, 0);
      error("exec=", rc);
      finish(127);
    }
    if (child < 0) failed = error("clone=", child);
    else {
      do { waited = call(260, child, (word)&raw, 0, 0, 0); } while (waited == -4);
      if (waited != child || raw) failed = -1;
    }
  }
  if (child > 0) record("shell-raw=", raw);
  int closed = child <= 0 || (waited == child && !new_processes_closed(before, count));
  record("descendants-closed=", closed);
  if (closed && child > 0 && (verify_hello(&local_hello) || verify_hello(&tmp_hello))) failed = -1;
  int cleaned = closed && !cleanup(child > 0);
  record("cleanup=", cleaned ? 0 : 1);
  finish(failed || !cleaned ? 1 : 0);
}
