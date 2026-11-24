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

static long
now_ns(void)
{
  struct timespec now;
  long rc = call(LINUX_SYS_clock_gettime, 1, (word)&now, 0, 0);
  return rc < 0 ? rc : now.sec * 1000000000L + now.nsec;
}

static void
closefd(int fd)
{
  if (fd >= 0) call(LINUX_SYS_close, fd, 0, 0, 0);
}

// Only the copied diagnostic script changes. Original mode never calls here.
static int
replace_once(char *text, unsigned capacity, const char *old, const char *replacement)
{
  unsigned n = length(text), before = length(old), after = length(replacement);
  unsigned position = 0, matches = 0;
  for (unsigned i = 0; i + before <= n; i++) {
    unsigned j = 0;
    while (j < before && text[i + j] == old[j]) j++;
    if (j == before) { position = i; matches++; }
  }
  if (matches != 1 || n - before + after >= capacity) return -22;
  if (after > before) {
    for (unsigned i = n + 1; i > position + before; i--)
      text[i - 1 + after - before] = text[i - 1];
  } else {
    for (unsigned i = position + before; i <= n; i++)
      text[i - before + after] = text[i];
  }
  for (unsigned i = 0; i < after; i++) text[position + i] = replacement[i];
  return 0;
}

static int
ready_script(int musl, int owner, char *path, int *owned)
{
  char text[4096];
  const char *original = musl ? "/musl/iperf_testcode.sh" : "/glibc/iperf_testcode.sh";
  int fd = call(LINUX_SYS_openat, AT_FDCWD, (word)original, 0x80000, 0);
  if (fd < 0) return fd;
  unsigned used = 0;
  int rc = 0;
  for (;;) {
    long got = call(LINUX_SYS_read, fd, (word)(text + used), sizeof(text) - 1 - used, 0);
    if (got == -EINTR) continue;
    if (got < 0) { rc = got; break; }
    if (!got) break;
    used += got;
    if (used == sizeof(text) - 1) { rc = -7; break; }
  }
  closefd(fd);
  if (rc) return rc;
  text[used] = 0;
  rc = replace_once(text, sizeof(text), "$iperf -s -p $port -D\n",
                    "netbench_ready_seq=1 # foreground server is supervised\n");
  if (!rc) rc = replace_once(text, sizeof(text),
                            "    $iperf -c $host -p $port -t 2 -i 0 $args\n",
                            "    read -r netbench_ready || exit 125\n"
                            "    [ \"$netbench_ready\" = \"$netbench_ready_seq\" ] || exit 125\n"
                            "    netbench_ready_seq=$((netbench_ready_seq + 1))\n"
                            "    $iperf -c $host -p $port -t 2 -i 0 $args\n");
  if (!rc) rc = replace_once(text, sizeof(text), "GROUP START iperf-", "GROUP START iperf-ready-");
  if (!rc) rc = replace_once(text, sizeof(text), "GROUP END iperf-", "GROUP END iperf-ready-");
  if (rc) return rc;
  const char *prefix = "/tmp/netbench-ready-";
  unsigned n = length(prefix), digits = 0;
  for (unsigned i = 0; i < n; i++) path[i] = prefix[i];
  char reverse[16];
  unsigned id = owner;
  do { reverse[digits++] = '0' + id % 10; id /= 10; } while (id);
  while (digits) path[n++] = reverse[--digits];
  path[n++] = '.'; path[n++] = 's'; path[n++] = 'h'; path[n] = 0;
  fd = call(LINUX_SYS_openat, AT_FDCWD, (word)path, 0x800c1, 0600);
  if (fd < 0) return fd;  // O_EXCL: never overwrite a pre-existing file.
  *owned = 1;
  n = length(text);
  for (unsigned written = 0; written < n;) {
    long got = call(LINUX_SYS_write, fd, (word)(text + written), n - written, 0);
    if (got == -EINTR) continue;
    if (got <= 0) { rc = got ? got : -5; break; }
    written += got;
  }
  closefd(fd);
  return rc;
}

struct pollfd { int fd; short events, revents; };

// Keep bounded server evidence outside the client scenario blocks. Draining
// continues after this prefix is full, so diagnostics never back up the pipe.
static struct {
  char bytes[16384];
  unsigned used, total;
} server_log;

static void
capture_server(const char *bytes, unsigned n)
{
  server_log.total += n;
  for (unsigned i = 0; i < n && server_log.used < sizeof(server_log.bytes); i++)
    server_log.bytes[server_log.used++] = bytes[i];
}

