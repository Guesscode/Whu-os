// Standard Linux ELF signal ABI regression; no libc or private trapframe ABI.
#include "syscall_arch.h"
#include "kernel/linux_signal.h"
#include "kernel/syscall.h"

typedef unsigned long word;

void *memset(void *destination, int byte, word size)
{
  volatile unsigned char *out = destination;
  while (size--)
    *out++ = byte;
  return destination;
}

#define BIT(n) (1UL << ((n)-1))
#define USR1 10
#define USR2 12
#define CANARY 0x7b8a9c0d12345678UL
#define OFFSET(t, f) __builtin_offsetof(t, f)

#if defined(__loongarch__)
__asm__(".text\n.global _start\n_start:\n move $a0, $sp\n b signal_entry\n");
#else
__asm__(".text\n.global _start\n_start:\n .option push\n .option norelax\n"
        " lla gp, __global_pointer$\n .option pop\n mv a0, sp\n tail signal_entry\n");
#endif

struct action24 { word handler, flags, mask; };
struct action32 { word handler, flags, restorer, mask; };
struct timespec64 { long sec, nsec; };
struct user_info {
  int signo, error, code, padding;
  int pid, uid;
  union {
    struct { int status, padding2; };
    word value;
  };
  word utime, stime;
  unsigned char reserved[80];
};
struct user_stack { word sp; int flags, padding; word size; };
#if defined(__loongarch__)
struct user_machine {
  word pc, regs[32];
  unsigned int flags, padding;
} __attribute__((aligned(16)));
struct user_extension { unsigned int magic, size; word padding; };
struct user_fp { word regs[32], fcc; unsigned int fcsr, padding; };
#else
struct user_fp {
  word regs[32];
  unsigned int fcsr, unused[67];
} __attribute__((aligned(16)));
struct user_machine { word regs[32]; struct user_fp fp; };
#endif
struct user_context {
  word flags, link;
  struct user_stack stack;
  word mask[16];
  struct user_machine machine;
#if defined(__loongarch__)
  struct user_extension fp_header;
  struct user_fp fp;
  struct user_extension end;
#endif
};
_Static_assert(sizeof(struct action24)==24 && sizeof(struct action32)==32,
               "raw Linux sigaction dialects");
_Static_assert(sizeof(struct user_info)==128 && sizeof(struct user_stack)==24,
               "Linux siginfo and stack_t");
_Static_assert(OFFSET(struct user_context,mask)==40 &&
               OFFSET(struct user_context,machine)==176,"Linux ucontext");
#if defined(__loongarch__)
_Static_assert(OFFSET(struct user_context,fp_header)==448 &&
               OFFSET(struct user_context,fp)==464 &&
               OFFSET(struct user_context,end)==736 &&
               sizeof(struct user_context)==752,"LA FPU extension chain");
#else
_Static_assert(OFFSET(struct user_context,machine.fp)==432 &&
               OFFSET(struct user_context,machine.fp.fcsr)==688 &&
               sizeof(struct user_context)==960,"RV FP signal context");
#endif

static long
call(word nr, word x0, word x1, word x2, word x3, word x4, word x5)
{
  register word a0 asm(UREG("a0"))=x0, a1 asm(UREG("a1"))=x1;
  register word a2 asm(UREG("a2"))=x2, a3 asm(UREG("a3"))=x3;
  register word a4 asm(UREG("a4"))=x4, a5 asm(UREG("a5"))=x5;
  register word a7 asm(UREG("a7"))=nr;
  asm volatile(USER_SYSCALL : "+r"(a0) : "r"(a1), "r"(a2), "r"(a3),
               "r"(a4), "r"(a5), "r"(a7) : "memory");
  return a0;
}
static void print(const char *s)
{ word n=0;while(s[n])n++;call(64,1,(word)s,n,0,0,0); }
static void __attribute__((noreturn)) quit(int status)
{ call(94,status,0,0,0,0,0);for(;;){} }
static void check(int ok, int line)
{
  if(ok)return;
  char out[24],reverse[24];int n=0,i=0;
  do {reverse[n++]='0'+line%10;line/=10;}while(line);
  while(n)out[i++]=reverse[--n];
  out[i]=0;print("linux_signaltest: FAIL line=");print(out);print("\n");quit(1);
}
#define CHECK(x) check(!!(x),__LINE__)
static long pid(void) { return call(172,0,0,0,0,0,0); }
static long send(long target,int sig) { return call(129,target,sig,0,0,0,0); }
static long fork_child(void)
{ long child=call(220,17,0,0,0,0,0);CHECK(child>=0);return child; }
static long action(int sig, const struct action24 *act, struct action24 *old)
{ return call(134,sig,(word)act,(word)old,8,0,0); }
static void install(int sig, word handler, word flags, word mask)
{ struct action24 a={handler,flags,mask};CHECK(action(sig,&a,0)==0); }
static void mask_set(word mask)
{ CHECK(call(135,2,(word)&mask,0,8,0,0)==0); }
static word mask_get(void)
{ word mask=0;CHECK(call(135,0,0,(word)&mask,8,0,0)==0);return mask; }
static word pending(void)
{ word mask=0;CHECK(call(136,(word)&mask,8,0,0,0,0)==0);return mask; }
static int wait_status(long child, int flags)
{
  int status=-1;long result;
  do {result=call(260,child,(word)&status,flags,0,0,0);}while(result==-4);
  CHECK(result==child);return status;
}
static void wait_ok(long child) { CHECK(wait_status(child,0)==0); }
static void close_fd(int fd) { CHECK(call(57,fd,0,0,0,0,0)==0); }
static void pipe_new(int fd[2]) { CHECK(call(59,(word)fd,0,0,0,0,0)==0); }
static void put_byte(int fd)
{ char c='x';CHECK(call(64,fd,(word)&c,1,0,0,0)==1); }
static void get_byte(int fd)
{ char c=0;CHECK(call(63,fd,(word)&c,1,0,0,0)==1 && c=='x'); }
static void delay(long nsec)
{
  struct timespec64 req={0,nsec},rem;
  long result;
  while((result=call(101,(word)&req,(word)&rem,0,0,0,0))==-4)req=rem;
  CHECK(result==0);
}
static int same(const char *a,const char *b)
{ while(*a && *a==*b){a++;b++;}return *a==*b; }

