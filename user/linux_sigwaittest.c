// Standard Linux rt_sigsuspend ABI regression, independent of libc and shell.
#include "syscall_arch.h"
#include "kernel/linux_signal.h"

typedef unsigned long word;
#define BIT(n) (1UL << ((n) - 1))
#define USR1 10
#define USR2 12
#define ORIGINAL (BIT(USR1) | BIT(USR2))

#if defined(__loongarch__)
__asm__(".text\n.global _start\n_start:\n move $a0, $sp\n b sigwait_entry\n");
#else
__asm__(".text\n.global _start\n_start:\n .option push\n .option norelax\n"
        " lla gp, __global_pointer$\n .option pop\n mv a0, sp\n tail sigwait_entry\n");
#endif

struct action24 { word handler, flags, mask; };
struct timespec64 { long sec, nsec; };
struct pollfd { int fd; short events, revents; };
struct info_prefix { int signo, error, code, padding, pid, uid; };
struct context_prefix {
  word flags, link;
  struct { word sp; int flags, padding; word size; } stack;
  word mask[16];
};
_Static_assert(__builtin_offsetof(struct context_prefix, mask) == 40,
               "Linux LP64 ucontext mask offset");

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
  print("linux_sigwaittest: FAIL line="); print(text); print("\n"); quit(1);
}
#define CHECK(x) check(!!(x), __LINE__)

static long pid(void) { return call(172, 0, 0, 0, 0, 0, 0); }
static long send(long child, int sig) { return call(129, child, sig, 0, 0, 0, 0); }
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
{
  word mask = 0;
  CHECK(call(135, 0, 0, (word)&mask, 8, 0, 0) == 0); return mask;
}
static word pending(void)
{
  word mask = 0;
  CHECK(call(136, (word)&mask, 8, 0, 0, 0, 0) == 0); return mask;
}
static int wait_status(long child, int flags)
{
  int status = -1; long rc;
  do { rc = call(260, child, (word)&status, flags, 0, 0, 0); } while (rc == -4);
  CHECK(rc == child); return status;
}
static void close_fd(int fd) { CHECK(call(57, fd, 0, 0, 0, 0, 0) == 0); }
static void pipe_new(int fd[2]) { CHECK(call(59, (word)fd, 0, 0, 0, 0, 0) == 0); }
static void put_byte(int fd)
{ char ch = 'x'; CHECK(call(64, fd, (word)&ch, 1, 0, 0, 0) == 1); }
static void get_byte(int fd)
{ char ch = 0; CHECK(call(63, fd, (word)&ch, 1, 0, 0, 0) == 1 && ch == 'x'); }
static void delay(void)
{
  struct timespec64 req = {0, 10000000}, rem; long rc;
  while ((rc = call(101, (word)&req, (word)&rem, 0, 0, 0, 0)) == -4) req = rem;
  CHECK(rc == 0);
}

static volatile int caught;
static int select_mode;
static volatile long expected_sender;
static void handler(int sig, struct info_prefix *info, struct context_prefix *uc)
{
  CHECK(sig == USR1 && info && uc && (word)uc == (word)info + 128);
  CHECK(info->signo == USR1 && info->error == 0 && info->code == 0 &&
        info->pid == expected_sender && info->uid == 0);
  CHECK(uc->mask[0] == ORIGINAL && mask_get() == BIT(USR1));
  for (int i = 1; i < 16; i++) CHECK(uc->mask[i] == 0);
  caught++;
}

static void prepare(long sender, int restart)
{
  caught = 0; expected_sender = sender;
  mask_set(ORIGINAL);
  install(USR1, (word)handler, LINUX_SA_SIGINFO | (restart ? LINUX_SA_RESTART : 0));
}
static void suspend_once(void)
{
  // KILL and STOP must be removed from the temporary user mask.
  word temporary = BIT(9) | BIT(19);
  word select_mask[2]={(word)&temporary,8};
  CHECK((select_mode?call(72,0,0,0,0,0,(word)select_mask):
         call(133, (word)&temporary, 8, 0, 0, 0, 0)) == -4);
  CHECK(caught == 1 && mask_get() == ORIGINAL && pending() == 0);
}

