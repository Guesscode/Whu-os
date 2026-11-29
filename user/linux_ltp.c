#include "syscall_arch.h"
#include "kernel/param.h"
#include "kernel/syscall.h"

typedef unsigned long word;
#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0, $sp\n b ltp_entry\n");
#else
__asm__(".global _start\n_start:\n .option push\n .option norelax\n lla gp, __global_pointer$\n .option pop\n mv a0, sp\n tail ltp_entry\n");
#endif

#define AT_FDCWD (-100)
#define WNOHANG 1
#define SIGCHLD 17
#define SIGKILL 9
#define EINTR 4
#define EEXIST 17
#define ESRCH 3
#define AT_SYMLINK_NOFOLLOW 0x100
#define AT_REMOVEDIR 0x200
#define CLEANUP_SECONDS 15

struct ltp_case {
  const char *words[9]; // runtest tag, executable, arguments, NULL
  int seconds;
};
#define LTP_DEFINE_CASES
#include "ltp_runtest.h"
#define CASE_COUNT (sizeof(ltp_cases) / sizeof(ltp_cases[0]))

static char manifest[64 * 1024];
static char *commands[CASE_COUNT][9];
static unsigned order[CASE_COUNT];

static long
call(word nr, word a0, word a1, word a2, word a3, word a4)
{
  register word x0 asm(UREG("a0")) = a0, x1 asm(UREG("a1")) = a1;
  register word x2 asm(UREG("a2")) = a2, x3 asm(UREG("a3")) = a3;
  register word x4 asm(UREG("a4")) = a4, x5 asm(UREG("a5")) = 0;
  register word x7 asm(UREG("a7")) = nr;
  asm volatile(USER_SYSCALL : "+r"(x0) : "r"(x1), "r"(x2), "r"(x3),
               "r"(x4), "r"(x5), "r"(x7) : "memory");
  return x0;
}

static char *
copy(char *out, const char *s)
{
  while ((*out = *s++)) out++;
  return out;
}

static char *
number(char *out, unsigned value)
{
  char digits[12];
  unsigned n = 0;
  do { digits[n++] = '0' + value % 10; value /= 10; } while (value);
  while (n) *out++ = digits[--n];
  *out = 0;
  return out;
}

static int
equal(const char *a, const char *b)
{
  while (*a && *a == *b) { a++; b++; }
  return *a == *b;
}

static void
print(const char *s)
{
  const char *end = s;
  while (*end) end++;
  while (s < end) {
    long wrote = call(LINUX_SYS_write, 1, (word)s, end - s, 0, 0);
    if (wrote == -EINTR) continue;
    if (wrote <= 0) return;
    s += wrote;
  }
}

static void __attribute__((noreturn))
finish(int status)
{
  call(LINUX_SYS_exit_group, status, 0, 0, 0, 0);
  for (;;) {}
}

#include "linux_runner_lifecycle.h"

// Check every selected row before running any of them. argv comes from the
// mounted disk after its tag, executable and arguments match the reviewed row.
static int
load_commands(void)
{
  long fd = call(LINUX_SYS_openat, AT_FDCWD, (word)"ltp/runtest/syscalls", 0x80000, 0, 0);
  if (fd < 0) return -1;
  word bytes = 0;
  long n;
  do {
    n = call(LINUX_SYS_read, fd, (word)(manifest + bytes), sizeof(manifest) - bytes, 0, 0);
    if (n > 0) bytes += n;
  } while (n == -EINTR || (n > 0 && bytes < sizeof(manifest)));
  long closed = call(LINUX_SYS_close, fd, 0, 0, 0, 0);
  if (n < 0 || closed < 0 || bytes == sizeof(manifest)) return -1;
  for (word i = 0; i < bytes; i++)
    if (!manifest[i]) return -1;
  manifest[bytes] = 0;

  unsigned found = 0;
  char *next = manifest;
  while (*next) {
    char *line = next;
    while (*next && *next != '\n') next++;
    if (*next) *next++ = 0;
    char *words[9];
    unsigned count = 0;
    while (*line) {
      while (*line == ' ' || *line == '\t') line++;
      if (!*line || *line == '#' || count == 9) break;
      words[count++] = line;
      while (*line && *line != ' ' && *line != '\t') line++;
      if (*line) *line++ = 0;
    }
    if (!count) continue;
    for (unsigned i = 0; i < CASE_COUNT; i++) {
      if (!equal(words[0], ltp_cases[i].words[0])) continue;
      if (commands[i][0] || count >= 9) return -1;
      unsigned j;
      for (j = 0; j < count; j++)
        if (!ltp_cases[i].words[j] || !equal(words[j], ltp_cases[i].words[j])) return -1;
      if (ltp_cases[i].words[j]) return -1;
      for (j = 1; j < count; j++) commands[i][j - 1] = words[j];
      order[found++] = i;
      break;
    }
  }
  return found == CASE_COUNT ? 0 : -1;
}

struct timespec { long seconds, nanos; };

static long
monotonic_ms(void)
{
  struct timespec now;
  if (call(LINUX_SYS_clock_gettime, 1, (word)&now, 0, 0, 0) < 0) return -1;
  return now.seconds * 1000 + now.nanos / 1000000;
}