enum { BASIC, INFO, CONTEXT, ACTION_MASK, NEST, RESET, CHILD, PPOLL, BAD_PC, BAD_FP };
static volatile int mode,count,depth,maxdepth,last_signal;
static volatile long sender;
static volatile int child_status;
extern long register_probe(long);
extern void clobber_registers(void);
extern void bad_return(void);
#if !defined(__loongarch__)
extern void user_restorer(void);
#endif

static void handler(int sig,struct user_info *info,struct user_context *uc)
{
  count++;last_signal=sig;
  if(mode==BASIC)return;
  CHECK(info && uc && (word)uc==(word)info+128 && !((word)uc&15));
  CHECK(info->signo==sig && info->error==0 && info->pid==sender && info->uid==0);
  CHECK(uc->flags==0 && uc->link==0 && uc->stack.flags==2 &&
        uc->stack.sp==0 && uc->stack.size==0);
  for(int i=1;i<16;i++)CHECK(uc->mask[i]==0);
  if(mode==CHILD) {
    CHECK(sig==17 && info->code==LINUX_CLD_EXITED && info->status==child_status);
    return;
  }
  CHECK(info->code==0);
  if(mode==ACTION_MASK) {
    CHECK(uc->mask[0]==0 && mask_get()==(BIT(USR1)|BIT(USR2)));return;
  }
  if(mode==PPOLL) {
    CHECK(uc->mask[0]==(BIT(USR1)|BIT(USR2)) && mask_get()==BIT(USR1));return;
  }
  if(mode==NEST) {
    depth++;if(depth>maxdepth)maxdepth=depth;
    if(count==1)CHECK(send(pid(),USR1)==0);
    depth--;return;
  }
  if(mode==RESET) {
    struct action24 old;
    CHECK(action(USR1,0,&old)==0 && old.handler==0 &&
          (old.flags&LINUX_SA_RESETHAND));return;
  }
  if(mode==BAD_PC) {
#if defined(__loongarch__)
    uc->machine.pc=0;
#else
    uc->machine.regs[0]=0;
#endif
    return;
  }
  if(mode==BAD_FP) {
#if defined(__loongarch__)
    uc->end.magic=1;
#else
    uc->machine.fp.unused[66]=1;
#endif
    return;
  }
  if(mode!=CONTEXT)return;
#if defined(__loongarch__)
  CHECK(uc->machine.regs[2]==0x11223344 && uc->machine.regs[15]==0x33445566);
  CHECK(uc->machine.regs[0]==0 && uc->machine.flags==1);
  CHECK(uc->fp_header.magic==0x46505501 && uc->fp_header.size==288 &&
        uc->fp_header.padding==0 && uc->end.magic==0 && uc->end.size==0);
  CHECK(uc->fp.regs[0]==0x3ff0000000000000UL &&
        uc->fp.regs[23]==0x4000000000000000UL && uc->fp.fcsr==0x200 &&
        (uc->fp.fcc&1)==1);
  uc->machine.regs[4]=0x12345;uc->fp.regs[0]=0x4008000000000000UL;
#else
  CHECK(uc->machine.regs[4]==0x11223344 && uc->machine.regs[28]==0x33445566);
  CHECK(uc->machine.fp.regs[0]==0x3ff0000000000000UL &&
        uc->machine.fp.regs[31]==0x4000000000000000UL && uc->machine.fp.fcsr==0x40);
  uc->machine.regs[10]=0x12345;uc->machine.fp.regs[0]=0x4008000000000000UL;
#endif
  // Deliberately damage live caller-saved state: sigreturn must restore the
  // ABI context, including the a0/FP changes above and the original TLS value.
  clobber_registers();
}

