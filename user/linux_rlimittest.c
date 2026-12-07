// Raw Linux prlimit64 stack/descriptor limits and their real exec boundaries.
#include "syscall_arch.h"
#include "kernel/param.h"
#include "kernel/syscall.h"

typedef unsigned long word;
#define PAGE 4096UL
#define CAP (128UL * PAGE)
#define DATA_RESOURCE 2
#define STACK_RESOURCE 3
#define CORE_RESOURCE 4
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
static void print_word(word value, int radix)
{
  const char digits[] = "0123456789abcdef";
  char text[24]; int pos = sizeof(text) - 1;
  text[pos] = 0;
  do { text[--pos] = digits[value % radix]; value /= radix; } while (value);
  print(text + pos);
}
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
  const word defaults[] = {
    ~0UL, ~0UL, ~0UL, CAP, 0, ~0UL, NPROC, NOFILE,
    8 * 1024 * 1024, ~0UL, ~0UL, 0, 0, 0, 0, ~0UL
  };
  for (word resource = 0; resource < sizeof(defaults) / sizeof(defaults[0]); resource++) {
    struct guarded g = {CANARY, {17, 23}, CANARY};
    CHECK(limit(pid(), resource | (1UL << 32), 0, (word)&g.limit) == 0);
    CHECK(g.limit.cur == defaults[resource] && g.limit.max == defaults[resource]);
    CHECK(g.before == CANARY && g.after == CANARY);
    CHECK(limit(0, resource, 0, 1) == -14);
  }
  const word fixed_zero[] = {11, 12};
  for (word i = 0; i < sizeof(fixed_zero) / sizeof(fixed_zero[0]); i++) {
    const word resource = fixed_zero[i];
    struct limit64 value = {0, 0};
    CHECK(limit(0, resource, (word)&value, (word)&value) == 0);
    CHECK(value.cur == 0 && value.max == 0);
    value = (struct limit64){0, 1};
    rejected(0, resource, (word)&value, -1);
    value = (struct limit64){1, 0};
    rejected(0, resource, (word)&value, -22);
    rejected(0, resource, ~0UL, -14);
  }
  const word mutable[] = {1, 8, 13, 14}; // FSIZE, MEMLOCK, NICE, RTPRIO
  for (word i = 0; i < sizeof(mutable) / sizeof(mutable[0]); i++) {
    word resource = mutable[i];
    struct limit64 initial = {defaults[resource], defaults[resource]}, changed = {1, 1}, old;
    CHECK(limit(0, resource, (word)&changed, (word)&old) == 0);
    CHECK(old.cur == initial.cur && old.max == initial.max);
    CHECK(limit(0, resource, (word)&initial, (word)&old) == 0);
    CHECK(old.cur == 1 && old.max == 1);
    changed = (struct limit64){2, 1};
    rejected(0, resource, (word)&changed, -22);
    rejected(0, resource, ~0UL, -14);
  }
  const word unlimited[] = {0, 2, 9, 15};
  struct limit64 finite = {1, 1};
  for (word i = 0; i < sizeof(unlimited) / sizeof(unlimited[0]); i++)
    rejected(0, unlimited[i], (word)&finite, -95);
  struct guarded data = {CANARY, {123, 456}, CANARY};
  CHECK(limit(0, DATA_RESOURCE, 0, (word)&data.limit) == 0);
  CHECK(data.limit.cur == ~0UL && data.limit.max == ~0UL);
  CHECK(data.before == CANARY && data.after == CANARY);
  CHECK(limit(pid(), DATA_RESOURCE | (1UL << 32), 0, 0) == 0);
  CHECK(limit(0, DATA_RESOURCE, 0, 1) == -14);
  rejected(0, DATA_RESOURCE, (word)&data.limit, -95);
  rejected(pid(), DATA_RESOURCE, ~0UL, -95);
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
  const struct limit64 invalid_pair = {CAP + 1, CAP}, too_large = {~0UL, ~0UL};
  rejected(0, STACK_RESOURCE, (word)&invalid_pair, -22);
  rejected(0, STACK_RESOURCE, (word)&too_large, -1);
  rejected(0, STACK_RESOURCE, 1, -14);
  rejected(0, STACK_RESOURCE, ~0UL, -14);
  struct limit64 alias = {PAGE, 2 * PAGE};
  long child=fork_child();
  if(!child) {
    CHECK(limit(pid(), STACK_RESOURCE, (word)&alias, (word)&alias) == 0);
    CHECK(alias.cur==CAP && alias.max==CAP);
    CHECK(limit(0,STACK_RESOURCE,0,(word)&alias)==0 && alias.cur==PAGE && alias.max==2*PAGE);
    quit(0);
  }
  CHECK(wait_status(child)==0);unchanged();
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
    unsigned char expected = offset >= 0 && offset < 16 ? ((CAP >> (8 * (offset % 8))) & 255) : 0xa5;
    CHECK(pages[i] == expected);
  }
  word edge = (word)(pages + PAGE - 8);
  pages[PAGE - 9] = 0x5a;
  CHECK(limit(0, STACK_RESOURCE, 0, edge) == -14);
  CHECK(pages[PAGE - 9] == 0x5a); unchanged();
  // Partial output on EFAULT is permitted; it never changes the limit itself.
  rejected(0, STACK_RESOURCE, edge, -14);
  struct limit64 *read_only = (void *)pages;
  read_only->cur = PAGE; read_only->max = 2 * PAGE;
  protect(pages, 1);
  CHECK(limit(0, STACK_RESOURCE, 0, (word)read_only) == -14);
  CHECK(read_only->cur == PAGE && read_only->max == 2 * PAGE); unchanged();
  CHECK(limit(0, STACK_RESOURCE, (word)read_only, (word)read_only) == -14);
  CHECK(read_only->cur == PAGE && read_only->max == 2 * PAGE);
  unchanged();
  long child=fork_child();
  if(!child) {
    CHECK(limit(0,STACK_RESOURCE,(word)read_only,0)==0);
    struct limit64 actual={0};
    CHECK(limit(0,STACK_RESOURCE,0,(word)&actual)==0 && actual.cur==PAGE && actual.max==2*PAGE);
    quit(0);
  }
  CHECK(wait_status(child)==0);unchanged();
  unmap(pages, 2 * PAGE);
}

