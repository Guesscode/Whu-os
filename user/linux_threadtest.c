// Optional P2 raw-ABI diagnostics; never installed on the default native disk.
#include "syscall_arch.h"
#include "kernel/param.h"
typedef unsigned long word;
// Large aggregate initialization may call this helper in a freestanding ELF.
void *memset(void *pointer,int value,word length)
{volatile unsigned char *out=pointer;while(length--)*out++=value;return pointer;}
enum { PAGE=4096, THREAD=1<<16, VM=1<<8, FS=1<<9, FILES=1<<10,
       SIGHAND=1<<11, SYSVSEM=1<<18, SETTLS=1<<19, PARENT_SETTID=1<<20,
       CHILD_CLEARTID=1<<21, DETACHED=1<<22, CHILD_SETTID=1<<24 };
#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0,$sp\n b threadtest_entry\n"
        ".global threadtest_clone\nthreadtest_clone:\n"
        " li.d $a7,220\n syscall 0\n bnez $a0,1f\n"
        " ld.d $t0,$sp,0\n ld.d $a0,$sp,8\n addi.d $sp,$sp,16\n"
        " jirl $ra,$t0,0\n li.d $a0,125\n li.d $a7,93\n syscall 0\n"
        "2: b 2b\n1: jirl $zero,$ra,0\n");
#else
__asm__(".global _start\n_start:\n .option push\n .option norelax\n"
        " lla gp,__global_pointer$\n .option pop\n mv a0,sp\n tail threadtest_entry\n"
        ".global threadtest_clone\nthreadtest_clone:\n"
        " li a7,220\n ecall\n bnez a0,1f\n"
        " ld t0,0(sp)\n ld a0,8(sp)\n addi sp,sp,16\n jalr t0\n"
        " li a0,125\n li a7,93\n ecall\n2: j 2b\n1: ret\n");
#endif
long threadtest_clone(word flags,word stack,word ptid,word slot3,word slot4);
static long call(word nr,word x0,word x1,word x2,word x3,word x4,word x5)
{
  register word a0 asm(UREG("a0"))=x0,a1 asm(UREG("a1"))=x1,a2 asm(UREG("a2"))=x2;
  register word a3 asm(UREG("a3"))=x3,a4 asm(UREG("a4"))=x4,a5 asm(UREG("a5"))=x5;
  register word a7 asm(UREG("a7"))=nr;
  asm volatile(USER_SYSCALL:"+r"(a0):"r"(a1),"r"(a2),"r"(a3),"r"(a4),"r"(a5),"r"(a7):"memory");
  return a0;
}
static const char *phase="entry";
static word length(const char *s){word n=0;while(s[n])n++;return n;}
static int same(const char *a,const char *b)
{while(*a && *a==*b){a++;b++;}return *a==*b;}
static void print(const char *s){call(64,1,(word)s,length(s),0,0,0);}
static void number(word value)
{
  char text[24],reverse[24];int n=0,k=0;
  do {reverse[n++]='0'+value%10;value/=10;}while(value);
  while(n)text[k++]=reverse[--n];
  call(64,1,(word)text,k,0,0,0);
}
static void __attribute__((noreturn)) finish(int status)
{call(94,status,0,0,0,0,0);for(;;){}}
static void __attribute__((noreturn)) task_exit(int status)
{call(93,status,0,0,0,0,0);for(;;){}}
static void check(int ok,int line)
{
  if(ok)return;
  print("linux_threadtest: FAIL mode=");print(phase);print(" line=");number(line);print("\n");
  finish(1);
}
#define CHECK(x) check(!!(x),__LINE__)
static long pid(void){return call(172,0,0,0,0,0,0);}
static long tid(void){return call(178,0,0,0,0,0,0);}
static long ppid(void){return call(173,0,0,0,0,0,0);}
static word tp(void)
{
  word value;
#if defined(__loongarch__)
  asm volatile("move %0,$tp":"=r"(value));
#else
  asm volatile("mv %0,tp":"=r"(value));
#endif
  return value;
}
static long clone_raw(word flags,word stack,word ptid,word ctid,word tls)
{
#if defined(__loongarch__)
  return call(220,flags,stack,ptid,ctid,tls,0);
#else
  return call(220,flags,stack,ptid,tls,ctid,0);
#endif
}
static long start(word flags,word stack,void (*fn)(word),word arg,
                  word ptid,word ctid,word tls)
{
  word *frame=(word *)(stack-16);frame[0]=(word)fn;frame[1]=arg;
#if defined(__loongarch__)
  return threadtest_clone(flags,(word)frame,ptid,ctid,tls);
#else
  return threadtest_clone(flags,(word)frame,ptid,tls,ctid);
#endif
}
// Capture the raw child SP before restoring 16-byte alignment for C.
#if defined(__loongarch__)
__asm__(".global threadtest_clone8\nthreadtest_clone8:\n"
        " li.d $a7,220\n syscall 0\n bnez $a0,1f\n"
        " ld.d $t0,$sp,0\n ld.d $a0,$sp,8\n st.d $sp,$a0,0\n"
        " addi.d $sp,$sp,24\n jirl $ra,$t0,0\n break 0\n1: jirl $zero,$ra,0\n");
#else
__asm__(".global threadtest_clone8\nthreadtest_clone8:\n"
        " li a7,220\n ecall\n bnez a0,1f\n"
        " ld t0,0(sp)\n ld a0,8(sp)\n sd sp,0(a0)\n"
        " addi sp,sp,24\n jalr t0\n ebreak\n1: ret\n");