static void
dump_server(void)
{
  const char *begin = "netbench: server-log-begin\n";
  const char *end = "\nnetbench: server-log-end\n";
  call(LINUX_SYS_write, 1, (word)begin, length(begin), 0);
  for (unsigned offset = 0; offset < server_log.used;) {
    long got = call(LINUX_SYS_write, 1, (word)(server_log.bytes + offset), server_log.used - offset, 0);
    if (got == -EINTR) continue;
    if (got <= 0) break;
    offset += got;
  }
  call(LINUX_SYS_write, 1, (word)end, length(end), 0);
  report("netbench: server_output_bytes=", server_log.total);
  report("netbench: server_output_truncated=", server_log.total > server_log.used);
}

static long
pipe_read(int fd, char *buffer, unsigned capacity, long wait_ns)
{
  struct timespec timeout = {wait_ns / 1000000000L, wait_ns % 1000000000L};
  struct pollfd item = {fd, 1, 0};
  long rc = call(LINUX_SYS_ppoll, (word)&item, 1, (word)&timeout, 0);
  if (rc <= 0) return rc ? rc : -11;
  if (item.revents & 0x20) return -9;
  return call(LINUX_SYS_read, fd, (word)buffer, capacity, 0);
}

static long
wait_ready(int fd, int server, long deadline)
{
  char bytes[256], line[128];
  unsigned used = 0, total = 0;
  for (;;) {
    int status;
    long exited = call(LINUX_SYS_wait4, server, (word)&status, WNOHANG, 0);
    if (exited == server || exited == -ECHILD) return -32;
    if (exited < 0 && exited != -EINTR) return exited;
    long now = now_ns();
    if (now < 0) return now;
    if (now >= deadline) return -110;
    long got = pipe_read(fd, bytes, sizeof(bytes), deadline - now);
    if (got == -EINTR || got == -11) continue;
    if (got <= 0) return got ? got : -32;
    capture_server(bytes, got);
    total += got;
    if (total > 1024) return -7;
    for (long i = 0; i < got; i++) {
      if (bytes[i] == '\n') {
        line[used] = 0;
        if (equal(line, "Server listening on 5001 (test #1)")) return 0;
        used = 0;
      } else {
        if (used == sizeof(line) - 1) return -7;
        line[used++] = bytes[i];
      }
    }
  }
}

static int
ready_token(int fd, int sequence)
{
  char token[2] = {'0' + sequence, '\n'};
  long rc;
  do { rc = call(LINUX_SYS_write, fd, (word)token, sizeof(token), 0); } while (rc == -EINTR);
  return rc == sizeof(token) ? 0 : rc < 0 ? rc : -5;
}

struct ready_lines { char line[160]; unsigned used; int overflow, next; };

static int
forward_ready(struct ready_lines *state, int fd, const char *bytes, unsigned count)
{
  for (unsigned i = 0; i < count; i++) {
    if (bytes[i] != '\n') {
      if (state->used < sizeof(state->line) - 1) state->line[state->used++] = bytes[i];
      else state->overflow = 1;
      continue;
    }
    state->line[state->used] = 0;
    const char *prefix = "Server listening on 5001 (test #";
    unsigned j = 0;
    while (prefix[j] && state->line[j] == prefix[j]) j++;
    if (!state->overflow && !prefix[j]) {
      char expected[] = "Server listening on 5001 (test #2)";
      expected[j] = '0' + state->next;
      if (state->next > 7 || !equal(state->line, expected)) return -71;
      if (state->next <= 6) {
        int rc = ready_token(fd, state->next);
        if (rc) return rc;
      }
      state->next++;
    }
    state->used = 0;
    state->overflow = 0;
  }
  return 0;
}

