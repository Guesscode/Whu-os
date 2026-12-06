#include "syscall_arch.h"
#include "kernel/param.h"
#include "kernel/syscall.h"

typedef unsigned long word;
#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0,$sp\n b entry\n");
#else
__asm__(".global _start\n_start:\n .option push\n .option norelax\n lla gp,__global_pointer$\n .option pop\n mv a0,sp\n tail entry\n");
#endif

enum { AT_FDCWD = -100, AT_REMOVEDIR = 0x200, AT_SYMLINK_NOFOLLOW = 0x100 };
enum { O_DIRECTORY_CLOEXEC = 0x90000, SIGCHLD = 17, SIGKILL = 9, WNOHANG = 1 };
enum { SCRIPT_MS = 180000, GRACE_MS = 15000, KILL_MS = 15000 };

#define SHM "/dev/shm"
#define APPLETS "/cyclicapp"
#define LIBC_SO "/musl/lib/libc.so"

#if defined(__loongarch__)
#define LOADER_DIR "/lib64"
static const char *const interpreters[] = {LOADER_DIR "/ld-musl-loongarch-lp64d.so.1"};
#else
#define LOADER_DIR "/lib"
static const char *const interpreters[] = {
  LOADER_DIR "/ld-musl-riscv64.so.1", LOADER_DIR "/ld-musl-riscv64-sf.so.1",
};
#endif

static long
call(word nr, word x, word y, word z, word u, word v)
{
  register word a0 asm(UREG("a0")) = x, a1 asm(UREG("a1")) = y;
  register word a2 asm(UREG("a2")) = z, a3 asm(UREG("a3")) = u;
  register word a4 asm(UREG("a4")) = v, a5 asm(UREG("a5")) = 0;
  register word a7 asm(UREG("a7")) = nr;
  asm volatile(USER_SYSCALL : "+r"(a0) : "r"(a1), "r"(a2), "r"(a3),
               "r"(a4), "r"(a5), "r"(a7) : "memory");
  return a0;
}

static char *
copy(char *out, const char *text)
{
  while ((*out = *text++)) out++;
  return out;
}

static char *
number(char *out, long value)
{
  char reverse[24];
  unsigned digits = 0;
  word magnitude = value;
  if (value < 0) {
    *out++ = '-';
    magnitude = 0UL - magnitude;
  }
  do {
    reverse[digits++] = '0' + magnitude % 10;
    magnitude /= 10;
  } while (magnitude);
  while (digits) *out++ = reverse[--digits];
  *out = 0;
  return out;
}

static int
equal(const char *a, const char *b)
{
  while (*a && *a == *b) {
    a++;
    b++;
  }
  return *a == *b;
}

#include "linux_runner_lifecycle.h"

static void
say(const char *text)
{
  const char *end = text;
  while (*end) end++;
  while (text < end) {
    long n = call(LINUX_SYS_write, 1, (word)text, end - text, 0, 0);
    if (n == -4) continue;
    if (n <= 0) break;
    text += n;
  }
}

static void __attribute__((noreturn))
finish(int status)
{
  call(LINUX_SYS_exit_group, status, 0, 0, 0, 0);
  for (;;) {}
}

static long
monotonic_ms(void)
{
  long time[2];
  if (call(LINUX_SYS_clock_gettime, 1, (word)time, 0, 0, 0) < 0) return -1;
  return time[0] * 1000 + time[1] / 1000000;
}

static void
pause_briefly(void)
{
  long delay[] = {0, 100000000};
  call(LINUX_SYS_nanosleep, (word)delay, 0, 0, 0, 0);
}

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

static int shm_created, applets_created, loader_dir_created, mounted, leased;
static unsigned applets_linked, loaders_linked;
static const char *const applets[] = {APPLETS "/sleep", APPLETS "/kill"};
static long volume[15];