#endif
long threadtest_clone8(word,word,word,word,word);
static word map(word pages)
{
  word area=call(222,0,pages*PAGE,3,0x22,~0UL,0);CHECK(area<(word)-4095);return area;
}
static void unmap(word area,word pages){CHECK(call(215,area,pages*PAGE,0,0,0,0)==0);}
static void closefd(int fd){CHECK(call(57,fd,0,0,0,0,0)==0);}
static void wait_child(long child)
{
  int status=-1;CHECK(child>0 && call(260,child,(word)&status,0,0,0,0)==child && status==0);
}
struct guard { unsigned before,value,after; };
_Static_assert(sizeof(unsigned)==4 && sizeof(struct guard)==12,"four-byte TID guards");
static void initialize(volatile struct guard *g)
{g->before=0x12345678;g->value=0xa1b2c3d4;g->after=0x87654321;}
static void canaries(volatile struct guard *g)
{CHECK(g->before==0x12345678 && g->after==0x87654321);}
struct clone_job { int input,child_check;long parent;word child_address,tls; };
static void clone_worker(word argument)
{
  struct clone_job *job=(void *)argument;long expected=-1;
  CHECK(call(63,job->input,(word)&expected,sizeof(expected),0,0,0)==sizeof(expected));
  CHECK(expected>0 && pid()==expected && tid()==expected && ppid()==job->parent);
  if(job->child_check>=0)
    CHECK(*(volatile unsigned *)job->child_address==
          (job->child_check?(unsigned)expected:0xa1b2c3d4U));
  if(job->tls)CHECK(tp()==job->tls);
  task_exit(0);
}
static word bytes(word address,int count);
static long clone_case(word flags,word parent_address,word child_address,
                       int check_parent,int child_check,word tls)
{
  int pipefd[2];CHECK(call(59,(word)pipefd,0,0,0,0,0)==0);
  struct clone_job job={pipefd[0],child_check,pid(),child_address,tls};
  word stack=map(2),old_tp=tp();
  long child=start(flags,stack+2*PAGE,clone_worker,(word)&job,parent_address,child_address,tls);
  CHECK(child>0);
  if(check_parent)CHECK(bytes(parent_address,4)==(unsigned)child);
  CHECK(tp()==old_tp);
  CHECK(call(64,pipefd[1],(word)&child,sizeof(child),0,0,0)==sizeof(child));
  closefd(pipefd[1]);wait_child(child);closefd(pipefd[0]);unmap(stack,2);
  return child;
}
static word bytes(word address,int count)
{
  word result=0;for(int i=0;i<count;i++)result|=(word)*(volatile unsigned char *)(address+i)<<(8*i);
  return result;
}
struct stack8_probe { volatile word observed; word expected; };
static void stack8_worker(word argument)
{ (void)argument;task_exit(0); }
static void stack8_test(void)
{
  word area=map(2);
  struct stack8_probe job={0,area+2*PAGE-24};
  word *frame=(void *)job.expected;frame[0]=(word)stack8_worker;frame[1]=(word)&job;frame[2]=0;
  long child=threadtest_clone8(17|VM,job.expected,0,0,0);
  CHECK(child>0);wait_child(child);
  CHECK(job.observed==job.expected && (job.observed&15)==8);
  unmap(area,2);
}
static void clone_tests(void)
{
  stack8_test();
  phase="clone";
  volatile struct guard parent_guard,child_guard;word tls=map(1);
  for(int shared=0;shared<2;shared++)for(int set_child=0;set_child<2;set_child++) {
    initialize(&parent_guard);initialize(&child_guard);
    word flags=17|PARENT_SETTID|SETTLS|(shared?VM:0)|(set_child?CHILD_SETTID:0);
    long child=clone_case(flags,(word)&parent_guard.value,(word)&child_guard.value,
                          1,set_child,tls+128);
    CHECK(parent_guard.value==(unsigned)child);canaries(&parent_guard);canaries(&child_guard);
    CHECK(child_guard.value==(shared && set_child?(unsigned)child:0xa1b2c3d4U));
  }
  initialize(&parent_guard);initialize(&child_guard);
  clone_case(17|VM|FS|FILES|SIGHAND|SYSVSEM|DETACHED|PARENT_SETTID|SETTLS,
             (word)&parent_guard.value,(word)&child_guard.value,1,0,tls+256);
  canaries(&parent_guard);canaries(&child_guard);
  // A clear-child target is independently registered, not written at creation.
  initialize(&parent_guard);initialize(&child_guard);
  clone_case(17|VM|PARENT_SETTID|CHILD_CLEARTID,(word)&parent_guard.value,
             (word)&child_guard.value,1,0,0);
  CHECK(child_guard.value==0);canaries(&parent_guard);canaries(&child_guard);
  // The glibc-style alias is valid too; neither address is a mandatory TLS field.
  initialize(&parent_guard);
  clone_case(17|VM|PARENT_SETTID|CHILD_SETTID,(word)&parent_guard.value,
             (word)&parent_guard.value,1,1,0);canaries(&parent_guard);
  const word invalid[]={0,1,~0UL};
  for(int i=0;i<sizeof(invalid)/sizeof(invalid[0]);i++) {
    initialize(&child_guard);
    clone_case(17|PARENT_SETTID,invalid[i],(word)&child_guard.value,0,0,0);
    initialize(&parent_guard);
    clone_case(17|PARENT_SETTID|CHILD_SETTID,(word)&parent_guard.value,invalid[i],1,-1,0);
    canaries(&parent_guard);canaries(&child_guard);
  }
  word area=map(3);
  for(word i=0;i<3*PAGE;i++)*(volatile unsigned char *)(area+i)=0x5a;
  long child=clone_case(17|PARENT_SETTID,area+PAGE-2,0,1,-1,0);
  CHECK(bytes(area+PAGE-2,4)==(unsigned)child);
  CHECK(bytes(area+PAGE-4,2)==0x5a5a && bytes(area+PAGE+2,2)==0x5a5a);
  for(word i=0;i<3*PAGE;i++)*(volatile unsigned char *)(area+i)=0x5a;
  CHECK(call(226,area+PAGE,PAGE,1,0,0,0)==0);
  clone_case(17|PARENT_SETTID,area+PAGE+32,0,0,-1,0);
  CHECK(bytes(area+PAGE+32,4)==0x5a5a5a5a);
  clone_case(17|PARENT_SETTID,area+PAGE-2,0,0,-1,0);
  CHECK(bytes(area+PAGE,4)==0x5a5a5a5a && bytes(area+PAGE-4,2)==0x5a5a);
  CHECK(call(226,area+PAGE,PAGE,0,0,0,0)==0);
  clone_case(17|PARENT_SETTID,area+PAGE+32,0,0,-1,0);
  CHECK(call(226,area+PAGE,PAGE,3,0,0,0)==0);
  CHECK(bytes(area+PAGE+32,4)==0x5a5a5a5a);
  unmap(area+PAGE,1);
  clone_case(17|PARENT_SETTID,area+PAGE+32,0,0,-1,0);
  clone_case(17|PARENT_SETTID,area+PAGE-2,0,0,-1,0);
  CHECK(call(226,area+PAGE,PAGE,1,0,0,0)==-12);
  CHECK(bytes(area+PAGE-4,2)==0x5a5a);
  unmap(area,3);unmap(tls,1);
  initialize(&parent_guard);
  CHECK(clone_raw(17|SIGHAND,0,(word)&parent_guard.value,0,0)==-22);
  CHECK(clone_raw(17|(1UL<<40),0,(word)&parent_guard.value,0,0)==-22);
  CHECK(parent_guard.value==0xa1b2c3d4);canaries(&parent_guard);
  // Linux publishes a supplied SP without probing it. The first child load
  // from an aligned, explicitly unmapped address must cause real SIGSEGV.
  CHECK(call(64,1,0x1008,8,0,0,0)==-14);
  long bad=threadtest_clone8(17|PARENT_SETTID,0x1008,(word)&parent_guard.value,0,0);
  CHECK(bad>0 && parent_guard.value==(unsigned)bad);canaries(&parent_guard);
  int status=-1;
  CHECK(call(260,bad,(word)&status,0,0,0,0)==bad && status==11);
  print("EXPECTED-USER-FAULT ");number(bad);print(" r 1008\n");
}
struct timespec64 {long sec,nsec;};
static word now(void)
{
  struct timespec64 time;CHECK(call(113,1,(word)&time,0,0,0,0)==0);
  CHECK(time.sec>=0 && time.nsec>=0 && time.nsec<1000000000L);
  return (word)time.sec*1000000000UL+time.nsec;
}
static void clear_tests(void)
{
  phase="clear";word area=map(3),cross=area+PAGE-2;
  for(word i=0;i<3*PAGE;i++)*(volatile unsigned char *)(area+i)=0x5a;
  clone_case(17|VM|CHILD_CLEARTID,0,cross,0,-1,0);
  CHECK(bytes(cross,4)==0 && bytes(cross-2,2)==0x5a5a && bytes(cross+4,2)==0x5a5a);
  for(word i=0;i<3*PAGE;i++)*(volatile unsigned char *)(area+i)=0x5a;
  CHECK(call(226,area+PAGE,PAGE,1,0,0,0)==0);
  clone_case(17|VM|CHILD_CLEARTID,0,area+PAGE+32,0,-1,0);
  CHECK(bytes(area+PAGE+32,4)==0x5a5a5a5a);
  clone_case(17|VM|CHILD_CLEARTID,0,cross,0,-1,0);
  CHECK(bytes(area+PAGE,4)==0x5a5a5a5a && bytes(cross-2,2)==0x5a5a);
  CHECK(call(226,area+PAGE,PAGE,0,0,0,0)==0);
  clone_case(17|VM|CHILD_CLEARTID,0,area+PAGE+32,0,-1,0);
  CHECK(call(226,area+PAGE,PAGE,3,0,0,0)==0);
  CHECK(bytes(area+PAGE+32,4)==0x5a5a5a5a);
  unmap(area+PAGE,1);
  clone_case(17|VM|CHILD_CLEARTID,0,area+PAGE+32,0,-1,0);
  clone_case(17|VM|CHILD_CLEARTID,0,cross,0,-1,0);
  CHECK(call(226,area+PAGE,PAGE,1,0,0,0)==-12 && bytes(cross-2,2)==0x5a5a);
  const word bad[]={0,1,~0UL};
  for(unsigned i=0;i<sizeof(bad)/sizeof(bad[0]);i++)
    clone_case(17|VM|CHILD_CLEARTID,0,bad[i],0,-1,0);
  unmap(area,3);
}
// Every scenario runs in its own externally waitable group.  A worker's
// message is only a rendezvous; only the final group wait permits stack unmap.
static char self[128];
static void sendword(int fd,word value)
{CHECK(call(64,fd,(word)&value,sizeof(value),0,0,0)==sizeof(value));}
static word receive(int fd)
{word value=0;long result;
 do {result=call(63,fd,(word)&value,sizeof(value),0,0,0);}while(result==-4);
 CHECK(result==sizeof(value));return value;}
static void pause_briefly(void)
{
  struct timespec64 duration={0,20000000};
  CHECK(call(101,(word)&duration,0,0,0,0,0)==0);
}
static int wait_status(long child)
{int status=-1;long result;
 do {result=call(260,child,(word)&status,0,0,0,0);}while(result==-4);
 CHECK(result==child);return status;}
static void decimal(char *text,word value)
{
  char reverse[24];int n=0,k=0;
  do {reverse[n++]='0'+value%10;value/=10;}while(value);
  while(n)text[k++]=reverse[--n];
  text[k]=0;
}
static word parse(const char *s)
{
  word value=0;CHECK(*s);
  while(*s){CHECK(*s>='0' && *s<='9');value=value*10+*s++-'0';}return value;
}
enum { GROUP_TASK_EXIT, GROUP_LEADER_EXIT, GROUP_MEMBER_EXIT_GROUP,
       GROUP_LEADER_EXIT_GROUP, GROUP_CHILD_WAIT, GROUP_EXEC_FAIL, GROUP_EXEC,
       GROUP_BAD_CLEAR };
