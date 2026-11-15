// Raw Linux sleep ABI regression; measured time comes from the guest clocks.
#include "syscall_arch.h"
typedef unsigned long word;
struct timespec64 { long sec, nsec; };
_Static_assert(sizeof(struct timespec64) == 16, "Linux timespec64");

#if defined(__loongarch__)
__asm__(".text\n.global _start\n_start:\n b clock_entry\n");
#else
__asm__(".text\n.global _start\n_start:\n.option push\n.option norelax\n"
        "lla gp,__global_pointer$\n.option pop\ntail clock_entry\n");
#endif

static long
call(word nr, word x0, word x1, word x2, word x3, word x4, word x5)
{
  register word a0 asm(UREG("a0")) = x0, a1 asm(UREG("a1")) = x1;
  register word a2 asm(UREG("a2")) = x2, a3 asm(UREG("a3")) = x3;
  register word a4 asm(UREG("a4")) = x4, a5 asm(UREG("a5")) = x5;
  register word a7 asm(UREG("a7")) = nr;
  asm volatile(USER_SYSCALL : "+r"(a0) : "r"(a1), "r"(a2), "r"(a3),
               "r"(a4), "r"(a5), "r"(a7) : "memory");
  return a0;
}

void *memset(void *p, int value, word n)
{
  volatile unsigned char *bytes = p;
  while (n--) *bytes++ = value;
  return p;
}
static void print(const char *s)
{
  word n = 0;
  while (s[n]) n++;
  while (n) {
    long sent = call(64, 1, (word)s, n, 0, 0, 0);
    if (sent <= 0) return;
    s += sent; n -= sent;
  }
}
static void number(word n)
{
  char buf[24]; int i = 0;
  do { buf[i++] = '0' + n % 10; n /= 10; } while (n);
  while (i) { char digit[2] = {buf[--i], 0}; print(digit); }
}
static void __attribute__((noreturn)) finish(int status)
{
  call(94, status, 0, 0, 0, 0, 0);
  for (;;) {}
}
static void check(int ok, int line)
{
  if (ok) return;
  print("linux_clocktest: FAIL line="); number(line); print("\n"); finish(1);
}
#define CHECK(x) check(!!(x), __LINE__)

static struct timespec64 now(int clock)
{
  struct timespec64 t;
  CHECK(call(113, clock, (word)&t, 0, 0, 0, 0) == 0);
  CHECK(t.sec >= 0 && t.nsec >= 0 && t.nsec < 1000000000L);
  return t;
}
static word monotonic(void)
{
  struct timespec64 t = now(1);
  return (word)t.sec * 1000000000UL + t.nsec;
}
static struct timespec64 later(struct timespec64 t, long ns)
{
  t.nsec += ns;
  if (t.nsec >= 1000000000L) { t.sec++; t.nsec -= 1000000000L; }
  return t;
}
static int reached(struct timespec64 t, struct timespec64 deadline)
{
  return t.sec > deadline.sec || (t.sec == deadline.sec && t.nsec >= deadline.nsec);
}
static long sleep_call(int kind, int flags, const struct timespec64 *req,
                       struct timespec64 *rem)
{
  if (kind < 0) return call(101, (word)req, (word)rem, 0, 0, 0, 0);
  return call(115, kind, flags, (word)req, (word)rem, 0, 0);
}

static void errors(void)
{
  struct timespec64 before = now(0), coarse = now(5), after = now(0);
  CHECK(reached(coarse, before) && reached(after, coarse));
  CHECK(call(113, 5, ~0UL, 0, 0, 0, 0) == -14);
  const struct timespec64 zero = {0, 0};
  CHECK(sleep_call(5, 0, &zero, 0) == -22);
  CHECK(sleep_call(5, 1, &zero, 0) == -22);
  const struct timespec64 bad[] = {{-1, 0}, {0, -1}, {0, 1000000000L}};
  for (int kind = -1; kind <= 1; kind++) {
    CHECK(sleep_call(kind, 0, (void *)~0UL, 0) == -14);
    for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
      CHECK(sleep_call(kind, 0, &bad[i], 0) == -22);
    // Successful/zero waits never inspect the remaining-time pointer.
    CHECK(sleep_call(kind, 0, &zero, (void *)~0UL) == 0);
  }
  const int unsupported[] = {-1, 2, 3, 4, 7, 11, 12345};
  for (unsigned i = 0; i < sizeof(unsupported) / sizeof(unsupported[0]); i++)
    CHECK(call(115, unsupported[i], 0, (word)&zero, 0, 0, 0) == -22);
  CHECK(sleep_call(0, 2, &zero, 0) == -22);
  CHECK(sleep_call(1, 3, &zero, 0) == -22);
  CHECK(sleep_call(1, -1, &zero, 0) == -22);
  for (int clock = 0; clock <= 1; clock++) {
    CHECK(sleep_call(clock, 1, &zero, (void *)~0UL) == 0);
    CHECK(sleep_call(clock, 1, &bad[0], 0) == -22);
    struct timespec64 deadline = later(now(clock), 100000000L);
    struct timespec64 guard = {-77, -88};
    CHECK(sleep_call(clock, 1, &deadline, &guard) == 0);
    CHECK(reached(now(clock), deadline) && guard.sec == -77 && guard.nsec == -88);
  }
}