// Foreground startup and the copied script form a distinct diagnostic identity.
// No test readiness state or special connection behavior enters the kernel.
static void __attribute__((noreturn))
run_ready(int musl, int owner, int budget)
{
  char path[64] = {0};
  int owned = 0, pipefd[2] = {-1, -1}, gate[2] = {-1, -1}, result = 125;
  struct ready_lines lines;
  lines.used = 0; lines.overflow = 0; lines.next = 2;
  long server = -1, script = -1;
  char *env[] = {
    musl ? "PATH=/musl/bin:/musl" : "PATH=/glibc/bin:/glibc",
    musl ? "LD_LIBRARY_PATH=/musl/lib" : "LD_LIBRARY_PATH=/glibc/lib",
    "LC_ALL=C", 0
  };
  const char *identity = "netbench: identity=iperf-ready\n";
  call(LINUX_SYS_write, 1, (word)identity, length(identity), 0);
  long now = now_ns(), deadline = now + budget * 1000000000L;
  int startup = now < 0 ? now : ready_script(musl, owner, path, &owned);
  if (!startup) startup = call(LINUX_SYS_pipe2, (word)pipefd, 0x80000, 0, 0);
  if (!startup) {
    server = call(LINUX_SYS_clone, 17, 0, 0, 0);
    if (!server) {
      closefd(pipefd[0]);
      long rc = call(LINUX_SYS_chdir, (word)(musl ? "/musl" : "/glibc"), 0, 0, 0);
      if (rc < 0) finish(126);
      if (call(LINUX_SYS_dup3, pipefd[1], 1, 0, 0) < 0 ||
          call(LINUX_SYS_dup3, pipefd[1], 2, 0, 0) < 0) finish(126);
      closefd(pipefd[1]);
      char *program = musl ? "/musl/iperf3" : "/glibc/iperf3";
      char *args[] = {"iperf3", "-s", "-p", "5001", "--forceflush", 0};
      call(LINUX_SYS_execve, (word)program, (word)args, (word)env, 0);
      finish(127);
    }
    closefd(pipefd[1]); pipefd[1] = -1;
    if (server < 0) startup = server;
  }
  if (!startup) {
    now = now_ns();
    long ready_deadline = now + 3000000000L;
    if (ready_deadline > deadline) ready_deadline = deadline;
    startup = now < 0 ? now : wait_ready(pipefd[0], server, ready_deadline);
  }
  report("netbench: startup=", startup);
  if (startup) {
    if (startup == -110) report("netbench: timeout_phase=", 1);
    result = startup == -110 ? 124 : 125;
  } else {
    long rc = call(LINUX_SYS_pipe2, (word)gate, 0x80000, 0, 0);
    script = rc < 0 ? rc : call(LINUX_SYS_clone, 17, 0, 0, 0);
    if (!script) {
      closefd(pipefd[0]);
      closefd(gate[1]);
      if (gate[0] != 0 && call(LINUX_SYS_dup3, gate[0], 0, 0, 0) < 0) finish(126);
      if (gate[0] != 0) closefd(gate[0]);
      char *program = musl ? "/musl/busybox" : "/glibc/busybox";
      char *args[] = {"busybox", "ash", path, 0};
      if (call(LINUX_SYS_chdir, (word)(musl ? "/musl" : "/glibc"), 0, 0, 0) < 0)
        finish(126);
      call(LINUX_SYS_execve, (word)program, (word)args, (word)env, 0);
      finish(127);
    }
    if (script < 0) report("netbench: clone=", script);
    // At most six two-byte tokens fit even without a reader. Keep our read
    // reference until cleanup, so an early script exit cannot SIGPIPE us.
    if (script > 0 && ready_token(gate[1], 1)) script = -1;
    while (script > 0) {
      // Drain while monitoring both owned processes; never fill the pipe.
      char discard[256];
      long got = 0;
      for (int i = 0; i < 16; i++) {
        got = pipe_read(pipefd[0], discard, sizeof(discard), 0);
        if (got <= 0) break;
        capture_server(discard, got);
        int rc = forward_ready(&lines, gate[1], discard, got);
        if (rc) { report("netbench: ready_sequence_error=", rc); got = rc; break; }
      }
      int status;
      long exited = call(LINUX_SYS_wait4, server, (word)&status, WNOHANG, 0);
      if (exited == server || exited == -ECHILD || got == 0 ||
          (got < 0 && got != -11 && got != -EINTR)) {
        report("netbench: server_lost=", exited);
        break;
      }
      if (exited < 0 && exited != -EINTR) break;
      exited = call(LINUX_SYS_wait4, script, (word)&status, WNOHANG, 0);
      if (exited == script) {
        result = (status & 127) ? 128 + (status & 127) : (status >> 8) & 255;
        break;
      }
      if (exited < 0 && exited != -EINTR) break;
      now = now_ns();
      if (now < 0 || now >= deadline) {
        result = now < 0 ? 125 : 124;
        if (result == 124) report("netbench: timeout_phase=", 2);
        break;
      }
      pause_briefly();
    }
  }
  int cleanup = reap_workload(owner);
  closefd(pipefd[0]); closefd(pipefd[1]);
  closefd(gate[0]); closefd(gate[1]);
  report("netbench: server_ready_count=", startup ? 0 : lines.next - 1);
  dump_server();
  if (owned) {
    int rc = call(LINUX_SYS_unlinkat, AT_FDCWD, (word)path, 0, 0);
    report("netbench: private_script_removed=", rc);
    if (!cleanup) cleanup = rc;
  }
  if (!cleanup) cleanup = check_port(5001, 1);
  if (!cleanup) cleanup = check_port(5001, 2);
  report("netbench: child_exit=", result);
  report("netbench: cleanup=", cleanup);
  finish(cleanup ? 125 : result);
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
  int ready = equal(argv[2], "iperf-ready");
  if (equal(argv[2], "iperf") || ready) {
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
  if (ready) run_ready(musl, owner, budget);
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
