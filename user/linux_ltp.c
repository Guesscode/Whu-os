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
#define ENOENT 2
#define EIO 5
#define EACCES 13
#define EEXIST 17
#define ESRCH 3
#define EXDEV 18
#define ENOTDIR 20
#define ENOTEMPTY 39
#define ELOOP 40
#define ESTALE 116
#define O_DIRECTORY 0x10000
#define O_NOFOLLOW 0x20000
#define O_CLOEXEC 0x80000
#define AT_SYMLINK_NOFOLLOW 0x100
#define AT_REMOVEDIR 0x200
#define POLLIN 1

struct ltp_case {
  const char *words[9]; // runtest tag, executable, arguments, NULL
  int seconds;
  int test_volume;
  unsigned source;
};
#define LTP_DEFINE_CASES
#include "ltp_runtest.h"
#define CASE_COUNT (sizeof(ltp_cases) / sizeof(ltp_cases[0]))
_Static_assert(CASE_COUNT == LTP_SELECTION_COUNT, "LTP selection count");

#define SOURCE_COUNT (sizeof(ltp_runtest_files) / sizeof(ltp_runtest_files[0]))
static char manifests[SOURCE_COUNT][64 * 1024];
static char *commands[CASE_COUNT][9];
static unsigned order[CASE_COUNT];
static long reap_reserve_ms = 1000 * LTP_REAP_RESERVE_SECONDS;

struct dir_identity {
  word dev, ino;
  unsigned mode;
  unsigned char unused[108];
};
_Static_assert(sizeof(struct dir_identity) == 128, "Linux stat64");

struct cleanup {
  const struct dir_identity *identity;
  int progress[2];
  long group_deadline;
};

struct resource {
  const char *path;
  const char *target; // A null target denotes a supporting directory.
  int allow_existing_program;
  int owned;
  struct dir_identity identity;
};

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

static void
report(const char *stage, const char *target, long value)
{
  char line[384];
  char *p = copy(copy(copy(line, "linux-ltp: "), stage), " target=");
  p = copy(copy(p, target), " value=");
  if (value < 0) *p++ = '-';
  copy(number(p, value < 0 ? 0U - (unsigned)value : (unsigned)value), "\n");
  print(line);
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
load_source(unsigned source, unsigned *original, unsigned *followup)
{
  char *manifest = manifests[source];
  long fd = call(LINUX_SYS_openat, AT_FDCWD, (word)ltp_runtest_files[source], O_CLOEXEC, 0, 0);
  if (fd < 0) return -1;
  word bytes = 0;
  long n;
  do {
    n = call(LINUX_SYS_read, fd, (word)(manifest + bytes), sizeof(manifests[0]) - bytes, 0, 0);
    if (n > 0) bytes += n;
  } while (n == -EINTR || (n > 0 && bytes < sizeof(manifests[0])));
  long closed = call(LINUX_SYS_close, fd, 0, 0, 0, 0);
  if (n < 0 || closed < 0 || bytes == sizeof(manifests[0])) return -1;
  for (word i = 0; i < bytes; i++)
    if (!manifest[i]) return -1;
  manifest[bytes] = 0;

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
      if (ltp_cases[i].source != source || !equal(words[0], ltp_cases[i].words[0])) continue;
      if (commands[i][0] || count >= 9) return -1;
      unsigned j;
      for (j = 0; j < count; j++)
        if (!ltp_cases[i].words[j] || !equal(words[j], ltp_cases[i].words[j])) return -1;
      if (ltp_cases[i].words[j]) return -1;
      for (j = 1; j < count; j++) commands[i][j - 1] = words[j];
      if (i < LTP_ORIGINAL_COUNT) order[(*original)++] = i;
      else order[(*followup)++] = i;
      break;
    }
  }
  return 0;
}