struct group_job {
  long group,parent,member,ordinary;
  word area,flags,bad_clear;
  int kind,command[2],events[2],gate[2],fd;
  struct guard parent_tid,child_tid,leader_clear;
  unsigned marker;
};
static word pthread_flags(word signal,int detached)
{
  return signal|VM|FS|FILES|SIGHAND|THREAD|SYSVSEM|SETTLS|
         PARENT_SETTID|CHILD_CLEARTID|(detached?DETACHED:0);
}
static void identity_member(struct group_job *job)
{
  CHECK(pid()==job->group && tid()!=pid() && tid()==job->parent_tid.value &&
        ppid()==job->parent && tp()==job->area+1024);
  CHECK(job->child_tid.value==0xa1b2c3d4U);
  canaries(&job->parent_tid);canaries(&job->child_tid);
}
static void exec_checks(struct group_job *job)
{
  long original=tid();
  const char *argv[]={self,0};
  CHECK(call(221,(word)"/threadtest-no-such-executable",(word)argv,0,0,0,0)==-2);
  CHECK(pid()==job->group && tid()==original && call(25,job->fd,1,0,0,0,0)==1);
  CHECK(call(221,(word)self,1,0,0,0,0)==-14);
  CHECK(pid()==job->group && tid()==original && call(25,job->fd,1,0,0,0,0)==1);
  CHECK(call(221,(word)"/README",(word)argv,0,0,0,0)==-8);
  CHECK(pid()==job->group && tid()==original && call(25,job->fd,1,0,0,0,0)==1);
  CHECK(job->child_tid.value==0xa1b2c3d4U && job->leader_clear.value==0x10293847U);
  // The old leader must still execute syscalls after all three failures.
  sendword(job->command[1],73);CHECK(receive(job->gate[0])==job->group);
  sendword(job->events[1],73);finish(0);
}
static void group_member(word pointer)
{
  struct group_job *job=(void *)pointer;identity_member(job);
  if(job->kind==GROUP_EXEC_FAIL)exec_checks(job);
  if(job->kind==GROUP_EXEC) {
    char group[24],old_tid[24],parent[24],fd[24];
    decimal(group,job->group);decimal(old_tid,tid());decimal(parent,job->parent);decimal(fd,job->fd);
    const char *argv[]={self,"after-exec",group,old_tid,parent,fd,0};
    sendword(job->events[1],74);
    CHECK(call(221,(word)self,(word)argv,0,0,0,0)==0);finish(125);
  }
  if(job->kind==GROUP_CHILD_WAIT) {
    CHECK(wait_status(job->ordinary)==(31<<8));
    job->marker=0x51525354;sendword(job->events[1],75);task_exit(0);
  }
  if(job->kind==GROUP_BAD_CLEAR)
    CHECK(call(96,job->bad_clear,0,0,0,0,0)==tid());
  sendword(job->events[1],71);
  if(job->kind==GROUP_LEADER_EXIT || job->kind==GROUP_MEMBER_EXIT_GROUP)
    CHECK(receive(job->gate[0])==72);
  if(job->kind==GROUP_MEMBER_EXIT_GROUP)finish(43);
  if(job->kind==GROUP_LEADER_EXIT)task_exit(47);
  if(job->kind==GROUP_LEADER_EXIT_GROUP) {
    // This peer must be interrupted while blocked, rather than released by IO.
    receive(job->gate[0]);finish(126);
  }
  task_exit(0);
}
static void group_driver(word pointer)
{
  struct group_job *job=(void *)pointer;CHECK(receive(job->command[0])==70);
  CHECK(pid()==job->group && tid()==pid() && ppid()==job->parent);
  CHECK(call(96,(word)&job->leader_clear.value,0,0,0,0,0)==tid());
  if(job->kind==GROUP_CHILD_WAIT) {
    long child=clone_raw(17,0,0,0,0);CHECK(child>=0);
    if(!child)task_exit(31);
    job->ordinary=child;
  }
  if(job->kind==GROUP_EXEC || job->kind==GROUP_EXEC_FAIL) {
    job->fd=call(56,(word)-100,(word)"/README",0x80000,0,0,0);CHECK(job->fd>=0);
    CHECK(call(25,job->fd,1,0,0,0,0)==1);
  }
  long member=start(job->flags,job->area+5*PAGE,group_member,pointer,
                     (word)&job->parent_tid.value,(word)&job->child_tid.value,job->area+1024);
  CHECK(member>0 && job->parent_tid.value==(unsigned)member);job->member=member;
  CHECK(call(260,member,0,1,0,0,0)==-10);
  if(job->kind==GROUP_LEADER_EXIT)task_exit(21);
  if(job->kind==GROUP_EXEC_FAIL) {
    CHECK(receive(job->command[0])==73 && pid()==job->group && tid()==pid());
    CHECK(call(25,job->fd,1,0,0,0,0)==1);sendword(job->gate[1],pid());
    receive(job->command[0]);finish(126);
  }
  if(job->kind==GROUP_EXEC || job->kind==GROUP_MEMBER_EXIT_GROUP) {
    receive(job->command[0]);finish(126);
  }
  CHECK(receive(job->command[0])==72);
  if(job->kind==GROUP_LEADER_EXIT_GROUP)finish(29);
  CHECK(pid()==job->group && tid()==pid());
  if(job->kind==GROUP_CHILD_WAIT)CHECK(job->marker==0x51525354);
  finish(0);
}
static void group_case(int kind,word signal,int detached,word bad_clear)
{
  word area=map(5);struct group_job *job=(void *)area;
  job->parent=pid();job->area=area;job->kind=kind;job->bad_clear=bad_clear;
  job->flags=pthread_flags(signal,detached);
  initialize(&job->parent_tid);initialize(&job->child_tid);initialize(&job->leader_clear);
  job->leader_clear.value=0x10293847;
  CHECK(call(59,(word)job->command,0,0,0,0,0)==0);
  CHECK(call(59,(word)job->events,0,0,0,0,0)==0);
  CHECK(call(59,(word)job->gate,0,0,0,0,0)==0);
  long group=start(17|VM,area+3*PAGE,group_driver,(word)job,0,0,0);CHECK(group>0);
  job->group=group;sendword(job->command[1],70);
  word event=receive(job->events[0]);
  CHECK(event==(kind==GROUP_EXEC?74:kind==GROUP_EXEC_FAIL?73:kind==GROUP_CHILD_WAIT?75:71));
  if(kind==GROUP_TASK_EXIT || kind==GROUP_LEADER_EXIT || kind==GROUP_BAD_CLEAR ||
     kind==GROUP_CHILD_WAIT) {
    pause_briefly();CHECK(call(260,group,0,1,0,0,0)==0);
    if(kind==GROUP_LEADER_EXIT)sendword(job->gate[1],72);
    else sendword(job->command[1],72);
  } else if(kind==GROUP_MEMBER_EXIT_GROUP)sendword(job->gate[1],72);
  else if(kind==GROUP_LEADER_EXIT_GROUP) {
    pause_briefly();sendword(job->command[1],72);
  }
  // A failed status copy must leave the complete group event available.
  CHECK(call(260,group,1,0,0,0,0)==-14);
  int expected=kind==GROUP_LEADER_EXIT?47:kind==GROUP_MEMBER_EXIT_GROUP?43:
               kind==GROUP_LEADER_EXIT_GROUP?29:0;
  CHECK(wait_status(group)==(expected<<8));CHECK(call(260,group,0,1,0,0,0)==-10);
  CHECK(job->leader_clear.value==0);canaries(&job->leader_clear);
  // exec releases this task's old mm while the external CLONE_VM parent
  // still holds it, so Linux clears this registration before resetting it.
  CHECK(job->child_tid.value==(kind==GROUP_BAD_CLEAR?0xa1b2c3d4U:0));
  canaries(&job->parent_tid);canaries(&job->child_tid);
  for(int i=0;i<2;i++){closefd(job->command[i]);closefd(job->events[i]);closefd(job->gate[i]);}
  unmap(area,5);
}
static void lifecycle_tests(void)
{
  phase="lifecycle";
  const word signals[]={0,17,10};
  for(unsigned i=0;i<sizeof(signals)/sizeof(signals[0]);i++)
    for(int detached=0;detached<2;detached++)group_case(GROUP_TASK_EXIT,signals[i],detached,0);
  group_case(GROUP_LEADER_EXIT,0,1,0);
  group_case(GROUP_MEMBER_EXIT_GROUP,0,0,0);
  group_case(GROUP_LEADER_EXIT_GROUP,0,1,0);
  group_case(GROUP_CHILD_WAIT,0,0,0);
  const word bad[]={0,1,~0UL};
  for(unsigned i=0;i<sizeof(bad)/sizeof(bad[0]);i++)group_case(GROUP_BAD_CLEAR,0,1,bad[i]);
  volatile struct guard untouched;initialize(&untouched);
  CHECK(clone_raw(THREAD|VM,0,(word)&untouched.value,0,0)==-22);
  CHECK(clone_raw(THREAD|SIGHAND,0,(word)&untouched.value,0,0)==-22);
  CHECK(untouched.value==0xa1b2c3d4U);canaries(&untouched);
}
static void exec_tests(void)
{
  phase="exec";group_case(GROUP_EXEC_FAIL,0,1,0);group_case(GROUP_EXEC,0,0,0);
}
struct pressure_job;
struct pressure_argument {struct pressure_job *job;int index;};
struct pressure_job {
  word stacks;long group;unsigned count;
  int command[2],gate[2];
  struct guard parent_tid[NPROC],child_tid[NPROC];
  struct pressure_argument args[NPROC];
};
enum { PRESSURE_METADATA_PAGES = (sizeof(struct pressure_job) + PAGE - 1) / PAGE };
static void pressure_worker(word pointer)
{
  struct pressure_argument *arg=(void *)pointer;struct pressure_job *job=arg->job;
  CHECK(pid()==job->group && tid()==job->parent_tid[arg->index].value && tp()==pointer);
  CHECK(job->child_tid[arg->index].value==0xa1b2c3d4U);
  receive(job->gate[0]);finish(126);
}
static void pressure_driver(word pointer)
{
  struct pressure_job *job=(void *)pointer;CHECK(receive(job->command[0])==70);
  for(int i=0;i<NPROC;i++) {
    job->args[i]=(struct pressure_argument){job,i};
    long member=start(pthread_flags(0,1),job->stacks+(4+2*i)*PAGE,pressure_worker,
                       (word)&job->args[i],(word)&job->parent_tid[i].value,
                       (word)&job->child_tid[i].value,(word)&job->args[i]);
    if(member<0) {
      CHECK(member==-11 && i>0 && job->parent_tid[i].value==0xa1b2c3d4U);
      canaries(&job->parent_tid[i]);job->count=i;finish(0);
    }
    CHECK(job->parent_tid[i].value==(unsigned)member);
  }
  finish(126); // Reaching NPROC would have bypassed the real task limit.
}
static void pressure_tests(void)
{
  phase="pressure";unsigned first=0;
  for(int round=0;round<3;round++) {
    word pages=PRESSURE_METADATA_PAGES+2+2*NPROC,area=map(pages);
    struct pressure_job *job=(void *)area;
    job->stacks=area+PRESSURE_METADATA_PAGES*PAGE;
    CHECK(call(59,(word)job->command,0,0,0,0,0)==0);
    CHECK(call(59,(word)job->gate,0,0,0,0,0)==0);
    for(int i=0;i<NPROC;i++){initialize(&job->parent_tid[i]);initialize(&job->child_tid[i]);}
    long group=start(17|VM,job->stacks+2*PAGE,pressure_driver,(word)job,0,0,0);CHECK(group>0);
    job->group=group;sendword(job->command[1],70);CHECK(wait_status(group)==0);
    CHECK(job->count>0 && job->count<NPROC && (!round || job->count>=first));
    if(!round)first=job->count;
    for(unsigned i=0;i<job->count;i++) {
      CHECK(job->parent_tid[i].value!=0xa1b2c3d4U && job->child_tid[i].value==0);
      canaries(&job->parent_tid[i]);canaries(&job->child_tid[i]);
    }
    print("linux_threadtest: pressure round=");number(round);print(" members=");number(job->count);print("\n");
    for(int i=0;i<2;i++){closefd(job->command[i]);closefd(job->gate[i]);}
    unmap(area,pages);
  }
}
enum { OOM_WORKERS=8, OOM_CHUNKS=48 };
struct oom_job {
  word area,chunks[OOM_CHUNKS],lengths[OOM_CHUNKS];
  unsigned mappings,count;long group,clone_error;
  int command[2],gate[2];
  struct guard parent_tid[OOM_WORKERS],child_tid[OOM_WORKERS];
};
_Static_assert(sizeof(struct oom_job)<PAGE,"OOM metadata fits one page");
static void oom_worker(word pointer)
{
  struct oom_job *job=(void *)pointer;CHECK(pid()==job->group && tid()!=pid());
  receive(job->gate[0]);finish(126);
}
static void oom_driver(word pointer)
{
  struct oom_job *job=(void *)pointer;CHECK(receive(job->command[0])==70);
  // Anonymous mmap is eager in the supported model.  Contiguous ranges merge;
  // reducing to one-page failure distinguishes RAM exhaustion from NPROC.
  for(word size=32UL*1024*1024;size>=PAGE;size/=2) {
    for(;;) {
      word result=call(222,0,size,3,0x22,~0UL,0);
      if(result>=(word)-4095){CHECK((long)result==-12);break;}
      CHECK(job->mappings<OOM_CHUNKS);
      job->chunks[job->mappings]=result;job->lengths[job->mappings++]=size;
    }
  }
  CHECK(job->mappings>0);
  for(unsigned i=0;i<OOM_WORKERS;i++) {
    long member=start(pthread_flags(0,1),job->area+(5+2*i)*PAGE,oom_worker,pointer,
                       (word)&job->parent_tid[i].value,(word)&job->child_tid[i].value,job->area+1024);
    if(member<0) {
      CHECK(member==-12 && job->parent_tid[i].value==0xa1b2c3d4U);
      canaries(&job->parent_tid[i]);job->count=i;job->clone_error=member;finish(0);
    }
    CHECK(job->parent_tid[i].value==(unsigned)member);
  }
  finish(126);
}
static void oom_test(void)
{
  phase="oom";word pages=3+2*OOM_WORKERS,area=map(pages);struct oom_job *job=(void *)area;
  job->area=area;
  CHECK(call(59,(word)job->command,0,0,0,0,0)==0);
  CHECK(call(59,(word)job->gate,0,0,0,0,0)==0);
  for(int i=0;i<OOM_WORKERS;i++){initialize(&job->parent_tid[i]);initialize(&job->child_tid[i]);}
  long group=start(17|VM,area+3*PAGE,oom_driver,(word)job,0,0,0);CHECK(group>0);
  job->group=group;sendword(job->command[1],70);CHECK(wait_status(group)==0);
  for(unsigned i=0;i<job->count;i++) {
    CHECK(job->child_tid[i].value==0);canaries(&job->parent_tid[i]);canaries(&job->child_tid[i]);
  }
  print("linux_threadtest: oom mappings=");number(job->mappings);
  print(" created_before_failure=");number(job->count);print(" clone_errno=");
  number(-job->clone_error);print("\n");
  for(unsigned i=job->mappings;i;i--)unmap(job->chunks[i-1],job->lengths[i-1]/PAGE);
  for(int i=0;i<2;i++){closefd(job->command[i]);closefd(job->gate[i]);}
  unmap(area,pages);
  // Recovery must allocate a real new group and thread, not just return memory.
  group_case(GROUP_TASK_EXIT,0,1,0);
}
struct signal_action {word handler,flags,mask;};
struct signal_info {
  int signo,error,code,padding,pid,uid,status,padding2;
  word utime,stime;unsigned char reserved[80];
};
_Static_assert(sizeof(struct signal_info)==128,"Linux siginfo layout");
struct signal_job {
  word area,heartbeat[2];long group,parent,member;
  int command[2][2],events[2],expected_code,expected_sender;
  unsigned count[2];int last_signal[2];
  struct guard parent_tid,child_tid,leader_clear;
};
static struct signal_job *active_signal_job;
static void signal_mask(word mask)
{CHECK(call(135,2,(word)&mask,0,8,0,0)==0);}
static void signal_handler(int signo,struct signal_info *info,void *context)
{
  struct signal_job *job=active_signal_job;long me=tid();unsigned role=me==job->group?0:1;
  CHECK(pid()==job->group && (role?me==job->parent_tid.value:1));
  CHECK(info && context && info->signo==signo && info->error==0 && info->uid==0 &&
        info->code==job->expected_code && info->pid==job->expected_sender);
  job->last_signal[role]=signo;job->count[role]++;
  sendword(job->events[1],100+role);
}
static void signal_loop(struct signal_job *job,unsigned role)
{
  int fd=job->command[role][0];CHECK(call(25,fd,4,0x800,0,0,0)==0);
  sendword(job->events[1],10+role);
  for(;;) {
    __atomic_fetch_add(&job->heartbeat[role],1,__ATOMIC_RELEASE);
    word command=0;long result=call(63,fd,(word)&command,sizeof(command),0,0,0);
    if(result==-11 || result==-4){CHECK(call(124,0,0,0,0,0,0)==0);continue;}
    CHECK(result==sizeof(command));
    if(command==20) {
      word pending=0;CHECK(call(136,(word)&pending,8,0,0,0,0)==0);
      CHECK(pending&(1UL<<9));sendword(job->events[1],200+role);
    } else if(command==21) {
      CHECK(role==0);signal_mask(1UL<<11);sendword(job->events[1],210);
    } else if(command==22) {
      CHECK(role==1 && call(131,job->group,job->group,12,0,0,0)==0);
      sendword(job->events[1],211);
    } else if(command==23) {
      CHECK(role==0);signal_mask(0);sendword(job->events[1],212);
    } else if(command==24) {
      CHECK(call(25,fd,4,0,0,0,0)==0);sendword(job->events[1],220+role);
      receive(fd);finish(126);
    } else finish(126);
  }
}
static void signal_member(word pointer)
{
  struct signal_job *job=(void *)pointer;
  CHECK(pid()==job->group && tid()==job->parent_tid.value && tid()!=pid());
  signal_mask(1UL<<11);signal_loop(job,1);finish(126);
}
static void signal_driver(word pointer)
{
  struct signal_job *job=(void *)pointer;CHECK(receive(job->command[0][0])==70);
  struct signal_action action={(word)signal_handler,4,0};
  CHECK(call(134,10,(word)&action,0,8,0,0)==0);
  CHECK(call(134,12,(word)&action,0,8,0,0)==0);
  CHECK(call(134,32,(word)&action,0,8,0,0)==0);
  CHECK(call(134,33,(word)&action,0,8,0,0)==0);
  signal_mask((1UL<<9)|(1UL<<11));
  CHECK(call(96,(word)&job->leader_clear.value,0,0,0,0,0)==tid());
  long member=start(pthread_flags(0,1),job->area+5*PAGE,signal_member,pointer,
                     (word)&job->parent_tid.value,(word)&job->child_tid.value,job->area+1024);
  CHECK(member>0);job->member=member;signal_loop(job,0);finish(126);
}
static void pair_events(int fd,word a,word b)
{word first=receive(fd),second=receive(fd);CHECK((first==a && second==b)||(first==b && second==a));}
static int signal_wait(long group,int flags)
{
  int status=-1;long result;
  do {result=call(260,group,(word)&status,flags,0,0,0);}while(result==-4);
  CHECK(result==group);return status;
}
static void signal_case(int kill_stopped)
{
  word area=map(5);struct signal_job *job=(void *)area;active_signal_job=job;
  job->area=area;job->parent=pid();job->expected_sender=pid();job->expected_code=0;
  initialize(&job->parent_tid);initialize(&job->child_tid);initialize(&job->leader_clear);
  CHECK(call(59,(word)job->events,0,0,0,0,0)==0);
  for(int i=0;i<2;i++)CHECK(call(59,(word)job->command[i],0,0,0,0,0)==0);
  long group=start(17|VM,area+3*PAGE,signal_driver,(word)job,0,0,0);CHECK(group>0);
  job->group=group;sendword(job->command[0][1],70);pair_events(job->events[0],10,11);
  long member=job->parent_tid.value;CHECK(member>0 && member!=group);
  CHECK(call(129,group,10,0,0,0,0)==0 && receive(job->events[0])==101);
  CHECK(job->count[0]==0 && job->count[1]==1 && job->last_signal[1]==10);
  job->expected_code=-6;
  CHECK(call(130,group,10,0,0,0,0)==0);pause_briefly();
  CHECK(job->count[0]==0 && job->count[1]==1);
  sendword(job->command[0][1],20);CHECK(receive(job->events[0])==200);
  sendword(job->command[0][1],21);pair_events(job->events[0],100,210);
  CHECK(job->count[0]==1 && job->count[1]==1 && job->last_signal[0]==10);
  CHECK(call(131,group,member,10,0,0,0)==0 && receive(job->events[0])==101);
  CHECK(job->count[0]==1 && job->count[1]==2);
  CHECK(call(131,group+100000,member,0,0,0,0)==-3);
  CHECK(call(130,member+100000,0,0,0,0,0)==-3);
  CHECK(call(131,group,member,0,0,0,0)==0);
  CHECK(call(130,member,34,0,0,0,0)==-95 && call(131,group,member,35,0,0,0)==-95);
  struct signal_action internal={(word)signal_handler,4,0};
  CHECK(call(134,34,(word)&internal,0,8,0,0)==-95);
  job->expected_sender=group;
  sendword(job->command[1][1],22);CHECK(receive(job->events[0])==211);
  CHECK(job->count[0]==1 && job->count[1]==2);
  sendword(job->command[0][1],23);pair_events(job->events[0],100,212);
  CHECK(job->count[0]==2 && job->last_signal[0]==12 && job->count[1]==2);
  // Reserved libc signals retain real directed SI_TKILL sender identity.
  job->expected_sender=pid();job->expected_code=-6;
  CHECK(call(130,member,32,0,0,0,0)==0 && receive(job->events[0])==101);
  CHECK(job->last_signal[1]==32);
  CHECK(call(131,group,member,33,0,0,0)==0 && receive(job->events[0])==101);
  CHECK(job->last_signal[1]==33);
  CHECK(call(129,group,32,0,0,0,0)==-95);
  CHECK(call(129,group,19,0,0,0,0)==0);
  CHECK(signal_wait(group,2)==((19<<8)|0x7f));
  CHECK(call(260,group,0,3,0,0,0)==0);
  word stopped[2]={__atomic_load_n(&job->heartbeat[0],__ATOMIC_ACQUIRE),
                   __atomic_load_n(&job->heartbeat[1],__ATOMIC_ACQUIRE)};
  pause_briefly();
  for(int i=0;i<2;i++)CHECK(__atomic_load_n(&job->heartbeat[i],__ATOMIC_ACQUIRE)==stopped[i]);
  CHECK(call(129,group,18,0,0,0,0)==0 && signal_wait(group,8)==0xffff);
  CHECK(call(260,group,0,9,0,0,0)==0);pause_briefly();
  for(int i=0;i<2;i++)CHECK(__atomic_load_n(&job->heartbeat[i],__ATOMIC_ACQUIRE)>stopped[i]);
  if(kill_stopped) {
    CHECK(call(129,group,19,0,0,0,0)==0 && signal_wait(group,2)==((19<<8)|0x7f));
  } else {
    for(int i=0;i<2;i++)sendword(job->command[i][1],24);
    pair_events(job->events[0],220,221);pause_briefly();
  }
  CHECK(call(129,group,9,0,0,0,0)==0 && wait_status(group)==9);
  CHECK(call(260,group,0,1,0,0,0)==-10);
  CHECK(call(130,member,0,0,0,0,0)==-3 && call(131,group,member,0,0,0,0)==-3);
  CHECK(job->leader_clear.value==0 && job->child_tid.value==0);
  canaries(&job->leader_clear);canaries(&job->parent_tid);canaries(&job->child_tid);
  for(int i=0;i<2;i++){closefd(job->command[i][0]);closefd(job->command[i][1]);closefd(job->events[i]);}
  active_signal_job=0;unmap(area,5);
}
static void signal_tests(void)
{phase="signal";signal_case(1);signal_case(0);}
enum { VM_ROUNDS=12 };
struct vm_job;
struct vm_argument {struct vm_job *job;unsigned role;};
struct vm_job {
  word area;long group;unsigned go;
  int command[2],events[2];unsigned char reference[16];
  struct guard parent_tid[2],child_tid[2];
  struct vm_argument args[2];
};
static void vm_worker(word pointer)
{
  struct vm_argument *arg=(void *)pointer;struct vm_job *job=arg->job;unsigned role=arg->role;
  while(!__atomic_load_n(&job->go,__ATOMIC_ACQUIRE)){}
  CHECK(pid()==job->group && tid()==job->parent_tid[role].value && tp()==pointer);
  for(unsigned round=0;round<VM_ROUNDS;round++) {
    word area=map(3);unsigned char pattern=0x31+role*32+round;
    for(word i=0;i<2*PAGE;i++)*(volatile unsigned char *)(area+i)=pattern;
    int fds[2];CHECK(call(59,(word)fds,0,0,0,0,0)==0);
    CHECK(call(64,fds[1],area,16,0,0,0)==16);
    CHECK(call(63,fds[0],area+2*PAGE,16,0,0,0)==16);
    for(int i=0;i<16;i++)CHECK(*(volatile unsigned char *)(area+2*PAGE+i)==pattern);
    closefd(fds[0]);closefd(fds[1]);
    CHECK(call(226,area+PAGE,PAGE,1,0,0,0)==0);
    CHECK(*(volatile unsigned char *)(area+PAGE)==pattern);
    CHECK(call(233,area+PAGE,PAGE,4,0,0,0)==0);
    CHECK(*(volatile unsigned char *)(area+PAGE)==0);
    CHECK(call(226,area+PAGE,PAGE,3,0,0,0)==0);
    for(word i=PAGE;i<2*PAGE;i++)*(volatile unsigned char *)(area+i)=pattern;
    long fd=call(56,(word)-100,(word)"/README",0,0,0,0);CHECK(fd>=0);
    long duplicate=call(23,fd,0,0,0,0,0);CHECK(duplicate>=0 && duplicate!=fd);
    long child=clone_raw(17,0,0,0,0);CHECK(child>=0);
    if(!child) {
      CHECK(pid()==tid() && pid()!=job->group && ppid()==job->group);
      CHECK(*(volatile unsigned char *)area==pattern &&
            *(volatile unsigned char *)(area+2*PAGE-1)==pattern);
      closefd(duplicate);task_exit(0);
    }
    CHECK(wait_status(child)==0);closefd(fd);
    CHECK(call(63,duplicate,area+2*PAGE,16,0,0,0)==16);
    for(int i=0;i<16;i++)CHECK(*(volatile unsigned char *)(area+2*PAGE+i)==job->reference[i]);
    closefd(duplicate);
    unmap(area+PAGE,1);CHECK(call(226,area+PAGE,PAGE,1,0,0,0)==-12);
    CHECK(call(222,area+PAGE,PAGE,3,0x32,~0UL,0)==area+PAGE);
    CHECK(bytes(area+PAGE,8)==0 && *(volatile unsigned char *)area==pattern);
    unmap(area,3);
    CHECK(tp()==pointer && tid()==job->parent_tid[role].value);
  }
  sendword(job->events[1],role);task_exit(0);
}
static void vm_driver(word pointer)
{
  struct vm_job *job=(void *)pointer;CHECK(receive(job->command[0])==70);
  long fd=call(56,(word)-100,(word)"/README",0,0,0,0);CHECK(fd>=0);
  CHECK(call(63,fd,(word)job->reference,sizeof(job->reference),0,0,0)==sizeof(job->reference));closefd(fd);
  for(unsigned i=0;i<2;i++) {
    job->args[i]=(struct vm_argument){job,i};
    long member=start(pthread_flags(0,1),job->area+(5+2*i)*PAGE,vm_worker,
                       (word)&job->args[i],(word)&job->parent_tid[i].value,
                       (word)&job->child_tid[i].value,(word)&job->args[i]);CHECK(member>0);
  }
  __atomic_store_n(&job->go,1,__ATOMIC_RELEASE);pair_events(job->events[0],0,1);finish(0);
}
enum { DISCARD_RACE_ROUNDS=64 };
struct fault_race_job;
struct fault_race_arg {struct fault_race_job *job;unsigned role;};
struct fault_race_job {
  word target;
  unsigned go,ready[2],done[2];
  struct fault_race_arg args[2];
};
_Static_assert(sizeof(struct fault_race_job)<PAGE,"fault control is not discarded");
static void fault_race_worker(word pointer)
{
  struct fault_race_arg *arg=(void *)pointer;
  struct fault_race_job *job=arg->job;unsigned role=arg->role;
  for(unsigned round=1;round<=DISCARD_RACE_ROUNDS;round++) {
    __atomic_store_n(&job->ready[role],round,__ATOMIC_RELEASE);
    word limit=now()+5000000000UL;unsigned spins=0;
    while(__atomic_load_n(&job->go,__ATOMIC_ACQUIRE)<round)
      if(!(++spins&65535))CHECK(now()<limit);
    // Both CPUs first touch the same absent page after one release gate.
    CHECK(*(volatile unsigned char *)job->target==0);
    __atomic_store_n(&job->done[role],round,__ATOMIC_RELEASE);
  }
  task_exit(0);
}
static void fault_race_wait(unsigned *one,unsigned *two,unsigned round)
{
  word limit=now()+5000000000UL;
  while(__atomic_load_n(one,__ATOMIC_ACQUIRE)!=round ||
        __atomic_load_n(two,__ATOMIC_ACQUIRE)!=round) {
    CHECK(now()<limit);CHECK(call(124,0,0,0,0,0,0)==0);
  }
}
static void fault_race_reap(long child)
{
  word limit=now()+5000000000UL;int status=-1;
  for(;;) {
    long result=call(260,child,(word)&status,1,0,0,0);
    if(result==child){CHECK(status==0);return;}
    CHECK((result==0 || result==-4) && now()<limit);
    CHECK(call(124,0,0,0,0,0,0)==0);
  }
}
static void fault_race_test(void)
{
  phase="vm-fault-race";word area=map(6);struct fault_race_job *job=(void *)area;
  job->target=area+PAGE;long children[2];
  for(unsigned role=0;role<2;role++) {
    job->args[role]=(struct fault_race_arg){job,role};
    children[role]=start(17|VM,area+(4+2*role)*PAGE,fault_race_worker,
                         (word)&job->args[role],0,0,0);CHECK(children[role]>0);
  }
  for(unsigned round=1;round<=DISCARD_RACE_ROUNDS;round++) {
    fault_race_wait(&job->ready[0],&job->ready[1],round);
    *(volatile unsigned char *)job->target=0x73;
    CHECK(call(233,job->target,PAGE,4,0,0,0)==0);
    __atomic_store_n(&job->go,round,__ATOMIC_RELEASE);
    fault_race_wait(&job->done[0],&job->done[1],round);
  }
  fault_race_reap(children[0]);fault_race_reap(children[1]);
  print("linux_threadtest: same-page discard fault rounds=");number(DISCARD_RACE_ROUNDS);
  print(" workers=2 PASS\n");unmap(area,6);
}
static void vm_test(void)
{
  phase="vm";word area=map(7);struct vm_job *job=(void *)area;job->area=area;
  CHECK(call(59,(word)job->command,0,0,0,0,0)==0);
  CHECK(call(59,(word)job->events,0,0,0,0,0)==0);
  for(int i=0;i<2;i++){initialize(&job->parent_tid[i]);initialize(&job->child_tid[i]);}
  long group=start(17|VM,area+3*PAGE,vm_driver,(word)job,0,0,0);CHECK(group>0);
  job->group=group;sendword(job->command[1],70);CHECK(wait_status(group)==0);
  for(int i=0;i<2;i++) {
    CHECK(job->child_tid[i].value==0);canaries(&job->parent_tid[i]);canaries(&job->child_tid[i]);
    closefd(job->command[i]);closefd(job->events[i]);
  }
  print("linux_threadtest: vm workers=2 rounds=");number(VM_ROUNDS);print("\n");unmap(area,7);
  fault_race_test();
}
struct proc_view {long threads;word bytes,rss;};
static long proc_integer(const char **cursor)
{
  const char *s=*cursor;while(*s==' ')s++;
  int negative=*s=='-';if(negative)s++;
  CHECK(*s>='0' && *s<='9');word value=0;
  while(*s>='0' && *s<='9')value=value*10+*s++-'0';
  *cursor=s;return negative?-(long)value:(long)value;
}
static struct proc_view proc_view(long group)
{
  char path[48]="/proc/",digits[24],text[1024];decimal(digits,group);
  int n=6;for(int i=0;digits[i];i++)path[n++]=digits[i];
  const char suffix[]="/stat";for(unsigned i=0;i<sizeof(suffix);i++)path[n++]=suffix[i];
  long fd=call(56,(word)-100,(word)path,0,0,0,0);CHECK(fd>=0);
  long total=0,count;
  while((count=call(63,fd,(word)text+total,sizeof(text)-1-total,0,0,0))>0) {
    total+=count;CHECK(total<sizeof(text)-1);
  }
  CHECK(count==0 && total>0);text[total]=0;closefd(fd);
  const char *cursor=text;CHECK(proc_integer(&cursor)==group);
  const char *last=0;for(const char *q=cursor;*q;q++)if(*q==')')last=q;
  CHECK(last && last[1]==' ' && last[2] && last[3]==' ');cursor=last+3;
  struct proc_view view={0};
  for(int field=4;field<=24;field++) {
    long value=proc_integer(&cursor);
    if(field==20)view.threads=value;
    if(field==23){CHECK(value>0);view.bytes=value;}
    if(field==24){CHECK(value>0);view.rss=value;}
  }
  CHECK(view.threads>0);return view;
}
struct observer_job;
struct observer_arg {struct observer_job *job;unsigned role;};
struct observer_job {
  word area,allocation;long group;
  int command[2],worker_command[2][2],events[2];
  struct guard parent_tid[2],child_tid[2];struct observer_arg args[2];
  struct proc_view leader;
};
static void observer_worker(word pointer)
{
  struct observer_arg *arg=(void *)pointer;struct observer_job *job=arg->job;
  CHECK(pid()==job->group && tid()==job->parent_tid[arg->role].value && tp()==pointer);
  sendword(job->events[1],60+arg->role);
  for(;;) {
    word command=receive(job->worker_command[arg->role][0]);
    if(command==1) {
      CHECK(arg->role==0 && !job->allocation);job->allocation=map(16);sendword(job->events[1],91);
    } else if(command==2) {
      CHECK(arg->role==0 && job->allocation);unmap(job->allocation,16);job->allocation=0;
      sendword(job->events[1],92);
    } else {
      CHECK(command==3);sendword(job->events[1],93+arg->role);task_exit(0);
    }
  }
}
static void observer_driver(word pointer)
{
  struct observer_job *job=(void *)pointer;CHECK(receive(job->command[0])==70);
  sendword(job->events[1],50);
  for(;;) {
    word command=receive(job->command[0]);
    if(command==71 || command==72) {
      unsigned role=command-71;job->args[role]=(struct observer_arg){job,role};
      CHECK(start(pthread_flags(0,1),job->area+(5+2*role)*PAGE,observer_worker,
                  (word)&job->args[role],(word)&job->parent_tid[role].value,
                  (word)&job->child_tid[role].value,(word)&job->args[role])>0);
      sendword(job->events[1],80+role);
    } else if(command==73) {
      job->leader=proc_view(pid());sendword(job->events[1],83);
    } else {CHECK(command==74);finish(0);}
  }
}
static struct proc_view observer_sample(struct observer_job *job,long threads)
{
  sendword(job->command[1],73);CHECK(receive(job->events[0])==83);
  struct proc_view external=proc_view(job->group),own=proc_view(pid());
  CHECK(job->leader.threads==threads && external.threads==threads && own.threads==1);
  CHECK(external.bytes==job->leader.bytes && external.rss==job->leader.rss &&
        own.bytes==external.bytes && own.rss==external.rss);
  return external;
}
static void observer_tests(void)
{
  phase="observers";word area=map(7);struct observer_job *job=(void *)area;job->area=area;
  CHECK(call(59,(word)job->command,0,0,0,0,0)==0 && call(59,(word)job->events,0,0,0,0,0)==0);
  for(int i=0;i<2;i++) {
    CHECK(call(59,(word)job->worker_command[i],0,0,0,0,0)==0);
    initialize(&job->parent_tid[i]);initialize(&job->child_tid[i]);
  }
  long group=start(17|VM,area+3*PAGE,observer_driver,(word)job,0,0,0);CHECK(group>0);
  job->group=group;sendword(job->command[1],70);CHECK(receive(job->events[0])==50);
  struct proc_view before=observer_sample(job,1);
  sendword(job->command[1],71);pair_events(job->events[0],60,80);observer_sample(job,2);
  sendword(job->command[1],72);pair_events(job->events[0],61,81);observer_sample(job,3);
  sendword(job->worker_command[0][1],1);CHECK(receive(job->events[0])==91);
  struct proc_view mapped=observer_sample(job,3);
  CHECK(mapped.bytes==before.bytes+16*PAGE && mapped.rss==before.rss+16);
  sendword(job->worker_command[0][1],2);CHECK(receive(job->events[0])==92);
  struct proc_view unmapped=observer_sample(job,3);
  CHECK(unmapped.bytes==before.bytes && unmapped.rss==before.rss);
  for(int i=0;i<2;i++)sendword(job->worker_command[i][1],3);
  pair_events(job->events[0],93,94);
  int returned=0;
  for(int attempts=0;attempts<100;attempts++) {
    if(proc_view(group).threads==1){returned=1;break;}pause_briefly();
  }
  CHECK(returned);observer_sample(job,1);
  // Logical live count is an observation, never permission to recycle stacks.
  sendword(job->command[1],74);CHECK(wait_status(group)==0);
  for(int i=0;i<2;i++) {
    CHECK(job->child_tid[i].value==0);canaries(&job->parent_tid[i]);canaries(&job->child_tid[i]);
    closefd(job->worker_command[i][0]);closefd(job->worker_command[i][1]);
    closefd(job->command[i]);closefd(job->events[i]);
  }
  print("linux_threadtest: observers threads=1,2,3,1 mmap_pages=16 shared_vm_rss_consistent\n");
  unmap(area,7);
}
struct discard_job {
  word area;long group,member;int separate;
  int command[2][2],events[2];struct guard parent_tid,child_tid;
};
static void unexpected_discard_handler(int sig,void *info,void *context)
{(void)sig;(void)info;(void)context;finish(126);}
static word signal_pending(void)
{word pending=0;CHECK(call(136,(word)&pending,8,0,0,0,0)==0);return pending;}
static long take_signal(int sig)
{word set=1UL<<(sig-1);struct timespec64 zero={0,0};return call(137,(word)&set,0,(word)&zero,8,0,0);}
static void discard_worker(word pointer)
{
  struct discard_job *job=(void *)pointer;signal_mask((1UL<<9)|(1UL<<17));
  CHECK(tid()==job->parent_tid.value && (job->separate?pid()==tid():pid()==job->group));
  sendword(job->events[1],11);
  for(;;) {
    word command=receive(job->command[1][0]);
    if(command==10)CHECK(signal_pending()&(1UL<<9));
    else if(command==11)CHECK(!(signal_pending()&(1UL<<9)) && take_signal(10)==-11);
    else if(command==14) {
      // CLONE_SIGHAND without THREAD shares dispositions, not signal queues.
      // do_sigaction in the other group must leave both blocked instances.
      CHECK(signal_pending()&(1UL<<9));
      CHECK(take_signal(10)==10 && take_signal(10)==10 && take_signal(10)==-11 && !(signal_pending()&(1UL<<9)));
    }
    else if(command==12)CHECK(signal_pending()&(1UL<<17));
    else if(command==13)CHECK(take_signal(18)==18 && take_signal(18)==-11 && !(signal_pending()&(1UL<<17)));
    else {CHECK(command==15);sendword(job->events[1],115);task_exit(0);}
    sendword(job->events[1],100+command);
  }
}
static void discard_driver(word pointer)
{
  struct discard_job *job=(void *)pointer;CHECK(receive(job->command[0][0])==70);
  struct signal_action action={(word)unexpected_discard_handler,4,0};
  CHECK(call(134,10,(word)&action,0,8,0,0)==0);signal_mask((1UL<<9)|(1UL<<17));
  word flags=job->separate?17|VM|SIGHAND|FILES|SETTLS|PARENT_SETTID|CHILD_CLEARTID:pthread_flags(0,1);
  long member=start(flags,job->area+5*PAGE,discard_worker,pointer,
                     (word)&job->parent_tid.value,(word)&job->child_tid.value,job->area+1024);
  CHECK(member>0);job->member=member;sendword(job->events[1],10);
  for(;;) {
    word command=receive(job->command[0][0]);
    if(command==20) {
      struct signal_action ignore={1,0,0};CHECK(call(134,10,(word)&ignore,0,8,0,0)==0);
    } else if(command==23)CHECK(!(signal_pending()&(1UL<<17)) && take_signal(18)==-11);
    else {CHECK(command==24);if(job->separate)CHECK(wait_status(member)==0);finish(0);}
    sendword(job->events[1],200+command);
  }
}
static void discard_send(struct discard_job *job,unsigned role,word command,word event)
{sendword(job->command[role][1],command);CHECK(receive(job->events[0])==event);}
static void discard_case(int separate)
{
  word area=map(5);struct discard_job *job=(void *)area;job->area=area;job->separate=separate;
  initialize(&job->parent_tid);initialize(&job->child_tid);
  CHECK(call(59,(word)job->events,0,0,0,0,0)==0);
  for(int i=0;i<2;i++)CHECK(call(59,(word)job->command[i],0,0,0,0,0)==0);
  long group=start(17|VM,area+3*PAGE,discard_driver,(word)job,0,0,0);CHECK(group>0);
  job->group=group;sendword(job->command[0][1],70);pair_events(job->events[0],10,11);
  long member=job->parent_tid.value,peer_group=separate?member:group;
  CHECK(call(130,member,10,0,0,0,0)==0 && call(129,peer_group,10,0,0,0,0)==0);
  discard_send(job,1,10,110);discard_send(job,0,20,220);
  if(separate)discard_send(job,1,14,114);else discard_send(job,1,11,111);
  if(!separate) {
    // Old private CONT, then a new group CONT: a leaked old private instance
    // would remain as a second consumable signal after the group resumes.
    CHECK(call(130,member,18,0,0,0,0)==0);discard_send(job,1,12,112);
    CHECK(call(129,group,19,0,0,0,0)==0 && signal_wait(group,2)==((19<<8)|0x7f));
    CHECK(call(129,group,18,0,0,0,0)==0 && signal_wait(group,8)==0xffff);
    discard_send(job,1,13,113);discard_send(job,0,23,223);
    // Old group CONT, then a new private CONT: this checks the other pending
    // domain without coalescing an old instance with the resume signal.
    CHECK(call(129,group,18,0,0,0,0)==0);discard_send(job,1,12,112);
    CHECK(call(129,group,19,0,0,0,0)==0 && signal_wait(group,2)==((19<<8)|0x7f));
    CHECK(call(130,member,18,0,0,0,0)==0 && signal_wait(group,8)==0xffff);
    discard_send(job,0,23,223);discard_send(job,1,13,113);
  }
  discard_send(job,1,15,115);sendword(job->command[0][1],24);CHECK(wait_status(group)==0);
  CHECK(job->child_tid.value==0);canaries(&job->parent_tid);canaries(&job->child_tid);
  for(int i=0;i<2;i++){closefd(job->command[i][0]);closefd(job->command[i][1]);closefd(job->events[i]);}
  unmap(area,5);
}
static void discard_tests(void)
{phase="signal-discard";discard_case(0);discard_case(1);}
enum { PARALLEL_ROUNDS=64 };
struct parallel_job {
  unsigned go,ready[2],turn[2];
  long ids[2],parent;
  word tls[2],elapsed[2];
};
struct parallel_argument {struct parallel_job *job;unsigned role;};
static void parallel_worker(word pointer)
{
  struct parallel_argument *argument=(void *)pointer;unsigned role=argument->role;
  struct parallel_job *job=argument->job;
  while(!__atomic_load_n(&job->go,__ATOMIC_ACQUIRE)){}
  CHECK(pid()==job->ids[role] && tid()==job->ids[role] && ppid()==job->parent);
  CHECK(tp()==job->tls[role]);
  // Finish both workers' startup syscalls before either timing window begins.
  __atomic_store_n(&job->ready[role],1,__ATOMIC_RELEASE);
  while(!__atomic_load_n(&job->ready[1-role],__ATOMIC_ACQUIRE)){}
  word begin=now();
  // No syscall/yield/IO inside this window. Every round depends on the peer.
  // On the old ticket model, timer scheduling cannot supply 64 round trips
  // inside half a 100ms tick even with four CPUs' pending timer interrupts.
  for(unsigned round=1;round<=PARALLEL_ROUNDS;round++) {
    if(role)while(__atomic_load_n(&job->turn[0],__ATOMIC_ACQUIRE)<round){}
    __atomic_store_n(&job->turn[role],round,__ATOMIC_RELEASE);
    if(!role)while(__atomic_load_n(&job->turn[1],__ATOMIC_ACQUIRE)<round){}
  }
  word end=now();CHECK(end>=begin);job->elapsed[role]=end-begin;
  CHECK(tp()==job->tls[role] && tid()==job->ids[role]);
  task_exit(0);
}
static void parallel_test(void)
{
  phase="parallel";
  word area=map(5);struct parallel_job *job=(void *)area;
  struct parallel_argument *args=(void *)(area+sizeof(*job));
  job->parent=pid();
  for(unsigned role=0;role<2;role++) {
    job->tls[role]=area+512+128*role;args[role]=(struct parallel_argument){job,role};
    long child=start(17|VM|SETTLS,area+(3+2*role)*PAGE,parallel_worker,
                     (word)&args[role],0,0,job->tls[role]);
    CHECK(child>0);job->ids[role]=child;
  }
  __atomic_store_n(&job->go,1,__ATOMIC_RELEASE);
  wait_child(job->ids[0]);wait_child(job->ids[1]);
  print("linux_threadtest: parallel rounds=");number(PARALLEL_ROUNDS);
  print(" elapsed_ns=");number(job->elapsed[0]);print(",");number(job->elapsed[1]);print("\n");
  CHECK(job->turn[0]==PARALLEL_ROUNDS && job->turn[1]==PARALLEL_ROUNDS);
  CHECK(job->elapsed[0]<50000000UL && job->elapsed[1]<50000000UL);
  unmap(area,5);
}
struct stack_limit_job {int events[2],gate[2];word soft,hard;};
static void stack_limit_worker(word argument)
{
  struct stack_limit_job *job=(void *)argument;word values[2]={job->soft,job->hard};
  CHECK(call(261,0,3,(word)values,0,0,0)==0);
  sendword(job->events[1],1);receive(job->gate[0]);task_exit(0);
}
static void stack_limit_tests(void)
{
  phase="rlimit";word area=map(10);struct stack_limit_job *jobs=(void *)area;
  for(int i=0;i<2;i++) {
    CHECK(call(59,(word)jobs[i].events,0,0,0,0,0)==0);
    CHECK(call(59,(word)jobs[i].gate,0,0,0,0,0)==0);
  }
  jobs[0].soft=jobs[0].hard=100*1024;
  CHECK(start(VM|SIGHAND|THREAD,area+5*PAGE,stack_limit_worker,(word)&jobs[0],0,0,0)>0);
  CHECK(receive(jobs[0].events[0])==1);word values[2]={0};
  CHECK(call(261,0,3,0,(word)values,0,0)==0 && values[0]==100*1024 && values[1]==values[0]);
  jobs[1].soft=2*PAGE;jobs[1].hard=4*PAGE;
  long child=start(17|VM,area+10*PAGE,stack_limit_worker,(word)&jobs[1],0,0,0);CHECK(child>0);
  CHECK(receive(jobs[1].events[0])==1);
  CHECK(call(261,0,3,0,(word)values,0,0)==0 && values[0]==100*1024 && values[1]==values[0]);
  sendword(jobs[1].gate[1],1);wait_child(child);
  // The blocked thread and mapped user stacks retire with the real group exit.
}
// Read pgrp and session from the Linux /proc/PID/stat record for that process.
static char group_ids(long process, long pgrp, long session)
{
  char path[48]="/proc/", text[512];
  decimal(path+6,process);
  char *tail=path+length(path);
  const char suffix[]="/stat";
  for(unsigned i=0;i<sizeof(suffix);i++) tail[i]=suffix[i];
  long fd=call(56,-100,(word)path,0,0,0,0);
  CHECK(fd>=0);
  long n=call(63,fd,(word)text,sizeof(text)-1,0,0,0);
  closefd(fd);
  CHECK(n>0);
  text[n]=0;
  char *right=0;
  for(char *c=text;*c;c++) if(*c==')') right=c;
  CHECK(right && right[1]==' ' && right[2] && right[3]==' ');
  char *c=right+4;
  for(int field=4;field<=6;field++){
    long value=0;
    CHECK(*c>='0' && *c<='9');
    while(*c>='0' && *c<='9') value=value*10+*c++-'0';
    CHECK(*c++==' ');
    if(field==5) CHECK(value==pgrp);
    if(field==6) CHECK(value==session);
  }
  return right[2];
}

