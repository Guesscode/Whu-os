// Independent-mm Linux clone/TID and real ppoll readiness, without libc.
#include "syscall_arch.h"
#include "kernel/param.h"
#include "kernel/linux_poll.h"

typedef unsigned long word;
#define PAGE 4096UL
#define CHILD_SETTID (1UL << 24)
#define CHILD_CLEARTID (1UL << 21)
#define CLONE_VM (1UL << 8)
#define CLONE_FS (1UL << 9)
#define CLONE_FILES (1UL << 10)
#define CLONE_SIGHAND (1UL << 11)
#define CLONE_SETTLS (1UL << 19)

#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0, $sp\n b task_entry\n");
#else
__asm__(".global _start\n_start:\n .option push\n .option norelax\n"
        " lla gp, __global_pointer$\n .option pop\n mv a0, sp\n tail task_entry\n");
#endif

struct timespec64 { long sec, nsec; };
struct pollfd64 { int fd; short events, revents; };
_Static_assert(sizeof(int)==4, "pid_t is four bytes");
_Static_assert(sizeof(struct timespec64)==16, "Linux timespec64");
_Static_assert(sizeof(struct pollfd64)==8 &&
               __builtin_offsetof(struct pollfd64,revents)==6, "Linux pollfd");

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
static void number(char *out, word value)
{
  char reverse[24];int n=0,i=0;
  do {reverse[n++]='0'+value%10;value/=10;}while(value);
  while(n)out[i++]=reverse[--n];
  out[i]=0;
}
static void check(int ok, int line)
{
  if(ok)return;
  char digits[24];number(digits,line);
  print("linux_task: FAIL line=");print(digits);print("\n");quit(1);
}
#define CHECK(x) check(!!(x),__LINE__)
static long pid(void)
{ return call(172,0,0,0,0,0,0); }
static void wait_child(long child)
{ int status=-1;CHECK(call(260,child,(word)&status,0,0,0,0)==child && status==0); }
static long clone_tid_tls(word flags, word stack, word ctid, word tls)
{
  // The two raw ABIs place child_tid and TLS in opposite slots.
#if defined(__loongarch__)
  return call(220,flags,stack,~0UL,ctid,tls,0);
#else
  return call(220,flags,stack,~0UL,tls,ctid,0);
#endif
}
static long clone_tid_stack(word flags, word stack, word ctid)
{ return clone_tid_tls(flags,stack,ctid,~0UL); }
static long clone_tid(word flags, word ctid)
{ return clone_tid_stack(flags,0,ctid); }
static word get_tp(void)
{
  word value;
#if defined(__loongarch__)
  asm volatile("move %0, $tp":"=r"(value));
#else
  asm volatile("mv %0, tp":"=r"(value));
#endif
  return value;
}
static word map_pages(word count)
{
  word address=call(222,0,count*PAGE,3,0x22,~0UL,0);
  CHECK(address<(word)-4095);return address;
}
static void unmap_pages(word address, word count)
{ CHECK(call(215,address,count*PAGE,0,0,0,0)==0); }
static long protect(word address, word bytes, word prot)
{ return call(226,address,bytes,prot,0,0,0); }
static word read_bytes(word address, int count)
{
  volatile unsigned char *p=(void *)address;word value=0;
  for(int i=0;i<count;i++)value|=(word)p[i]<<(8*i);
  return value;
}
static void store_bytes(word address, word value, int count)
{
  volatile unsigned char *p=(void *)address;
  for(int i=0;i<count;i++){p[i]=value&255;value>>=8;}
}

