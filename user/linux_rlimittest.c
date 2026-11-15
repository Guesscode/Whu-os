// Raw Linux prlimit64 stack query and enforced descriptor limits.
#include "syscall_arch.h"

typedef unsigned long word;
#define PAGE 4096UL
#define CAP (16UL * PAGE)
#define STACK_RESOURCE 3
#define CANARY 0x6b92a7134cdef580UL
#define BIT(n) (1UL << ((n) - 1))

#if defined(__loongarch__)
__asm__(".text\n.global _start\n_start:\n move $a0, $sp\n b rlimit_entry\n");
#else
__asm__(".text\n.global _start\n_start:\n .option push\n .option norelax\n"
        " lla gp, __global_pointer$\n .option pop\n mv a0, sp\n tail rlimit_entry\n");
#endif

struct limit64 { word cur, max; };
struct guarded { word before; struct limit64 limit; word after; };
struct timespec64 { long sec, nsec; };
_Static_assert(sizeof(struct limit64) == 16 && sizeof(word) == 8,
               "Linux LP64 rlimit64 wire size");
_Static_assert(__builtin_offsetof(struct guarded, limit) == 8 &&
               __builtin_offsetof(struct guarded, after) == 24,
               "guard both sides of the 16-byte output");
static const char self[] = "/linux_rlimittest";
static word stack_top;
static volatile word marker = CANARY;
static const char *phase = "entry";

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
static void __attribute__((noreturn)) quit(int code)
{ call(94, code, 0, 0, 0, 0, 0); for (;;) {} }
static void check(int ok, int line)
{
  if (ok) return;
  char text[24], reverse[24]; int n = 0, i = 0;
  do { reverse[n++] = '0' + line % 10; line /= 10; } while (line);
  while (n) text[i++] = reverse[--n];
  text[i] = 0;
  print("linux_rlimittest: FAIL "); print(phase); print(" line="); print(text); print("\n");
  quit(1);
}
#define CHECK(x) check(!!(x), __LINE__)
static int equal(const char *a, const char *b)
{ while (*a && *a == *b) { a++; b++; } return *a == *b; }
static long pid(void) { return call(172, 0, 0, 0, 0, 0, 0); }
static long limit(word who, word resource, word new_limit, word old_limit)
{ return call(261, who, resource, new_limit, old_limit, 0, 0); }
static long fork_child(void)
{ long child = call(220, 17, 0, 0, 0, 0, 0); CHECK(child >= 0); return child; }
static int wait_status(long child)
{
  int status = -1; long result;
  do { result = call(260, child, (word)&status, 0, 0, 0, 0); } while (result == -4);
  CHECK(result == child); return status;
}
static void pipe_new(int fd[2]) { CHECK(call(59, (word)fd, 0, 0, 0, 0, 0) == 0); }
static void close_fd(int fd) { CHECK(call(57, fd, 0, 0, 0, 0, 0) == 0); }
static void put_byte(int fd)
{ char byte = 'x'; CHECK(call(64, fd, (word)&byte, 1, 0, 0, 0) == 1); }
static void get_byte(int fd)
{ char byte = 0; CHECK(call(63, fd, (word)&byte, 1, 0, 0, 0) == 1 && byte == 'x'); }
static word mask_get(void)
{ word mask = 0; CHECK(call(135, 0, 0, (word)&mask, 8, 0, 0) == 0); return mask; }
static void mask_set(word mask)
{ CHECK(call(135, 2, (word)&mask, 0, 8, 0, 0) == 0); }
static word pending(void)
{ word bits = 0; CHECK(call(136, (word)&bits, 8, 0, 0, 0, 0) == 0); return bits; }
static void *mapping(word size)
{
  long p = call(222, 0, size, 3, 0x22, -1, 0);
  CHECK(p > 0); return (void *)p;
}
static void unmap(void *p, word size)
{ CHECK(call(215, (word)p, size, 0, 0, 0, 0) == 0); }
static void protect(void *p, int protection)
{ CHECK(call(226, (word)p, PAGE, protection, 0, 0, 0) == 0); }