static void basic_tests(void)
{
  struct { struct action24 act; word guard; } old={{0},CANARY};
  mode=BASIC;count=0;
  install(USR1,(word)handler,0,0); // Explicitly establish the standard dialect.
  CHECK(action(USR1,0,&old.act)==0 && old.guard==CANARY &&
        old.act.handler==(word)handler && old.act.flags==0 && old.act.mask==0);
  CHECK(send(pid(),USR1)==0 && count==1 && last_signal==USR1);
  mode=INFO;sender=pid();count=0;
  install(USR1,(word)handler,LINUX_SA_SIGINFO,0);
  CHECK(send(pid(),USR1)==0 && count==1);
  mode=CONTEXT;count=0;
  CHECK(register_probe(pid())==0 && count==1);
  mode=BASIC;
  for(int sig=1;sig<=31;sig++) {
    if(sig==9 || sig==19)continue;
    install(sig,(word)handler,0,0);count=0;
    CHECK(send(pid(),sig)==0 && count==1 && last_signal==sig);
    install(sig,0,0,0);
  }
  install(USR1,(word)handler,0,0);count=0;
  mask_set(BIT(USR1)|BIT(9)|BIT(19)|BIT(64));
  CHECK(mask_get()==(BIT(USR1)|BIT(64)));
  CHECK(send(pid(),USR1)==0 && send(pid(),USR1)==0 && count==0);
  CHECK(pending()==BIT(USR1));
  word bit=BIT(USR1);CHECK(call(135,1,(word)&bit,0,8,0,0)==0);
  CHECK(count==1 && pending()==0 && mask_get()==BIT(64));mask_set(0);
  mode=ACTION_MASK;sender=pid();
  install(USR1,(word)handler,LINUX_SA_SIGINFO,BIT(USR2));
  CHECK(send(pid(),USR1)==0 && mask_get()==0);
  for(int nested=0;nested<2;nested++) {
    mode=NEST;count=depth=maxdepth=0;
    install(USR1,(word)handler,LINUX_SA_SIGINFO|(nested?LINUX_SA_NODEFER:0),0);
    CHECK(send(pid(),USR1)==0 && count==2 && depth==0 && maxdepth==nested+1);
  }
  long child=fork_child();
  if(!child) {
    mode=RESET;sender=pid();count=0;
    install(USR1,(word)handler,LINUX_SA_SIGINFO|LINUX_SA_RESETHAND,0);
    CHECK(send(pid(),USR1)==0 && count==1);
    send(pid(),USR1);quit(2);
  }
  CHECK((wait_status(child,0)&127)==USR1);
  mode=BASIC;install(USR1,(word)handler,0,0);
}

static void inheritance_tests(const char *self)
{
  mode=BASIC;count=0;mask_set(BIT(USR1));
  install(USR1,(word)handler,0,0);install(USR2,1,0,0);
  CHECK(send(pid(),USR1)==0 && pending()==BIT(USR1));
  long child=fork_child();
  if(!child) {
    struct action24 old;
    CHECK(action(USR1,0,&old)==0 && old.handler==(word)handler);
    CHECK(mask_get()==BIT(USR1) && pending()==0);
    mask_set(0);CHECK(count==0 && send(pid(),USR1)==0 && count==1);quit(0);
  }
  wait_ok(child);CHECK(pending()==BIT(USR1) && count==0);
  char *bad[]={"/linux_signaltest/missing",0};
  CHECK(call(221,(word)bad[0],(word)bad,0,0,0,0)<0);
  struct action24 old;
  CHECK(action(USR1,0,&old)==0 && old.handler==(word)handler &&
        mask_get()==BIT(USR1) && pending()==BIT(USR1));
  child=fork_child();
  if(!child) {
    CHECK(pending()==0 && send(pid(),USR1)==0);
    char *argv[]={(char *)self,"after-exec",0};
    call(221,(word)self,(word)argv,0,0,0,0);quit(2);
  }
  wait_ok(child);CHECK(pending()==BIT(USR1));
  mask_set(0);CHECK(count==1 && pending()==0);install(USR2,0,0,0);
#if !defined(__loongarch__)
  child=fork_child();
  if(!child) {
    struct action32 a={(word)handler,LINUX_SA_RESTORER,(word)user_restorer,0};
    struct {struct action32 act;word guard;} query={{0},CANARY};
    count=0;
    CHECK(call(134,USR1,(word)&a,0,8,0,0)==0);
    CHECK(call(134,USR1,0,(word)&query.act,8,0,0)==0 && query.guard==CANARY &&
          query.act.handler==a.handler && query.act.restorer==a.restorer &&
          query.act.flags==a.flags && query.act.mask==0);
    CHECK(send(pid(),USR1)==0 && count==1);
    long nested=fork_child();
    if(!nested) {
      query.act.restorer=0;
      CHECK(call(134,USR1,0,(word)&query.act,8,0,0)==0 &&
            query.act.restorer==(word)user_restorer && query.guard==CANARY);quit(0);
    }
    wait_ok(nested);
    char *argv[]={(char *)self,"after-legacy",0};
    call(221,(word)self,(word)argv,0,0,0,0);quit(2);
  }
  wait_ok(child);
#endif
}

