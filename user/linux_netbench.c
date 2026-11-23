#include "syscall_arch.h"
#include "kernel/param.h"
#include "kernel/syscall.h"

// Run only in the private benchmark guest. PIDs are assigned monotonically
// and the idle shell/init do not start other work while this command runs.
typedef unsigned long word;

#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0, $sp\n b netbench_entry\n");
#define MUSL_LIB_DIR "/lib64"
#define MUSL_INTERP "/lib64/ld-musl-loongarch-lp64d.so.1"
#else
__asm__(".global _start\n_start:\n"
        " .option push\n .option norelax\n lla gp, __global_pointer$\n .option pop\n"
        " mv a0, sp\n tail netbench_entry\n");
#define MUSL_LIB_DIR "/lib"
#define MUSL_INTERP "/lib/ld-musl-riscv64-sf.so.1"
#endif
#define MUSL_LOADER "/musl/lib/libc.so"
#define AT_FDCWD (-100)
#define WNOHANG 1
#define SIGKILL 9
#define ESRCH 3
#define EINTR 4
#define ECHILD 10
#define EEXIST 17

static long
call(word nr, word x0, word x1, word x2, word x3)
{
  register word a0 asm(UREG("a0")) = x0, a1 asm(UREG("a1")) = x1;
  register word a2 asm(UREG("a2")) = x2, a3 asm(UREG("a3")) = x3;
  register word a7 asm(UREG("a7")) = nr;
  asm volatile(USER_SYSCALL : "+r"(a0) : "r"(a1), "r"(a2), "r"(a3), "r"(a7) : "memory");
  return a0;
}

static void __attribute__((noreturn))
finish(int status)
{
  call(LINUX_SYS_exit_group, status, 0, 0, 0);
  for (;;) {}
}

static unsigned
length(const char *s)
{
  unsigned n = 0;
  while (s[n]) n++;
  return n;
}

static int
equal(const char *a, const char *b)
{
  while (*a && *a == *b) { a++; b++; }
  return *a == *b;
}

static int
decimal(const char *s, unsigned len)
{
  if (!len) return -1;
  int value = 0;
  for (unsigned i = 0; i < len; i++) {
    if (s[i] < '0' || s[i] > '9' || value > (2147483647 - (s[i] - '0')) / 10)
      return -1;
    value = value * 10 + s[i] - '0';
  }
  return value;
}

static void
report(const char *label, int value)
{
  char line[96], reverse[16];
  unsigned n = length(label), digits = 0;
  for (unsigned i = 0; i < n; i++) line[i] = label[i];
  unsigned magnitude = value;
  if (value < 0) { line[n++] = '-'; magnitude = 0U - magnitude; }
  do { reverse[digits++] = '0' + magnitude % 10; magnitude /= 10; } while (magnitude);
  while (digits) line[n++] = reverse[--digits];
  line[n++] = '\n';
  call(LINUX_SYS_write, 1, (word)line, n, 0);
}

struct timespec {
  long sec, nsec;
};

static long
elapsed_seconds(void)
{
  struct timespec now;
  long rc = call(LINUX_SYS_clock_gettime, 1, (word)&now, 0, 0);
  return rc < 0 ? rc : now.sec;
}

static void
pause_briefly(void)
{
  struct timespec delay = {0, 20000000};
  call(LINUX_SYS_nanosleep, (word)&delay, 0, 0, 0);
}

// A new /proc directory fd snapshots the published PIDs, including live
// reparented daemons. Signal all new PIDs, then rescan to catch concurrent
// forks and wait for init to reap the orphans.
static int
stop_workload(int owner)
{
  static unsigned char entries[4096];
  long fd = call(LINUX_SYS_openat, AT_FDCWD, (word)"/proc", 0x90000, 0);
  if (fd < 0) return fd;
  int found = 0;
  for (;;) {
    long bytes = call(LINUX_SYS_getdents64, fd, (word)entries, sizeof(entries), 0);
    if (bytes == -EINTR) continue;
    if (bytes <= 0) {
      if (bytes < 0) found = bytes;
      break;
    }
    for (long offset = 0; offset < bytes;) {
      unsigned char *entry = entries + offset;
      if (bytes - offset < 24) { found = -1; goto done; }
      unsigned size = entry[16] | (entry[17] << 8);
      if (size < 24 || size % 8 || size > bytes - offset) { found = -1; goto done; }
      const char *name = (const char *)entry + 19;
      unsigned len = 0;
      while (len < size - 19 && name[len]) len++;
      if (len == size - 19) { found = -1; goto done; }
      int pid = decimal(name, len);
      if (pid > owner) {
        long rc = call(LINUX_SYS_kill, pid, SIGKILL, 0, 0);
        if (rc < 0 && rc != -ESRCH) { found = rc; goto done; }
        found++;
      }
      offset += size;
    }
  }
done:
  call(LINUX_SYS_close, fd, 0, 0, 0);
  return found;
}

