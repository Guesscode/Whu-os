// Exercise the raw LP64 ABI and real alarm delivery independently of libc.
#include "syscall_arch.h"
#include "kernel/syscall.h"
#include "kernel/linux_signal.h"

typedef unsigned long word;
struct timeval64 { long sec, usec; };
struct itimerval64 { struct timeval64 interval, value; };
struct timespec64 { long sec, nsec; };
struct action24 { word handler, flags, mask; };
struct info128 { int signo, error, code, padding, sender; char rest[108]; };
struct pollfd { int fd; short events, revents; };

#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0,$sp\n b itimertest_entry\n"
        ".global itimertest_clone\nitimertest_clone:\n"
        "li.d $a7,220\nsyscall 0\nbnez $a0,1f\n"
        "ld.d $t0,$sp,0\naddi.d $sp,$sp,16\njirl $ra,$t0,0\nbreak 0\n"
        "1: jirl $zero,$ra,0\n");
#else
__asm__(".global _start\n_start:\n.option push\n.option norelax\n"
        "lla gp,__global_pointer$\n.option pop\nmv a0,sp\ntail itimertest_entry\n"
        ".global itimertest_clone\nitimertest_clone:\n"
        "li a7,220\necall\nbnez a0,1f\nld t0,0(sp)\naddi sp,sp,16\njalr t0\nebreak\n1: ret\n");
#endif
long itimertest_clone(word, word, word, word, word);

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

#define SYS(n,a,b,c,d,e,f) call(LINUX_SYS_##n,(word)(a),(word)(b),(word)(c),(word)(d),(word)(e),(word)(f))
#define CHECK(test) do { if (!(test)) fail(__LINE__); } while (0)

static const word alarm_mask = 1UL << (LINUX_SIGALRM - 1);
static volatile int caught;
static char payload[16384];
static char worker_stack[8192] __attribute__((aligned(16)));

static void
say(const char *text)
{
  word len = 0;
  while (text[len]) len++;
  SYS(write,1,text,len,0,0,0);
}

static void __attribute__((noreturn))
finish(int status)
{
  SYS(exit_group,status,0,0,0,0,0);
  for (;;) {}
}

static void __attribute__((noreturn))
fail(int line)
{
  char digits[12];
  int i = sizeof(digits) - 1;
  digits[i] = 0;
  do { digits[--i] = '0' + line % 10; line /= 10; } while (line);
  say("linux_itimertest: FAIL line "); say(digits + i); say("\n");
  finish(1);
}

static long
now_us(void)
{
  struct timespec64 t;
  CHECK(SYS(clock_gettime,1,&t,0,0,0,0) == 0);
  return t.sec * 1000000 + t.nsec / 1000;
}

static long
sleep_us(long us)
{
  struct timespec64 t = {us / 1000000, us % 1000000 * 1000};
  return SYS(nanosleep,&t,0,0,0,0,0);
}

static void
mask(int how)
{
  CHECK(SYS(rt_sigprocmask,how,&alarm_mask,0,8,0,0) == 0);
}

static long
timer(long initial, long interval, struct itimerval64 *old)
{
  struct itimerval64 value = {
    {interval / 1000000, interval % 1000000},
    {initial / 1000000, initial % 1000000}
  };
  return SYS(setitimer,0,&value,old,0,0,0);
}

static long
micros(struct timeval64 value)
{
  return value.sec * 1000000 + value.usec;
}

static long
take_alarm(long timeout)
{
  struct info128 info;
  struct timespec64 t = {timeout / 1000000, timeout % 1000000 * 1000};
  long rc = SYS(rt_sigtimedwait,&alarm_mask,&info,&t,8,0,0);
  if (rc == LINUX_SIGALRM)
    CHECK(info.signo == LINUX_SIGALRM && info.error == 0 &&
          info.code == LINUX_SI_KERNEL && info.sender == 0);
  return rc;
}

static void
handler(int sig, struct info128 *info)
{
  CHECK(sig == LINUX_SIGALRM && info->signo == sig &&
        info->code == LINUX_SI_KERNEL && info->sender == 0);
  caught++;
}

