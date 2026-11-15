// Raw Linux getrandom subset: ABI, output bounds, independent-mm fork and exec.
// Different samples detect stream reuse; they do not prove entropy or CSPRNG quality.
#include "syscall_arch.h"

typedef unsigned long word;
#define PAGE 4096UL
#define MAX_READ 256UL
#define CHILDREN 8
#define SAMPLES 8
#define SAMPLE_SIZE 32
#define BIT(n) (1UL << ((n) - 1))
#define CANARY 0x693b7a4e12cdef80UL

#if defined(__loongarch__)
__asm__(".text\n.global _start\n_start:\n move $a0, $sp\n b random_entry\n");
#else
__asm__(".text\n.global _start\n_start:\n .option push\n .option norelax\n"
        " lla gp, __global_pointer$\n .option pop\n mv a0, sp\n tail random_entry\n");
#endif

struct sample_record {
  word owner;
  unsigned char auxiliary[16];
  unsigned char sample[SAMPLES][SAMPLE_SIZE];
};
struct timespec64 { long sec, nsec; };
_Static_assert(sizeof(word) == 8 && sizeof(struct sample_record) < 512,
               "LP64 raw ABI and one bounded pipe record");
static const char self[] = "/linux_randomtest";
static const char *phase = "entry";
static volatile word marker = CANARY;
static unsigned char initial_random[16];
static unsigned char *auxiliary;
static struct sample_record records[CHILDREN + 3];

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
static void number(char *out, word value)
{
  char reverse[24]; int n = 0;
  do { reverse[n++] = '0' + value % 10; value /= 10; } while (value);
  while (n) *out++ = reverse[--n];
  *out = 0;
}
static void check(int ok, int line)
{
  if (ok) return;
  char digits[24]; number(digits, line);
  print("linux_randomtest: FAIL "); print(phase); print(" line="); print(digits); print("\n");
  quit(1);
}
#define CHECK(x) check(!!(x), __LINE__)
static int equal(const char *a, const char *b)
{ while (*a && *a == *b) { a++; b++; } return *a == *b; }
static int same(const void *a, const void *b, word length)
{
  const unsigned char *x = a, *y = b;
  for (word i = 0; i < length; i++) if (x[i] != y[i]) return 0;
  return 1;
}
static void fill(void *out, word length, unsigned char value)
{ volatile unsigned char *p = out; for (word i = 0; i < length; i++) p[i] = value; }
static void copy(void *out, const void *in, word length)
{
  volatile unsigned char *to = out; const unsigned char *from = in;
  for (word i = 0; i < length; i++) to[i] = from[i];
}
static void pattern(const void *address, word length, unsigned char value)
{
  const unsigned char *p = address;
  for (word i = 0; i < length; i++) CHECK(p[i] == value);
}
static long random_bytes(word address, word length, word flags)
{ return call(278, address, length, flags, 0, 0, 0); }
static long pid(void) { return call(172, 0, 0, 0, 0, 0, 0); }
static long fork_child(void)
{ long child = call(220, 17, 0, 0, 0, 0, 0); CHECK(child >= 0); return child; }
static void wait_ok(long child)
{
  int status = -1; long result;
  do { result = call(260, child, (word)&status, 0, 0, 0, 0); } while (result == -4);
  CHECK(result == child && status == 0);
}
static void pipe_new(int fd[2]) { CHECK(call(59, (word)fd, 0, 0, 0, 0, 0) == 0); }
static void close_fd(int fd) { CHECK(call(57, fd, 0, 0, 0, 0, 0) == 0); }
static void write_all(int fd, const void *address, word size)
{
  word done = 0;
  while (done < size) {
    long n = call(64, fd, (word)address + done, size - done, 0, 0, 0);
    if (n == -4) continue;
    CHECK(n > 0 && (word)n <= size - done); done += n;
  }
}
static void read_all(int fd, void *address, word size)
{
  word done = 0;
  while (done < size) {
    long n = call(63, fd, (word)address + done, size - done, 0, 0, 0);
    if (n == -4) continue;
    CHECK(n > 0 && (word)n <= size - done); done += n;
  }
}
static word mask_get(void)
{ word mask = 0; CHECK(call(135, 0, 0, (word)&mask, 8, 0, 0) == 0); return mask; }
static void mask_set(word mask)
{ CHECK(call(135, 2, (word)&mask, 0, 8, 0, 0) == 0); }
static word pending(void)
{ word bits = 0; CHECK(call(136, (word)&bits, 8, 0, 0, 0, 0) == 0); return bits; }
static unsigned char *mapping(word length)
{
  long p = call(222, 0, length, 3, 0x22, -1, 0);
  CHECK(p > 0); return (void *)p;
}
static void protect(void *p, word prot)
{ CHECK(call(226, (word)p, PAGE, prot, 0, 0, 0) == 0); }
static void unmap(void *p, word length)
{ CHECK(call(215, (word)p, length, 0, 0, 0, 0) == 0); }

