// Raw Linux syscall 137 regression. The separate syscall 133 probe is unchanged.
#include "syscall_arch.h"
#include "kernel/linux_signal.h"

typedef unsigned long word;
#define BIT(n) (1UL << ((n) - 1))
#define USR1 10
#define USR2 12
#define CANARY 0x6b9ad3e112345678UL

#if defined(__loongarch__)
__asm__(".text\n.global _start\n_start:\n move $a0, $sp\n b timedwait_entry\n");
#else
__asm__(".text\n.global _start\n_start:\n .option push\n .option norelax\n"
        " lla gp, __global_pointer$\n .option pop\n mv a0, sp\n tail timedwait_entry\n");
#endif

struct action24 { word handler, flags, mask; };
struct timespec64 { long sec, nsec; };
struct pollfd { int fd; short events, revents; };
struct user_info {
  int signo, error, code, padding, pid, uid, status, padding2;
  word utime, stime;
  unsigned char reserved[80];
};
_Static_assert(sizeof(struct user_info) == 128, "Linux siginfo size");
_Static_assert(__builtin_offsetof(struct user_info, pid) == 16 &&
               __builtin_offsetof(struct user_info, status) == 24 &&
               sizeof(struct timespec64) == 16, "Linux LP64 signal wire ABI");
static const struct timespec64 zero = {0, 0};

static long call(word nr, word x0, word x1, word x2, word x3, word x4, word x5)
{
  register word a0 asm(UREG("a0")) = x0, a1 asm(UREG("a1")) = x1;
  register word a2 asm(UREG("a2")) = x2, a3 asm(UREG("a3")) = x3;
  register word a4 asm(UREG("a4")) = x4, a5 asm(UREG("a5")) = x5;
  register word a7 asm(UREG("a7")) = nr;
  asm volatile(USER_SYSCALL : "+r"(a0) : "r"(a1), "r"(a2), "r"(a3),
               "r"(a4), "r"(a5), "r"(a7) : "memory");
  return a0;
}
static void print(const char *s)
{ word n = 0; while (s[n]) n++; call(64, 1, (word)s, n, 0, 0, 0); }
static void __attribute__((noreturn)) quit(int status)
{ call(94, status, 0, 0, 0, 0, 0); for (;;) {} }
static char *number(char *out, word value)
{
  char reverse[24]; int n = 0;
  do { reverse[n++] = '0' + value % 10; value /= 10; } while (value);
  while (n) *out++ = reverse[--n];
  *out = 0; return out;
}
static void check(int ok, int line)
{
  if (ok) return;
  char text[24]; number(text, line);
  print("linux_timedwaittest: FAIL line="); print(text); print("\n"); quit(1);
}
#define CHECK(x) check(!!(x), __LINE__)
static long pid(void) { return call(172, 0, 0, 0, 0, 0, 0); }
static long send(long target, int sig) { return call(129, target, sig, 0, 0, 0, 0); }
static long fork_child(void)
{ long child = call(220, 17, 0, 0, 0, 0, 0); CHECK(child >= 0); return child; }
static void install(int sig, word handler, word flags)
{
  struct action24 act = {handler, flags, 0};
  CHECK(call(134, sig, (word)&act, 0, 8, 0, 0) == 0);
}
static void mask_set(word mask)
{ CHECK(call(135, 2, (word)&mask, 0, 8, 0, 0) == 0); }
static word mask_get(void)
{ word mask = 0; CHECK(call(135, 0, 0, (word)&mask, 8, 0, 0) == 0); return mask; }
static word pending(void)
{ word mask = 0; CHECK(call(136, (word)&mask, 8, 0, 0, 0, 0) == 0); return mask; }
static long take(word set, struct user_info *info, const struct timespec64 *time)
{ return call(137, (word)&set, (word)info, (word)time, 8, 0, 0); }
static void close_fd(int fd) { CHECK(call(57, fd, 0, 0, 0, 0, 0) == 0); }
static void pipe_new(int fd[2]) { CHECK(call(59, (word)fd, 0, 0, 0, 0, 0) == 0); }
static void put_byte(int fd)
{ char byte = 'x'; CHECK(call(64, fd, (word)&byte, 1, 0, 0, 0) == 1); }
static void get_byte(int fd)
{ char byte = 0; CHECK(call(63, fd, (word)&byte, 1, 0, 0, 0) == 1 && byte == 'x'); }
static int wait_status(long child, int flags)
{
  int status = -1; long result;
  do { result = call(260, child, (word)&status, flags, 0, 0, 0); } while (result == -4);
  CHECK(result == child); return status;
}
static void delay(long ns)
{
  struct timespec64 req = {0, ns}, rem; long result;
  while ((result = call(101, (word)&req, (word)&rem, 0, 0, 0, 0)) == -4) req = rem;
  CHECK(result == 0);
}
static word now(void)
{
  struct timespec64 t;
  CHECK(call(113, 1, (word)&t, 0, 0, 0, 0) == 0);
  return (word)t.sec * 1000000000UL + t.nsec;
}
static void *mapping(word length)
{
  long p = call(222, 0, length, 3, 0x22, -1, 0);
  CHECK(p > 0); return (void *)p;
}
static void protect(void *p, int prot)
{ CHECK(call(226, (word)p, 4096, prot, 0, 0, 0) == 0); }
static void unmap(void *p, word length)
{ CHECK(call(215, (word)p, length, 0, 0, 0, 0) == 0); }
static void fill_info(struct user_info *info)
{ unsigned char *p = (void *)info; for (word i = 0; i < sizeof(*info); i++) p[i] = 0xa5; }
static void info_ok(struct user_info *info, int sig, long sender, int code, int status)
{
  CHECK(info->signo == sig && info->error == 0 && info->code == code);
  CHECK(info->pid == sender && info->uid == 0 && info->status == status);
  CHECK(info->padding == 0 && info->padding2 == 0);
  if (sig != 17 || code == 0) CHECK(info->utime == 0 && info->stime == 0);
  for (word i = 0; i < sizeof(info->reserved); i++) CHECK(info->reserved[i] == 0);
}
static volatile int caught, last_signal;
static volatile long caught_sender;
static void handler(int sig, struct user_info *info, void *context)
{
  CHECK(info && context && info->signo == sig && info->uid == 0);
  caught++; last_signal = sig; caught_sender = info->pid;
}

