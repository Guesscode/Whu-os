#include "syscall_arch.h"

// A standard Linux-ABI parent runs the unchanged disk script in its own cwd.
// The top-level shell status is evidence only; the host validates every line.
typedef unsigned long word;
#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0, $sp\n b suite_entry\n");
#else
__asm__(".global _start\n_start:\n"
        " .option push\n .option norelax\n lla gp, __global_pointer$\n .option pop\n"
        " mv a0, sp\n tail suite_entry\n");
#endif

static long
call(word number, word x0, word x1, word x2, word x3, word x4)
{
  register word a0 asm(UREG("a0")) = x0, a1 asm(UREG("a1")) = x1;
  register word a2 asm(UREG("a2")) = x2, a3 asm(UREG("a3")) = x3;
  register word a4 asm(UREG("a4")) = x4, a7 asm(UREG("a7")) = number;
  asm volatile(USER_SYSCALL : "+r"(a0) : "r"(a1), "r"(a2), "r"(a3),
               "r"(a4), "r"(a7) : "memory");
  return a0;
}

static void
print(const char *s)
{
  word n = 0;
  while (s[n]) n++;
  while (n) {
    long wrote = call(64, 1, (word)s, n, 0, 0);
    if (wrote <= 0) return;
    s += wrote;
    n -= wrote;
  }
}

static int
equal(const char *a, const char *b)
{
  while (*a && *a == *b) { a++; b++; }
  return *a == *b;
}

static void __attribute__((noreturn))
finish(int code)
{
  call(94, code, 0, 0, 0, 0);
  for (;;) {}
}

static char *
copy(char *out, const char *s)
{
  while ((*out = *s++)) out++;
  return out;
}

static char *
decimal(char *out, word value)
{
  char reverse[24]; int n = 0;
  do { reverse[n++] = '0' + value % 10; value /= 10; } while (value);
  while (n) *out++ = reverse[--n];
  *out = 0;
  return out;
}

static long
wait_status(long child)
{
  int status = -1; long rc;
  do { rc = call(260, child, (word)&status, 0, 0, 0); } while (rc == -4);
  return rc == child ? status : -1;
}

static long
spawn(char *program, char *const *argv, char **env, int input, int output)
{
  long child = call(220, 17, 0, 0, 0, 0);
  if (!child) {
    if ((input >= 0 && call(24, input, 0, 0, 0, 0) < 0) ||
        (output >= 0 && call(24, output, 1, 0, 0, 0) < 0)) finish(126);
    call(221, (word)program, (word)argv, (word)env, 0, 0);
    finish(127);
  }
  return child;
}

static long
integer(const char **cursor)
{
  const char *s = *cursor; long value = 0;
  if (*s < '0' || *s > '9') return -1;
  while (*s >= '0' && *s <= '9') {
    if (value > (2147483647L - (*s - '0')) / 10) return -1;
    value = value * 10 + *s++ - '0';
  }
  *cursor = s;
  return value;
}

static long
read_file(const char *path, char *out, word size)
{
  long fd = call(56, -100, (word)path, 0x80000, 0, 0), used = 0, n;
  if (fd < 0) return fd;
  do {
    n = call(63, fd, (word)(out + used), size - used - 1, 0, 0);
    if (n > 0) used += n;
  } while ((n > 0 && (word)used < size - 1) || n == -4);
  long closed = call(57, fd, 0, 0, 0, 0);
  out[used] = 0;
  return n < 0 || (word)used == size - 1 || closed < 0 ? -1 : used;
}