static void flags_and_lengths(void)
{
  phase = "flags-and-lengths";
  unsigned char buffer[320];
  static const word accepted[] = {0, 1, 1UL << 32, 0x8000000000000001UL,
                                 0xffffffff00000000UL, 0xffffffff00000001UL};
  static const word lengths[] = {0, 1, 2, 7, 8, 15, 16, 31, 32, 63, 64, 65,
                                127, 128, 129, 255, 256, 257, PAGE,
                                0xffffffffUL, 1UL << 32, (1UL << 32) + 1, ~0UL};
  for (word i = 0; i < sizeof(accepted) / sizeof(accepted[0]); i++) {
    CHECK(random_bytes(0, 0, accepted[i]) == 0);
    CHECK(random_bytes(~0UL, 0, accepted[i]) == 0);
    for (word j = 0; j < sizeof(lengths) / sizeof(lengths[0]); j++) {
      word count = lengths[j] < MAX_READ ? lengths[j] : MAX_READ;
      fill(buffer, sizeof(buffer), 0xa5);
      CHECK(random_bytes((word)(buffer + 17), lengths[j], accepted[i]) == (long)count);
      pattern(buffer, 17, 0xa5);
      pattern(buffer + 17 + count, sizeof(buffer) - 17 - count, 0xa5);
    }
  }
  static const word unsupported[] = {2, 3, 4, 5, 6, 7, 0xffffffff00000002UL,
                                    0x100000007UL};
  static const word invalid[] = {8, 9, 10, 15, 16, 0x80000000UL,
                                0xffffffffUL, ~0UL};
  for (int kind = 0; kind < 2; kind++) {
    const word *flags = kind ? invalid : unsupported;
    word count = kind ? sizeof(invalid) / sizeof(invalid[0]) :
                        sizeof(unsupported) / sizeof(unsupported[0]);
    for (word i = 0; i < count; i++) {
      long error = kind ? -22 : -95;
      fill(buffer, sizeof(buffer), 0xa5);
      CHECK(random_bytes((word)(buffer + 17), 32, flags[i]) == error);
      pattern(buffer, sizeof(buffer), 0xa5);
      CHECK(random_bytes(~0UL, 32, flags[i]) == error);
      CHECK(random_bytes(~0UL, 0, flags[i]) == error);
    }
  }
}

static void pointer_boundaries(void)
{
  phase = "pointer-boundaries";
  unsigned char local[32];
  static const word bad[] = {0, 1, ~0UL, ~0UL - 15, 1UL << 63};
  for (word i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
    CHECK(random_bytes(bad[i], 1, 0) == -14);
    CHECK(random_bytes(bad[i], 256, 1) == -14);
  }
  CHECK(random_bytes((word)local | (1UL << 63), 32, 0) == -14);
  CHECK(random_bytes((word)self, 1, 0) == -14 && equal(self, "/linux_randomtest"));
  unsigned char *pages = mapping(3 * PAGE);
  fill(pages, 3 * PAGE, 0xa5);
  CHECK(random_bytes((word)(pages + PAGE - 13), 32, 0) == 32);
  pattern(pages, PAGE - 13, 0xa5);
  pattern(pages + PAGE + 19, 2 * PAGE - 19, 0xa5);
  fill(pages, 3 * PAGE, 0xa5);
  // The original length would overflow address arithmetic; the 256-byte short
  // read ends exactly at this page boundary and must remain a valid request.
  CHECK(random_bytes((word)(pages + PAGE - MAX_READ), ~0UL, 1) == MAX_READ);
  pattern(pages, PAGE - MAX_READ, 0xa5); pattern(pages + PAGE, 2 * PAGE, 0xa5);
  fill(pages, 3 * PAGE, 0xa5);
  protect(pages + PAGE, 1);
  CHECK(random_bytes((word)(pages + PAGE), 32, 0) == -14);
  CHECK(random_bytes((word)(pages + PAGE - 13), 32, 1) == 13);
  pattern(pages, PAGE - 13, 0xa5); pattern(pages + PAGE, 2 * PAGE, 0xa5);
  protect(pages + PAGE, 3);
  fill(pages, PAGE, 0xa5);
  unmap(pages + PAGE, PAGE);
  CHECK(random_bytes((word)(pages + PAGE), 0, 1) == 0);
  CHECK(random_bytes((word)(pages + PAGE), 1, 0) == -14);
  CHECK(random_bytes((word)(pages + PAGE - 13), 32, 0) == 13);
  pattern(pages, PAGE - 13, 0xa5); pattern(pages + 2 * PAGE, PAGE, 0xa5);
  CHECK(call(226, (word)(pages + PAGE), PAGE, 1, 0, 0, 0) == -12);
  unmap(pages, PAGE); unmap(pages + 2 * PAGE, PAGE);
}