// Fresh proc reads prove the child is asleep in the tested call. After ready,
// it performs no blocking operation except syscall 137.
static char state(long child)
{
  char path[48], text[512]; const char *prefix = "/proc/";
  for (int i = 0; i < 6; i++) path[i] = prefix[i];
  char *end = number(path + 6, child); const char *suffix = "/stat";
  while ((*end++ = *suffix++)) {}
  long fd = call(56, -100, (word)path, 0, 0, 0, 0); CHECK(fd >= 0);
  long n = call(63, fd, (word)text, sizeof(text) - 1, 0, 0, 0);
  close_fd(fd); CHECK(n > 0 && n < (long)sizeof(text)); text[n] = 0;
  char *last = 0; for (char *s = text; *s; s++) if (*s == ')') last = s;
  CHECK(last && last[1] == ' ' && last[2] && last[3] == ' '); return last[2];
}
static void await_sleep(long child)
{
  for (int i = 0; i < 100; i++) {
    char current = state(child); CHECK(current == 'R' || current == 'S');
    if (current == 'S') return;
    delay(10000000);
  }
  CHECK(0);
}
static int completion(int fd, long ns)
{
  struct pollfd f = {fd, 1, 0}; struct timespec64 t = {0, ns};
  long result = call(73, (word)&f, 1, (word)&t, 0, 0, 0);
  CHECK(result == 0 || result == 1);
  if (!result) CHECK(f.revents == 0);
  else CHECK(f.revents & 1);
  return result;
}