static void query(word who, word resource)
{
  struct guarded g = {CANARY, {~0UL, 17}, CANARY};
  CHECK(limit(who, resource, 0, (word)&g.limit) == 0);
  CHECK(g.limit.cur == CAP && g.limit.max == CAP);
  CHECK(g.before == CANARY && g.after == CANARY);
}
static void unchanged(void)
{
  query(0, STACK_RESOURCE);
  CHECK(marker == CANARY && (word)call(214, 0, 0, 0, 0, 0, 0) == stack_top);
}
static void rejected(word who, word resource, word new_limit, long error)
{
  struct guarded g = {CANARY, {123, 456}, CANARY};
  CHECK(limit(who, resource, new_limit, (word)&g.limit) == error);
  CHECK(g.before == CANARY && g.limit.cur == 123 && g.limit.max == 456 && g.after == CANARY);
  // An unsupported/invalid operation must not inspect this output pointer.
  CHECK(limit(who, resource, new_limit, ~0UL) == error);
  CHECK(limit(who, resource, new_limit, 0) == error);
  unchanged();
}

static void queries_and_errors(void)
{
  phase = "query-and-rejection";
  const word identities[] = {0, (word)pid(), 1UL << 32, 0xffffffff00000000UL,
                             (1UL << 32) | (word)pid(), 0xffffffff00000000UL | (word)pid()};
  const word resources[] = {3, 0x100000003UL, 0xffffffff00000003UL};
  for (word i = 0; i < sizeof(identities) / sizeof(identities[0]); i++)
    for (word j = 0; j < sizeof(resources) / sizeof(resources[0]); j++) {
      query(identities[i], resources[j]);
      CHECK(limit(identities[i], resources[j], 0, 0) == 0);
    }
  for (word resource = 0; resource < 16; resource++)
    if (resource != STACK_RESOURCE && resource != 7) {
      rejected(0, resource, 0, -95);
      rejected(pid(), resource | (1UL << 32), ~0UL, -95);
    }
  const word invalid[] = {16, 0x7fffffffUL, 0x80000000UL, ~0UL, 0x100000010UL};
  for (word i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
    rejected(0, invalid[i], 0, -22);
    rejected(0, invalid[i], ~0UL, -22);
  }
  const word negative[] = {~0UL, 0x80000000UL, 0xffffffffUL, 0x180000000UL};
  for (word i = 0; i < sizeof(negative) / sizeof(negative[0]); i++) {
    rejected(negative[i], STACK_RESOURCE, 0, -22);
    rejected(negative[i], 0, ~0UL, -22);
  }
  rejected(0x7fffffffUL, STACK_RESOURCE, 0, -95);
  rejected(0xffffffff7fffffffUL, STACK_RESOURCE, ~0UL, -95);
  const struct limit64 requests[] = {{PAGE, PAGE}, {CAP, CAP}, {100 * 1024UL, 100 * 1024UL},
                                      {CAP + 1, CAP}, {~0UL, ~0UL}};
  for (word i = 0; i < sizeof(requests) / sizeof(requests[0]); i++)
    rejected(0, STACK_RESOURCE, (word)&requests[i], -95);
  rejected(0, STACK_RESOURCE, 1, -95);
  rejected(0, STACK_RESOURCE, ~0UL, -95);
  struct limit64 alias = {PAGE, 2 * PAGE};
  CHECK(limit(pid(), STACK_RESOURCE, (word)&alias, (word)&alias) == -95);
  CHECK(alias.cur == PAGE && alias.max == 2 * PAGE); unchanged();
}

static void pointer_errors(void)
{
  phase = "pointer-boundaries";
  const word bad[] = {1, ~0UL, ~0UL - 7, 0x100000001UL};
  for (word i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
    CHECK(limit(0, STACK_RESOURCE, 0, bad[i]) == -14); unchanged();
  }
  unsigned char *pages = mapping(2 * PAGE);
  unmap(pages + PAGE, PAGE);
  for (int i = 0; i < 64; i++) pages[i] = 0xa5;
  // copyout accepts unaligned bytes; do not perform an unaligned C word load.
  CHECK(limit(0, STACK_RESOURCE, 0, (word)(pages + 17)) == 0);
  for (int i = 0; i < 64; i++) {
    int offset = i - 17;
    unsigned char expected = offset >= 0 && offset < 16 ? (offset % 8 == 2 ? 1 : 0) : 0xa5;
    CHECK(pages[i] == expected);
  }
  word edge = (word)(pages + PAGE - 8);
  pages[PAGE - 9] = 0x5a;
  CHECK(limit(0, STACK_RESOURCE, 0, edge) == -14);
  CHECK(pages[PAGE - 9] == 0x5a); unchanged();
  // Partial output on EFAULT is permitted; it never changes the limit itself.
  rejected(0, STACK_RESOURCE, edge, -95);
  struct limit64 *read_only = (void *)pages;
  read_only->cur = PAGE; read_only->max = 2 * PAGE;
  protect(pages, 1);
  CHECK(limit(0, STACK_RESOURCE, 0, (word)read_only) == -14);
  CHECK(read_only->cur == PAGE && read_only->max == 2 * PAGE); unchanged();
  CHECK(limit(0, STACK_RESOURCE, (word)read_only, (word)read_only) == -95);
  CHECK(read_only->cur == PAGE && read_only->max == 2 * PAGE);
  rejected(0, STACK_RESOURCE, (word)read_only, -95);
  unmap(pages, 2 * PAGE);
}