static void sample_record(struct sample_record *out)
{
  out->owner = pid();
  copy(out->auxiliary, auxiliary, sizeof(out->auxiliary));
  for (int i = 0; i < SAMPLES; i++)
    CHECK(random_bytes((word)out->sample[i], SAMPLE_SIZE, i & 1) == SAMPLE_SIZE);
  CHECK(same(auxiliary, initial_random, sizeof(initial_random)));
}
static void parallel_fork(void)
{
  phase = "parallel-fork";
  int gate[2], output[CHILDREN][2]; long child[CHILDREN];
  pipe_new(gate);
  for (int i = 0; i < CHILDREN; i++) pipe_new(output[i]);
  for (int i = 0; i < CHILDREN; i++) {
    child[i] = fork_child();
    if (!child[i]) {
      close_fd(gate[1]);
      for (int j = 0; j < CHILDREN; j++) {
        close_fd(output[j][0]);
        if (j != i) close_fd(output[j][1]);
      }
      unsigned char ready; read_all(gate[0], &ready, 1); CHECK(ready == 0x71);
      close_fd(gate[0]);
      sample_record(&records[0]);
      write_all(output[i][1], &records[0], sizeof(records[0])); close_fd(output[i][1]);
      quit(0);
    }
  }
  close_fd(gate[0]);
  for (int i = 0; i < CHILDREN; i++) close_fd(output[i][1]);
  unsigned char ready[CHILDREN]; fill(ready, sizeof(ready), 0x71);
  write_all(gate[1], ready, sizeof(ready)); close_fd(gate[1]);
  // Parent and all ready children draw from the same kernel service. Running
  // with multiple CPUs can overlap these calls; the probe does not claim a
  // particular interleaving or that the scheduler ran every call in parallel.
  sample_record(&records[0]);
  for (int i = 0; i < CHILDREN; i++) {
    read_all(output[i][0], &records[i + 1], sizeof(records[i + 1]));
    close_fd(output[i][0]); wait_ok(child[i]);
    CHECK(records[i + 1].owner == (word)child[i]);
    CHECK(same(records[i + 1].auxiliary, initial_random, sizeof(initial_random)));
  }
}

static word decimal(const char *s)
{
  word value = 0; CHECK(*s);
  while (*s) {
    CHECK(*s >= '0' && *s <= '9' && value <= (~0UL - (*s - '0')) / 10);
    value = value * 10 + (*s++ - '0');
  }
  return value;
}
static void fork_exec(word mask)
{
  phase = "fork-exec";
  int output[2]; pipe_new(output);
  long child = fork_child();
  if (!child) {
    close_fd(output[0]);
    sample_record(&records[0]);
    write_all(output[1], &records[0], sizeof(records[0]));
    char fd_text[24], mask_text[24]; number(fd_text, output[1]); number(mask_text, mask);
    char *args[] = {(char *)self, "after-exec", fd_text, mask_text, 0};
    char *env[] = {0}; long before = pid();
    CHECK(call(221, (word)"/random_missing", (word)args, (word)env, 0, 0, 0) == -2);
    CHECK(pid() == before && marker == CANARY && mask_get() == mask);
    CHECK(call(221, (word)self, (word)args, (word)env, 0, 0, 0) == 0);
    CHECK(0); // Successful exec never returns to this image.
  }
  close_fd(output[1]);
  read_all(output[0], &records[CHILDREN + 1], sizeof(records[0]));
  read_all(output[0], &records[CHILDREN + 2], sizeof(records[0]));
  unsigned char tail; CHECK(call(63, output[0], (word)&tail, 1, 0, 0, 0) == 0);
  close_fd(output[0]); wait_ok(child);
  CHECK(records[CHILDREN + 1].owner == (word)child &&
        records[CHILDREN + 2].owner == (word)child);
  CHECK(same(records[CHILDREN + 1].auxiliary, initial_random, sizeof(initial_random)));
  CHECK(!same(records[CHILDREN + 2].auxiliary, initial_random, sizeof(initial_random)));
}