static void child_tests(void)
{
  mask_set(BIT(17));mode=CHILD;count=0;child_status=7;
  install(17,(word)handler,LINUX_SA_SIGINFO,0);
  long child=fork_child();if(!child)quit(7);
  sender=child;CHECK(wait_status(child,0)==7<<8);mask_set(0);CHECK(count==1);
  for(int no_wait=0;no_wait<2;no_wait++) {
    mask_set(BIT(17));count=0;child_status=9;
    install(17,no_wait?(word)handler:1,
            no_wait?(LINUX_SA_SIGINFO|LINUX_SA_NOCLDWAIT):0,0);
    int exited[2];pipe_new(exited);
    child=fork_child();
    if(!child) {
      close_fd(exited[0]);delay(50000000);put_byte(exited[1]);quit(9);
    }
    close_fd(exited[1]);
    sender=child;int status=-1;
    CHECK(call(260,child,(word)&status,0,0,0,0)==-10);
    // A zero-timeout readiness check catches ECHILD before the exit marker;
    // a blocking read by itself would hide that premature return.
    struct {int fd;short events,revents;} marker={exited[0],1,0};
    struct timespec64 immediate={0,0};
    CHECK(call(73,(word)&marker,1,(word)&immediate,0,0,0)==1 &&
          (marker.revents&1));
    get_byte(exited[0]);close_fd(exited[0]);
    // The final kernel-stack release may be delegated to init after ECHILD.
    long exists=0;
    for(int tries=0;tries<100 && (exists=send(child,0))==0;tries++)delay(10000000);
    CHECK(exists==-3);
    mask_set(0);CHECK(count==no_wait);
  }
  install(17,0,0,0);mode=BASIC;
  int ready[2],control[2];pipe_new(ready);pipe_new(control);
  child=fork_child();
  if(!child) {
    close_fd(ready[0]);close_fd(control[1]);put_byte(ready[1]);close_fd(ready[1]);
    get_byte(control[0]);quit(2);
  }
  close_fd(ready[1]);close_fd(control[0]);get_byte(ready[0]);close_fd(ready[0]);
  CHECK(send(child,19)==0 && wait_status(child,2)==0x137f);
  int status=-1;CHECK(call(260,child,(word)&status,3,0,0,0)==0);
  CHECK(send(child,18)==0 && wait_status(child,8)==0xffff);
  CHECK(call(260,child,(word)&status,9,0,0,0)==0);
  CHECK(send(child,19)==0 && wait_status(child,2)==0x137f);
  CHECK(send(child,9)==0 && (wait_status(child,0)&127)==9);close_fd(control[1]);
}