static void tid_tests(void)
{
  long parent=pid();CHECK(parent>0 && call(178,0,0,0,0,0,0)==parent);
  volatile unsigned int marker=0xa1b2c3d4;
  CHECK(call(96,(word)&marker,0,0,0,0,0)==parent && marker==0xa1b2c3d4);
  CHECK(call(96,0,0,0,0,0,0)==parent && marker==0xa1b2c3d4);
  CHECK(call(96,~0UL,0,0,0,0,0)==parent && marker==0xa1b2c3d4);
  CHECK(clone_tid(17|CLONE_SIGHAND,0)==-22); // Requires CLONE_VM.
  CHECK(clone_tid(17|0x100000,0)==-22); // CLONE_PARENT_SETTID is not this subset.
  CHECK(clone_tid(17|(1UL<<40),0)==-22);

  word tls=map_pages(1), expected_tls=tls+128, parent_tp=get_tp();
  long tls_child=clone_tid_tls(17|CLONE_SETTLS,0,~0UL,expected_tls);
  CHECK(tls_child>=0);
  if(!tls_child){CHECK(get_tp()==expected_tls);quit(0);}
  wait_child(tls_child);
  CHECK(get_tp()==parent_tp);unmap_pages(tls,1);

  for(int clear=0;clear<2;clear++) {
    volatile struct { unsigned int before, tid, after; } guard =
      {0x11223344,0xaabbccdd,0x55667788};
    long child=clone_tid(17|CHILD_SETTID|(clear?CHILD_CLEARTID:0),(word)&guard.tid);
    CHECK(child>=0);
    if(!child) {
      long current=pid();CHECK(call(178,0,0,0,0,0,0)==current);
      CHECK(guard.tid==(unsigned int)current && guard.before==0x11223344 &&
            guard.after==0x55667788);
      long nested=clone_tid(17,~0UL);CHECK(nested>=0);
      if(!nested){CHECK(guard.tid==(unsigned int)current);quit(0);}
      wait_child(nested);quit(0);
    }
    wait_child(child);
    CHECK(guard.tid==0xaabbccdd && guard.before==0x11223344 && guard.after==0x55667788);
  }
  for(int clear=0;clear<2;clear++) {
    long child=clone_tid(17|(clear?CHILD_CLEARTID:0),~0UL);CHECK(child>=0);
    if(!child){CHECK(marker==0xa1b2c3d4 && call(178,0,0,0,0,0,0)==pid());quit(0);}
    wait_child(child);
  }
  CHECK(call(96,0,0,0,0,0,0)==parent);
}

static void bad_child_pointer(word address, word hole)
{
  long child=clone_tid(17|CHILD_SETTID|CHILD_CLEARTID,address);CHECK(child>=0);
  if(!child) {
    CHECK(call(178,0,0,0,0,0,0)==pid());
    if(hole)CHECK(protect(hole,PAGE,1)==-12); // The failed write did not fill a hole.
    if(!address)CHECK(protect(0,PAGE,1)==-12);
    quit(0); // Bad child_tid writes never turn a valid clone into a child fault.
  }
  wait_child(child);
}

static void tid_pointer_tests(void)
{
  word base=map_pages(3);
  for(word i=0;i<3*PAGE;i++)((volatile unsigned char *)base)[i]=0x5a;
  word cross=base+PAGE-2;
  long child=clone_tid(17|CHILD_SETTID,cross);CHECK(child>=0);
  if(!child) {
    CHECK(read_bytes(cross,4)==(unsigned int)pid());
    CHECK(read_bytes(cross-2,2)==0x5a5a && read_bytes(cross+4,2)==0x5a5a);quit(0);
  }
  wait_child(child);CHECK(read_bytes(cross,4)==0x5a5a5a5a);
  CHECK(protect(base+PAGE,PAGE,1)==0);
  child=clone_tid(17|CHILD_SETTID,base+PAGE+32);CHECK(child>=0);
  if(!child){CHECK(read_bytes(base+PAGE+32,4)==0x5a5a5a5a);quit(0);}
  wait_child(child);
  child=clone_tid(17|CHILD_SETTID,cross);CHECK(child>=0);
  if(!child) {
    // A cross-page copy may modify its writable prefix before it fails. Only
    // the protected bytes and bytes outside the four-byte target must survive.
    CHECK(read_bytes(base+PAGE,4)==0x5a5a5a5a && read_bytes(cross-2,2)==0x5a5a);
    quit(0);
  }
  wait_child(child);CHECK(read_bytes(cross,4)==0x5a5a5a5a);
  CHECK(call(96,base+PAGE+32,0,0,0,0,0)==pid());
  CHECK(read_bytes(base+PAGE+32,4)==0x5a5a5a5a);
  unmap_pages(base+PAGE,1);
  CHECK(call(96,base+PAGE+32,0,0,0,0,0)==pid());
  CHECK(protect(base+PAGE,PAGE,1)==-12);
  bad_child_pointer(base+PAGE+32,base+PAGE);
  bad_child_pointer(cross,base+PAGE);
  bad_child_pointer(0,0);bad_child_pointer(~0UL,0);
  CHECK(read_bytes(cross-2,4)==0x5a5a5a5a);
  CHECK(call(96,0,0,0,0,0,0)==pid());unmap_pages(base,3);
}