static void fault(word address, int write)
{
  long child = fork_child();
  if (!child) {
    volatile unsigned char *byte = (void *)address;
    if (write) *byte = 0x71;
    else { unsigned char value = *byte; asm volatile("" : : "r"(value) : "memory"); }
    quit(99); // A successful access is a test failure, not a successful child.
  }
  CHECK(wait_status(child) == 11); // Real SIGSEGV; assertion exits cannot satisfy it.
  unchanged();
}
static void stack_bounds(word initial_sp)
{
  phase = "real-stack-and-guard";
  CHECK((stack_top & (PAGE - 1)) == 0 && initial_sp < stack_top &&
        stack_top - initial_sp < PAGE && stack_top > CAP + PAGE);
  long child = fork_child();
  if (!child) {
    // Touch the low byte of every mapped stack page, below our small active
    // frame. Save/restore before calling CHECK so live stack data is unchanged.
    for (word i = 0; i < 16; i++) {
      volatile unsigned char *byte = (void *)(stack_top - CAP + i * PAGE);
      unsigned char saved = *byte;
      *byte = saved ^ 0x5a;
      unsigned char observed = *byte;
      *byte = saved;
      CHECK(observed == (unsigned char)(saved ^ 0x5a));
    }
    query(pid(), STACK_RESOURCE); quit(0);
  }
  CHECK(wait_status(child) == 0);
  word guard = stack_top - CAP - PAGE;
  fault(guard, 0); fault(guard + PAGE - 1, 1);
  // A lower page could be a real ELF LOAD, not a stack hole. Create an explicit
  // unmapped hole in the mmap arena to test the Linux no-lazy-growth policy.
  unsigned char *pages = mapping(2 * PAGE); pages[0] = 0x3c;
  unmap(pages + PAGE, PAGE);
  fault((word)(pages + PAGE), 0); fault((word)(pages + 2 * PAGE - 1), 1);
  CHECK(pages[0] == 0x3c); unmap(pages, 2 * PAGE);
}

static void fork_and_exec(void)
{
  phase = "fork-and-exec";
  int gate[2]; pipe_new(gate); long parent = pid(), child = fork_child();
  if (!child) {
    close_fd(gate[1]); get_byte(gate[0]); close_fd(gate[0]);
    query(0, STACK_RESOURCE); query(pid(), STACK_RESOURCE);
    rejected(parent, STACK_RESOURCE, 0, -95); quit(0);
  }
  close_fd(gate[0]);
  // The gate keeps a real other PID alive until both refusal checks complete.
  rejected(child, STACK_RESOURCE, 0, -95);
  rejected((1UL << 32) | (word)child, STACK_RESOURCE, ~0UL, -95);
  put_byte(gate[1]); close_fd(gate[1]); CHECK(wait_status(child) == 0);
  child = fork_child();
  if (!child) {
    query(pid(), STACK_RESOURCE);
    char *argv[] = {(char *)self, "after-exec", 0}; char *env[] = {0};
    call(221, (word)self, (word)argv, (word)env, 0, 0, 0);
    CHECK(0);
  }
  CHECK(wait_status(child) == 0); unchanged();
}

static void nofile_query(word current, word maximum)
{
  struct limit64 value = {~0UL, ~0UL};
  CHECK(limit(0, 7, 0, (word)&value) == 0);
  CHECK(value.cur == current && value.max == maximum);
}