static void errors_and_pending(void)
{
  prepare(pid(), 1);
  word temporary = 0;
  const word sizes[] = {0, 1, 7, 9, 16, ~0UL};
  for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
    CHECK(call(133, (word)&temporary, sizes[i], 0, 0, 0, 0) == -22);
    CHECK(mask_get() == ORIGINAL && caught == 0);
  }
  const word pointers[] = {0, 1, ~0UL, ~0UL - 3};
  for (unsigned i = 0; i < sizeof(pointers) / sizeof(pointers[0]); i++) {
    CHECK(call(133, pointers[i], 8, 0, 0, 0, 0) == -14);
    CHECK(mask_get() == ORIGINAL && caught == 0);
  }
  for (int restart = 0; restart < 2; restart++) {
    for (int attempt = 0; attempt < 8; attempt++) {
      prepare(pid(), restart);
      CHECK(send(pid(), USR1) == 0 && caught == 0 && pending() == BIT(USR1));
      suspend_once();
    }
  }
  mask_set(0);
}

// A fresh /proc open distinguishes real sleep from a caller spinning on ENOSYS.
// After the ready byte the child has no other blocking operation before suspend.
static char state(long child)
{
  char path[48], text[512];
  const char *prefix = "/proc/";
  for (int i = 0; i < 6; i++) path[i] = prefix[i];
  char *end = number(path + 6, child);
  const char *suffix = "/stat";
  while ((*end++ = *suffix++)) {}
  long fd = call(56, -100, (word)path, 0, 0, 0, 0);
  CHECK(fd >= 0);
  long n = call(63, fd, (word)text, sizeof(text) - 1, 0, 0, 0);
  close_fd(fd); CHECK(n > 0 && n < (long)sizeof(text)); text[n] = 0;
  char *last = 0;
  for (char *s = text; *s; s++) if (*s == ')') last = s;
  CHECK(last && last[1] == ' ' && last[2] && last[3] == ' ');
  return last[2];
}
static void await_sleep(long child)
{
  for (int attempt = 0; attempt < 100; attempt++) {
    char current = state(child);
    CHECK(current == 'R' || current == 'S');
    if (current == 'S') return;
    delay();
  }
  CHECK(0);
}
static void no_completion(int fd)
{
  struct pollfd done = {fd, 1, 0};
  struct timespec64 timeout = {0, 50000000};
  CHECK(call(73, (word)&done, 1, (word)&timeout, 0, 0, 0) == 0);
  CHECK(done.revents == 0);
}

static void asynchronous(int stop_continue)
{
  int ready[2], done[2]; pipe_new(ready); pipe_new(done);
  long parent = pid(), child = fork_child();
  if (!child) {
    close_fd(ready[0]); close_fd(done[0]);
    prepare(parent, 1); install(USR2, LINUX_SIG_IGN, 0);
    put_byte(ready[1]); close_fd(ready[1]);
    suspend_once(); put_byte(done[1]); close_fd(done[1]); quit(0);
  }
  close_fd(ready[1]); close_fd(done[1]); get_byte(ready[0]); close_fd(ready[0]);
  await_sleep(child);
  CHECK(send(child, USR2) == 0 && send(child, 17) == 0);
  no_completion(done[0]); await_sleep(child);
  if (stop_continue) {
    CHECK(send(child, 19) == 0 && wait_status(child, 2) == 0x137f);
    CHECK(state(child) == 'T');
    CHECK(send(child, 18) == 0 && wait_status(child, 8) == 0xffff);
    no_completion(done[0]); await_sleep(child);
  }
  CHECK(send(child, USR1) == 0); get_byte(done[0]); close_fd(done[0]);
  CHECK(wait_status(child, 0) == 0);
}

static volatile int caught_secondary;
static void restart_handler(int sig, struct info_prefix *info, struct context_prefix *uc)
{
  CHECK(info && uc && info->signo == sig && info->pid == expected_sender);
  CHECK(uc->mask[0] == BIT(USR1) && mask_get() == ORIGINAL);
  if (sig == USR2) caught_secondary++;
  else { CHECK(sig == USR1 && caught_secondary == 1); caught++; }
}