static void core_limit_tests(void)
{
  phase = "core-limit";
  struct limit64 requested = {1, 1}, actual = {3, 4};
  CHECK(limit(0, CORE_RESOURCE, (word)&requested, 1) == -14);
  CHECK(limit(0, CORE_RESOURCE, (word)&requested, (word)&actual) == 0);
  CHECK(actual.cur == 0 && actual.max == 0);

  long child = fork_child();
  if (!child) {
    CHECK(limit(0, CORE_RESOURCE, 0, (word)&actual) == 0);
    CHECK(actual.cur == 1 && actual.max == 1);
    struct limit64 invalid = {2, 1};
    CHECK(limit(0, CORE_RESOURCE, (word)&invalid, 0) == -22);
    struct limit64 raised = {0, 2 * PAGE};
    CHECK(limit(0, CORE_RESOURCE, (word)&raised, (word)&actual) == 0);
    CHECK(actual.cur == 1 && actual.max == 1);
    CHECK(limit(0, CORE_RESOURCE, 0, (word)&actual) == 0);
    CHECK(actual.cur == 0 && actual.max == 2 * PAGE);
    quit(0);
  }
  CHECK(wait_status(child) == 0);
  struct limit64 reset = {0, 0};
  CHECK(limit(0, CORE_RESOURCE, (word)&reset, (word)&actual) == 0);
  CHECK(actual.cur == 1 && actual.max == 1);
  print("linux_rlimittest: PASS core limit old value, errors and fork inheritance\n");
}