static void errors(void)
{
  word target = BIT(USR1), original = target | BIT(64);
  mask_set(original); install(USR1, (word)handler, LINUX_SA_SIGINFO); caught = 0;
  CHECK(send(pid(), USR1) == 0 && pending() == target);
  const word sizes[] = {0, 1, 7, 9, 16, ~0UL};
  for (word i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++)
    CHECK(call(137, (word)&target, 0, (word)&zero, sizes[i], 0, 0) == -22);
  const word badptr[] = {0, 1, ~0UL, ~0UL - 3};
  for (word i = 0; i < sizeof(badptr) / sizeof(badptr[0]); i++)
    CHECK(call(137, badptr[i], 0, (word)&zero, 8, 0, 0) == -14);
  for (word i = 1; i < sizeof(badptr) / sizeof(badptr[0]); i++)
    CHECK(call(137, (word)&target, 0, badptr[i], 8, 0, 0) == -14);
  const struct timespec64 badtime[] = {{-1, 0}, {0, -1}, {0, 1000000000L}};
  for (word i = 0; i < sizeof(badtime) / sizeof(badtime[0]); i++)
    CHECK(take(target, 0, &badtime[i]) == -22);
  CHECK(take(target | BIT(32), 0, &zero) == -95);
  CHECK(take(target | BIT(64), 0, &zero) == -95);
  CHECK(pending() == target && mask_get() == original && caught == 0);

  unsigned char *pages = mapping(8192); unmap(pages + 4096, 4096);
  CHECK(call(137, (word)(pages + 4092), 0, (word)&zero, 8, 0, 0) == -14);
  CHECK(call(137, (word)&target, 0, (word)(pages + 4088), 8, 0, 0) == -14);
  CHECK(pending() == target);
  struct { word before; struct user_info info; word after; } guarded;
  guarded.before = guarded.after = CANARY; fill_info(&guarded.info);
  CHECK(take(target | BIT(9) | BIT(19), &guarded.info, &zero) == USR1);
  info_ok(&guarded.info, USR1, pid(), 0, 0);
  CHECK(guarded.before == CANARY && guarded.after == CANARY);
  CHECK(take(target, 0, &zero) == -11 && pending() == 0);
  CHECK(take(0, 0, &zero) == -11 && take(BIT(9) | BIT(19), 0, &zero) == -11);
  word outputs[] = {1, ~0UL, (word)(pages + 4096 - 64), (word)pages};
  for (word i = 0; i < sizeof(outputs) / sizeof(outputs[0]); i++) {
    if (i == 3) protect(pages, 1);
    CHECK(send(pid(), USR1) == 0);
    CHECK(call(137, (word)&target, outputs[i], (word)&zero, 8, 0, 0) == -14);
    CHECK(pending() == 0 && take(target, 0, &zero) == -11);
    CHECK(mask_get() == original && caught == 0);
  }
  unmap(pages, 8192); mask_set(0);
}

static void selection(void)
{
  const int ordered[] = {4, 5, 7, 8, 11, 31, 1, 2, USR1, USR2};
  word set = 0; for (word i = 0; i < sizeof(ordered) / sizeof(ordered[0]); i++) set |= BIT(ordered[i]);
  mask_set(set | BIT(64)); install(USR2, LINUX_SIG_IGN, 0); caught = 0;
  // Reverse arrival order must not affect next_signal's synchronous priority.
  for (int i = sizeof(ordered) / sizeof(ordered[0]) - 1; i >= 0; i--)
    CHECK(send(pid(), ordered[i]) == 0);
  long parent = pid(), child = fork_child();
  if (!child) { CHECK(send(parent, USR1) == 0); quit(0); }
  CHECK(wait_status(child, 0) == 0); // Duplicate USR1 retains its first sender.
  for (word i = 0; i < sizeof(ordered) / sizeof(ordered[0]); i++) {
    struct user_info info; fill_info(&info);
    CHECK(take(set, &info, &zero) == ordered[i]);
    info_ok(&info, ordered[i], parent, 0, 0);
    CHECK(mask_get() == (set | BIT(64)) && caught == 0);
  }
  CHECK(take(set, 0, &zero) == -11 && pending() == 0); mask_set(0);
  install(USR2, (word)handler, LINUX_SA_SIGINFO);
}