static long set_group(long process,long pgrp)
{
  return call(154,process,pgrp,0,0,0,0);
}

static void pgid_thread(word ready_fd)
{
  CHECK(pid()!=tid());
  CHECK(set_group(tid(),0)==-22);
  CHECK(set_group(0,0)==0);
  group_ids(pid(),pid(),ppid());
  sendword(ready_fd,1);
  task_exit(0);
}

struct pgid_pipes { int request[2],reply[2]; };

static void pgid_anchor(struct pgid_pipes *io,long parent)
{
  long own=pid();
  group_ids(own,parent,parent);
  CHECK(set_group(parent,0)==-3);
  int ready[2];
  CHECK(call(59,(word)ready,0,0,0,0,0)==0);
  word stack=map(4);
  CHECK(start(VM|SIGHAND|THREAD,stack+4*PAGE,pgid_thread,ready[1],0,0,0)>0);
  CHECK(receive(ready[0])==1);
  closefd(ready[0]);closefd(ready[1]);
  group_ids(own,own,parent); // the sibling thread changed our shared TGID's PGID
  CHECK(call(157,0,0,0,0,0,0)==-1);
  sendword(io->reply[1],1);
  CHECK(receive(io->request[0])==1);
  group_ids(own,parent,parent);
  CHECK(call(157,0,0,0,0,0,0)==-1); // another process still has PGID == own
  sendword(io->reply[1],2);
  CHECK(receive(io->request[0])==2);
  CHECK(call(157,0,0,0,0,0,0)==own);
  group_ids(own,own,own);
  long nested=call(220,17,0,0,0,0,0);
  CHECK(nested>=0);
  if(!nested){
    group_ids(pid(),own,own);
    CHECK(set_group(0,parent)==-1); // existing group belongs to our parent's old session
    CHECK(set_group(0,0)==0);
    group_ids(pid(),pid(),own);
    finish(0);
  }
  wait_child(nested);
  sendword(io->reply[1],3);
  CHECK(receive(io->request[0])==3);
  finish(0);
}