static void
install(word flags)
{
  struct action24 act = {(word)handler, flags | LINUX_SA_SIGINFO | LINUX_SA_INTERRUPT, 0}, old;
  CHECK(SYS(rt_sigaction,LINUX_SIGALRM,&act,0,8,0,0) == 0);
  CHECK(SYS(rt_sigaction,LINUX_SIGALRM,0,&old,8,0,0) == 0);
  CHECK(old.handler == (word)handler && old.flags == (flags | LINUX_SA_SIGINFO));
}

static long
fork_child(void)
{
  long id = SYS(clone,17,0,0,0,0,0);
  CHECK(id >= 0);
  return id;
}

static int
wait_child(long id, int options)
{
  int status;
  long rc;
  do { rc = SYS(wait4,id,&status,options,0,0,0); } while (rc == -4);
  CHECK(rc == id);
  return status;
}

static void
abi_and_periodic(void)
{
  struct itimerval64 old, alias = {{0,50000},{1,0}};
  CHECK(SYS(setitimer,0,&alias,&alias,0,0,0) == 0);
  CHECK(!micros(alias.interval) && !micros(alias.value));
  CHECK(SYS(setitimer,3,0,0,0,0,0) == -22);
  CHECK(SYS(setitimer,1,0,0,0,0,0) == -95);
  CHECK(SYS(setitimer,2,0,0,0,0,0) == -95);
  CHECK(SYS(setitimer,0,1,0,0,0,0) == -14);
  CHECK(timer(-1,0,0) == -22);
  struct itimerval64 invalid = {{0,1000000},{0,1}};
  CHECK(SYS(setitimer,0,&invalid,0,0,0,0) == -22);
  CHECK(timer(1000000,0,(void *)1) == -14);
  CHECK(SYS(setitimer,0,0,&old,0,0,0) == 0);
  CHECK(!micros(old.interval) && micros(old.value) > 0 && micros(old.value) <= 1000000);
  CHECK(SYS(setitimer,0,0,&old,0,0,0) == 0 && !micros(old.value));
  struct itimerval64 huge = {{0,0},{0x7fffffffffffffffL,999999}};
  CHECK(SYS(setitimer,0,&huge,0,0,0,0) == 0);
  CHECK(timer(0,0,&old) == 0 && old.value.sec > 9000000000L && old.value.usec < 1000000);

  mask(0);
  long start = now_us();
  CHECK(timer(25000,0,0) == 0 && take_alarm(1000000) == LINUX_SIGALRM);
  CHECK(now_us() - start >= 25000 && take_alarm(0) == -11);
  CHECK(timer(5000,20000,0) == 0 && sleep_us(125000) == 0);
  CHECK(take_alarm(0) == LINUX_SIGALRM);
  CHECK(take_alarm(1000000) == LINUX_SIGALRM);
  CHECK(timer(0,20000,&old) == 0 && micros(old.interval) == 20000);
  CHECK(timer(0,0,&old) == 0 && !micros(old.interval) && !micros(old.value));

  // Isolate the period while pending, then cancel without dropping the signal.
  CHECK(timer(10000,20000,0) == 0 && sleep_us(125000) == 0);
  CHECK(timer(0,0,&old) == 0 && !micros(old.value) && micros(old.interval) == 20000);
  CHECK(take_alarm(0) == LINUX_SIGALRM && take_alarm(120000) == -11);
  say("itimer ABI/periodic PASS\n");
}

static void
exec_case(void)
{
  char *argv[] = {"/linux_itimertest", "after-exec", 0};
  char *env[] = {0};
  long child = fork_child();
  if (!child) {
    struct itimerval64 old;
    CHECK(timer(0,0,&old) == 0 && !micros(old.value));
    CHECK(timer(90000,0,0) == 0);
    CHECK(SYS(execve,"/nonexistent-itimer",argv,env,0,0,0) == -2);
    CHECK(take_alarm(1000000) == LINUX_SIGALRM);
    CHECK(timer(200000,0,0) == 0);
    SYS(execve,argv[0],argv,env,0,0,0);
    finish(2);
  }
  CHECK(wait_child(child,0) == 0);
  say("itimer fork/exec PASS\n");
}

static void
worker(void)
{
  CHECK(take_alarm(1000000) == LINUX_SIGALRM);
  finish(0);
}