static void phases(void)
{
  const word phase[] = {10000000, 50000000, 90000000, 95000000, 90000000};
  for (int kind = -1; kind <= 1; kind++) {
    for (unsigned i = 0; i < sizeof(phase) / sizeof(phase[0]); i++) {
      struct timespec64 align = {0, 1}, req = {0, 100000000}, rem = {-77, -88};
      CHECK(sleep_call(-1, 0, &align, 0) == 0);
      word edge = monotonic();
      while (monotonic() - edge < phase[i]) {}
      word before = monotonic();
      CHECK(sleep_call(kind, 0, &req, &rem) == 0);
      word elapsed = monotonic() - before;
      CHECK(elapsed >= 100000000UL && rem.sec == -77 && rem.nsec == -88);
      print("CLOCKPHASE syscall="); number(kind < 0 ? 101 : 115);
      print(" clock="); number(kind < 0 ? 1 : kind);
      print(" sample="); number(i);
      print(" requested_ns=100000000 elapsed_ns="); number(elapsed); print("\n");
    }
  }
}

static volatile int delivered;
static void handler(int signal) { if (signal == 10) delivered++; }

static void interrupted(int kind, int absolute, int bad_rem, int long_duration)
{
  int gate[2];
  CHECK(call(59, (word)gate, 0, 0, 0, 0, 0) == 0);
  long parent = call(172, 0, 0, 0, 0, 0, 0);
  long child = call(220, 17, 0, 0, 0, 0, 0);
  CHECK(child >= 0);
  if (!child) {
    CHECK(call(57, gate[1], 0, 0, 0, 0, 0) == 0);
    char byte;
    CHECK(call(63, gate[0], (word)&byte, 1, 0, 0, 0) == 1);
    struct timespec64 pause = {0, 150000000};
    CHECK(sleep_call(-1, 0, &pause, 0) == 0);
    CHECK(call(129, parent, 10, 0, 0, 0, 0) == 0);
    finish(0);
  }
  CHECK(call(57, gate[0], 0, 0, 0, 0, 0) == 0);
  struct timespec64 request = {long_duration ? 214748365L : 2, 123456789};
  if (absolute) request = later(now(kind), 750000000L);
  struct timespec64 rem = {-77, -88};
  int before = delivered;
  CHECK(call(64, gate[1], (word)"x", 1, 0, 0, 0) == 1);
  long result = sleep_call(kind, absolute, &request, bad_rem ? (void *)~0UL : &rem);
  CHECK(result == (bad_rem && !absolute ? -14 : -4));
  CHECK(delivered == before + 1); // SA_RESTART must not hide this EINTR.
  int status = -1;
  CHECK(call(260, child, (word)&status, 0, 0, 0, 0) == child && status == 0);
  CHECK(call(57, gate[1], 0, 0, 0, 0, 0) == 0);
  if (absolute) {
    CHECK(rem.sec == -77 && rem.nsec == -88);
    CHECK(sleep_call(kind, 1, &request, (void *)~0UL) == 0);
    CHECK(reached(now(kind), request));
  } else if (!bad_rem) {
    CHECK(rem.sec >= 0 && rem.nsec >= 0 && rem.nsec < 1000000000L);
    CHECK(!reached(rem, request) && (rem.sec || rem.nsec));
    if (long_duration) CHECK(rem.sec >= 214748360L);
  }
}

void __attribute__((noreturn)) clock_entry(void)
{
  print("linux_clocktest: errors/absolute\n"); errors();
  print("linux_clocktest: phase\n"); phases();
  struct { word handler, flags, mask; } action = {(word)handler, 0x10000000UL, 0};
  CHECK(call(134, 10, (word)&action, 0, 8, 0, 0) == 0);
  print("linux_clocktest: interruption\n");
  for (int kind = -1; kind <= 1; kind++) interrupted(kind, 0, 0, 0);
  interrupted(-1, 0, 0, 1);
  interrupted(1, 0, 0, 1);
  interrupted(1, 0, 1, 0);
  interrupted(0, 1, 0, 0);
  interrupted(1, 1, 1, 0);
  action.handler = 0; action.flags = 0;
  CHECK(call(134, 10, (word)&action, 0, 8, 0, 0) == 0);
  print("linux_clocktest: PASS\n"); finish(0);
}