// Keep this evidence separate from the official wrapper: its special handling
// of false does not reveal that original invocation's raw exit status.
static const char *
semantics(char *program, char *directory, char **env)
{
  static char *const false_argv[] = {"busybox", "false", 0};
  long child = spawn(program, false_argv, env, -1, -1);
  if (child < 0) return "false-clone";
  if (wait_status(child) != 0x100) return "false-wait";
  if (call(49, (word)directory, 0, 0, 0, 0) < 0) return "directory";

  char name[48], *suffix = decimal(copy(name, ".suite-"), call(172, 0, 0, 0, 0, 0));
  *suffix++ = '-';
  long made = -17;
  for (unsigned attempt = 0; attempt < 32 && made == -17; attempt++) {
    decimal(suffix, attempt);
    made = call(34, -100, (word)name, 0700, 0, 0);
  }
  if (made < 0) return "mkdir";
  const char *failure = 0;
  int entered = call(49, (word)name, 0, 0, 0, 0) == 0;
  int pipes[4] = {-1, -1, -1, -1};
  if (!entered) { failure = "cwd"; goto cleanup; }
  if (call(59, (word)pipes, 0x80000, 0, 0, 0) < 0 ||
      call(59, (word)(pipes + 2), 0x80000, 0, 0, 0) < 0) {
    failure = "pipe"; goto cleanup;
  }
  // $! is observed alive through a fresh proc open before releasing read.
  // Foreground sleep gives the shell chain time to run; it does not guarantee
  // the scheduling instant at which the background process has completed exec.
  static char *const argv[] = {"busybox", "sh", "-c",
    "echo first > lines && echo second >> lines && echo third >> lines || exit 21; "
    "sleep 5 & p=$!; echo $p; read go; r=$?; sleep 1; f=$?; "
    "kill -15 $p; k=$?; wait $p; w=$?; "
    "[ $r = 0 ] || exit 22; [ $f = 0 ] || exit 23; "
    "[ $k = 0 ] || exit 24; [ $w = 143 ] || exit 25; "
    "kill -0 $p 2>/dev/null && exit 26; exit 0", 0};
  child = spawn(program, argv, env, pipes[0], pipes[3]);
  if (child < 0) { failure = "clone"; goto cleanup; }
  call(57, pipes[0], 0, 0, 0, 0); pipes[0] = -1;
  call(57, pipes[3], 0, 0, 0, 0); pipes[3] = -1;
  // A shell startup failure can close its input before the handshake write.
  // Ignore SIGPIPE only in this parent, after fork, so cleanup still executes.
  struct { word handler, flags, mask; } ignored = {1, 0, 0};
  long ignore = call(134, 13, (word)&ignored, 0, 8, 0);
  if (ignore < 0) failure = "sigpipe";
  char line[24], path[48], text[512];
  copy(path, "/proc/");
  unsigned count = 0;
  while (count < sizeof(line) - 1) {
    long n = call(63, pipes[2], (word)(line + count), 1, 0, 0);
    if (n == -4) continue;
    if (n != 1) break;
    if (line[count++] == '\n') break;
  }
  line[count] = 0;
  const char *cursor = line;
  long background = integer(&cursor);
  if (background <= 0 || !equal(cursor, "\n")) failure = "pid-line";
  else {
    copy(decimal(path + 6, background), "/stat");
    if (read_file(path, text, sizeof(text)) <= 0) failure = "proc-open";
    else {
      cursor = text;
      if (integer(&cursor) != background) failure = "proc-pid";
      const char *close = 0;
      for (const char *p = cursor; *p; p++) if (*p == ')') close = p;
      if (!close || close[1] != ' ' || (close[2] != 'R' && close[2] != 'S') ||
          close[3] != ' ') failure = "proc-state";
      else { cursor = close + 4; if (integer(&cursor) != child) failure = "proc-ppid"; }
    }
  }
  // Even a failed observation must release the shell to kill/wait its child.
  if (ignore == 0 && call(64, pipes[1], (word)"go\n", 3, 0, 0) != 3 && !failure)
    failure = "ack";
  call(57, pipes[1], 0, 0, 0, 0); pipes[1] = -1;
  long status = wait_status(child);
  if (status) {
    static const char *const stages[] = {"append-shell", "shell-read", "sleep1",
                                        "kill15", "wait143", "shell-reap"};
    if (status >= 21 * 256 && status <= 26 * 256 && !(status & 255))
      failure = stages[(status >> 8) - 21];
    else if (!failure) failure = "shell-wait";
  }
  if (background > 0 && read_file(path, text, sizeof(text)) != -2 && !failure)
    failure = "proc-reap";
  if (call(260, -1, 0, 1, 0, 0) != -10 && !failure) failure = "parent-reap";
  if ((read_file("lines", text, sizeof(text)) != 19 ||
       !equal(text, "first\nsecond\nthird\n")) && !failure) failure = "append-bytes";

cleanup:
  for (unsigned i = 0; i < 4; i++)
    if (pipes[i] >= 0 && call(57, pipes[i], 0, 0, 0, 0) < 0 && !failure) failure = "close";
  if (entered) {
    long rc = call(35, -100, (word)"lines", 0, 0, 0);
    if (rc < 0 && rc != -2 && !failure) failure = "unlink";
    if (call(49, (word)directory, 0, 0, 0, 0) < 0) return "cleanup-cwd";
  }
  if (call(35, -100, (word)name, 0x200, 0, 0) < 0 && !failure) failure = "rmdir";
  return failure;
}