static void checked_fault(long child, word address, int write)
{
  CHECK(wait_status(child) == 11);
  print("EXPECTED-USER-FAULT ");
  print_word(child, 10); print(write ? " w " : " r ");
  print_word(address, 16); print("\n");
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
  checked_fault(child, address, write);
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
    for (word i = 0; i < CAP / PAGE; i++) {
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

static void stack_setting_tests(void)
{
  phase="stack-setting";
  long child=fork_child();
  if(!child) {
    struct limit64 small={PAGE,CAP},old={0},restored={2*PAGE,CAP};
    CHECK(limit(0,3,(word)&small,(word)&old)==0 && old.cur==CAP && old.max==CAP);
    CHECK(limit(0,3,(word)&restored,0)==0); // Soft may rise within the existing hard limit.
    struct limit64 target={100*1024,100*1024};
    CHECK(limit(0,3,(word)&target,0)==0);
    CHECK(limit(0,3,(word)&restored,0)==-1); // Lowered hard cannot rise again.
    CHECK(limit(0,3,(word)&small,~0UL)==-1);
    struct limit64 zero={0,100*1024};
    CHECK(limit(0,3,(word)&zero,~0UL)==-14);
    CHECK(limit(0,3,0,(word)&old)==0 && old.cur==target.cur && old.max==target.max);
    CHECK(limit(0,3,(word)&zero,0)==0);
    char *args[]={(char *)self,"after-stack-exec",0},*env[]={0};
    CHECK(call(221,(word)self,(word)args,(word)env,0,0,0)==-7 && marker==CANARY);
    CHECK(limit(0,3,(word)&target,0)==0);
    static char large[PAGE];static char *many[31];
    for(word i=0;i<PAGE-1;i++)large[i]='x';
    large[PAGE-1]=0;
    many[0]=(char *)self;for(int i=1;i<30;i++)many[i]=large;many[30]=0;
    CHECK(call(221,(word)self,(word)many,(word)env,0,0,0)==-7 && marker==CANARY);
    CHECK(limit(0,3,0,(word)&old)==0 && old.cur==target.cur && old.max==target.max);
    long grandchild=fork_child();
    if(!grandchild){CHECK(limit(0,3,0,(word)&old)==0 && old.cur==target.cur && old.max==target.max);quit(0);}
    CHECK(wait_status(grandchild)==0);
    call(221,(word)self,(word)args,(word)env,0,0,0);CHECK(0);
  }
  CHECK(wait_status(child)==0);unchanged();
}

// RSS and LOCKS are retained Linux ABI fields. NPROC exempts the guest's
// fixed real uid 0. RTPRIO also constrains actual FIFO priority increases.
static const word group_resources[] = {5, 6, 10, 14};
static const word group_defaults[] = {~0UL, NPROC, ~0UL, 0};

static void group_queries(void)
{
  for (word i = 0; i < sizeof(group_resources) / sizeof(group_resources[0]); i++) {
    struct limit64 value = {17, 23};
    CHECK(limit(0, group_resources[i], 0, (word)&value) == 0);
    CHECK(value.cur == 0 && value.max == 2);
  }
}

static void group_limit_tests(void)
{
  phase = "group-limits";
  long child = fork_child();
  if (!child) {
    for (word i = 0; i < sizeof(group_resources) / sizeof(group_resources[0]); i++) {
      word resource = group_resources[i];
      struct limit64 value = {0, 2};
      CHECK(limit(0, resource, (word)&value, 1) == -14);
      CHECK(limit(0, resource, (word)&value, (word)&value) == 0);
      CHECK(value.cur == group_defaults[i] && value.max == group_defaults[i]);
    }
    // The parent has CAP_SYS_RESOURCE and CAP_SYS_NICE. Exercise the limit
    // checks below as an unprivileged child, after setting its hard limits.
    struct { unsigned version; int pid; } header = {0x20080522, 0};
    struct { unsigned effective, permitted, inheritable; } caps[2] = {{0}};
    CHECK(call(LINUX_SYS_capset, (word)&header, (word)caps, 0, 0, 0, 0) == 0);
    for (word i = 0; i < sizeof(group_resources) / sizeof(group_resources[0]); i++) {
      struct limit64 value = {1, 3};
      CHECK(limit(0, group_resources[i], (word)&value, 0) == -1);
    }
    group_queries();
    int priority = 1;
    long result = call(119, 0, 1, (word)&priority, 0, 0, 0);
    if (result != -95) { // FIFO admission is a single-CPU feature.
      CHECK(result == -1);
      struct limit64 raised = {1, 2};
      CHECK(limit(0, 14, (word)&raised, 0) == 0);
      CHECK(call(119, 0, 1, (word)&priority, 0, 0, 0) == 0);
      struct limit64 lowered = {0, 2};
      CHECK(limit(0, 14, (word)&lowered, 0) == 0);
      CHECK(call(119, 0, 1, (word)&priority, 0, 0, 0) == 0);
      priority = 2;
      CHECK(call(119, 0, 1, (word)&priority, 0, 0, 0) == -1);
      priority = 0;
      CHECK(call(119, 0, 0, (word)&priority, 0, 0, 0) == 0);
    }
    long grandchild = fork_child();
    if (!grandchild) {
      group_queries();
      char *argv[] = {(char *)self, "after-group-exec", 0}, *env[] = {0};
      call(221, (word)self, (word)argv, (word)env, 0, 0, 0);
      CHECK(0);
    }
    CHECK(wait_status(grandchild) == 0);
    quit(0);
  }
  CHECK(wait_status(child) == 0);
  for (word i = 0; i < sizeof(group_resources) / sizeof(group_resources[0]); i++) {
    struct limit64 value;
    CHECK(limit(0, group_resources[i], 0, (word)&value) == 0);
    CHECK(value.cur == group_defaults[i] && value.max == group_defaults[i]);
  }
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
  nofile_query(NOFILE, NOFILE);
  long child = fork_child();
  if (!child) {
    struct limit64 value = {43, 42};
    CHECK(limit(0, 7, (word)&value, 0) == -22);
    value = (struct limit64){1, NOFILE + 1};
    CHECK(limit(0, 7, (word)&value, 0) == -1);
    value = (struct limit64){42, 42};
    CHECK(limit(0, 7, 1, 0) == -14);
    CHECK(limit(0, 7, (word)&value, 1) == -14);
    nofile_query(NOFILE, NOFILE);
    // Lowering a limit must preserve already open descriptors above it.
    CHECK(call(24, 1, 70, 0, 0, 0, 0) == 70);
    CHECK(limit(0, 7, (word)&value, (word)&value) == 0);
    CHECK(value.cur == NOFILE && value.max == NOFILE);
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
  nofile_query(NOFILE, NOFILE);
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
    if(equal(argv[1],"after-stack-exec")) {
      phase="limited-exec";struct limit64 actual={0};
      CHECK(limit(0,3,0,(word)&actual)==0 && actual.cur==100*1024 && actual.max==actual.cur);
      volatile unsigned char *low=(void *)(stack_top-actual.cur);
      unsigned char saved=*low;*low=saved^0x5a;CHECK(*low==(unsigned char)(saved^0x5a));*low=saved;
      word guard = stack_top - actual.cur - 1;
      long child=fork_child();
      if(!child){*(volatile unsigned char *)guard=7;quit(99);}
      checked_fault(child, guard, 1);quit(0);
    }
    if (equal(argv[1], "after-group-exec")) {
      group_queries(); quit(0);
    }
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
  queries_and_errors(); group_limit_tests(); pointer_errors(); core_limit_tests();
  CHECK(mask_get() == blocked && pending() == BIT(10));
  fork_and_exec(); stack_bounds((word)initial); stack_setting_tests(); nofile_tests();
  CHECK(mask_get() == blocked && pending() == BIT(10) && marker == CANARY);
  get_byte(retained[0]); close_fd(retained[0]); close_fd(retained[1]);
  word set = BIT(10); struct timespec64 zero = {0, 0};
  CHECK(call(137, (word)&set, 0, (word)&zero, 8, 0, 0) == 10);
  mask_set(original_mask); CHECK(mask_get() == original_mask && pending() == 0);
  CHECK(call(260, -1, 0, 0, 0, 0, 0) == -10);
  print("linux_rlimittest: PASS query abi truncation pointers refusals fork exec stack guard resources nofile\n");
  quit(0);
}