static void exec_tests(const char *self)
{
  volatile unsigned int marker=0x1234abcd;
  long parent=pid();CHECK(call(96,(word)&marker,0,0,0,0,0)==parent);
  char *bad[]={"/linux_task/absent",0};
  CHECK(call(221,(word)bad[0],(word)bad,0,0,0,0)<0);
  CHECK(pid()==parent && marker==0x1234abcd);
  long child=clone_tid(17|CHILD_SETTID|CHILD_CLEARTID,(word)&marker);CHECK(child>=0);
  if(!child) {
    CHECK(marker==(unsigned int)pid());
    CHECK(call(96,~0UL,0,0,0,0,0)==pid());
    char digits[24];number(digits,pid());
    char *args[]={(char *)self,"after-exec",digits,0};
    call(221,(word)self,(word)args,0,0,0,0);CHECK(0);
  }
  wait_child(child);CHECK(marker==0x1234abcd);
  CHECK(call(96,0,0,0,0,0,0)==parent);
  // No shared mm/futex exists: these observations do not claim to inspect the
  // internal clear_child_tid record, its exec reset, or an exit-time wakeup.
}

static void make_pipe(int ends[2])
{ CHECK(call(59,(word)ends,0,0,0,0,0)==0); }
static void close_file(int fd)
{ CHECK(call(57,fd,0,0,0,0,0)==0); }
static long poll_fds(struct pollfd64 *fds, word count, struct timespec64 *timeout)
{ return call(73,(word)fds,count,(word)timeout,0,0,0); }
static word now(void)
{
  struct timespec64 time;
  CHECK(call(113,1,(word)&time,0,0,0,0)==0 && time.sec>=0 &&
        time.nsec>=0 && time.nsec<1000000000L);
  return (word)time.sec*1000000000UL+time.nsec;
}

static void poll_pipe_tests(void)
{
  int ends[2];make_pipe(ends);struct timespec64 zero={0,0};
  struct pollfd64 fds[4]={{-1,LINUX_POLLIN,99},{NOFILE,0,99},
                         {ends[0],LINUX_POLLIN,99},{ends[1],LINUX_POLLOUT,99}};
  CHECK(poll_fds(fds,4,&zero)==2);
  CHECK(fds[0].revents==0 && fds[1].revents==LINUX_POLLNVAL &&
        fds[2].revents==0 && fds[3].revents==LINUX_POLLOUT);
  CHECK(fds[0].fd==-1 && fds[1].fd==NOFILE && fds[2].fd==ends[0] &&
        fds[2].events==LINUX_POLLIN && fds[3].events==LINUX_POLLOUT);
  CHECK(poll_fds(&fds[2],1,&zero)==0 && fds[2].revents==0);
  CHECK(call(64,ends[1],(word)"AB",2,0,0,0)==2);
  fds[0]=(struct pollfd64){ends[0],LINUX_POLLIN,99};
  fds[1]=fds[0];CHECK(poll_fds(fds,2,&zero)==2);
  CHECK(fds[0].revents==LINUX_POLLIN && fds[1].revents==LINUX_POLLIN);
  close_file(ends[1]);
  CHECK(poll_fds(fds,1,&zero)==1 &&
        fds[0].revents==(LINUX_POLLIN|LINUX_POLLHUP));
  char data[2];CHECK(call(63,ends[0],(word)data,2,0,0,0)==2 && data[0]=='A' && data[1]=='B');
  fds[0].events=0;CHECK(poll_fds(fds,1,&zero)==1 && fds[0].revents==LINUX_POLLHUP);
  CHECK(call(63,ends[0],(word)data,1,0,0,0)==0);close_file(ends[0]);
  make_pipe(ends);close_file(ends[0]);fds[0]=(struct pollfd64){ends[1],0,99};
  CHECK(poll_fds(fds,1,&zero)==1 && fds[0].revents==LINUX_POLLERR);
  close_file(ends[1]);
  fds[0]=(struct pollfd64){ends[1],0,99};
  CHECK(poll_fds(fds,1,&zero)==1 && fds[0].revents==LINUX_POLLNVAL);
}