void __attribute__((noreturn))
suite_entry(word *stack)
{
  if (stack[0] != 2 || (!equal((char *)stack[2], "musl") &&
                        !equal((char *)stack[2], "glibc"))) {
    print("usage: linux_suite <musl|glibc>\n");
    finish(2);
  }
  int musl = equal((char *)stack[2], "musl");
  char *libc = musl ? "musl" : "glibc";
  char *directory = musl ? "/musl" : "/glibc";
  char *program = musl ? "/musl/busybox" : "/glibc/busybox";
  static char *const argv[] = {"busybox", "sh", "./busybox_testcode.sh", 0};
  char *env[] = {musl ? "PATH=/musl/bin:/musl" : "PATH=/glibc/bin:/glibc",
                 "LC_ALL=C", "TERM=vt100", 0};
  long child = call(220, 17, 0, 0, 0, 0);
  if (child < 0) {
    print("linux-suite: clone failed\n");
    finish(2);
  }
  if (!child) {
    if (call(49, (word)directory, 0, 0, 0, 0) < 0) {
      print("linux-suite: "); print(libc); print(" chdir failed\n");
      finish(126);
    }
    // The shell's unqualified commands need executable aliases in this libc's
    // PATH. These are ordinary symlinks to the original disk binary.
    long made = call(34,-100,(word)"bin",0755,0,0);
    if (made < 0 && made != -17) { print("linux-suite: bin mkdir failed\n"); finish(126); }
    const char *aliases[] = {"bin/ls", "bin/sleep"};
    for (unsigned i = 0; i < sizeof(aliases)/sizeof(aliases[0]); i++) {
      long rc = call(36,(word)program,-100,(word)aliases[i],0,0);
      if (rc == -17) {
        char target[128];
        long n = call(78,-100,(word)aliases[i],(word)target,sizeof(target)-1,0);
        if (n >= 0) { target[n] = 0; rc = equal(target,program) ? 0 : -17; }
      }
      if (rc < 0) { print("linux-suite: applet install failed\n"); finish(126); }
    }
    call(221, (word)program, (word)argv, (word)env, 0, 0);
    print("linux-suite: "); print(libc); print(" exec failed\n");
    finish(127);
  }
  long status = wait_status(child);
  if (status < 0) {
    print("linux-suite: wait failed\n");
    finish(2);
  }
  const char *failure = status == 0 ? semantics(program, directory, env) : 0;
  if (status == 0) {
    print("linux-suite: "); print(libc); print(" semantics ");
    if (failure) { print("fail stage="); print(failure); }
    else print("false=1 append=pass background=pass reap=pass");
    print("\n");
  }
  // Linux wait status: preserve signal termination as a conventional 128+sig.
  int code = (status & 0x7f) ? 128 + (status & 0x7f) : (status >> 8) & 255;
  char digits[24]; decimal(digits, code);
  print("linux-suite: "); print(libc); print(" exit=");
  print(digits);
  print("\n");
  finish(status == 0 && !failure ? 0 : 1);
}