static void pgid_exec_child(struct pgid_pipes *io,long parent,long anchor)
{
  char *missing[]={"/missing-pgid-executable",0}, *env[]={0};
  CHECK(call(221,(word)missing[0],(word)missing,(word)env,0,0,0)==-2);
  sendword(io->reply[1],1);
  CHECK(receive(io->request[0])==1);
  group_ids(pid(),anchor,parent);
  char group_arg[24],session_arg[24],request_arg[24],reply_arg[24];
  decimal(group_arg,anchor);decimal(session_arg,parent);
  decimal(request_arg,io->request[0]);decimal(reply_arg,io->reply[1]);
  char *args[]={self,"pgid-exec",group_arg,session_arg,request_arg,reply_arg,0};
  call(221,(word)self,(word)args,(word)env,0,0,0);
  finish(127);
}

static void pgid_after_exec(const char **argv)
{
  long anchor=parse(argv[2]),parent=parse(argv[3]);
  long request=parse(argv[4]),reply=parse(argv[5]);
  group_ids(pid(),anchor,parent);
  sendword(reply,2);
  CHECK(receive(request)==2);
  CHECK(set_group(0,parent)==0); // the process itself can change its PGID after exec
  group_ids(pid(),parent,parent);
  sendword(reply,3);
  CHECK(receive(request)==3);
  finish(0);
}