static void poll_pointer_tests(void)
{
  struct timespec64 zero={0,0};struct pollfd64 all[NOFILE];
  for(int i=0;i<NOFILE;i++)all[i]=(struct pollfd64){-1,LINUX_POLLIN,99};
  CHECK(poll_fds(all,NOFILE,&zero)==0);
  for(int i=0;i<NOFILE;i++)CHECK(all[i].revents==0);
  CHECK(poll_fds((void *)~0UL,0,&zero)==0);
  CHECK(poll_fds(all,NOFILE+1,&zero)==-22 && poll_fds(all,1UL<<32,&zero)==-22);
  CHECK(poll_fds(all,~0UL,&zero)==-22);
  CHECK(poll_fds(0,1,&zero)==-14 && poll_fds((void *)(~0UL-4),1,&zero)==-14);
  CHECK(poll_fds(0,0,(void *)1)==-14);
  struct timespec64 bad[3]={{-1,0},{0,-1},{0,1000000000L}};
  for(int i=0;i<3;i++)CHECK(poll_fds(0,0,&bad[i])==-22);
  word pages=map_pages(2);struct pollfd64 *readonly=(void *)pages;
  *readonly=(struct pollfd64){-1,0,99};CHECK(protect(pages,PAGE,1)==0);
  CHECK(poll_fds(readonly,1,&zero)==-14 && readonly->revents==99);
  CHECK(protect(pages,PAGE,3)==0);
  int ends[2];make_pipe(ends);
  word split=pages+PAGE-6;
  store_bytes(split,ends[1],4);store_bytes(split+4,LINUX_POLLOUT,2);store_bytes(split+6,99,2);
  CHECK(protect(pages,PAGE,1)==0);
  CHECK(poll_fds((void *)split,1,&zero)==1 && read_bytes(split+6,2)==LINUX_POLLOUT);
  CHECK(read_bytes(split,4)==(word)ends[1] && read_bytes(split+4,2)==LINUX_POLLOUT);
  CHECK(protect(pages,PAGE,3)==0);
  struct timespec64 *readonly_time=(void *)pages;
  *readonly_time=(struct timespec64){0x7fffffffffffffffL,1};
  CHECK(protect(pages,PAGE,1)==0);
  struct pollfd64 ready={ends[1],LINUX_POLLOUT,0};
  CHECK(poll_fds(&ready,1,readonly_time)==1 && ready.revents==LINUX_POLLOUT);
  CHECK(readonly_time->sec==0x7fffffffffffffffL && readonly_time->nsec==1);
  CHECK(poll_fds(&ready,1,0)==1); // Infinite timeout still returns for real readiness.
  close_file(ends[0]);close_file(ends[1]);unmap_pages(pages,2);
}

static void poll_time_tests(void)
{
  const word duration=50000000UL;
  struct timespec64 timeout={0,duration};word start=now();
  CHECK(poll_fds(0,0,&timeout)==0);
  word elapsed=now()-start;
  CHECK(elapsed>=duration && timeout.sec==0 && timeout.nsec==0);
  // The kernel observes readiness on the existing <=100ms tick. Host scheduling
  // can add delay, so this is a no-early-expiry assertion, not a speed benchmark.
  int gate[2], data[2];make_pipe(gate);make_pipe(data);
  long child=clone_tid(17,~0UL);CHECK(child>=0);
  if(!child) {
    close_file(gate[1]);close_file(data[0]);char byte;
    CHECK(call(63,gate[0],(word)&byte,1,0,0,0)==1);close_file(gate[0]);
    word released=now();
    while(now()-released<60000000UL)CHECK(call(124,0,0,0,0,0,0)==0);
    word written=now();CHECK(call(64,data[1],(word)&written,sizeof(written),0,0,0)==sizeof(written));
    close_file(data[1]);quit(0);
  }
  close_file(gate[0]);close_file(data[1]);start=now();
  CHECK(call(64,gate[1],(word)"G",1,0,0,0)==1);close_file(gate[1]);
  timeout=(struct timespec64){2,0};struct pollfd64 event={data[0],LINUX_POLLIN,0};
  CHECK(poll_fds(&event,1,&timeout)==1 && (event.revents&LINUX_POLLIN));
  word observed=now(), written=0;
  CHECK(call(63,data[0],(word)&written,sizeof(written),0,0,0)==sizeof(written));
  CHECK(written>=start && observed>=written && observed-start>=60000000UL);
  CHECK(timeout.sec>=0 && timeout.sec<=2 && timeout.nsec>=0 && timeout.nsec<1000000000L);
  close_file(data[0]);wait_child(child);
  char digits[24];number(digits,observed-written);
  print("linux_task: ppoll observation_ns=");print(digits);print("\n");
}

static int same(const char *a, const char *b)
{ while(*a && *a==*b){a++;b++;}return *a==*b; }
static void signal_marker(int sig) { (void)sig; }