// blocked controls pre-entry retention; immediate deliberately races enqueue
// with registration. The unblocked/caught case sends only after observing S.
static void asynchronous(int blocked, int immediate, int ignored, int huge)
{
  int ready[2]; pipe_new(ready); long parent = pid(), child = fork_child();
  if (!child) {
    close_fd(ready[0]); caught = 0;
    word original = (blocked ? BIT(USR1) : 0) | BIT(64); mask_set(original);
    install(USR1, ignored ? LINUX_SIG_IGN : (word)handler, LINUX_SA_SIGINFO);
    struct user_info info; fill_info(&info);
    struct timespec64 longwait = {0x7fffffffffffffffL, 999999999};
    put_byte(ready[1]); close_fd(ready[1]);
    CHECK(take(BIT(USR1), &info, huge ? &longwait : 0) == USR1);
    info_ok(&info, USR1, parent, 0, 0);
    CHECK(caught == 0 && mask_get() == original && pending() == 0); quit(0);
  }
  close_fd(ready[1]); get_byte(ready[0]); close_fd(ready[0]);
  if (!immediate) await_sleep(child);
  CHECK(send(child, USR1) == 0 && wait_status(child, 0) == 0);
}

static void interrupted(int restart, int ignored_target)
{
  int ready[2], done[2]; pipe_new(ready); pipe_new(done);
  long parent = pid(), child = fork_child();
  if (!child) {
    close_fd(ready[0]); close_fd(done[0]); caught = 0;
    int target = ignored_target == 2 ? 17 : USR1;
    word original = ignored_target ? BIT(64) : BIT(USR1) | BIT(64);
    mask_set(original);
    install(target, ignored_target ? (ignored_target == 2 ? LINUX_SIG_DFL : LINUX_SIG_IGN) : (word)handler,
            LINUX_SA_SIGINFO);
    install(USR2, (word)handler, LINUX_SA_SIGINFO | (restart ? LINUX_SA_RESTART : 0));
    put_byte(ready[1]); close_fd(ready[1]);
    CHECK(take(BIT(target), 0, 0) == -4);
    CHECK(caught == 1 && last_signal == USR2 && caught_sender == parent);
    CHECK(mask_get() == original && pending() == 0);
    put_byte(done[1]); close_fd(done[1]); quit(0);
  }
  close_fd(ready[1]); close_fd(done[1]); get_byte(ready[0]); close_fd(ready[0]);
  await_sleep(child);
  if (ignored_target) {
    CHECK(send(child, ignored_target == 2 ? 17 : USR1) == 0);
    CHECK(completion(done[0], 50000000) == 0); await_sleep(child);
  }
  CHECK(send(child, USR2) == 0); get_byte(done[0]); close_fd(done[0]);
  CHECK(wait_status(child, 0) == 0);
}

static void timeouts(void)
{
  word original = BIT(USR1) | BIT(USR2) | BIT(64); mask_set(original);
  struct timespec64 shortwait = {0, 1}; word start = now();
  CHECK(take(BIT(USR1), 0, &shortwait) == -11 && now() > start);
  CHECK(shortwait.sec == 0 && shortwait.nsec == 1);
  int ready[2], done[2]; pipe_new(ready); pipe_new(done); long child = fork_child();
  if (!child) {
    close_fd(ready[0]); close_fd(done[0]);
    struct timespec64 req = {0, 500000000};
    put_byte(ready[1]); close_fd(ready[1]); word before = now();
    CHECK(take(BIT(USR1), 0, &req) == -11);
    word elapsed = now() - before;
    // The generous upper guard detects resetting the deadline on every wake.
    CHECK(elapsed >= 500000000UL && elapsed < 1500000000UL);
    CHECK(mask_get() == original && pending() == BIT(USR2));
    CHECK(take(BIT(USR2), 0, &zero) == USR2);
    char text[24]; number(text, elapsed);
    print("TIMEDWAIT elapsed_ns="); print(text); print(" requested_ns=500000000\n");
    put_byte(done[1]); close_fd(done[1]); quit(0);
  }
  close_fd(ready[1]); close_fd(done[1]); get_byte(ready[0]); close_fd(ready[0]);
  await_sleep(child); start = now(); int finished = 0;
  while (now() - start < 2000000000UL) {
    CHECK(send(child, USR2) == 0);
    if (completion(done[0], 50000000)) { finished = 1; break; }
  }
  CHECK(finished); get_byte(done[0]); close_fd(done[0]); CHECK(wait_status(child, 0) == 0);
  mask_set(0);
}