static void nofile_tests(void)
{
  phase = "descriptor-limits";
  // All mutations stay in a child; the parent's resources and hard limit
  // survive both successful exec and failed setter/copyout paths.
  nofile_query(128, 128);
  long child = fork_child();
  if (!child) {
    struct limit64 value = {43, 42};
    CHECK(limit(0, 7, (word)&value, 0) == -22);
    value = (struct limit64){1, 129};
    CHECK(limit(0, 7, (word)&value, 0) == -1);
    value = (struct limit64){42, 42};
    CHECK(limit(0, 7, 1, 0) == -14);
    CHECK(limit(0, 7, (word)&value, 1) == -14);
    nofile_query(128, 128);
    // Lowering a limit must preserve already open descriptors above it.
    CHECK(call(24, 1, 70, 0, 0, 0, 0) == 70);
    CHECK(limit(0, 7, (word)&value, (word)&value) == 0);
    CHECK(value.cur == 128 && value.max == 128);
    nofile_query(42, 42);
    CHECK(call(25, 70, 1, 0, 0, 0, 0) == 0); // F_GETFD
    CHECK(call(24, 1, 42, 0, 0, 0, 0) == -9);
    CHECK(call(25, 1, 0, 42, 0, 0, 0) == -22);
    value = (struct limit64){43, 43};
    CHECK(limit(0, 7, (word)&value, 0) == -1);
    long grandchild = fork_child();
    if (!grandchild) {
      nofile_query(42, 42);
      char *argv[] = {(char *)self, "after-nofile-exec", 0}, *env[] = {0};
      call(221, (word)self, (word)argv, (word)env, 0, 0, 0);
      CHECK(0);
    }
    CHECK(wait_status(grandchild) == 0);
    int maximum = 0; long fd;
    while ((fd = call(23, 1, 0, 0, 0, 0, 0)) >= 0) {
      CHECK(fd < 42);
      if (fd > maximum) maximum = fd;
    }
    CHECK(fd == -24 && maximum == 41);
    close_fd(70);
    CHECK(call(23, 1, 0, 0, 0, 0, 0) == -24);
    close_fd(41);
    CHECK(call(23, 1, 0, 0, 0, 0, 0) == 41);
    quit(0);
  }
  CHECK(wait_status(child) == 0);
  nofile_query(128, 128);
}

void __attribute__((noreturn)) rlimit_entry(word *initial)
{
  word argc = initial[0]; char **argv = (void *)(initial + 1);
  CHECK((argc == 1 || argc == 2) && argv[argc] == 0);
  // The same fixed root identity must survive fork and both exec branches.
  for (word nr = 174; nr <= 177; nr++) CHECK(call(nr,0,0,0,0,0,0) == 0);
  stack_top = call(214, 0, 0, 0, 0, 0, 0);
  CHECK(stack_top == (((word)initial + PAGE - 1) & ~(PAGE - 1)));
  if (argc == 2) {
    if (equal(argv[1], "after-nofile-exec")) {
      nofile_query(42, 42); quit(0);
    }
    CHECK(equal(argv[1], "after-exec"));
    query(0, STACK_RESOURCE); query(pid(), STACK_RESOURCE);
    stack_bounds((word)initial); quit(0);
  }
  word original_mask = mask_get(), blocked = original_mask | BIT(10) | BIT(64);
  mask_set(blocked); CHECK(call(129, pid(), 10, 0, 0, 0, 0) == 0);
  CHECK(pending() == BIT(10));
  int retained[2]; pipe_new(retained); put_byte(retained[1]);
  queries_and_errors(); pointer_errors();
  CHECK(mask_get() == blocked && pending() == BIT(10));
  fork_and_exec(); stack_bounds((word)initial); nofile_tests();
  CHECK(mask_get() == blocked && pending() == BIT(10) && marker == CANARY);
  get_byte(retained[0]); close_fd(retained[0]); close_fd(retained[1]);
  word set = BIT(10); struct timespec64 zero = {0, 0};
  CHECK(call(137, (word)&set, 0, (word)&zero, 8, 0, 0) == 10);
  mask_set(original_mask); CHECK(mask_get() == original_mask && pending() == 0);
  CHECK(call(260, -1, 0, 0, 0, 0, 0) == -10);
  print("linux_rlimittest: PASS query abi truncation pointers refusals fork exec stack guard resources nofile\n");
  quit(0);
}