static void check_samples(void)
{
  phase = "sample-reuse";
  // This is a regression against repeated/overlapping user-visible samples,
  // not an entropy estimate or a substitute for the host known-answer checks.
  for (int i = 0; i < CHILDREN + 3; i++) {
    for (int j = 0; j < SAMPLES; j++) {
      CHECK(!same(records[i].sample[j], records[i].auxiliary, 16));
      for (int k = 0; k <= i; k++) {
        int end = k == i ? j : SAMPLES;
        for (int l = 0; l < end; l++)
          CHECK(!same(records[i].sample[j], records[k].sample[l], SAMPLE_SIZE));
      }
    }
  }
}

void __attribute__((noreturn)) random_entry(word *initial)
{
  word argc = initial[0]; char **argv = (void *)(initial + 1);
  CHECK((argc == 1 || argc == 4) && argv[argc] == 0);
  char **env = argv + argc + 1; word envc = 0;
  while (envc < 32 && env[envc]) envc++;
  CHECK(envc < 32);
  word *aux = (void *)(env + envc + 1);
  for (int i = 0; i < 32 && aux[2 * i]; i++)
    if (aux[2 * i] == 25) { CHECK(!auxiliary); auxiliary = (void *)aux[2 * i + 1]; }
  CHECK(auxiliary);
  copy(initial_random, auxiliary, sizeof(initial_random));
  if (argc == 4) {
    phase = "after-exec";
    CHECK(equal(argv[1], "after-exec") && marker == CANARY);
    word fd = decimal(argv[2]), mask = decimal(argv[3]); CHECK(fd < 128 && mask_get() == mask);
    sample_record(&records[0]); write_all(fd, &records[0], sizeof(records[0]));
    close_fd(fd); quit(0);
  }
  long original_pid = pid(); word original_break = call(214, 0, 0, 0, 0, 0, 0);
  word original_mask = mask_get(), blocked = original_mask | BIT(10) | BIT(64);
  mask_set(blocked); CHECK(call(129, original_pid, 10, 0, 0, 0, 0) == 0);
  CHECK(pending() == BIT(10));
  unsigned char *retained = mapping(PAGE); fill(retained, PAGE, 0x6b);
  int keep[2]; pipe_new(keep); unsigned char stamp = 0x5c; write_all(keep[1], &stamp, 1);
  flags_and_lengths(); pointer_boundaries(); parallel_fork(); fork_exec(blocked); check_samples();
  phase = "retained-resources";
  CHECK(pid() == original_pid && marker == CANARY &&
        (word)call(214, 0, 0, 0, 0, 0, 0) == original_break);
  CHECK(mask_get() == blocked && pending() == BIT(10));
  CHECK(same(auxiliary, initial_random, sizeof(initial_random)));
  pattern(retained, PAGE, 0x6b); unmap(retained, PAGE);
  unsigned char observed = 0; read_all(keep[0], &observed, 1); CHECK(observed == stamp);
  close_fd(keep[0]); close_fd(keep[1]);
  word wanted = BIT(10); struct timespec64 zero = {0, 0};
  CHECK(call(137, (word)&wanted, 0, (word)&zero, 8, 0, 0) == 10);
  mask_set(original_mask); CHECK(mask_get() == original_mask && pending() == 0);
  CHECK(call(260, -1, 0, 0, 0, 0, 0) == -10);
  print("linux_randomtest: PASS abi flags lengths pointers short-read fork exec resources\n");
  quit(0);
}