static void
pause_briefly(void)
{
  struct timespec delay = {0, 100000000};
  call(LINUX_SYS_nanosleep, (word)&delay, 0, 0, 0, 0);
}

// The submission VM runs one workload at a time. The contest parent and its
// watchdog predate the snapshot. Linux kill accepts positive PIDs only here.
static int
stop_new_processes(const int *baseline, int count)
{
  int pids[PID_SNAPSHOT_CAPACITY], current;
  if (process_snapshot(pids, &current) < 0) return -1;
  for (int i = 0; i < current; i++) {
    int known = 0;
    for (int j = 0; j < count; j++)
      if (pids[i] == baseline[j]) known = 1;
    if (known) continue;
    long rc = call(LINUX_SYS_kill, pids[i], SIGKILL, 0, 0, 0);
    if (rc < 0 && rc != -ESRCH) return -1;
  }
  return 0;
}

static int
run_child(const char *program, char **argv, char **env, int seconds, const char *tag)
{
  int baseline[PID_SNAPSHOT_CAPACITY], count;
  long started = monotonic_ms();
  if (started < 0 || process_snapshot(baseline, &count) < 0) return -1;

  long pid = call(LINUX_SYS_clone, SIGCHLD, 0, 0, 0, 0);
  if (!pid) {
    call(LINUX_SYS_execve, (word)program, (word)argv, (word)env, 0, 0);
    finish(127);
  }
  if (pid < 0) return -1;

  int status = 0, reaped = 0, timed_out = 0;
  long deadline = started + 1000 * seconds;
  for (;;) {
    if (!reaped) {
      long rc = call(LINUX_SYS_wait4, pid, (word)&status, WNOHANG, 0, 0);
      if (rc < 0 && rc != -EINTR) return -1;
      reaped = rc == pid;
    }
    if (reaped && !new_processes_closed(baseline, count))
      return (status & 127) ? 128 + (status & 127) : (status >> 8) & 255;

    long now = monotonic_ms();
    if (now < 0) return -1;
    if (!timed_out && now >= deadline) {
      timed_out = 1;
      deadline = now + 1000 * LTP_REAP_SECONDS;
      if (tag) {
        char line[100];
        copy(copy(copy(line, "TIMEOUT LTP CASE "), tag), "\n");
        print(line);
      } else {
        print("linux-ltp: private TMPDIR cleanup timed out\n");
      }
    }
    if (timed_out && (now >= deadline || stop_new_processes(baseline, count) < 0))
      return -1;
    pause_briefly();
  }
}

static int
mkdir_path(const char *path, int mode)
{
  long rc = call(LINUX_SYS_mkdirat, AT_FDCWD, (word)path, mode, 0, 0);
  return rc == 0 ? 1 : rc == -EEXIST ? 0 : -1;
}

static int
volume_empty(void)
{
  unsigned char buffer[512];
  long fd = call(LINUX_SYS_openat, AT_FDCWD, (word)"/tmp", 0x90000, 0, 0);
  if (fd < 0) return -1;
  int failed = 0;
  while (!failed) {
    long n = call(LINUX_SYS_getdents64, fd, (word)buffer, sizeof(buffer), 0, 0);
    if (n == -EINTR) continue;
    if (n < 0 || n > (long)sizeof(buffer)) { failed = 1; break; }
    if (!n) break;
    for (long offset = 0; offset < n;) {
      unsigned char *entry = buffer + offset;
      if (n - offset < 24) { failed = 1; break; }
      unsigned size = entry[16] | ((unsigned)entry[17] << 8);
      if (size < 24 || size % 8 || size > n - offset) { failed = 1; break; }
      unsigned end = 19;
      while (end < size && entry[end]) end++;
      const char *name = (char *)entry + 19;
      if (end == size || (!equal(name, ".") && !equal(name, "..") && !equal(name, "lost+found"))) {
        failed = 1;
        break;
      }
      offset += size;
    }
  }
  if (call(LINUX_SYS_close, fd, 0, 0, 0, 0) < 0) failed = 1;
  return failed ? -1 : 0;
}

struct dir_identity {
  word dev, ino;
  unsigned mode;
  unsigned char unused[108];
};
_Static_assert(sizeof(struct dir_identity) == 128, "Linux stat64");

static int
directory_identity(const char *path, struct dir_identity *identity)
{
  long rc = call(LINUX_SYS_newfstatat, AT_FDCWD, (word)path, (word)identity,
                 AT_SYMLINK_NOFOLLOW, 0);
  return rc == 0 && (identity->mode & 0170000) == 0040000 ? 0 : -1;
}

static int
release_tmp(int made_tmp)
{
  if (call(LINUX_SYS_umount2, (word)"/tmp", 0, 0, 0, 0) < 0) return -1;
  if (made_tmp && call(LINUX_SYS_unlinkat, AT_FDCWD, (word)"/tmp", AT_REMOVEDIR, 0, 0) < 0)
    return -1;
  return 0;
}