static void shared_context_tests(void)
{
  word shared=map_pages(2);
  for(int round=0;round<4;round++) {
    *(volatile word *)shared=0x1122334455667788UL;
    long child=clone_tid_stack(17|CLONE_VM,shared+2*PAGE,~0UL);CHECK(child>=0);
    if(!child){
      CHECK(*(volatile word *)shared==0x1122334455667788UL);
      *(volatile word *)shared=0x8877665544332211UL;quit(0);
    }
    while(*(volatile word *)shared==0x1122334455667788UL)
      CHECK(call(124,0,0,0,0,0,0)==0);
    wait_child(child);
    CHECK(*(volatile word *)shared==0x8877665544332211UL);
  }
  unmap_pages(shared,2);

  int ends[2];make_pipe(ends);
  long child=clone_tid(17|CLONE_FILES,~0UL);CHECK(child>=0);
  if(!child){close_file(ends[0]);quit(0);}
  wait_child(child);
  CHECK(call(25,ends[0],1,0,0,0,0)==-9); // F_GETFD sees the shared close.
  close_file(ends[1]);

  const char *dir="/linux_task_fs_share";
  CHECK(call(34,(word)-100,(word)dir,0755,0,0,0)==0);
  child=clone_tid(17|CLONE_FS,~0UL);CHECK(child>=0);
  if(!child){CHECK(call(49,(word)dir,0,0,0,0,0)==0);quit(0);}
  wait_child(child);
  char cwd[128];CHECK(call(17,(word)cwd,sizeof(cwd),0,0,0,0)>0);
  CHECK(same(cwd,dir));
  CHECK(call(49,(word)"/",0,0,0,0,0)==0);
  CHECK(call(35,(word)-100,(word)dir,0x200,0,0,0)==0);
}

static void shared_sighand_tests(const char *self)
{
  struct raw_action { word handler, flags, mask; };
  struct raw_action action={0,0,0}, observed={0,0,0};
  CHECK(call(134,10,(word)&action,0,8,0,0)==0);
  word stack=map_pages(1);
  long child=clone_tid_stack(17|CLONE_VM|CLONE_SIGHAND,stack+PAGE,~0UL);
  CHECK(child>=0);
  if(!child) {
    struct raw_action changed={1,0,0};
    CHECK(call(134,10,(word)&changed,0,8,0,0)==0);quit(0);
  }
  wait_child(child);
  CHECK(call(134,10,0,(word)&observed,8,0,0)==0 && observed.handler==1);
  action=(struct raw_action){0,0,0};
  CHECK(call(134,10,(word)&action,0,8,0,0)==0);
  unmap_pages(stack,1);

  action=(struct raw_action){(word)signal_marker,0,0};
  CHECK(call(134,10,(word)&action,0,8,0,0)==0);
  stack=map_pages(1);
  child=clone_tid_stack(17|CLONE_VM|CLONE_SIGHAND,stack+PAGE,~0UL);
  CHECK(child>=0);
  if(!child) {
    char digits[24];number(digits,pid());
    char *args[]={(char *)self,"after-exec",digits,0};
    call(221,(word)self,(word)args,0,0,0,0);CHECK(0);
  }
  wait_child(child);
  observed=(struct raw_action){0,0,0};
  CHECK(call(134,10,0,(word)&observed,8,0,0)==0 &&
        observed.handler==(word)signal_marker);
  action=(struct raw_action){0,0,0};
  CHECK(call(134,10,(word)&action,0,8,0,0)==0);
  unmap_pages(stack,1);
}

void __attribute__((noreturn)) task_entry(word *initial)
{
  if(initial[0]==3) {
    const char *mode=(void *)initial[2], expected[]="after-exec";
    for(int i=0;i<sizeof(expected);i++)CHECK(mode[i]==expected[i]);
    word expected_pid=0;const char *s=(void *)initial[3];CHECK(*s);
    for(;*s;s++){CHECK(*s>='0' && *s<='9');expected_pid=expected_pid*10+*s-'0';}
    CHECK((word)pid()==expected_pid && call(178,0,0,0,0,0,0)==pid());
    volatile unsigned int marker=0xabcdef01;
    CHECK(call(96,(word)&marker,0,0,0,0,0)==pid() && marker==0xabcdef01);
    CHECK(call(96,0,0,0,0,0,0)==pid());quit(0);
  }
  CHECK(initial[0]==1);const char *argument=(void *)initial[1];char self[128];int n=0;
  if(argument[0]!='/')self[n++]='/';
  for(int i=0;;i++){CHECK(n<sizeof(self));self[n++]=argument[i];if(!argument[i])break;}
  tid_tests();tid_pointer_tests();exec_tests(self);
  print("linux_task: clone/TID PASS\n");
  poll_pipe_tests();poll_pointer_tests();poll_time_tests();
  shared_context_tests();
  shared_sighand_tests(self);
  print("linux_task: PASS clone/TID/ppoll/shared-context/sighand\n");quit(0);
}