static void error_tests(void)
{
  mode=BASIC;count=0;install(USR1,(word)handler,0,0);
  CHECK(send(pid(),0)==0 && count==0 && send(0x7fffffff,0)==-3);
  CHECK(send(0x7fffffff,USR1)==-3 && send(-0x7fffffff,USR1)==-3 && send(-1,0)==-38);
  long group_child = fork_child();
  if (!group_child) {
    CHECK(call(LINUX_SYS_setpgid,0,0,0,0,0,0)==0);
    CHECK(send(0,USR1)==0 && count==1 && last_signal==USR1);
    quit(0);
  }
  wait_ok(group_child);
  CHECK(send(1,0)==0 && send(1,9)==-1 && send(1,19)==-1);
  CHECK(send(pid(),65)==-22 && send(pid(),-1)==-22);
  struct action24 a={(word)handler,0,0},old;
  CHECK(action(0,&a,0)==-22 && action(65,&a,0)==-22);
  CHECK(action(9,&a,0)==-22 && action(19,&a,0)==-22);
  for(int sig=32;sig<=64;sig++) {
    CHECK(action(sig,&a,0)==0);
    int before=count;
    if(sig<LINUX_RT_SIGNAL_MIN)
      CHECK(send(pid(),sig)==-95 && count==before); // Reserved libc signals.
    else
      CHECK(send(pid(),sig)==0 && count==before+1 && last_signal==sig);
  }
  for(int sig=32;sig<=33;sig++) {
    word blocked=BIT(sig),pending=0;int before=count;
    CHECK(call(135,0,(word)&blocked,0,8,0,0)==0);
    long own=call(178,0,0,0,0,0,0);
    CHECK(call(131,pid(),own,sig,0,0,0)==0 && count==before);
    CHECK(call(136,(word)&pending,8,0,0,0,0)==0 && (pending&blocked));
    CHECK(call(135,1,(word)&blocked,0,8,0,0)==0);
    CHECK(count==before+1 && last_signal==sig);
  }
  CHECK(call(134,USR1,~0UL,0,8,0,0)==-14);
  CHECK(call(134,USR1,(word)&a,0,16,0,0)==-22);
  a.flags=LINUX_SA_INTERRUPT;
  CHECK(action(USR1,&a,0)==0 && action(USR1,0,&old)==0 && old.flags==0);
  a.flags=0;a.handler=1;CHECK(call(134,USR1,(word)&a,~0UL,8,0,0)==-14);
  CHECK(action(USR1,0,&old)==0 && old.handler==(word)handler);
  CHECK(call(135,0,~0UL,0,8,0,0)==-14);
  word bits=0;CHECK(call(135,3,(word)&bits,0,8,0,0)==-22);
  CHECK(call(135,0,0,~0UL,8,0,0)==-14);
  CHECK(call(136,~0UL,8,0,0,0,0)==-14);
  CHECK(call(136,~0UL,0,0,0,0,0)==0 && call(136,(word)&bits,9,0,0,0,0)==-22);
#if !defined(__loongarch__)
  struct action32 legacy={(word)handler,LINUX_SA_RESTORER,0,0};
  CHECK(call(134,USR1,(word)&legacy,0,8,0,0)==-22);
#endif
  for(int fault=0;fault<4;fault++) {
    long child=fork_child();
    if(!child) {
      if(fault==0)bad_return();
      sender=pid();mode=fault==2?BAD_PC:BAD_FP;
      install(USR1,fault==1?0x1234:(word)handler,LINUX_SA_SIGINFO,0);
      send(pid(),USR1);quit(2);
    }
    CHECK((wait_status(child,0)&127)==11);
  }
  mode=BASIC;
}

static long
take_realtime(word mask, struct user_info *info)
{
  struct timespec64 immediate = {0,0};
  return call(137,(word)&mask,(word)info,(word)&immediate,8,0,0);
}

static long
send_queued(long target, int sig, struct user_info *info)
{
  return call(138, target, sig, (word)info, 0, 0, 0);
}

static void
queued_payload_tests(void)
{
  const int sig = 48;
  const long self = pid();
  const word mask = BIT(sig) | BIT(USR1);
  const word saved = mask_get();
  struct user_info wire = {.code = -1, .pid = self, .uid = 57, .error = 9, .value = 777};
  struct user_info seen;
  mask_set(saved | mask);
  CHECK(send_queued(0x7fffffff, 65, 0) == -14);
  CHECK(send_queued(0x7fffffff, 65, &wire) == -3);
  CHECK(send_queued(self, 65, &wire) == -22);
  CHECK(send_queued(-self, sig, &wire) == -3);
  CHECK(send_queued(self, 0, &wire) == 0 && !(pending() & mask));
  wire.code = 0;
  CHECK(send_queued(0x7fffffff, sig, &wire) == -1);
  wire.code = LINUX_SI_TKILL;
  CHECK(send_queued(0x7fffffff, sig, &wire) == -1);
  CHECK(send_queued(self, sig, &wire) == 0);
  CHECK(take_realtime(BIT(sig), &seen) == sig && seen.code == LINUX_SI_TKILL && seen.value == 777);
  wire.code = -1;
  CHECK(send_queued(self, sig, &wire) == 0);
  wire.value = 0x1234567890abcdefUL;
  CHECK(send_queued(self, sig, &wire) == 0);
  CHECK(take_realtime(BIT(sig), &seen) == sig && seen.signo == sig && seen.code == -1 &&
        seen.pid == self && seen.uid == 57 && seen.error == 9 && seen.value == 777);
  CHECK(take_realtime(BIT(sig), &seen) == sig && seen.value == wire.value);
  CHECK(take_realtime(mask, &seen) == -11);
  CHECK(send_queued(self, USR1, &wire) == 0);
  wire.value = 91;
  CHECK(send_queued(self, USR1, &wire) == 0);
  CHECK(take_realtime(BIT(USR1), &seen) == USR1 && seen.value == 0x1234567890abcdefUL);
  CHECK(take_realtime(mask, &seen) == -11);
  mask_set(saved);
  print("linux_signaltest: SI_QUEUE payload, ordering and errors PASS\n");
}