static long pgid_fork(struct pgid_pipes *io,long parent,long anchor)
{
  CHECK(call(59,(word)io->request,0,0,0,0,0)==0);
  CHECK(call(59,(word)io->reply,0,0,0,0,0)==0);
  long child=call(220,17,0,0,0,0,0);
  CHECK(child>=0);
  if(!child){
    closefd(io->request[1]);closefd(io->reply[0]);
    if(!anchor) pgid_anchor(io,parent);
    else pgid_exec_child(io,parent,anchor);
    finish(125);
  }
  closefd(io->request[0]);closefd(io->reply[1]);
  CHECK(receive(io->reply[0])==1);
  return child;
}

// Move the waiter after it sleeps. Its child stays in the original PGID.
static void wait_pgid_snapshot(void)
{
  long group=call(155,0,0,0,0,0,0),session=call(156,0,0,0,0,0,0);
  int ready[2],gate[2];
  CHECK(call(59,(word)ready,0,0,0,0,0)==0 && call(59,(word)gate,0,0,0,0,0)==0);
  long waiter=call(220,17,0,0,0,0,0);
  CHECK(waiter>=0);
  if(!waiter){
    long child=call(220,17,0,0,0,0,0);
    CHECK(child>=0);
    if(!child){receive(gate[0]);finish(23);}
    sendword(ready[1],child);
    int status=-1;
    CHECK(call(260,0,(word)&status,0,0,0,0)==child && status==(23<<8));
    finish(0);
  }
  long grandchild=receive(ready[0]);
  int tries;
  for(tries=0;tries<100;tries++){
    if(group_ids(waiter,group,session)=='S')break;
    pause_briefly();
  }
  CHECK(tries<100 && set_group(waiter,0)==0);
  CHECK(call(260,grandchild,0,1,0,0,0)==-10);
  sendword(gate[1],1);
  wait_child(waiter);
  closefd(ready[0]);closefd(ready[1]);closefd(gate[0]);closefd(gate[1]);
}