static void stopped_pending(void)
{
  int ready[2], done[2]; pipe_new(ready); pipe_new(done);
  long parent = pid(), child = fork_child();
  if (!child) {
    close_fd(ready[0]); close_fd(done[0]);
    caught = caught_secondary = 0; expected_sender = parent;
    mask_set(BIT(USR1));
    install(USR1, (word)restart_handler, LINUX_SA_SIGINFO | LINUX_SA_RESTART);
    install(USR2, (word)restart_handler, LINUX_SA_SIGINFO);
    put_byte(ready[1]); close_fd(ready[1]);
    word temporary = BIT(USR2);
    CHECK(call(133, (word)&temporary, 8, 0, 0, 0, 0) == -4);
    CHECK(caught == 1 && caught_secondary == 1 && mask_get() == BIT(USR1));
    CHECK(pending() == 0); put_byte(done[1]); close_fd(done[1]); quit(0);
  }
  close_fd(ready[1]); close_fd(done[1]); get_byte(ready[0]); close_fd(ready[0]);
  await_sleep(child);
  CHECK(send(child, 19) == 0 && wait_status(child, 2) == 0x137f);
  // Restoring the old mask after CONT exposes USR2. Its handler must return
  // to the restarted suspend, whose temporary mask still blocks USR2.
  CHECK(send(child, USR2) == 0 && send(child, 18) == 0);
  CHECK(wait_status(child, 8) == 0xffff);
  no_completion(done[0]); await_sleep(child);
  CHECK(send(child, USR1) == 0); get_byte(done[0]); close_fd(done[0]);
  CHECK(wait_status(child, 0) == 0);
}

static void fatal(void)
{
  const int signals[] = {15, 9};
  for (unsigned i = 0; i < sizeof(signals) / sizeof(signals[0]); i++) {
    int ready[2]; pipe_new(ready);
    long child = fork_child();
    if (!child) {
      close_fd(ready[0]); mask_set(ORIGINAL); install(15, 0, 0);
      put_byte(ready[1]); close_fd(ready[1]);
      word temporary = BIT(9) | BIT(19);
      call(133, (word)&temporary, 8, 0, 0, 0, 0); quit(99);
    }
    close_fd(ready[1]); get_byte(ready[0]); close_fd(ready[0]); await_sleep(child);
    CHECK(send(child, signals[i]) == 0 && wait_status(child, 0) == signals[i]);
  }
}

static void pselect_tests(void)
{
  print("linux_sigwaittest: pselect6 begin\n");
  struct timespec64 t={0,0},a,b;
  word temporary=0,args[2]={(word)&temporary,8};
  CHECK(call(72,-1,0,0,0,(word)&t,0)==-22);
  CHECK(call(72,1,0,0,0,(word)&t,0)==0);
  CHECK(call(72,0,0,0,0,~0UL,0)==-14);
  CHECK(call(72,0,0,0,0,(word)&t,~0UL)==-14);
  args[1]=7;CHECK(call(72,0,0,0,0,(word)&t,(word)args)==-22);args[1]=8;
  args[0]=~0UL;CHECK(call(72,0,0,0,0,(word)&t,(word)args)==-14);args[0]=(word)&temporary;
  t.sec=-1;CHECK(call(72,0,0,0,0,(word)&t,0)==-22);t.sec=0;
  t.nsec=1000000000;CHECK(call(72,0,0,0,0,(word)&t,0)==-22);
  t.nsec=0;CHECK(call(72,0,0,0,0,(word)&t,(word)args)==0);
  t.nsec=20000000;CHECK(call(113,1,(word)&a,0,0,0,0)==0);
  CHECK(call(72,0,0,0,0,(word)&t,0)==0 && t.sec==0 && t.nsec==0);
  CHECK(call(113,1,(word)&b,0,0,0,0)==0);
  CHECK((b.sec-a.sec)*1000000000L+b.nsec-a.nsec>=20000000);
  select_mode=1;
  for(int restart=0;restart<2;restart++){
    prepare(pid(),restart);CHECK(send(pid(),USR1)==0);suspend_once();
  }
  mask_set(0);asynchronous(1);select_mode=0;mask_set(0);
  print("linux_sigwaittest: pselect6 zero-fd timeout/errors/EINTR/mask/stop-cont PASS\n");
}