static void blocking_tests(void)
{
  mode=BASIC;mask_set(0);long parent=pid();
  for(int restart=0;restart<2;restart++) {
    count=0;install(USR1,(word)handler,restart?LINUX_SA_RESTART:0,0);
    int data[2],gate[2];pipe_new(data);pipe_new(gate);
    long child=fork_child();
    if(!child) {
      close_fd(data[0]);close_fd(gate[1]);get_byte(gate[0]);close_fd(gate[0]);
      delay(50000000);CHECK(send(parent,USR1)==0);
      delay(50000000);put_byte(data[1]);close_fd(data[1]);quit(0);
    }
    close_fd(data[1]);close_fd(gate[0]);put_byte(gate[1]);close_fd(gate[1]);
    char c=0;long result=call(63,data[0],(word)&c,1,0,0,0);
    CHECK(count==1 && (restart?(result==1 && c=='x'):result==-4));
    if(!restart)get_byte(data[0]);
    close_fd(data[0]);wait_ok(child);
  }
  int fd[2];pipe_new(fd);close_fd(fd[0]);
  count=0;install(13,(word)handler,0,0);char c='x';
  CHECK(call(64,fd[1],(word)&c,1,0,0,0)==-32 && count==1 && last_signal==13);
  install(13,1,0,0);
  CHECK(call(64,fd[1],(word)&c,1,0,0,0)==-32 && count==1);
  long child=fork_child();
  if(!child) {install(13,0,0,0);call(64,fd[1],(word)&c,1,0,0,0);quit(2);}
  CHECK((wait_status(child,0)&127)==13);close_fd(fd[1]);install(13,0,0,0);

  count=0;install(USR1,(word)handler,LINUX_SA_RESTART,0);
  int gate[2];pipe_new(gate);child=fork_child();
  if(!child) {
    close_fd(gate[1]);get_byte(gate[0]);close_fd(gate[0]);
    delay(50000000);CHECK(send(parent,USR1)==0);quit(0);
  }
  close_fd(gate[0]);put_byte(gate[1]);close_fd(gate[1]);
  struct timespec64 req={2,0},rem={-1,-1};
  CHECK(call(101,(word)&req,(word)&rem,0,0,0,0)==-4 && count==1);
  CHECK(rem.sec>=0 && rem.sec<2 && rem.nsec>=0 && rem.nsec<1000000000 &&
        (rem.sec>0 || rem.nsec>0));wait_ok(child);

  // Already pending USR1 makes the ppoll temporary-unmask test deterministic.
  mode=PPOLL;sender=pid();count=0;mask_set(BIT(USR1)|BIT(USR2));
  install(USR1,(word)handler,LINUX_SA_SIGINFO|LINUX_SA_RESTART,0);
  CHECK(send(pid(),USR1)==0 && count==0 && pending()==BIT(USR1));
  word temporary=0;req=(struct timespec64){2,0};
  CHECK(call(73,0,0,(word)&req,(word)&temporary,8,0)==-4 && count==1);
  CHECK(mask_get()==(BIT(USR1)|BIT(USR2)) && pending()==0);mask_set(0);
  mode=BASIC;install(USR1,0,0,0);
}

enum { ONSTACK = 1, DISABLE_STACK = 2 };
#define AUTODISARM (1U << 31)
static char alternate_stack[16384] __attribute__((aligned(16)));
static volatile int altstack_entries;
static unsigned int altstack_flags;

static long
altstack(const struct user_stack *next, struct user_stack *old)
{
  return call(LINUX_SYS_sigaltstack, (word)next, (word)old, 0, 0, 0, 0);
}

static void
altstack_handler(int sig, struct user_info *info, struct user_context *context)
{
  struct user_stack old, disabled = {0, DISABLE_STACK, 0, 0};
  word base = (word)alternate_stack;
  CHECK((word)&old >= base && (word)&old < base + sizeof(alternate_stack));
  CHECK(altstack(0, &old) == 0);
  if (altstack_flags == AUTODISARM) {
    CHECK(old.flags == DISABLE_STACK && old.size == 0 && old.sp == 0);
    CHECK(altstack(&disabled, 0) == 0);
  } else {
    CHECK(old.flags == ONSTACK && old.sp == base && old.size == sizeof(alternate_stack));
    CHECK(altstack(&disabled, 0) == -1);
  }
  if (sig == USR1) {
    CHECK(context->stack.sp == base && (unsigned int)context->stack.flags == altstack_flags &&
          context->stack.size == sizeof(alternate_stack));
    CHECK(send(pid(), USR2) == 0);
  }
  altstack_entries++;
}