static void
groups(void)
{
  long child = fork_child();
  if (!child) {
    word *stack = (word *)(worker_stack + sizeof(worker_stack) - 16);
    stack[0] = (word)worker;
    CHECK(timer(70000,0,0) == 0);
    CHECK(itimertest_clone(0x10900,(word)stack,0,0,0) > 0);
    SYS(exit,0,0,0,0,0,0);
    finish(3);
  }
  CHECK(wait_child(child,0) == 0);

  for (int i = 0; i < 8; i++) {
    child = fork_child();
    if (!child) {
      CHECK(timer(5000000,5000,0) == 0);
      finish(0);
    }
    CHECK(wait_child(child,0) == 0);
  }

  int pipe[2];
  char ready = 'x';
  CHECK(SYS(pipe2,pipe,0,0,0,0,0) == 0);
  child = fork_child();
  if (!child) {
    CHECK(timer(80000,0,0) == 0);
    CHECK(SYS(write,pipe[1],&ready,1,0,0,0) == 1);
    // The stop can interrupt sigtimedwait. Retry with the original deadline.
    long deadline = now_us() + 2000000, result;
    do {
      long left = deadline - now_us();
      CHECK(left > 0);
      result = take_alarm(left);
    } while (result == -4);
    CHECK(result == LINUX_SIGALRM);
    finish(0);
  }
  CHECK(SYS(read,pipe[0],&ready,1,0,0,0) == 1);
  CHECK(SYS(kill,child,LINUX_SIGSTOP,0,0,0,0) == 0);
  CHECK((wait_child(child,2) & 0xff) == 0x7f);
  CHECK(sleep_us(220000) == 0);
  CHECK(SYS(kill,child,LINUX_SIGCONT,0,0,0,0) == 0);
  CHECK(wait_child(child,0) == 0);
  CHECK(SYS(close,pipe[0],0,0,0,0,0) == 0);
  CHECK(SYS(close,pipe[1],0,0,0,0,0) == 0);
  say("itimer thread/exit/stop PASS\n");
}

static void
interrupted_io(void)
{
  int pipe[2];
  char ch = 0;
  install(0);
  mask(1);
  CHECK(SYS(pipe2,pipe,0,0,0,0,0) == 0);
  CHECK(timer(30000,0,0) == 0);
  CHECK(SYS(read,pipe[0],&ch,1,0,0,0) == -4 && caught == 1);
  CHECK(timer(30000,0,0) == 0);
  long n = SYS(write,pipe[1],payload,sizeof(payload),0,0,0);
  CHECK(n > 0 && n < sizeof(payload) && caught == 2);
  CHECK(SYS(read,pipe[0],payload,n,0,0,0) == n);
  struct pollfd item = {pipe[0],1,0};
  CHECK(timer(30000,0,0) == 0 && SYS(ppoll,&item,1,0,0,8,0) == -4 && caught == 3);
  CHECK(timer(30000,0,0) == 0 && sleep_us(2000000) == -4 && caught == 4);

  int socket = SYS(socket,2,2,0,0,0,0);
  CHECK(socket >= 0);
  CHECK(timer(30000,0,0) == 0);
  CHECK(SYS(recvfrom,socket,&ch,1,0,0,0) == -4 && caught == 5);
  CHECK(SYS(close,socket,0,0,0,0,0) == 0);

  install(LINUX_SA_RESTART);
  long child = fork_child();
  if (!child) {
    CHECK(sleep_us(300000) == 0);
    CHECK(SYS(write,pipe[1],"z",1,0,0,0) == 1);
    finish(0);
  }
  CHECK(timer(30000,0,0) == 0);
  CHECK(SYS(read,pipe[0],&ch,1,0,0,0) == 1 && ch == 'z' && caught == 6);
  CHECK(wait_child(child,0) == 0);
  CHECK(SYS(close,pipe[0],0,0,0,0,0) == 0);
  CHECK(SYS(close,pipe[1],0,0,0,0,0) == 0);
  CHECK(timer(20000,30000,0) == 0);
  while (caught < 9)
    CHECK(sleep_us(1000000) == -4);
  CHECK(timer(0,0,0) == 0);
  say("itimer interrupt/restart PASS\n");
}

void __attribute__((noreturn))
itimertest_entry(word *stack)
{
  if (stack[0] == 2) {
    CHECK(take_alarm(1000000) == LINUX_SIGALRM);
    finish(0);
  }
  abi_and_periodic();
  CHECK(timer(5000000,0,0) == 0);
  exec_case();
  CHECK(timer(0,0,0) == 0);
  groups();
  interrupted_io();
  say("linux_itimertest: PASS\n");
  finish(0);
}