static void pgid_tests(void)
{
  phase="pgid";
  long parent=pid();
  CHECK(call(157,0,0,0,0,0,0)==parent);
  CHECK(set_group(0,0)==-1); // session leader
  CHECK(set_group(0,-1)==-22);
  CHECK(set_group(-1,0)==-22 && set_group(-1,1)==-3);
  CHECK(set_group(0x70000000,-1)==-22);
  CHECK(set_group(0x70000000,0)==-3);
  group_ids(parent,parent,parent);
  struct pgid_pipes a,b;
  long anchor=pgid_fork(&a,parent,0);
  long other=pgid_fork(&b,parent,anchor);
  CHECK(set_group(other,0x70000000)==-1);
  CHECK(set_group(other,0)==0); // failed exec did not close the parent's window
  group_ids(other,other,parent);
  CHECK(set_group(other,anchor)==0);
  group_ids(other,anchor,parent);
  CHECK(set_group(anchor,parent)==0);
  sendword(a.request[1],1);CHECK(receive(a.reply[0])==2);
  sendword(b.request[1],1);CHECK(receive(b.reply[0])==2);
  CHECK(set_group(other,parent)==-13);
  group_ids(other,anchor,parent);
  CHECK(call(129,other,0,0,0,0,0)==0);
  int status=-1;
  CHECK(call(260,other,(word)&status,1,0,0,0)==0);
  CHECK(call(129,-anchor,0,0,0,0,0)==-38);
  CHECK(call(260,-anchor,(word)&status,1,0,0,0)==0);
  CHECK(call(260,0,(word)&status,1,0,0,0)==0);
  CHECK(call(260,-0x70000000,0,1,0,0,0)==-10);
  CHECK(call(260,-2147483648L,0,0,0,0,0)==-3);
  CHECK(call(260,-2147483648L,0,-1,0,0,0)==-22);
  CHECK(call(129,other,19,0,0,0,0)==0);
  CHECK(call(260,-anchor,(word)&status,2,0,0,0)==other && status==((19<<8)|0x7f));
  CHECK(call(129,other,18,0,0,0,0)==0);
  CHECK(call(260,-anchor,(word)&status,8,0,0,0)==other && status==0xffff);
  sendword(b.request[1],2);CHECK(receive(b.reply[0])==3);
  sendword(a.request[1],2);CHECK(receive(a.reply[0])==3);
  CHECK(set_group(anchor,parent)==-1); // our child has created a different session
  group_ids(anchor,anchor,anchor);
  closefd(a.reply[0]);closefd(b.reply[0]);
  sendword(a.request[1],3);closefd(a.request[1]);
  CHECK(call(260,-anchor,(word)&status,0,0,0,0)==anchor && status==0);
  sendword(b.request[1],3);closefd(b.request[1]);
  CHECK(call(260,0,(word)&status,0,0,0,0)==other && status==0);
  wait_pgid_snapshot();
  print("linux_threadtest: wait4 PGID selection/status/snapshot PASS\n");
  CHECK(call(260,-1,(word)&status,1,0,0,0)==-10);
}

