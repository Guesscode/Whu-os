#include "syscall_arch.h"
#include "kernel/param.h"

// Run the original disk script. The writable mount owns only its temporary
// files; the script and its executables remain on the read-only test disk.
typedef unsigned long word;
#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0,$sp\n b entry\n");
#else
__asm__(".global _start\n_start:\n .option push\n .option norelax\n lla gp,__global_pointer$\n .option pop\n mv a0,sp\n tail entry\n");
#endif

static long call(word n, word x, word y, word z, word w, word v)
{
  register word a0 asm(UREG("a0"))=x, a1 asm(UREG("a1"))=y;
  register word a2 asm(UREG("a2"))=z, a3 asm(UREG("a3"))=w;
  register word a4 asm(UREG("a4"))=v, a5 asm(UREG("a5"))=0;
  register word a7 asm(UREG("a7"))=n;
  asm volatile(USER_SYSCALL : "+r"(a0) : "r"(a1), "r"(a2), "r"(a3), "r"(a4), "r"(a5), "r"(a7) : "memory");
  return a0;
}

static int equal(const char *a, const char *b)
{ while (*a && *a == *b) { a++; b++; } return *a == *b; }
static char *copy(char *out, const char *in)
{ while ((*out = *in++)) out++; return out; }
static char *number(char *out, long value)
{
  char reverse[24];
  int count = 0;
  word digits = value;
  if (value < 0) { *out++ = '-'; digits = 0 - digits; }
  do { reverse[count++] = '0' + digits % 10; digits /= 10; } while (digits);
  while (count) *out++ = reverse[--count];
  *out = 0;
  return out;
}

#include "linux_runner_lifecycle.h"

static void __attribute__((noreturn)) finish(int status)
{ call(94, status, 0, 0, 0, 0); for (;;) {} }

static void record(const char *phase, const char *libc, long value)
{
  char line[120];
  char *end = copy(copy(copy(copy(copy(line,"linux-lmbench: "),phase)," "),libc)," value=");
  end = number(end, value);
  *end++ = '\n';
  for (char *p = line; p < end;) {
    long n = call(64, 1, (word)p, end - p, 0, 0);
    if (n == -4) continue;
    if (n <= 0) finish(1);
    p += n;
  }
}

struct path {
  const char *name;
  const char *target; // Directories have no link target.
};

static int create_path(struct path path)
{
  if (path.target) return call(36, (word)path.target, -100, (word)path.name, 0, 0);
  return call(34, -100, (word)path.name, 0755, 0, 0);
}

static int remove_path(struct path path)
{ return call(35, -100, (word)path.name, path.target ? 0 : 0x200, 0, 0); }

static int write_all(long fd, const char *data, word length)
{
  while (length) {
    long n = call(64,fd,(word)data,length,0,0);
    if (n == -4) continue;
    if (n <= 0) return n < 0 ? n : -5;
    data += n;
    length -= n;
  }
  return 0;
}

// Select the bundled ash explicitly. The image's `sh` applet can be a
// different shell, including one that does not interpret ENOEXEC text.
static int install_shell(const char *busybox)
{
  const char *path = "/bin/sh";
  long fd = call(56,-100,(word)path,0xc1,0755,0);
  if (fd < 0) return fd;
  char script[128];
  char *end = copy(copy(copy(copy(copy(script,"#!"),busybox)," ash\nexec "),busybox)," ash \"$@\"\n");
  int rc = write_all(fd,script,end-script);
  int closed = call(57,fd,0,0,0,0);
  if (!rc) rc = closed;
  if (rc) call(35,-100,(word)path,0,0,0);
  return rc;
}

static int seed_hello(const char *source)
{
  long from = call(56, -100, (word)source, 0, 0, 0);
  if (from < 0) return from;
  long to = call(56, -100, (word)"/tmp/hello", 0xc1, 0755, 0);
  int rc = to < 0 ? to : 0;
  char buffer[512];
  while (!rc) {
    long n = call(63, from, (word)buffer, sizeof(buffer), 0, 0);
    if (n == -4) continue;
    if (n <= 0) { rc = n; break; }
    rc = write_all(to,buffer,n);
  }
  call(57, from, 0, 0, 0, 0);
  if (to >= 0) {
    int closed = call(57, to, 0, 0, 0, 0);
    if (!rc) rc = closed;
    if (rc) call(35, -100, (word)"/tmp/hello", 0, 0, 0);
  }
  return rc;
}