static int
loader_link(const char *path)
{
  const char *target = "/musl/lib/libc.so";
  long rc = call(LINUX_SYS_symlinkat, (word)target, AT_FDCWD, (word)path, 0, 0);
  if (rc == 0) return 0;
  if (rc != -EEXIST) return -1;
  char existing[64];
  long n = call(LINUX_SYS_readlinkat, AT_FDCWD, (word)path, (word)existing,
                sizeof(existing) - 1, 0);
  if (n < 0 || n >= (long)sizeof(existing) - 1) return -1;
  existing[n] = 0;
  return equal(existing, target) ? 0 : -1;
}

static int
prepare_musl(void)
{
#if defined(__loongarch__)
  return mkdir_path("/lib64", 0755) < 0 ||
         loader_link("/lib64/ld-musl-loongarch-lp64d.so.1");
#else
  return mkdir_path("/lib", 0755) < 0 ||
         loader_link("/lib/ld-musl-riscv64-sf.so.1") ||
         loader_link("/lib/ld-musl-riscv64.so.1");
#endif
}

void __attribute__((noreturn))
ltp_entry(word *stack)
{
  if (stack[0] != 2) finish(2);
  const char *libc = (char *)stack[2];
  int musl = equal(libc, "musl");
  if (!musl && !equal(libc, "glibc")) finish(2);
  const char *directory = musl ? "/musl" : "/glibc";
  if (call(LINUX_SYS_chdir, (word)directory, 0, 0, 0, 0) < 0 || load_commands() < 0) {
    print("linux-ltp: runtest/syscalls missing or selected command differs\n");
    finish(2);
  }
  if ((musl && prepare_musl()) || mkdir_path("/dev/shm", 01777) < 0) {
    print("linux-ltp: environment setup failed\n");
    finish(2);
  }

  int made_tmp = mkdir_path("/tmp", 01777);
  if (made_tmp < 0 || call(LINUX_SYS_mount, (word)"/dev/vda3", (word)"/tmp",
                           (word)"ext4", 0, 0) < 0) {
    print("linux-ltp: ext4 /tmp mount failed\n");
    finish(2);
  }

  char tmpdir_env[64];
  char *tmpdir = copy(tmpdir_env, "TMPDIR=");
  long pid = call(LINUX_SYS_getpid, 0, 0, 0, 0, 0);
  number(copy(tmpdir, "/tmp/whu-ltp-"), (unsigned)pid);
  struct dir_identity owned;
  if (pid <= 0 || volume_empty() || mkdir_path(tmpdir, 0700) != 1 ||
      directory_identity(tmpdir, &owned)) {
    release_tmp(made_tmp);
    print("linux-ltp: private TMPDIR setup failed\n");
    finish(2);
  }

  char *env[] = {
    musl ? "PATH=/musl/ltp/testcases/bin:/musl/bin:/musl:/bin"
         : "PATH=/glibc/ltp/testcases/bin:/glibc/bin:/glibc:/bin",
    musl ? "LD_LIBRARY_PATH=/musl/lib" : "LD_LIBRARY_PATH=/glibc/lib",
    musl ? "LTPROOT=/musl/ltp" : "LTPROOT=/glibc/ltp",
    tmpdir_env, "LC_ALL=C", "TERM=vt100", 0
  };
  char line[128];
  copy(copy(copy(line, "#### OS COMP TEST GROUP START ltp-"), libc), " ####\n");
  print(line);
  for (unsigned position = 0; position < CASE_COUNT; position++) {
    unsigned i = order[position];
    const char *tag = ltp_cases[i].words[0];
    copy(copy(copy(line, "RUN LTP CASE "), tag), "\n");
    print(line);
    char program[128];
    copy(copy(copy(program, directory), "/ltp/testcases/bin/"), commands[i][0]);
    int code = run_child(program, commands[i], env, ltp_cases[i].seconds, tag);
    if (code < 0) {
      print("linux-ltp: could not verify process cleanup\n");
      finish(2);
    }
    copy(number(copy(copy(copy(line, "FAIL LTP CASE "), tag), " : "), code), "\n");
    print(line);
  }
  struct dir_identity current;
  if (directory_identity(tmpdir, &current) || current.dev != owned.dev || current.ino != owned.ino) {
    release_tmp(made_tmp);
    print("linux-ltp: private TMPDIR identity changed\n");
    finish(2);
  }
  // Every workload has closed before removing only this launcher's directory.
  char *cleanup[] = {"busybox", "rm", "-rf", "--", tmpdir, 0};
  const char *busybox = musl ? "/musl/busybox" : "/glibc/busybox";
  int removed = run_child(busybox, cleanup, env, CLEANUP_SECONDS, 0);
  if (removed < 0) {
    print("linux-ltp: could not verify TMPDIR cleanup process\n");
    finish(2);
  }
  int empty = removed == 0 && !volume_empty();
  if (release_tmp(made_tmp) || !empty) {
    print("linux-ltp: /tmp cleanup failed\n");
    finish(2);
  }
  copy(copy(copy(line, "#### OS COMP TEST GROUP END ltp-"), libc), " ####\n");
  print(line);
  finish(0);
}