void __attribute__((noreturn)) threadtest_entry(word *stack)
{
  const char **argv=(void *)(stack+1);
  if(stack[0]==6 && same(argv[1],"pgid-exec")){phase="pgid-exec";pgid_after_exec(argv);}
  if(stack[0]==6 && same(argv[1],"after-exec")) {
    phase="after-exec";word expected=parse(argv[2]),old_tid=parse(argv[3]),parent=parse(argv[4]);
    CHECK(pid()==expected && tid()==expected && old_tid!=expected && ppid()==parent);
    CHECK(call(130,old_tid,0,0,0,0,0)==-3 && call(131,expected,old_tid,0,0,0,0)==-3);
    CHECK(call(25,parse(argv[5]),1,0,0,0,0)==-9);finish(0);
  }
  CHECK(stack[0]==2);const char *mode=argv[1];
  int n=0;if(argv[0][0]!='/')self[n++]='/';
  for(int i=0;;i++){CHECK(n<sizeof(self));self[n++]=argv[0][i];if(!argv[0][i])break;}
  if(same(mode,"clone"))clone_tests();
  else if(same(mode,"clear"))clear_tests();
  else if(same(mode,"lifecycle"))lifecycle_tests();
  else if(same(mode,"exec"))exec_tests();
  else if(same(mode,"pressure"))pressure_tests();
  else if(same(mode,"oom"))oom_test();
  else if(same(mode,"signal"))signal_tests();
  else if(same(mode,"vm"))vm_test();
  else if(same(mode,"observers"))observer_tests();
  else if(same(mode,"signal-discard"))discard_tests();
  else if(same(mode,"parallel"))parallel_test();
  else if(same(mode,"rlimit"))stack_limit_tests();
  else if(same(mode,"pgid"))pgid_tests();
  else CHECK(0);
  print("linux_threadtest: PASS ");print(mode);print("\n");finish(0);
}