static void
check_altstack(const char *program)
{
  struct user_stack old, config = {(word)alternate_stack, 0, 0, sizeof(alternate_stack)};
  CHECK(altstack(0, &old) == 0 && old.flags == DISABLE_STACK && !old.size && !old.sp);
  CHECK(altstack((void *)~0UL, 0) == -14);
  struct user_stack invalid = config;
  invalid.flags = 99;
  CHECK(altstack(&invalid, 0) == -22);
  invalid.flags = 0;
  invalid.size = 2047;
  CHECK(altstack(&invalid, 0) == -12);
  install(USR1, (word)altstack_handler, LINUX_SA_SIGINFO | LINUX_SA_ONSTACK, 0);
  install(USR2, (word)altstack_handler, LINUX_SA_SIGINFO, 0);
  for (int autodisarm = 0; autodisarm <= 1; autodisarm++) {
    config.flags = altstack_flags = autodisarm ? AUTODISARM : 0;
    CHECK(altstack(&config, &old) == 0);
    altstack_entries = 0;
    CHECK(send(pid(), USR1) == 0 && altstack_entries == 2);
    CHECK(altstack(0, &old) == 0 && old.sp == config.sp && old.size == config.size &&
          (unsigned int)old.flags == altstack_flags);
  }
  long child = fork_child();
  if (!child) {
    CHECK(altstack(0, &old) == 0 && old.sp == config.sp &&
          (unsigned int)old.flags == AUTODISARM);
    const char *argv[] = {program, "after-altstack-exec", 0};
    CHECK(call(221, (word)program, (word)argv, 0, 0, 0, 0) == 0);
    quit(2);
  }
  wait_ok(child);
  print("linux_signaltest: PASS alternate signal stack nesting restore fork and exec\n");
}

struct cpu_timeval { long sec, usec; };
struct cpu_itimerval { struct cpu_timeval interval, value; };
static volatile int cpu_signals;

static void
cpu_timer_handler(int sig)
{
  CHECK(sig == LINUX_SIGVTALRM || sig == LINUX_SIGPROF);
  cpu_signals++;
}

static word
monotonic_ns(void)
{
  struct timespec64 now;
  CHECK(call(LINUX_SYS_clock_gettime, 1, (word)&now, 0, 0, 0, 0) == 0);
  return now.sec * 1000000000UL + now.nsec;
}

static void
cpu_timer_tests(void)
{
  struct cpu_itimerval periodic = {{0, 150000}, {0, 200000}};
  struct cpu_itimerval cancel = {{0, 0}, {0, 0}};
  struct cpu_itimerval sample;
  for (int which = 1; which <= 2; which++) {
    int sig = which == 1 ? LINUX_SIGVTALRM : LINUX_SIGPROF;
    install(sig, (word)cpu_timer_handler, 0, 0);
    cpu_signals = 0;
    CHECK(call(LINUX_SYS_setitimer, which, (word)&periodic, 0, 0, 0, 0) == 0);
    delay(450000000);
    CHECK(cpu_signals == 0);
    CHECK(call(LINUX_SYS_getitimer, which, (word)&sample, 0, 0, 0, 0) == 0);
    CHECK(sample.interval.sec == 0 && sample.interval.usec == 150000);
    long child = fork_child();
    if (!child) {
      CHECK(call(LINUX_SYS_getitimer, which, (word)&sample, 0, 0, 0, 0) == 0);
      CHECK(sample.value.sec == 0 && sample.value.usec == 0);
      quit(0);
    }
    wait_ok(child);
    word limit = monotonic_ns() + 5000000000UL;
    do {
      for (int i = 0; i < 16384; i++) asm volatile("" ::: "memory");
    } while (cpu_signals < 2 && monotonic_ns() < limit);
    CHECK(cpu_signals >= 2);
    CHECK(call(LINUX_SYS_setitimer, which, (word)&cancel, (word)&sample, 0, 0, 0) == 0);
    CHECK(sample.interval.sec == 0 && sample.interval.usec == 150000);
  }
  print("linux_signaltest: PASS virtual and profile CPU timers, idle and fork semantics\n");
}

void __attribute__((noreturn)) signal_entry(word *stack)
{
  long argc=stack[0];char **argv=(void *)(stack+1);
  CHECK(argc>0 && argv[0]);
  if (argc == 2 && same(argv[1], "altstack")) {
    check_altstack(argv[0]);
    quit(0);
  }
  if (argc == 2 && same(argv[1], "after-altstack-exec")) {
    struct user_stack old;
    CHECK(altstack(0, &old) == 0 && old.flags == DISABLE_STACK && !old.size && !old.sp);
    quit(0);
  }
  if (argc == 2 && same(argv[1], "cpu-itimer")) {
    cpu_timer_tests();
    quit(0);
  }
  if(argc==2 && same(argv[1],"after-exec")) {
    struct {struct action24 a;word guard;} old={{0},CANARY};
    CHECK(action(USR1,0,&old.a)==0 && old.a.handler==0 && old.guard==CANARY);
    CHECK(action(USR2,0,&old.a)==0 && old.a.handler==1 && old.guard==CANARY);
    CHECK(mask_get()==BIT(USR1) && pending()==BIT(USR1));
    mode=BASIC;count=0;install(USR1,(word)handler,0,0);mask_set(0);
    CHECK(count==1 && pending()==0 && send(pid(),USR2)==0);quit(0);
  }
  if(argc==2 && same(argv[1],"after-legacy")) {
    struct {struct action24 a;word guard;} old={{0},CANARY};
    CHECK(action(USR1,0,&old.a)==0 && old.a.handler==0 && old.a.flags==0 &&
          old.a.mask==0 && old.guard==CANARY);quit(0);
  }
  CHECK(argc==1);basic_tests();inheritance_tests(argv[0]);child_tests();
  error_tests();queued_payload_tests();blocking_tests();
  print("linux_signaltest: PASS action mask context fork exec wait errors blocking\n");
  quit(0);
}