static int
ensure_directory(const char *path, int mode, int *created)
{
  long rc = call(LINUX_SYS_mkdirat, AT_FDCWD, (word)path, mode, 0, 0);
  if (rc == 0) {
    *created = 1;
    return 0;
  }
  if (rc != -17) return -1;
  struct stat64 st;
  rc = call(LINUX_SYS_newfstatat, AT_FDCWD, (word)path, (word)&st, AT_SYMLINK_NOFOLLOW, 0);
  return rc < 0 || (st.mode & 0170000) != 0040000 ? -1 : 0;
}

static int
prepare_links(const char *busybox, int musl)
{
  if (call(LINUX_SYS_mkdirat, AT_FDCWD, (word)APPLETS, 0755, 0, 0) < 0) return -1;
  applets_created = 1;
  for (unsigned i = 0; i < sizeof(applets) / sizeof(applets[0]); i++) {
    if (call(LINUX_SYS_symlinkat, (word)busybox, AT_FDCWD, (word)applets[i], 0, 0) < 0) return -1;
    applets_linked |= 1U << i;
  }
  if (!musl) return 0;
  if (ensure_directory(LOADER_DIR, 0755, &loader_dir_created)) return -1;
  for (unsigned i = 0; i < sizeof(interpreters) / sizeof(interpreters[0]); i++) {
    const char *path = interpreters[i];
    long rc = call(LINUX_SYS_symlinkat, (word)LIBC_SO, AT_FDCWD, (word)path, 0, 0);
    if (!rc) {
      loaders_linked |= 1U << i;
      continue;
    }
    if (rc != -17) return -1;
    char target[64];
    rc = call(LINUX_SYS_readlinkat, AT_FDCWD, (word)path, (word)target, sizeof(target) - 1, 0);
    if (rc < 0 || rc >= (long)sizeof(target)) return -1;
    target[rc] = 0;
    if (!equal(target, LIBC_SO)) return -1;
  }
  return 0;
}

static int
cyclic_output(const char *name)
{
  const char *prefix = "cyclictest";
  while (*prefix && *name == *prefix) {
    name++;
    prefix++;
  }
  if (*prefix || *name < '1' || *name > '9') return 0;
  while (*name >= '0' && *name <= '9') name++;
  return *name == 0;
}

// Check the leased filesystem and remove only the official program's stale
// statistics files, after all processes that could hold them have been reaped.
static int
volume_state(long stats[15], int repair, int *recovered)
{
  for (unsigned attempts = 0; attempts <= NPROC; attempts++) {
    long fd = call(LINUX_SYS_openat, AT_FDCWD, (word)SHM, O_DIRECTORY_CLOEXEC, 0, 0);
    if (fd < 0) return -1;
    unsigned char entries[512];
    char output[32] = "";
    int error = call(LINUX_SYS_fstatfs, fd, (word)stats, 0, 0, 0) < 0;
    while (!error && !output[0]) {
      long n = call(LINUX_SYS_getdents64, fd, (word)entries, sizeof(entries), 0, 0);
      if (n == -4) continue;
      if (n <= 0 || n > (long)sizeof(entries)) {
        error = n != 0;
        break;
      }
      for (long offset = 0; offset < n;) {
        unsigned char *entry = entries + offset;
        if (n - offset < 24) { error = 1; break; }
        unsigned length = entry[16] | (entry[17] << 8);
        if (length < 24 || length % 8 || length > n - offset) { error = 1; break; }
        unsigned end = 19;
        while (end < length && entry[end]) end++;
        if (end == length) { error = 1; break; }
        const char *name = (const char *)entry + 19;
        offset += length;
        if (equal(name, ".") || equal(name, "..") || equal(name, "lost+found")) continue;
        if (!repair || end - 19 >= sizeof(output) || !cyclic_output(name)) { error = 1; break; }
        copy(output, name);
        break;
      }
    }
    if (output[0] && !error) {
      struct stat64 st;
      long rc = call(LINUX_SYS_newfstatat, fd, (word)output, (word)&st, AT_SYMLINK_NOFOLLOW, 0);
      if (rc < 0 || (st.mode & 0170000) != 0100000 ||
          call(LINUX_SYS_unlinkat, fd, (word)output, 0, 0, 0) < 0) error = 1;
      else *recovered = 1;
    }
    if (call(LINUX_SYS_close, fd, 0, 0, 0, 0) < 0 || error) return -1;
    if (!output[0]) return 0;
  }
  return -1;
}