static int
load_commands(void)
{
  unsigned original = 0, followup = LTP_ORIGINAL_COUNT;
  for (unsigned source = 0; source < SOURCE_COUNT; source++)
    if (load_source(source, &original, &followup) < 0) return -1;
  return original == LTP_ORIGINAL_COUNT && followup == CASE_COUNT ? 0 : -1;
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

static int remove_owned_tree(const char *path, const struct dir_identity *owned,
                             int progress);

static long
read_cleanup_progress(int fd)
{
  struct { int fd; short events, revents; } item = {fd, POLLIN, 0};
  struct timespec immediate = {0, 0};
  long ready = call(LINUX_SYS_ppoll, (word)&item, 1, (word)&immediate, 0, 0);
  if (ready <= 0) return ready == -EINTR ? 0 : ready;
  if (!(item.revents & POLLIN)) return 0;
  char updates[512];
  long n = call(LINUX_SYS_read, fd, (word)updates, sizeof(updates), 0, 0);
  return n == -EINTR ? 0 : n;
}

static void
kill_case_task(int pid)
{
  long rc = call(LINUX_SYS_kill, pid, SIGKILL, 0, 0, 0);
  if (rc < 0 && rc != -ESRCH) {
    char name[16];
    number(name, pid);
    report("kill", name, rc);
  }
}

// The submission VM runs one workload at a time. The contest parent and its
// watchdog predate the snapshot. Linux kill accepts positive PIDs only here.
static void
stop_new_processes(const int *baseline, int count, int direct_pid)
{
  int pids[PID_SNAPSHOT_CAPACITY], current;
  if (process_snapshot(pids, &current) < 0) return;
  for (int i = 0; i < current; i++) {
    if (pids[i] == direct_pid) continue;
    int known = 0;
    for (int j = 0; j < count; j++)
      if (pids[i] == baseline[j]) known = 1;
    if (!known) kill_case_task(pids[i]);
  }
}

static int
run_child(const char *program, char **argv, char **env, int seconds, const char *tag,
          struct cleanup *cleanup)
{
  int baseline[PID_SNAPSHOT_CAPACITY], count;
  long started = monotonic_ms();
  if (started < 0 || process_snapshot(baseline, &count) < 0) {
    report("baseline", program, -1);
    return -1;
  }

  long pid = call(LINUX_SYS_clone, SIGCHLD, 0, 0, 0, 0);
  if (!pid) {
    if (cleanup) {
      call(LINUX_SYS_close, cleanup->progress[0], 0, 0, 0, 0);
      finish(remove_owned_tree(program, cleanup->identity, cleanup->progress[1]) != 0);
    }
    long rc = call(LINUX_SYS_execve, (word)program, (word)argv, (word)env, 0, 0);
    report("execve", program, rc);
    finish(127);
  }
  if (pid < 0) {
    report("clone", program, pid);
    return -1;
  }

  int status = 0, reaped = 0, timed_out = 0;
  long rescue_started = -1;
  long deadline = started + 1000 * seconds;
  long hard_deadline = 0;
  if (cleanup) {
    call(LINUX_SYS_close, cleanup->progress[1], 0, 0, 0, 0);
    cleanup->progress[1] = -1;
    hard_deadline = started + 1000 * LTP_CLEANUP_MAX_SECONDS;
    if (hard_deadline > cleanup->group_deadline) hard_deadline = cleanup->group_deadline;
    if (deadline > hard_deadline) deadline = hard_deadline;
  }
  for (;;) {
    if (!reaped) {
      long rc = call(LINUX_SYS_wait4, pid, (word)&status, WNOHANG, 0, 0);
      if (rc < 0 && rc != -EINTR) {
        report("wait4", program, rc);
        return -1;
      }
      reaped = rc == pid;
    }
    if (reaped && !new_processes_closed(baseline, count)) {
      if (rescue_started >= 0) {
        long recovered = monotonic_ms();
        if (recovered < 0) return -1;
        long elapsed = recovered - rescue_started;
        reap_reserve_ms = elapsed < reap_reserve_ms ? reap_reserve_ms - elapsed : 0;
        report("reap-rescue-complete", program, elapsed);
      }
      return (status & 127) ? 128 + (status & 127) : (status >> 8) & 255;
    }

    long now = monotonic_ms();
    if (now < 0) return -1;
    if (cleanup && !timed_out && now < deadline) {
      // The sole writer reports completed deletions. Drain the pipe before
      // sleeping so even a deletion burst cannot leave the writer blocked.
      long progress = read_cleanup_progress(cleanup->progress[0]);
      if (progress > 0) deadline = now + 1000 * seconds;
      if (progress < 0) {
        report("cleanup-progress", program, progress);
        deadline = now;
      }
      if (deadline > hard_deadline) deadline = hard_deadline;
    }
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
    if (timed_out) {
      if (now >= deadline) {
        if (rescue_started >= 0 || !reap_reserve_ms) {
          report("reap-unconfirmed", program, pid);
          report("reap-direct-exited", program, reaped);
          return -1;
        }
        rescue_started = now;
        deadline = now + reap_reserve_ms;
        report("reap-rescue", program, reap_reserve_ms);
      }
      // A failed /proc observation must neither bypass the final proof nor
      // prevent the direct child from receiving SIGKILL.
      if (!reaped) kill_case_task(pid);
      stop_new_processes(baseline, count, pid);
    }
    pause_briefly();
  }
}

static int
mkdir_path(const char *path, int mode)
{
  long rc = call(LINUX_SYS_mkdirat, AT_FDCWD, (word)path, mode, 0, 0);
  return rc == 0 ? 1 : rc == -EEXIST ? 0 : -1;
}

static const char *
next_dirent(unsigned char *buffer, long bytes, long *offset)
{
  unsigned char *entry = buffer + *offset;
  if (bytes - *offset < 24) return 0;
  unsigned size = entry[16] | ((unsigned)entry[17] << 8);
  if (size < 24 || size % 8 || size > bytes - *offset) return 0;
  const char *name = (const char *)entry + 19;
  unsigned end = 19;
  while (end < size && entry[end]) {
    if (entry[end] == '/') return 0;
    end++;
  }
  if (end == 19 || end == size || end - 19 > 255) return 0;
  *offset += size;
  return name;
}

static long
stat_at(int fd, const char *name, struct dir_identity *identity)
{
  return call(LINUX_SYS_newfstatat, fd, (word)name, (word)identity,
              AT_SYMLINK_NOFOLLOW, 0);
}

static int
is_directory(const struct dir_identity *identity)
{
  return (identity->mode & 0170000) == 0040000;
}

static int
same_identity(const struct dir_identity *a, const struct dir_identity *b)
{
  return a->dev == b->dev && a->ino == b->ino;
}

static long
directory_identity(const char *path, struct dir_identity *identity)
{
  long rc = stat_at(AT_FDCWD, path, identity);
  if (rc == 0 && !is_directory(identity)) return -ENOTDIR;
  return rc;
}

static int
volume_empty(void)
{
  unsigned char buffer[512];
  long fd = call(LINUX_SYS_openat, AT_FDCWD, (word)"/tmp",
                 O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC, 0, 0);
  if (fd < 0) {
    report("volume-open", "/tmp", fd);
    return -1;
  }
  int failed = 0;
  while (!failed) {
    long n = call(LINUX_SYS_getdents64, fd, (word)buffer, sizeof(buffer), 0, 0);
    if (n == -EINTR) continue;
    if (n < 0 || n > (long)sizeof(buffer)) {
      report("volume-getdents", "/tmp", n);
      failed = 1;
      break;
    }
    if (!n) break;
    for (long offset = 0; offset < n;) {
      const char *name = next_dirent(buffer, n, &offset);
      if (!name || (!equal(name, ".") && !equal(name, "..") && !equal(name, "lost+found"))) {
        report("volume-entry", name ? name : "/tmp", name ? -ENOTEMPTY : -EIO);
        failed = 1;
        break;
      }
    }
  }
  long rc = call(LINUX_SYS_close, fd, 0, 0, 0, 0);
  if (rc < 0) {
    report("volume-close", "/tmp", rc);
    failed = 1;
  }
  return failed ? -1 : 0;
}

// Like the native file fixture's remove_tree, walk entries relative to an
// open directory and lstat before recursing. A p3 lease must never cross a
// symlink or remove a mounted subtree from another device.
static long
remove_entry(int parent, const char *name, int flags, int progress)
{
  long rc = call(LINUX_SYS_unlinkat, parent, (word)name, flags, 0, 0);
  if (rc) return rc;
  do {
    rc = call(LINUX_SYS_write, progress, (word)"R", 1, 0, 0);
  } while (rc == -EINTR);
  return rc == 1 ? 0 : -EIO;
}

static long
remove_tree(int parent, const char *name, const struct dir_identity *identity,
            unsigned depth, int progress)
{
  // WHU-OS resolves absolute paths within MAXPATH. Each descent consumes
  // at least one slash and one name byte, so this also bounds stack use.
  if (depth >= MAXPATH / 2) return -ELOOP;
  if (!is_directory(identity))
    return remove_entry(parent, name, 0, progress);
  long fd = call(LINUX_SYS_openat, parent, (word)name,
                 O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC, 0, 0);
  if (fd < 0) return fd;

  struct dir_identity opened;
  long rc = call(LINUX_SYS_fstat, fd, (word)&opened, 0, 0, 0);
  if (!rc && !same_identity(identity, &opened)) rc = -ESTALE;
  while (!rc) {
    unsigned char buffer[512];
    long n = call(LINUX_SYS_getdents64, fd, (word)buffer, sizeof(buffer), 0, 0);
    if (n == -EINTR) continue;
    if (n < 0 || n > (long)sizeof(buffer)) { rc = n < 0 ? n : -EIO; break; }
    if (!n) break;
    for (long offset = 0; offset < n;) {
      const char *child = next_dirent(buffer, n, &offset);
      if (!child) { rc = -EIO; break; }
      if (equal(child, ".") || equal(child, "..")) continue;
      struct dir_identity found;
      rc = stat_at(fd, child, &found);
      if (rc == -ENOENT) {
        rc = 0;
        continue;
      }
      if (!rc && identity->dev != found.dev) rc = -EXDEV;
      if (!rc) rc = remove_tree(fd, child, &found, depth + 1, progress);
      if (rc) {
        report("cleanup-entry", child, rc);
        break;
      }
    }
  }
  long closed = call(LINUX_SYS_close, fd, 0, 0, 0, 0);
  if (rc) return rc;
  if (closed) return closed;
  return remove_entry(parent, name, AT_REMOVEDIR, progress);
}

static int
remove_owned_tree(const char *path, const struct dir_identity *owned, int progress)
{
  struct dir_identity current;
  long rc = directory_identity(path, &current);
  if (rc == 0 && !same_identity(owned, &current)) rc = -ESTALE;
  if (!rc) rc = remove_tree(AT_FDCWD, path, owned, 0, progress);
  if (rc) report("cleanup-tree", path, rc);
  return rc != 0;
}

#if defined(LTP_AUX_P4)
static int
release_test_volume(const char *tmpdir)
{
  static const char device[] = "/dev/vda4 ";
  long fd = call(LINUX_SYS_openat, AT_FDCWD, (word)"/proc/mounts", O_CLOEXEC, 0, 0);
  if (fd < 0) return fd;
  char mounts[4096];
  long used = 0;
  while (used < (long)sizeof(mounts) - 1) {
    long got = call(LINUX_SYS_read, fd, (word)(mounts + used), sizeof(mounts) - 1 - used, 0, 0);
    if (got == -EINTR) continue;
    if (got < 0) { used = got; break; }
    if (!got) break;
    if (got > (long)sizeof(mounts) - 1 - used) { used = -EIO; break; }
    used += got;
  }
  call(LINUX_SYS_close, fd, 0, 0, 0, 0);
  if (used < 0) return used;
  if (used == sizeof(mounts) - 1) return -EIO;
  mounts[used] = '\0';
  for (char *line = mounts; *line;) {
    char *next = line;
    while (*next && *next != '\n') next++;
    char *target = line;
    const char *name = device;
    while (*name && *target == *name) { target++; name++; }
    if (!*name) {
      char *end = target;
      while (end < next && *end != ' ') end++;
      const char *root = tmpdir;
      char *child = target;
      while (*root && *child == *root) { root++; child++; }
      if (end == next || *root || *child != '/' || child + 1 >= end) return -EXDEV;
      *end = '\0';
      return call(LINUX_SYS_umount2, (word)target, 0, 0, 0, 0);
    }
    line = *next ? next + 1 : next;
  }
  return 0;
}
#endif

static int
release_tmp(const struct dir_identity *owned_mountpoint)
{
  long rc = call(LINUX_SYS_umount2, (word)"/tmp", 0, 0, 0, 0);
  if (rc < 0) {
    report("umount", "/tmp", rc);
    return -1;
  }
  if (!owned_mountpoint) return 0;
  struct dir_identity current;
  rc = directory_identity("/tmp", &current);
  if (!rc && !same_identity(owned_mountpoint, &current)) rc = -ESTALE;
  if (rc) {
    report("mountpoint-identity", "/tmp", rc);
    return -1;
  }
  rc = call(LINUX_SYS_unlinkat, AT_FDCWD, (word)"/tmp", AT_REMOVEDIR, 0, 0);
  if (rc) {
    report("mountpoint-remove", "/tmp", rc);
    return -1;
  }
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

static long
resource_identity(const struct resource *resource, struct dir_identity *identity)
{
  if (!resource->target) return directory_identity(resource->path, identity);
  long rc = stat_at(AT_FDCWD, resource->path, identity);
  if (rc) return rc;
  if ((identity->mode & 0170000) != 0120000) return -EEXIST;
  char target[MAXPATH];
  long n = call(LINUX_SYS_readlinkat, AT_FDCWD, (word)resource->path, (word)target,
                sizeof(target) - 1, 0);
  if (n < 0) return n;
  if (n >= (long)sizeof(target) - 1) return -ESTALE;
  target[n] = 0;
  return equal(target, resource->target) ? 0 : -ESTALE;
}

static int
prepare_resources(struct resource *resources, int count)
{
  for (int i = 0; i < count; i++) {
    struct resource *resource = &resources[i];
    long made;
    if (resource->target) {
      struct dir_identity source;
      long rc = stat_at(AT_FDCWD, resource->target, &source);
      if (!rc && (source.mode & 0170000) != 0100000) rc = -EACCES;
      if (rc) {
        report("resource-target", resource->target, rc);
        return -1;
      }
      made = call(LINUX_SYS_symlinkat, (word)resource->target, AT_FDCWD,
                  (word)resource->path, 0, 0);
    } else {
      made = call(LINUX_SYS_mkdirat, AT_FDCWD, (word)resource->path, 0755, 0, 0);
    }
    if (made == -EEXIST && resource->allow_existing_program) {
      struct dir_identity program;
      long rc = call(LINUX_SYS_newfstatat, AT_FDCWD, (word)resource->path,
                     (word)&program, 0, 0);
      if (!rc && (program.mode & 0170000) == 0100000 && (program.mode & 0111))
        continue;
    }
    long rc = made && made != -EEXIST ? made : resource_identity(resource, &resource->identity);
    if (rc) {
      report("resource-setup", resource->path, rc);
      return -1;
    }
    resource->owned = made == 0;
  }
  return 0;
}

static int
release_resources(struct resource *resources, int count)
{
  int failed = 0;
  while (count) {
    struct resource *resource = &resources[--count];
    if (!resource->owned) continue;
    struct dir_identity current;
    long rc = resource_identity(resource, &current);
    if (!rc && !same_identity(&resource->identity, &current)) rc = -ESTALE;
    if (!rc)
      rc = call(LINUX_SYS_unlinkat, AT_FDCWD, (word)resource->path,
                resource->target ? 0 : AT_REMOVEDIR, 0, 0);
    if (rc) {
      report("resource-remove", resource->path, rc);
      failed = 1;
    } else {
      resource->owned = 0;
    }
  }
  return failed ? -1 : 0;
}

void __attribute__((noreturn))
ltp_entry(word *stack)
{
  long started = monotonic_ms();
  if (started < 0) finish(2);
  if (stack[0] != 2) finish(2);
  const char *libc = (char *)stack[2];
  int musl = equal(libc, "musl");
  if (!musl && !equal(libc, "glibc")) finish(2);
  const char *directory = musl ? "/musl" : "/glibc";
  if (call(LINUX_SYS_chdir, (word)directory, 0, 0, 0, 0) < 0 || load_commands() < 0) {
    print("linux-ltp: runtest file missing or selected command differs\n");
    finish(2);
  }
  if ((musl && prepare_musl()) || mkdir_path("/dev/shm", 01777) < 0) {
    print("linux-ltp: environment setup failed\n");
    finish(2);
  }

  // Use the matching official BusyBox for applets invoked by absolute path.
  // Companion glibc executables copied into p3 use the interpreter and libc
  // paths encoded by their original links and executable headers.
  const char *busybox = musl ? "/musl/busybox" : "/glibc/busybox";
  static const char library[] = "/glibc/lib/libc.so.6";
  enum {
    CAT_RESOURCE = 1, SHELL_RESOURCE, COPY_RESOURCE, ZCAT_RESOURCE, TRUE_RESOURCE,
#if defined(LTP_AUX_P4)
    MKFS_RESOURCE, MKFS_EXT4_RESOURCE,
#endif
    APPLET_RESOURCE_COUNT
  };
  static struct resource resources[] = {
    { .path = "/bin" },
    [CAT_RESOURCE] = { .path = "/bin/cat", .allow_existing_program = 1 },
    [SHELL_RESOURCE] = { .path = "/bin/sh" },
    [COPY_RESOURCE] = { .path = "/bin/cp" },
    [ZCAT_RESOURCE] = { .path = "/bin/zcat", .allow_existing_program = 1 },
    [TRUE_RESOURCE] = { .path = "/bin/true", .allow_existing_program = 1 },
#if defined(LTP_AUX_P4)
    [MKFS_RESOURCE] = { .path = "/bin/mkfs.ext2", .target = "/mkfs.ext2" },
    [MKFS_EXT4_RESOURCE] = { .path = "/bin/mkfs.ext4", .target = "/mkfs.ext4" },
#endif
#if defined(__loongarch__)
    { .path = "/usr" },
    { .path = "/usr/lib64" },
    { .path = "/usr/lib64/libc.so.6", .target = library },
#if defined(PLATFORM_SUBMISSION)
    { .path = "/usr/lib64/libgcc_s.so.1", .target = "/libgcc_s.so.1" },
#endif
    { .path = "/lib64" },
    { .path = "/lib64/ld-linux-loongarch-lp64d.so.1",
      .target = "/glibc/lib/ld-linux-loongarch-lp64d.so.1" },
#else
    { .path = "/lib" },
    { .path = "/lib/libc.so.6", .target = library },
#if defined(PLATFORM_SUBMISSION)
    { .path = "/lib/libgcc_s.so.1", .target = "/libgcc_s.so.1" },
#endif
    { .path = "/lib/ld-linux-riscv64-lp64d.so.1",
      .target = "/glibc/lib/ld-linux-riscv64-lp64d.so.1" },
#endif
  };
  resources[CAT_RESOURCE].target = busybox;
  resources[SHELL_RESOURCE].target = busybox;
  resources[COPY_RESOURCE].target = busybox;
  resources[ZCAT_RESOURCE].target = busybox;
  resources[TRUE_RESOURCE].target = busybox;
  int resource_count = musl ? APPLET_RESOURCE_COUNT : sizeof(resources) / sizeof(resources[0]);
  if (prepare_resources(resources, resource_count)) {
    release_resources(resources, resource_count);
    finish(2);
  }

  int made_tmp = mkdir_path("/tmp", 01777);
  struct dir_identity mountpoint;
  long mount_result = made_tmp < 0 ? made_tmp : directory_identity("/tmp", &mountpoint);
  if (!mount_result)
    mount_result = call(LINUX_SYS_mount, (word)"/dev/vda3", (word)"/tmp", (word)"ext4", 0, 0);
  if (mount_result < 0) {
    report("mount", "/tmp", mount_result);
    release_resources(resources, resource_count);
    finish(2);
  }
  const struct dir_identity *owned_mountpoint = made_tmp ? &mountpoint : 0;

  char tmpdir_env[64];
  char *tmpdir = copy(tmpdir_env, "TMPDIR=");
  long pid = call(LINUX_SYS_getpid, 0, 0, 0, 0, 0);
  number(copy(tmpdir, "/tmp/whu-ltp-"), (unsigned)pid);
  struct dir_identity owned;
  // Original LTP programs control access to their own subdirectories. This
  // parent must remain searchable after a program switches away from root.
  if (pid <= 0 || volume_empty() || mkdir_path(tmpdir, 0711) != 1 ||
      directory_identity(tmpdir, &owned)) {
    release_tmp(owned_mountpoint);
    release_resources(resources, resource_count);
    print("linux-ltp: private TMPDIR setup failed\n");
    finish(2);
  }

  char *env[] = {
    musl ? "PATH=/musl/ltp/testcases/bin:/musl/bin:/musl:/bin"
         : "PATH=/glibc/ltp/testcases/bin:/glibc/bin:/glibc:/bin",
    musl ? "LD_LIBRARY_PATH=/musl/lib" : "LD_LIBRARY_PATH=/glibc/lib",
    musl ? "LTPROOT=/musl/ltp" : "LTPROOT=/glibc/ltp",
    tmpdir_env, "LC_ALL=C", "TERM=vt100",
    0, 0, 0, 0, 0
  };
  unsigned fixture_env = 0;
  while (env[fixture_env]) fixture_env++;
#if defined(__loongarch__)
  if (musl) env[fixture_env++] = "LD_PRELOAD=/linux-sched.so";
#endif
  char line[128];
  int rotation_failed = 0, budget_exhausted = 0;
#if defined(PLATFORM_SUBMISSION)
  char *info = copy(copy(copy(line, "linux-ltp: "), libc), " cases=");
  copy(number(info, CASE_COUNT), " selection=" LTP_SELECTION_SHA256 "\n");
  print(line);
#endif
  copy(copy(copy(line, "#### OS COMP TEST GROUP START ltp-"), libc), " ####\n");
  print(line);
  for (unsigned position = 0; position < CASE_COUNT; position++) {
    // Preserve every original case and its watchdog. Admit the complete
    // follow-up batch only when it fits alongside cleanup and reap reserves.
    if (position == LTP_ORIGINAL_COUNT) {
      long now = monotonic_ms();
      long latest = started + 1000L * LTP_FOLLOWUP_LATEST_START;
      if (now < started || now >= latest) {
        print("linux-ltp: insufficient time for complete follow-up batch\n");
        budget_exhausted = 1;
        break;
      }
    }
    unsigned i = order[position];
    const char *tag = ltp_cases[i].words[0];
    copy(copy(copy(line, "RUN LTP CASE "), tag), "\n");
    print(line);
    char program[128];
    copy(copy(copy(program, directory), "/ltp/testcases/bin/"), commands[i][0]);
#if defined(LTP_AUX_P4)
    int test_volume = ltp_cases[i].test_volume;
    env[fixture_env] = test_volume ? "LTP_DEV=/dev/vda4" : 0;
    env[fixture_env + 1] = test_volume == 2 ? "LTP_SINGLE_FS_TYPE=ext4" :
                           test_volume ? "LTP_SINGLE_FS_TYPE=ext2" : 0;
    env[fixture_env + 2] = test_volume == 2 ? "LTP_DEV_FS_TYPE=ext4" : 0;
#endif
    int code = run_child(program, commands[i], env, ltp_cases[i].seconds, tag, 0);
    if (code < 0) {
      print("linux-ltp: could not verify process cleanup\n");
      finish(2);
    }
    copy(number(copy(copy(copy(line, "FAIL LTP CASE "), tag), " : "), code), "\n");
    print(line);
#if defined(LTP_AUX_P4)
    if (test_volume) {
      int unmounted = release_test_volume(tmpdir);
      if (unmounted) {
        report("test-volume-umount", tmpdir, unmounted);
        rotation_failed = 1;
        break;
      }
    }
#endif
  }
  // Every workload has closed. Reuse the same reap contract for cleanup, and
  // keep cleanup independent of the loader that launches workload programs.
  int resources_failed = release_resources(resources, resource_count);
  struct cleanup cleanup = {
    .identity = &owned,
    // Leave the existing reap windows and time to unmount before contest's
    // group watchdog. Progress can only consume time left by the cases.
    .group_deadline = started + 1000 * (LTP_GROUP_SECONDS - LTP_REAP_SECONDS -
                                       LTP_REAP_RESERVE_SECONDS - 1),
  };
  long pipe_result = call(LINUX_SYS_pipe2, (word)cleanup.progress, O_CLOEXEC, 0, 0, 0);
  if (pipe_result < 0) {
    report("cleanup-pipe", tmpdir, pipe_result);
    release_tmp(owned_mountpoint);
    finish(2);
  }
  int removed = run_child(tmpdir, 0, 0, LTP_CLEANUP_SECONDS, 0, &cleanup);
  call(LINUX_SYS_close, cleanup.progress[0], 0, 0, 0, 0);
  if (cleanup.progress[1] >= 0)
    call(LINUX_SYS_close, cleanup.progress[1], 0, 0, 0, 0);
  if (removed < 0) {
    print("linux-ltp: could not verify TMPDIR cleanup process\n");
    finish(2);
  }
  if (removed) report("cleanup-child-exit", tmpdir, removed);
  int empty = volume_empty() == 0;
  if (release_tmp(owned_mountpoint) || removed || !empty) {
    print("linux-ltp: /tmp cleanup failed\n");
    finish(2);
  }
  if (resources_failed || rotation_failed || budget_exhausted) finish(2);
  copy(copy(copy(line, "#### OS COMP TEST GROUP END ltp-"), libc), " ####\n");
  print(line);
  finish(0);
}