// These leaf probes use only caller-saved GPR/FP registers except TLS, which is
// explicitly saved and restored. The handler edits the real Linux ucontext.
#if defined(__loongarch__)
__asm__(
".text\n.balign 4\n.global register_probe,clobber_registers,bad_return\n"
"register_probe:\n addi.d $sp,$sp,-48\n st.d $tp,$sp,0\n"
" fst.d $f0,$sp,8\n fst.d $f23,$sp,16\n movfcsr2gr $t0,$fcsr0\n"
" st.d $t0,$sp,24\n movcf2gr $t0,$fcc0\n st.d $t0,$sp,32\n"
" li.d $tp,0x11223344\n li.d $t3,0x33445566\n"
" li.d $t0,0x3ff0000000000000\n movgr2fr.d $f0,$t0\n"
" li.d $t0,0x4000000000000000\n movgr2fr.d $f23,$t0\n"
" li.d $t0,0x200\n movgr2fcsr $fcsr0,$t0\n li.d $t0,1\n movgr2cf $fcc0,$t0\n"
" li.d $a1,10\n li.d $a7,129\n syscall 0\n"
" li.d $t0,0x12345\n bne $a0,$t0,1f\n"
" li.d $t0,0x11223344\n bne $tp,$t0,1f\n"
" li.d $t0,0x33445566\n bne $t3,$t0,1f\n"
" movfr2gr.d $t0,$f0\n li.d $t1,0x4008000000000000\n bne $t0,$t1,1f\n"
" movfr2gr.d $t0,$f23\n li.d $t1,0x4000000000000000\n bne $t0,$t1,1f\n"
" movfcsr2gr $t0,$fcsr0\n li.d $t1,0x200\n bne $t0,$t1,1f\n"
" movcf2gr $t0,$fcc0\n li.d $t1,1\n bne $t0,$t1,1f\n"
" li.d $a0,0\n b 2f\n1: li.d $a0,1\n2:\n"
" ld.d $tp,$sp,0\n fld.d $f0,$sp,8\n fld.d $f23,$sp,16\n"
" ld.d $t0,$sp,24\n movgr2fcsr $fcsr0,$t0\n"
" ld.d $t0,$sp,32\n movgr2cf $fcc0,$t0\n addi.d $sp,$sp,48\n jr $ra\n"
"clobber_registers:\n li.d $tp,0\n li.d $t3,0\n"
" movgr2fr.d $f0,$zero\n movgr2fr.d $f23,$zero\n"
" movgr2fcsr $fcsr0,$zero\n movgr2cf $fcc0,$zero\n jr $ra\n"
"bad_return:\n move $sp,$zero\n li.d $a7,139\n syscall 0\n b bad_return\n");
#else
__asm__(
".text\n.balign 4\n.global register_probe,clobber_registers,bad_return,user_restorer\n"
"register_probe:\n addi sp,sp,-32\n sd tp,0(sp)\n fsd f0,8(sp)\n fsd f31,16(sp)\n"
" frcsr t0\n sd t0,24(sp)\n li tp,0x11223344\n li t3,0x33445566\n"
" li t0,0x3ff0000000000000\n fmv.d.x f0,t0\n"
" li t0,0x4000000000000000\n fmv.d.x f31,t0\n li t0,0x40\n fscsr t0\n"
" li a1,10\n li a7,129\n ecall\n li t0,0x12345\n bne a0,t0,1f\n"
" li t0,0x11223344\n bne tp,t0,1f\n li t0,0x33445566\n bne t3,t0,1f\n"
" fmv.x.d t0,f0\n li t1,0x4008000000000000\n bne t0,t1,1f\n"
" fmv.x.d t0,f31\n li t1,0x4000000000000000\n bne t0,t1,1f\n"
" frcsr t0\n li t1,0x40\n bne t0,t1,1f\n li a0,0\n j 2f\n"
"1: li a0,1\n2: ld tp,0(sp)\n fld f0,8(sp)\n fld f31,16(sp)\n"
" ld t0,24(sp)\n fscsr t0\n addi sp,sp,32\n ret\n"
"clobber_registers:\n li tp,0\n li t3,0\n fmv.d.x f0,zero\n"
" fmv.d.x f31,zero\n fscsr zero\n ret\n"
"bad_return:\n li sp,0\n li a7,139\n ecall\n j bad_return\n"
"user_restorer:\n li a7,139\n ecall\n j user_restorer\n");
#endif