static int
prepare(const char *busybox, int musl, int *recovered)
{
  if (prepare_links(busybox, musl) || ensure_directory(SHM, 01777, &shm_created)) return -1;
  if (call(LINUX_SYS_mount, (word)"/dev/vda3", (word)SHM, (word)"ext4", 0, 0) < 0) return -1;
  mounted = 1;
  if (volume_state(volume, 0, recovered) || volume[0] != 0xef53) return -1;
  leased = 1;
  return 0;
}

static int
cleanup(int *recovered)
{
  int failed = 0;
  if (mounted) {
    long after[15];
    // Sync releases deferred writeback references and can reap hidden
    // orphans. Read the free counts again after that cleanup.
    if (leased && (volume_state(after, 1, recovered) ||
        call(LINUX_SYS_sync, 0, 0, 0, 0, 0) < 0 ||
        volume_state(after, 0, recovered) ||
        after[3] != volume[3] || after[6] != volume[6])) failed = 1;
    if (call(LINUX_SYS_umount2, (word)SHM, 0, 0, 0, 0) < 0) return -1;
  }
  if (shm_created && call(LINUX_SYS_unlinkat, AT_FDCWD, (word)SHM, AT_REMOVEDIR, 0, 0) < 0)
    failed = 1;
  for (unsigned i = 0; i < sizeof(interpreters) / sizeof(interpreters[0]); i++)
    if ((loaders_linked & (1U << i)) &&
        call(LINUX_SYS_unlinkat, AT_FDCWD, (word)interpreters[i], 0, 0, 0) < 0)
      failed = 1;
  if (loader_dir_created &&
      call(LINUX_SYS_unlinkat, AT_FDCWD, (word)LOADER_DIR, AT_REMOVEDIR, 0, 0) < 0)
    failed = 1;
  for (unsigned i = 0; i < sizeof(applets) / sizeof(applets[0]); i++)
    if ((applets_linked & (1U << i)) &&
        call(LINUX_SYS_unlinkat, AT_FDCWD, (word)applets[i], 0, 0, 0) < 0)
      failed = 1;
  if (applets_created &&
      call(LINUX_SYS_unlinkat, AT_FDCWD, (word)APPLETS, AT_REMOVEDIR, 0, 0) < 0)
    failed = 1;
  return failed ? -1 : 0;
}

// Init reaps orphaned workers. An empty difference from the stable baseline
// proves every child is gone, including zombies still waiting to be reaped.
static int
drain(const int *before, int count, long child, int *raw, int kill_remaining)
{
  long started = monotonic_ms();
  if (started < 0) return -1;
  long limit = kill_remaining ? KILL_MS : GRACE_MS;
  int signaled[PID_SNAPSHOT_CAPACITY], signals = 0;
  for (;;) {
    if (child) {
      long rc = call(LINUX_SYS_wait4, child, (word)raw, WNOHANG, 0, 0);
      if (rc == child) child = 0;
      else if (rc != 0 && rc != -4) return -1;
    }
    int after[PID_SNAPSHOT_CAPACITY], n;
    if (process_snapshot(after, &n)) return -1;
    int remaining = 0;
    for (int i = 0; i < n; i++) {
      int known = 0;
      for (int j = 0; j < count; j++) if (after[i] == before[j]) known = 1;
      if (known) continue;
      remaining++;
      if (kill_remaining) {
        int already_signaled = 0;
        for (int j = 0; j < signals; j++) if (signaled[j] == after[i]) already_signaled = 1;
        if (already_signaled) continue;
        if (signals == PID_SNAPSHOT_CAPACITY) return -1;
        long rc = call(LINUX_SYS_kill, after[i], SIGKILL, 0, 0, 0);
        if (rc < 0 && rc != -3) return -1;
        signaled[signals++] = after[i];
      }
    }
    if (!remaining && !child) return 0;
    long now = monotonic_ms();
    if (now < 0 || now - started >= limit) return -1;
    pause_briefly();
  }
}