static void child_info(void)
{
  word original = BIT(17) | BIT(64); mask_set(original);
  install(17, (word)handler, LINUX_SA_SIGINFO); caught = 0;
  long child = fork_child(); if (!child) quit(37);
  struct user_info info; fill_info(&info); struct timespec64 limit = {2, 0};
  CHECK(take(BIT(17), &info, &limit) == 17);
  info_ok(&info, 17, child, LINUX_CLD_EXITED, 37);
  CHECK(caught == 0 && pending() == 0 && mask_get() == original);
  CHECK(wait_status(child, 0) == (37 << 8));
  CHECK(call(260, child, 0, 0, 0, 0, 0) == -10);
  install(17, LINUX_SIG_DFL, 0); mask_set(0);
}

static void stop_and_fatal(void)
{
  int ready[2], resumed[2]; pipe_new(ready); pipe_new(resumed); long child = fork_child();
  if (!child) {
    close_fd(ready[0]); close_fd(resumed[0]); mask_set(BIT(USR1));
    put_byte(ready[1]); close_fd(ready[1]);
    CHECK(take(BIT(USR1) | BIT(19), 0, 0) == -4);
    put_byte(resumed[1]); close_fd(resumed[1]);
    CHECK(take(BIT(USR1), 0, 0) == USR1); quit(0);
  }
  close_fd(ready[1]); close_fd(resumed[1]); get_byte(ready[0]); close_fd(ready[0]);
  await_sleep(child); CHECK(send(child, 19) == 0 && wait_status(child, 2) == 0x137f);
  CHECK(state(child) == 'T'); CHECK(send(child, 18) == 0 && wait_status(child, 8) == 0xffff);
  get_byte(resumed[0]); close_fd(resumed[0]); await_sleep(child);
  CHECK(send(child, USR1) == 0 && wait_status(child, 0) == 0);
  const int fatal[] = {15, 9};
  for (word i = 0; i < sizeof(fatal) / sizeof(fatal[0]); i++) {
    pipe_new(ready); child = fork_child();
    if (!child) {
      close_fd(ready[0]); mask_set(BIT(USR1)); install(15, LINUX_SIG_DFL, 0);
      put_byte(ready[1]); close_fd(ready[1]);
      take(BIT(USR1) | BIT(9) | BIT(19), 0, 0); quit(99);
    }
    close_fd(ready[1]); get_byte(ready[0]); close_fd(ready[0]); await_sleep(child);
    CHECK(send(child, fatal[i]) == 0 && wait_status(child, 0) == fatal[i]);
  }
}

void __attribute__((noreturn)) timedwait_entry(word *stack)
{
  CHECK(stack[0] == 1); word original = mask_get();
  int retained[2]; pipe_new(retained); put_byte(retained[1]);
  word *page = mapping(4096); page[0] = page[511] = CANARY;
  print("linux_timedwaittest: errors/selection\n"); errors(); selection();
  print("linux_timedwaittest: arrival/masks\n");
  for (int i = 0; i < 24; i++) asynchronous(1, 1, 0, 0);
  for (int i = 0; i < 4; i++) asynchronous(0, 0, 0, 0);
  asynchronous(1, 0, 1, 0); asynchronous(1, 0, 0, 1);
  print("linux_timedwaittest: interruption/timeout\n");
  interrupted(0, 0); interrupted(1, 0); interrupted(1, 1); interrupted(1, 2);
  timeouts(); child_info(); stop_and_fatal();
  CHECK(page[0] == CANARY && page[511] == CANARY); unmap(page, 4096);
  get_byte(retained[0]); close_fd(retained[0]); close_fd(retained[1]);
  CHECK(call(260, -1, 0, 0, 0, 0, 0) == -10);
  mask_set(original); CHECK(mask_get() == original && pending() == 0);
  print("linux_timedwaittest: PASS errors info selection race ignored interrupt timeout child stop fatal resources\n");
  quit(0);
}