static int
reap_workload(int owner)
{
  for (int attempt = 0; attempt < 100; attempt++) {
    long child;
    do {
      child = call(LINUX_SYS_wait4, -1, 0, WNOHANG, 0);
    } while (child > 0 || child == -EINTR);
    if (child < 0 && child != -ECHILD) return child;
    int remaining = stop_workload(owner);
    if (remaining < 0) return remaining;
    if (!remaining && child == -ECHILD) return 0;
    pause_briefly();
  }
  return -1;
}

static int
check_port(int port, int type)
{
  unsigned char addr[16] = {2, 0, port >> 8, port, 127, 0, 0, 1};
  long fd = call(LINUX_SYS_socket, 2, type, 0, 0);
  if (fd < 0) return fd;
  int rc = call(LINUX_SYS_bind, fd, (word)addr, sizeof(addr), 0);
  call(LINUX_SYS_close, fd, 0, 0, 0);
  return rc;
}

static int
prepare_musl(void)
{
  long rc = call(LINUX_SYS_mkdirat, AT_FDCWD, (word)MUSL_LIB_DIR, 0755, 0);
  if (rc < 0 && rc != -EEXIST) return rc;
  rc = call(LINUX_SYS_symlinkat, (word)MUSL_LOADER, AT_FDCWD, (word)MUSL_INTERP, 0);
  if (rc != -EEXIST) return rc;
  char target[128];
  rc = call(LINUX_SYS_readlinkat, AT_FDCWD, (word)MUSL_INTERP, (word)target, sizeof(target) - 1);
  if (rc < 0) return rc;
  target[rc] = 0;
  return equal(target, MUSL_LOADER) ? 0 : -EEXIST;
}

void __attribute__((noreturn))
netbench_entry(word *stack)
{
  int argc = stack[0];
  char **argv = (char **)(stack + 1);
  int musl = argc >= 2 && equal(argv[1], "musl");
  if (argc < 4 || (!musl && !equal(argv[1], "glibc"))) finish(2);
  int budget = decimal(argv[3], length(argv[3]));
  if (budget <= 0 || budget > 600) finish(2);
  char *directory = musl ? "/musl" : "/glibc";
  char *program = musl ? "/musl/busybox" : "/glibc/busybox";
  char *shell[] = {"busybox", "ash", 0, 0};
  int port = 0;
  if (equal(argv[2], "iperf")) {
    port = 5001;
    shell[2] = "./iperf_testcode.sh";
  } else if (equal(argv[2], "netperf")) {
    port = 12865;
    shell[2] = "./netperf_testcode.sh";
  } else if (!equal(argv[2], "exec") || argc < 5 || argv[4][0] != '/') {
    finish(2);
  }
  int rc = musl ? prepare_musl() : 0;
  if (!rc && port) {
    rc = call(LINUX_SYS_mkdirat, AT_FDCWD, (word)"/tmp", 0777, 0);
    if (rc == -EEXIST) rc = 0;
  }
  if (rc < 0) { report("netbench: setup=", rc); finish(2); }

  int owner = call(LINUX_SYS_getpid, 0, 0, 0, 0);
  long now = elapsed_seconds();
  if (owner <= 0 || now < 0) finish(2);
  long deadline = now + budget + 1;
  long child = call(LINUX_SYS_clone, 17, 0, 0, 0);
  if (child == 0) {
    char *env[] = {
      musl ? "PATH=/musl/bin:/musl" : "PATH=/glibc/bin:/glibc",
      musl ? "LD_LIBRARY_PATH=/musl/lib" : "LD_LIBRARY_PATH=/glibc/lib",
      "LC_ALL=C", 0
    };
    rc = call(LINUX_SYS_chdir, (word)directory, 0, 0, 0);
    if (rc < 0) { report("netbench: chdir=", rc); finish(126); }
    if (!port) program = argv[4];
    rc = call(LINUX_SYS_execve, (word)program, (word)(port ? shell : argv + 4), (word)env, 0);
    report("netbench: exec=", rc);
    finish(127);
  }
  if (child < 0) { report("netbench: clone=", child); finish(2); }

  int status = 0;
  int result = 125;
  for (;;) {
    long waited = call(LINUX_SYS_wait4, child, (word)&status, WNOHANG, 0);
    if (waited == child) {
      result = (status & 127) ? 128 + (status & 127) : (status >> 8) & 255;
      break;
    }
    if (waited < 0 && waited != -EINTR) { report("netbench: wait=", waited); break; }
    now = elapsed_seconds();
    if (now < 0 || now >= deadline) {
      result = now < 0 ? 125 : 124;
      break;
    }
    pause_briefly();
  }
  int cleanup = reap_workload(owner);
  if (!cleanup && port) cleanup = check_port(port, 1);
  if (!cleanup && port) cleanup = check_port(port, 2);
  report("netbench: child_exit=", result);
  report("netbench: cleanup=", cleanup);
  finish(cleanup ? 125 : result);
}