static long
wait_child(long child, int *status, long limit)
{
  long started = monotonic_ms();
  if (started < 0) return -1;
  for (;;) {
    long rc = call(LINUX_SYS_wait4, child, (word)status, WNOHANG, 0, 0);
    if (rc && rc != -4) return rc;
    long now = monotonic_ms();
    if (now < 0) return -1;
    if (now - started >= limit) return 0;
    pause_briefly();
  }
}

static void
report(const char *libc, int raw, int timeout, int drained, int recovered, int failed)
{
  char line[128];
  char *end = copy(copy(line, "linux-cyclictest: "), libc);
  end = number(copy(end, " shell-raw="), raw);
  end = number(copy(end, " timeout="), timeout);
  end = number(copy(end, " script-drained="), drained);
  end = number(copy(end, " recovered="), recovered);
  copy(number(copy(end, " cleanup="), failed), "\n");
  say(line);
}

void __attribute__((noreturn))
entry(word *stack)
{
  if (stack[0] != 2) finish(2);
  const char *libc = (const char *)stack[2];
  int musl = equal(libc, "musl");
  if (!musl && !equal(libc, "glibc")) finish(2);
  const char *busybox = musl ? "/musl/busybox" : "/glibc/busybox";
  const char *directory = musl ? "/musl" : "/glibc";

  int before[PID_SNAPSHOT_CAPACITY], count;
  int raw = -1, timeout = 0, drained = 0, recovered = 0;
  int safe_to_cleanup = 1;
  int failed = prepare(busybox, musl, &recovered) || process_snapshot(before, &count);
  if (!failed) {
    long child = call(LINUX_SYS_clone, SIGCHLD, 0, 0, 0, 0);
    if (!child) {
      if (call(LINUX_SYS_chdir, (word)directory, 0, 0, 0, 0) < 0) finish(126);
      char *argv[] = {"busybox", "sh", "./cyclictest_testcode.sh", 0};
      char *env[] = {musl ? "PATH=" APPLETS ":/musl/bin:/musl" : "PATH=" APPLETS ":/glibc/bin:/glibc",
                     musl ? "LD_LIBRARY_PATH=/musl/lib" : "LD_LIBRARY_PATH=/glibc/lib", "LC_ALL=C",
#if defined(__loongarch__)
                     musl ? "LD_PRELOAD=/linux-sched.so" : 0,
#endif
                     0};
      call(LINUX_SYS_execve, (word)busybox, (word)argv, (word)env, 0, 0);
      finish(127);
    }
    if (child < 0) failed = 1;
    else {
      long waited = wait_child(child, &raw, SCRIPT_MS);
      timeout = waited == 0;
      drained = waited == child && raw == 0 && !drain(before, count, 0, &raw, 0);
      if (!drained) {
        recovered = 1;
        // A timed-out shell may still depend on its descendants. Reap it
        // during the same bounded recovery window used to stop those tasks.
        long pending = waited == child ? 0 : child;
        safe_to_cleanup = !drain(before, count, pending, &raw, 1);
      }
    }
  }
  // Never unmount or remove workload paths while a descendant could use them.
  if (!safe_to_cleanup) {
    report(libc, raw, timeout, drained, recovered, 1);
    finish(2);
  }
  int cleanup_failed = cleanup(&recovered) != 0;
  report(libc, raw, timeout, drained, recovered, cleanup_failed);
  if (failed || cleanup_failed || raw == (126 << 8) || raw == (127 << 8)) finish(2);
  finish(raw || timeout || recovered ? 1 : 0);
}