void __attribute__((noreturn)) entry(word *stack)
{
  if (stack[0] != 2) finish(2);
  const char *libc = (const char *)stack[2];
  int musl = equal(libc, "musl");
  if (!musl && !equal(libc, "glibc")) finish(2);
  const char *busybox = musl ? "/musl/busybox" : "/glibc/busybox";
  const char *bench = musl ? "/musl/lmbench_all" : "/glibc/lmbench_all";
  struct path paths[] = {
    {"/var", 0}, {"/var/tmp", "/tmp/lmbench-var"},
    {"/bin", 0}, {"/bin/cp", busybox},
    {"/code", 0}, {"/code/lmbench_src", 0}, {"/code/lmbench_src/bin", 0},
    {"/code/lmbench_src/bin/build", 0}, {"/code/lmbench_src/bin/build/lmbench_all", bench},
  };
  const struct path tmp = {"/tmp", 0}, work = {"/tmp/lmbench-var", 0};
  int rc = create_path(tmp), tmp_owned = !rc, mounted = 0, work_owned = 0;
  int created = 0, hello_owned = 0, shell_owned = 0;
  if (!rc) {
    rc = call(40, (word)"/dev/vda3", (word)tmp.name, (word)"ext4", 0, 0);
    mounted = !rc;
  }
  if (!rc) {
    rc = create_path(work);
    work_owned = !rc;
  }
  const int path_count = sizeof(paths) / sizeof(paths[0]);
  while (!rc && created < path_count) {
    rc = create_path(paths[created]);
    if (!rc) created++;
  }
  if (!rc) {
    rc = install_shell(busybox);
    shell_owned = !rc;
  }
  if (!rc) {
    rc = seed_hello(musl ? "/musl/hello" : "/glibc/hello");
    hello_owned = !rc;
  }
  record("prepare", libc, rc);

  int before[PID_SNAPSHOT_CAPACITY], count = 0, closed = 1, raw = -1;
  if (!rc) rc = process_snapshot(before, &count);
  if (!rc) {
    long child = call(220, 17, 0, 0, 0, 0);
    if (!child) {
      const char *directory = musl ? "/musl" : "/glibc";
      const char *argv[] = {"busybox", "ash", "./lmbench_testcode.sh", 0};
      const char *envp[] = {musl ? "PATH=/musl:/bin" : "PATH=/glibc:/bin", "LC_ALL=C", 0};
      rc = call(49, (word)directory, 0, 0, 0, 0);
      if (!rc) rc = call(221, (word)busybox, (word)argv, (word)envp, 0, 0);
      record("child-exec", libc, rc);
      finish(127);
    }
    if (child < 0) rc = child;
    else {
      long waited;
      do { waited = call(260, child, (word)&raw, 0, 0, 0); } while (waited == -4);
      closed = waited == child && new_processes_closed(before, count) == 0;
      if (!closed || raw) rc = -5;
    }
  }
  record("shell", libc, raw);
  if (closed) {
    if (shell_owned && call(35,-100,(word)"/bin/sh",0,0,0)) rc = -5;
    while (created) if (remove_path(paths[--created])) rc = -5;
    if (hello_owned && call(35,-100,(word)"/tmp/hello",0,0,0)) rc = -5;
    if (work_owned) {
      // These two fixed outputs are created by the original script.
      call(35, -100, (word)"/tmp/lmbench-var/XXX", 0, 0, 0);
      call(35, -100, (word)"/tmp/lmbench-var/lmbench", 0, 0, 0);
      if (remove_path(work)) rc = -5;
    }
    if (mounted && call(39, (word)tmp.name, 0, 0, 0, 0)) rc = -5;
    if (tmp_owned && remove_path(tmp)) rc = -5;
  }
  record("lifecycle", libc, closed ? 0 : -1);
  record("end", libc, rc);
  finish(rc ? 1 : 0);
}