static void pselect_descriptors(void)
{
  struct timespec64 zero={0,0};
  int pipefd[2];
  CHECK(call(59,(word)pipefd,0,0,0,0,0)==0);
  long readfd=call(25,pipefd[0],0,64,0,0,0);
  CHECK(readfd>=64 && readfd<128 && pipefd[1]<64);
  word read_set[2]={0,1UL<<(readfd-64)};
  word write_set[2]={1UL<<pipefd[1],0};
  word except_set[2]={0,read_set[1]};
  CHECK(call(72,readfd+1,(word)read_set,(word)write_set,(word)except_set,(word)&zero,0)==1);
  CHECK(!read_set[1] && write_set[0]==(1UL<<pipefd[1]) && !except_set[1]);
  char byte='x';
  CHECK(call(64,pipefd[1],(word)&byte,1,0,0,0)==1);
  read_set[1]=1UL<<(readfd-64);
  CHECK(call(72,readfd+1,(word)read_set,0,0,(word)&zero,0)==1 && read_set[1]);
  CHECK(call(63,readfd,(word)&byte,1,0,0,0)==1 && byte=='x');
  CHECK(call(57,pipefd[1],0,0,0,0,0)==0);
  CHECK(call(72,readfd+1,(word)read_set,0,0,(word)&zero,0)==1 && read_set[1]);
  CHECK(call(63,readfd,(word)&byte,1,0,0,0)==0);
  CHECK(call(57,pipefd[0],0,0,0,0,0)==0);
  CHECK(call(57,readfd,0,0,0,0,0)==0);
  CHECK(call(72,readfd+1,(word)read_set,0,0,(word)&zero,0)==-9 && read_set[1]);
  CHECK(call(72,readfd+1,~0UL,0,0,(word)&zero,0)==-14);
  print("linux_sigwaittest: pselect6 descriptor sets PASS\n");
}

static void timers_and_usage(void)
{
  struct itimerval64 { struct timespec64 interval, value; };
  struct itimerval64 current, timer = {{0,30000},{0,15000}};
  struct timespec64 before, after, second = {1,0}, zero = {0,0};
  word alarm = BIT(LINUX_SIGALRM);
  mask_set(alarm);
  CHECK(call(102,0,(word)&current,0,0,0,0) == 0);
  CHECK(current.value.sec == 0 && current.value.nsec == 0);
  CHECK(call(113,1,(word)&before,0,0,0,0) == 0);
  CHECK(call(103,0,(word)&timer,0,0,0,0) == 0);
  long child = fork_child();
  if (child == 0) {
    CHECK(call(102,0,(word)&current,0,0,0,0) == 0);
    CHECK(!current.value.sec && !current.value.nsec && !current.interval.nsec);
    quit(0);
  }
  CHECK(wait_status(child,0) == 0);
  for (int i = 0; i < 2; i++)
    CHECK(call(137,(word)&alarm,0,(word)&second,8,0,0) == LINUX_SIGALRM);
  CHECK(call(113,1,(word)&after,0,0,0,0) == 0);
  CHECK((after.sec-before.sec)*1000000000L+after.nsec-before.nsec >= 45000000L);
  CHECK(call(103,0,0,(word)&current,0,0,0) == 0);
  CHECK(!current.interval.sec && current.interval.nsec <= 30000 && current.interval.nsec >= 29999);
  while (call(137,(word)&alarm,0,(word)&zero,8,0,0) == LINUX_SIGALRM) {}
  mask_set(0);
  CHECK(call(102,0,(word)&current,0,0,0,0) == 0);
  CHECK(!current.value.sec && !current.value.nsec && !current.interval.nsec);
  long usage[18];
  CHECK(call(165,0,(word)usage,0,0,0,0) == 0 && usage[4] > 0);
  CHECK(call(165,-1,(word)usage,0,0,0,0) == 0 && usage[4] > 0);
  CHECK(call(165,1,(word)usage,0,0,0,0) == 0 && usage[4] > 0);
  CHECK(call(165,10,(word)usage,0,0,0,0) == -22);
  CHECK(call(165,0,~0UL,0,0,0,0) == -14);
  print("linux_sigwaittest: ITIMER_REAL and rusage PASS\n");
}

void __attribute__((noreturn)) sigwait_entry(word *stack)
{
  CHECK(stack[0] == 1);
  errors_and_pending();
  for (int attempt = 0; attempt < 4; attempt++) asynchronous(0);
  asynchronous(1); stopped_pending(); fatal();
  pselect_tests();
  pselect_descriptors();
  timers_and_usage();
  print("linux_sigwaittest: PASS errors pending masks async ignored stop-cont fatal\n");
  quit(0);
}
