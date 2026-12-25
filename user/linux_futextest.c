// Raw Linux futex acceptance probe; optional user ELF, never a kernel hook.
#include "syscall_arch.h"
typedef unsigned long word;
enum { PAGE=4096, PRIVATE=128, REALTIME=256, VM=256, WAIT=0, WAKE=1, REQUEUE=3, CMP_REQUEUE=4,
       WAIT_BITSET=9, WAKE_BITSET=10, ROUNDS=3 };
_Static_assert(sizeof(unsigned)==4,"Linux futex and clear-TID words are 32 bits");
#if defined(__loongarch__)
#define TOP (1UL<<46)
__asm__(".global _start\n_start:\n move $a0,$sp\n b futex_entry\n"
 ".global futex_clone\nfutex_clone:\n li.d $a7,220\n syscall 0\n bnez $a0,1f\n"
 " ld.d $t0,$sp,0\n ld.d $a0,$sp,8\n addi.d $sp,$sp,16\n jirl $ra,$t0,0\n"
 " li.d $a0,125\n li.d $a7,93\n syscall 0\n2: b 2b\n1: jirl $zero,$ra,0\n");
#else
#define TOP (1UL<<38)
__asm__(".global _start\n_start:\n .option push\n .option norelax\n"
 " lla gp,__global_pointer$\n .option pop\n mv a0,sp\n tail futex_entry\n"
 ".global futex_clone\nfutex_clone:\n li a7,220\n ecall\n bnez a0,1f\n"
 " ld t0,0(sp)\n ld a0,8(sp)\n addi sp,sp,16\n jalr t0\n"
 " li a0,125\n li a7,93\n ecall\n2: j 2b\n1: ret\n");
#endif
long futex_clone(word,word,word,word,word);
void *memset(void *p,int c,word n){volatile unsigned char *s=p;while(n--)*s++=c;return p;}
static long call(word n,word x0,word x1,word x2,word x3,word x4,word x5)
{
 register word a0 asm(UREG("a0"))=x0,a1 asm(UREG("a1"))=x1,a2 asm(UREG("a2"))=x2;
 register word a3 asm(UREG("a3"))=x3,a4 asm(UREG("a4"))=x4,a5 asm(UREG("a5"))=x5;
 register word a7 asm(UREG("a7"))=n;
 asm volatile(USER_SYSCALL:"+r"(a0):"r"(a1),"r"(a2),"r"(a3),"r"(a4),"r"(a5),"r"(a7):"memory");return a0;
}
static long active[4];static const char *phase="entry";static unsigned signals;
static void print(const char *s){word n=0;while(s[n])n++;call(64,1,(word)s,n,0,0,0);}
static void number(word n){char s[24];int k=0;do{s[k++]='0'+n%10;n/=10;}while(n);while(k)call(64,1,(word)&s[--k],1,0,0,0);}
static void __attribute__((noreturn)) quit(int code){call(93,code,0,0,0,0,0);for(;;){}}
static void check(int ok,int line)
{
 if(ok)return;
 print("linux_futextest: FAIL phase=");print(phase);print(" line=");number(line);print("\n");
 for(int i=0;i<4;i++)if(active[i]>0)call(129,active[i],9,0,0,0,0);
 quit(1);
}
#define CHECK(x) check(!!(x),__LINE__)
struct time64 {long sec,nsec;};
static word clock_ns(int clock){struct time64 t;CHECK(call(113,clock,(word)&t,0,0,0,0)==0);CHECK(t.sec>=0&&t.nsec>=0&&t.nsec<1000000000);return (word)t.sec*1000000000UL+t.nsec;}
static word now(void){return clock_ns(1);}
static void yield(void){CHECK(call(124,0,0,0,0,0,0)==0);}
static word map(word pages){word p=call(222,0,pages*PAGE,3,0x22,~0UL,0);CHECK(p<(word)-4095);return p;}
static void unmap(word p,word pages){CHECK(call(215,p,pages*PAGE,0,0,0,0)==0);}
static void closefd(long fd){CHECK(call(57,fd,0,0,0,0,0)==0);}
static long opened(const char *name,int flags){long fd=call(56,-100,(word)name,flags,0600,0,0);CHECK(fd>=0);return fd;}
static long futex(word a,unsigned op,word value,const struct time64 *timeout,word mask)
{return call(98,a,op,value,(word)timeout,0,mask);}
static long requeue(word source,unsigned flags,word wake,word move,word target)
{return call(98,source,REQUEUE|flags,wake,move,target,~0UL);}
static void await(unsigned *p,unsigned value)
{word limit=now()+5000000000UL;while(__atomic_load_n(p,__ATOMIC_ACQUIRE)!=value){CHECK(now()<limit);yield();}}
static char state(long id)
{
 char path[48]="/proc/",digits[24],text[512];int n=6,k=0;word x=id;
 do{digits[k++]='0'+x%10;x/=10;}while(x);while(k)path[n++]=digits[--k];
 const char tail[]="/stat";for(unsigned i=0;i<sizeof(tail);i++)path[n++]=tail[i];
 long fd=opened(path,0),count=call(63,fd,(word)text,sizeof(text)-1,0,0,0);CHECK(count>0&&count<sizeof(text));closefd(fd);text[count]=0;
 char *last=0;for(char *p=text;*p;p++)if(*p==')')last=p;CHECK(last&&last[1]==' ');return last[2];
}
static void asleep(long id){word limit=now()+5000000000UL;while(state(id)!='S'){CHECK(now()<limit);yield();}}
struct job {
 word address,stack,duration,elapsed;long child,result,parent;
 unsigned operation,expected,mask,style,ready,done,go,entered;
};
static void reap_code(struct job *j,int expected)
{
 word limit=now()+5000000000UL;int status=-1;
 for(;;){long r=call(260,j->child,(word)&status,1,0,0,0);if(r==j->child){CHECK(status==expected);break;}CHECK((r==0||r==-4)&&now()<limit);yield();}
 for(int i=0;i<4;i++)if(active[i]==j->child)active[i]=0;
 unmap(j->stack,2);
}
static void reap(struct job *j){reap_code(j,0);}
static void start(struct job *j,word flags,void (*fn)(word))
{
 j->ready=j->done=j->go=j->entered=0;j->result=12345;j->stack=map(2);
 word *sp=(void *)(j->stack+2*PAGE-16);sp[0]=(word)fn;sp[1]=(word)j;
 j->child=futex_clone(flags,(word)sp,0,0,0);CHECK(j->child>0);
 int slot=0;while(slot<4&&active[slot])slot++;CHECK(slot<4);active[slot]=j->child;
}
static void wait_worker(word pointer)
{
 struct job *j=(void *)pointer;struct time64 t,*timeout=0;word begin=now();
 if(j->style!=3){word limit=j->style==0?j->duration:clock_ns(j->style==2?0:1)+j->duration;t=(struct time64){limit/1000000000UL,limit%1000000000UL};timeout=&t;}
 __atomic_store_n(&j->ready,1,__ATOMIC_RELEASE);
 j->result=futex(j->address,j->operation,j->expected,timeout,j->mask);
 j->elapsed=now()-begin;__atomic_store_n(&j->done,1,__ATOMIC_RELEASE);quit(0);
}
static void finish(struct job *j,long result){await(&j->done,1);CHECK(j->result==result);reap(j);}
static void waiting(struct job *j){await(&j->ready,1);asleep(j->child);CHECK(!__atomic_load_n(&j->done,__ATOMIC_ACQUIRE));}
static void prepare(struct job *j,word address,unsigned operation,unsigned mask,unsigned style)
{memset(j,0,sizeof(*j));j->address=address;j->operation=operation;j->mask=mask;j->expected=7;j->style=style;j->duration=2000000000UL;}

static void abi_tests(word area)
{
 phase="ABI";unsigned *wordp=(void *)area;*wordp=7;struct time64 bad={-1,0};
 CHECK(futex(area+1,WAIT|PRIVATE,7,0,0)==-22&&futex(area+1,WAKE|PRIVATE,1,0,0)==-22);
 const word missing[]={0,4,4096};for(unsigned i=0;i<3;i++){
  CHECK(futex(missing[i],WAKE|PRIVATE,1,0,0)==0);CHECK(futex(missing[i],WAKE,1,0,0)==-14);
  CHECK(futex(missing[i],WAIT|PRIVATE,0,0,0)==-14);
 }
 CHECK(futex(TOP,WAKE|PRIVATE,1,0,0)==-14);
 CHECK(futex(area,WAIT|PRIVATE,8,0,0)==-11);
 CHECK(call(98,area,CMP_REQUEUE|PRIVATE,1,0,area+4,7)==0);
 CHECK(call(98,area,CMP_REQUEUE|PRIVATE,1,0,area+4,8)==-11);
 CHECK(futex(area,WAIT|PRIVATE,(1UL<<32)|8,0,0)==-11);
 CHECK(futex(area,WAIT_BITSET|PRIVATE,7,0,0)==-22&&futex(area,WAIT_BITSET|PRIVATE,7,0,1UL<<32)==-22);
 CHECK(futex(area,WAKE_BITSET|PRIVATE,1,0,0)==-22&&futex(area,WAKE_BITSET|PRIVATE,1,0,1UL<<32)==-22);
 CHECK(futex(area,WAKE_BITSET|PRIVATE,1,0,(1UL<<32)|1)==0);
 CHECK(futex(area,WAIT|PRIVATE,7,(void *)4096,0)==-14);
 CHECK(futex(area,WAIT|PRIVATE,7,&bad,0)==-22);bad=(struct time64){0,1000000000};
 CHECK(futex(area,WAIT|PRIVATE,7,&bad,0)==-22);
 CHECK(call(226,area,PAGE,0,0,0,0)==0);
 CHECK(futex(area,WAKE|PRIVATE,1,0,0)==0&&futex(area,WAKE,1,0,0)==-14);
 CHECK(futex(area,WAIT|PRIVATE,7,0,0)==-14);
 CHECK(call(226,area,PAGE,3,0,0,0)==0);*wordp=7;
}
static void requeue_tests(word area)
{
 word target=area+4;*(unsigned *)target=19;struct job jobs[3];
 phase="requeue-ABI";
 CHECK(requeue(area,PRIVATE,0,0,target)==0);
 CHECK(requeue(area,PRIVATE|REALTIME,0,0,target)==-38);
 CHECK(requeue(area,PRIVATE,0,1,TOP)==-14);
 CHECK(requeue(area,PRIVATE,0,0,TOP)==-14); // Both keys even for 0/0.
 CHECK(requeue(area+1,PRIVATE,0,0,target)==-22);
 CHECK(requeue(area,PRIVATE,0,0,target+1)==-22);
 CHECK(requeue(TOP,PRIVATE,~0UL,0,TOP)==-22);
 CHECK(requeue(TOP,PRIVATE,0,(word)0xffffffffU,TOP)==-22);
 CHECK(requeue(4,PRIVATE,0,0,PAGE)==0); // PRIVATE keys need no PTE.
 CHECK(requeue(area,0,0,0,PAGE)==-14);
 for(unsigned flags=0;flags<=PRIVATE;flags+=PRIVATE){
  phase=flags?"requeue-private":"requeue-ordinary-anonymous";
  prepare(&jobs[0],area,WAIT|flags,~0U,3);start(&jobs[0],17|VM,wait_worker);waiting(&jobs[0]);
  CHECK(requeue(area,flags,0,0,target)==0);
  CHECK(state(jobs[0].child)=='S'&&!__atomic_load_n(&jobs[0].done,__ATOMIC_ACQUIRE));
  // a3 is the integer 1 (with ignored high bits), not a timespec at address 1.
  CHECK(requeue(area,flags,1UL<<32,(1UL<<32)|1,target)==1);
  CHECK(state(jobs[0].child)=='S'&&!__atomic_load_n(&jobs[0].done,__ATOMIC_ACQUIRE));
  CHECK(futex(area,WAKE|flags,1,0,0)==0);
  CHECK(futex(target,WAKE|flags,1,0,0)==1);finish(&jobs[0],0);
  CHECK(*(unsigned *)area==7&&*(unsigned *)target==19);
 }
 phase="requeue-private-unmapped-target";
 prepare(&jobs[0],area,WAIT|PRIVATE,~0U,3);start(&jobs[0],17|VM,wait_worker);waiting(&jobs[0]);
 CHECK(requeue(area,PRIVATE,0,1,PAGE)==1);
 CHECK(futex(area,WAKE|PRIVATE,1,0,0)==0&&futex(PAGE,WAKE|PRIVATE,1,0,0)==1);finish(&jobs[0],0);
 phase="requeue-same-address";
 prepare(&jobs[0],area,WAIT|PRIVATE,~0U,3);start(&jobs[0],17|VM,wait_worker);waiting(&jobs[0]);
 CHECK(requeue(area,PRIVATE,0,1,area)==1);
 CHECK(state(jobs[0].child)=='S'&&!__atomic_load_n(&jobs[0].done,__ATOMIC_ACQUIRE));
 CHECK(futex(area,WAKE|PRIVATE,1,0,0)==1);finish(&jobs[0],0);
 phase="requeue-wake-and-move-count";
 for(unsigned i=0;i<3;i++){prepare(&jobs[i],area,WAIT|PRIVATE,~0U,3);start(&jobs[i],17|VM,wait_worker);waiting(&jobs[i]);}
 CHECK(requeue(area,PRIVATE,1,1,target)==2);
 word limit=now()+5000000000UL;unsigned completed;
 do{completed=0;for(unsigned i=0;i<3;i++)completed+=__atomic_load_n(&jobs[i].done,__ATOMIC_ACQUIRE);CHECK(now()<limit);if(!completed)yield();}while(!completed);
 CHECK(completed==1);
 CHECK(requeue(area,PRIVATE,1,0,target)==1&&futex(area,WAKE|PRIVATE,1,0,0)==0);
 CHECK(futex(target,WAKE|PRIVATE,1,0,0)==1);
 for(unsigned i=0;i<3;i++)finish(&jobs[i],0);
 phase="requeue-bitset";
 prepare(&jobs[0],area,WAIT_BITSET|PRIVATE,2,3);start(&jobs[0],17|VM,wait_worker);waiting(&jobs[0]);
 CHECK(requeue(area,PRIVATE,0,1,target)==1);
 CHECK(futex(target,WAKE_BITSET|PRIVATE,1,0,1)==0&&futex(area,WAKE|PRIVATE,1,0,0)==0);
 CHECK(futex(target,WAKE_BITSET|PRIVATE,1,0,2)==1);finish(&jobs[0],0);
 for(unsigned style=0;style<2;style++){
  phase=style?"requeue-absolute-deadline":"requeue-relative-deadline";
  prepare(&jobs[0],area,(style?WAIT_BITSET:WAIT)|PRIVATE,1,style);jobs[0].duration=800000000UL;
  start(&jobs[0],17|VM,wait_worker);waiting(&jobs[0]);
  word until=now()+500000000UL;while(now()<until)yield();
  CHECK(!__atomic_load_n(&jobs[0].done,__ATOMIC_ACQUIRE));
  CHECK(requeue(area,PRIVATE,0,1,target)==1);finish(&jobs[0],-110);
  CHECK(jobs[0].elapsed>=jobs[0].duration&&jobs[0].elapsed<1100000000UL);
  CHECK(futex(area,WAKE|PRIVATE,1,0,0)==0&&futex(target,WAKE|PRIVATE,1,0,0)==0);
 }
 phase="requeue-killed-waiter-cleanup";
 for(unsigned i=0;i<ROUNDS;i++){
  prepare(&jobs[0],area,WAIT|PRIVATE,~0U,3);start(&jobs[0],17|VM,wait_worker);waiting(&jobs[0]);
  CHECK(requeue(area,PRIVATE,0,1,target)==1&&call(129,jobs[0].child,9,0,0,0,0)==0);reap_code(&jobs[0],9);
  CHECK(futex(area,WAKE|PRIVATE,1,0,0)==0&&futex(target,WAKE|PRIVATE,1,0,0)==0);
 }
}
static void timeout_tests(word area)
{
 phase="timeouts";struct job j;
 for(unsigned style=0;style<3;style++){
  prepare(&j,area,(style?WAIT_BITSET:WAIT)|PRIVATE|(style==2?REALTIME:0),1,style);j.duration=120000000UL;
  start(&j,17|VM,wait_worker);finish(&j,-110);CHECK(j.elapsed>=j.duration&&j.elapsed<2000000000UL);
 }
}
static void queue_tests(word area)
{
 phase="mask-and-NULL-timeout";struct job jobs[2];
 for(unsigned i=0;i<2;i++){prepare(&jobs[i],area,WAIT_BITSET|PRIVATE|(i?REALTIME:0),1U<<i,3);start(&jobs[i],17|VM,wait_worker);waiting(&jobs[i]);}
 CHECK(futex(area,WAKE_BITSET|PRIVATE,2,0,4)==0);
 CHECK(!__atomic_load_n(&jobs[0].done,__ATOMIC_ACQUIRE)&&!__atomic_load_n(&jobs[1].done,__ATOMIC_ACQUIRE));
 CHECK(futex(area,WAKE_BITSET|PRIVATE,1,0,1)==1);finish(&jobs[0],0);CHECK(state(jobs[1].child)=='S');
 CHECK(futex(area,WAKE_BITSET|PRIVATE,1,0,(1UL<<32)|2)==1);finish(&jobs[1],0);
 CHECK(futex(area,WAKE|PRIVATE,1,0,0)==0);
 phase="wake-zero-negative-count";
 const word counts[]={0,~0UL};for(unsigned i=0;i<2;i++){
  prepare(&jobs[0],area,WAIT|PRIVATE,~0U,0);start(&jobs[0],17|VM,wait_worker);waiting(&jobs[0]);
  CHECK(futex(area,WAKE|PRIVATE,counts[i],0,0)==1);finish(&jobs[0],0);
 }
}
static void shared_and_isolation(void)
{
 phase="cross-mm-shared-alias";const char *path="/futex_job";long fd=opened(path,0xc2);
 CHECK(call(46,fd,PAGE,0,0,0,0)==0);word aliases[2];
 for(int i=0;i<2;i++){aliases[i]=call(222,0,PAGE,i?1:3,1,fd,0);CHECK(aliases[i]<(word)-4095);}
 struct job *j=(void *)aliases[0];unsigned *shared=(void *)(aliases[0]+512);*shared=7;
 prepare(j,aliases[1]+512,WAIT,~0U,0);start(j,17,wait_worker);waiting(j);
 CHECK(futex(aliases[0]+512,WAKE|PRIVATE,1,0,0)==0);
 CHECK(futex(aliases[0]+512,WAKE,1,0,0)==1);finish(j,0);
 phase="requeue-cross-mm-same-inode-key";
 prepare(j,aliases[1]+512,WAIT,~0U,3);start(j,17,wait_worker);waiting(j);
 CHECK(requeue(aliases[0]+512,0,0,1,aliases[1]+512)==1);
 CHECK(state(j->child)=='S'&&!__atomic_load_n(&j->done,__ATOMIC_ACQUIRE));
 CHECK(futex(aliases[0]+512,WAKE,1,0,0)==1);finish(j,0);
 phase="requeue-cross-mm-inode-offset";*(unsigned *)(aliases[0]+516)=19;
 prepare(j,aliases[1]+512,WAIT,~0U,3);start(j,17,wait_worker);waiting(j);
 CHECK(requeue(aliases[0]+512,0,0,1,aliases[1]+516)==1);
 CHECK(futex(aliases[0]+512,WAKE,1,0,0)==0&&futex(aliases[0]+516,WAKE,1,0,0)==1);finish(j,0);
 phase="requeue-cross-mm-inode-to-caller-mm";word target=map(1);*(unsigned *)target=19;
 prepare(j,aliases[1]+512,WAIT,~0U,3);start(j,17,wait_worker);waiting(j);
 CHECK(requeue(aliases[0]+512,0,0,1,target)==1);
 CHECK(futex(aliases[0]+512,WAKE,1,0,0)==0&&futex(target,WAKE,1,0,0)==1);finish(j,0);unmap(target,1);
 phase="requeue-cross-mm-inode-killed-cleanup";
 prepare(j,aliases[1]+512,WAIT,~0U,3);start(j,17,wait_worker);waiting(j);
 CHECK(requeue(aliases[0]+512,0,0,1,aliases[0]+516)==1);
 CHECK(call(129,j->child,9,0,0,0,0)==0);reap_code(j,9);
 CHECK(futex(aliases[0]+512,WAKE,1,0,0)==0&&futex(aliases[0]+516,WAKE,1,0,0)==0);
 phase="private-mm-isolation";word private=map(1);*(unsigned *)private=7;
 prepare(j,private,WAIT|PRIVATE,~0U,0);j->duration=1000000000UL;
 start(j,17,wait_worker);waiting(j);CHECK(futex(private,WAKE|PRIVATE,1,0,0)==0);
 CHECK(requeue(private,PRIVATE,0,1,private+4)==0&&futex(private+4,WAKE|PRIVATE,1,0,0)==0);
 CHECK(futex(private,WAKE,1,0,0)==0);finish(j,-110);CHECK(j->elapsed>=j->duration);
 unmap(private,1);for(int i=0;i<2;i++)unmap(aliases[i],1);
 CHECK(call(46,fd,0,0,0,0,0)==0);closefd(fd);CHECK(call(35,-100,(word)path,0,0,0,0)==0);
}

static void shared_anon_and_sysv(void)
{
 phase="cmp-requeue-anonymous-shared-pages";
 word area=call(222,0,2*PAGE,3,0x21,~0UL,0);
 CHECK(area<(word)-4095);
 struct job *j=(void *)area;
 word source=area+512,target=source+PAGE;
 *(unsigned *)source=7;
 prepare(j,source,WAIT,~0U,3);start(j,17,wait_worker);waiting(j);
 CHECK(call(98,source,CMP_REQUEUE,0,1,target,8)==-11);
 CHECK(call(98,source,CMP_REQUEUE,0,1,target,7)==1);
 CHECK(futex(source,WAKE,1,0,0)==0 && futex(target,WAKE,1,0,0)==1);
 finish(j,0);

 phase="sysv-shared-futex-alias";
 long id=call(194,0,PAGE,01000|0600,0,0,0);
 CHECK(id>0);
 word addr=call(196,id,0,0,0,0,0),alias=call(196,id,0,0,0,0,0);
 CHECK(addr<(word)-4095 && alias<(word)-4095 && addr!=alias);
 *(unsigned *)addr=7;
 prepare(j,addr,WAIT,~0U,3);start(j,17,wait_worker);waiting(j);
 CHECK(call(195,id,0,0,0,0,0)==0);
 CHECK(futex(alias,WAKE|PRIVATE,1,0,0)==0 && futex(alias,WAKE,1,0,0)==1);
 finish(j,0);
 CHECK(call(197,addr,0,0,0,0,0)==0 && call(197,alias,0,0,0,0,0)==0);
 unmap(area,2);
}
static void discard_test(void)
{
 phase="discard-replace-private-key";word address=map(1);*(unsigned *)address=7;struct job j;
 prepare(&j,address,WAIT|PRIVATE,~0U,0);start(&j,17|VM,wait_worker);waiting(&j);
 CHECK(call(233,address,PAGE,4,0,0,0)==0);
 // Eager heap growth retains reclaimed pages; unlike mmap staging roots,
 // these allocations stay live while the original address faults back in.
 word oldbrk=call(214,0,0,0,0,0,0);CHECK(oldbrk && oldbrk<(word)-4095);
 CHECK(call(214,oldbrk+8*PAGE,0,0,0,0,0)==oldbrk+8*PAGE);
 *(volatile unsigned *)address=19;
 CHECK(futex(address,WAKE,1,0,0)==0);CHECK(futex(address,WAKE|PRIVATE,1,0,0)==1);
 finish(&j,0);CHECK(*(unsigned *)address==19);
 CHECK(call(214,oldbrk,0,0,0,0,0)==oldbrk);unmap(address,1);
}
static void handler(int signo){CHECK(signo==10);__atomic_add_fetch(&signals,1,__ATOMIC_RELEASE);}
static void signal_tests(word area)
{
 phase="handler-EINTR";struct action {word handler,flags,mask;} action={(word)handler,0,0},old;
 CHECK(call(134,10,(word)&action,(word)&old,8,0,0)==0);unsigned begin=signals;
 for(int i=0;i<ROUNDS;i++){
  struct job j;prepare(&j,area,WAIT|PRIVATE,~0U,0);start(&j,17|VM,wait_worker);waiting(&j);
  CHECK(call(129,j.child,10,0,0,0,0)==0);finish(&j,-4);
  CHECK(__atomic_load_n(&signals,__ATOMIC_ACQUIRE)==begin+(unsigned)i+1);
  CHECK(futex(area,WAKE|PRIVATE,1,0,0)==0);
 }
 CHECK(call(134,10,(word)&old,0,8,0,0)==0);
}
struct clear_area {struct job target,observer;unsigned entered,release,before,value,after;};
static void clear_worker(word pointer)
{
 struct job *j=(void *)pointer;struct clear_area *area=(void *)j->address;unsigned *p=&area->value;
 long own=call(178,0,0,0,0,0,0);CHECK(call(96,(word)p,0,0,0,0,0)==own);
 __atomic_store_n(p,(unsigned)own,__ATOMIC_RELEASE);__atomic_store_n(&j->ready,1,__ATOMIC_RELEASE);
 await(&area->release,1);quit(0);
}
static void clear_observer(word pointer)
{
 struct job *j=(void *)pointer;struct clear_area *area=(void *)j->address;
 await(&area->entered,1);asleep(j->parent); // Parent has really blocked in WAIT.
 __atomic_store_n(&area->release,1,__ATOMIC_RELEASE);quit(0);
}
static void clear_test(void)
{
 phase="clear-TID-nonprivate-wake";word memory=map(1);struct clear_area *a=(void *)memory;
 a->before=0x13579bdf;a->after=0x2468ace0;
 prepare(&a->target,memory,0,0,0);start(&a->target,17|VM,clear_worker);await(&a->target.ready,1);
 prepare(&a->observer,memory,0,0,0);a->observer.parent=call(172,0,0,0,0,0,0);start(&a->observer,17|VM,clear_observer);
 unsigned expected=__atomic_load_n(&a->value,__ATOMIC_ACQUIRE);CHECK(expected==(unsigned)a->target.child);
 struct time64 limit={3,0};__atomic_store_n(&a->entered,1,__ATOMIC_RELEASE);
 CHECK(futex((word)&a->value,WAIT,expected,&limit,0)==0); // EAGAIN is not accepted.
 CHECK(__atomic_load_n(&a->value,__ATOMIC_ACQUIRE)==0&&a->before==0x13579bdf&&a->after==0x2468ace0);
 reap(&a->target);reap(&a->observer);CHECK(futex((word)&a->value,WAKE,1,0,0)==0);unmap(memory,1);
}

struct robust_head {word next;long offset;word pending;};
struct robust_node {unsigned value,guard;word next;};
struct robust_area {
 struct job owner,release;
 struct robust_head head;
 struct robust_node node;
 unsigned mode,clear,clear_guard;
 struct robust_head peer_head;
 struct robust_node peer_node;
};
static void robust_worker(word pointer)
{
 struct job *j=(void *)pointer;struct robust_area *a=(void *)j->address;
 unsigned own=call(178,0,0,0,0,0,0);
 a->head=(struct robust_head){(word)&a->node.next,-8,0};
 a->node=(struct robust_node){own|0x80000000U,0x13579bdf,(word)&a->head};
 if(a->mode==1){a->head.next=(word)&a->head;a->head.pending=(word)&a->node.next;}
 if(a->mode==2)a->head.pending=(word)&a->node.next;
 if(a->mode==3)a->node.value=0x80000000U|1;
 if(a->mode==5)a->node.next=4;
 if(a->mode==6)a->node.next=(word)&a->node.next;
 if(a->mode==7)a->head.next|=1;
 if(a->mode==9){a->head.pending=(word)&a->node.next;a->node.value=0;}
 if(a->mode==10)a->head.offset=-(long)(1UL<<60);
 CHECK(call(99,a->mode==4?4:(word)&a->head,24,0,0,0,0)==0);
 if(a->mode==8)CHECK(call(99,0,24,0,0,0,0)==0);
 a->clear=own;a->clear_guard=0x2468ace0;
 CHECK(call(96,(word)&a->clear,0,0,0,0,0)==own);
 __atomic_store_n(&j->ready,1,__ATOMIC_RELEASE);await(&j->go,1);quit(0);
}
static void robust_release(word pointer)
{
 struct job *j=(void *)pointer;struct robust_area *a=(void *)j->address;
 asleep(j->parent);__atomic_store_n(&a->owner.go,1,__ATOMIC_RELEASE);quit(0);
}

static const char *robust_self;
static void robust_exec_worker(word pointer)
{
 struct job *j=(void *)pointer;struct robust_area *a=(void *)j->address;
 unsigned own=call(178,0,0,0,0,0,0);
 word inherited=123,headlen=0;
 CHECK(call(100,0,(word)&inherited,(word)&headlen,0,0,0)==0&&inherited==0&&headlen==24);
 a->head=(struct robust_head){(word)&a->node.next,-8,0};
 a->node=(struct robust_node){own|0x80000000U,0x13579bdf,(word)&a->head};
 CHECK(call(99,(word)&a->head,24,0,0,0,0)==0);
 __atomic_store_n(&j->ready,1,__ATOMIC_RELEASE);await(&j->go,1);
 word registered=0,length=0;char *empty[]={0};char *bad[]={(char *)"/no-such-robust-exec",0};
 CHECK(call(221,(word)bad[0],(word)bad,(word)empty,0,0,0)==-2);
 CHECK(call(100,0,(word)&registered,(word)&length,0,0,0)==0&&registered==(word)&a->head);
 CHECK(a->node.value==(own|0x80000000U));
 char *argv[]={(char *)robust_self,(char *)"robust-after-exec",0};
 call(221,(word)robust_self,(word)argv,(word)empty,0,0,0);CHECK(0);quit(1);
}
static void robust_exec_driver(word pointer)
{
 struct job *j=(void *)pointer;struct robust_area *a=(void *)j->address;
 a->peer_head=(struct robust_head){(word)&a->peer_node.next,-8,0};
 a->peer_node=(struct robust_node){(unsigned)call(178,0,0,0,0,0,0)|0x80000000U,0x13579bdf,(word)&a->peer_head};
 CHECK(call(99,(word)&a->peer_head,24,0,0,0,0)==0);
 word memory=map(2),*sp=(void *)(memory+2*PAGE-16);
 sp[0]=(word)robust_exec_worker;sp[1]=pointer;
 CHECK(futex_clone(0x10f00,(word)sp,0,0,0)>0);for(;;)yield();
}
static void robust_exec_tests(void)
{
 phase="robust-exec";word memory=map(1);struct robust_area *a=(void *)memory;
 for(int member=0;member<2;member++){
  memset(a,0,sizeof(*a));prepare(&a->owner,memory,0,0,0);
  start(&a->owner,17|VM,member?robust_exec_driver:robust_exec_worker);
  await(&a->owner.ready,1);__atomic_store_n(&a->owner.go,1,__ATOMIC_RELEASE);
  reap(&a->owner);CHECK(a->node.value==0xc0000000U&&a->node.guard==0x13579bdf);
  if(member)CHECK(a->peer_node.value==0xc0000000U&&a->peer_node.guard==0x13579bdf);
 }
 unmap(memory,1);
}

static void robust_tests(void)
{
 phase="robust-registration";word head=123,length=0;
 CHECK(call(99,4,23,0,0,0,0)==-22);
 CHECK(call(99,4,24,0,0,0,0)==0);
 CHECK(call(100,0,(word)&head,(word)&length,0,0,0)==0&&head==4&&length==24);
 CHECK(call(100,-1,(word)&head,(word)&length,0,0,0)==-3);
 CHECK(call(100,0,4,(word)&length,0,0,0)==-14);
 CHECK(call(100,0,(word)&head,4,0,0,0)==-14);
 CHECK(call(99,0,24,0,0,0,0)==0);
 phase="robust-owner-death";
 word memory=map(1);struct robust_area *a=(void *)memory;
 for(unsigned mode=0;mode<=10;mode++){
  memset(a,0,sizeof(*a));a->mode=mode;
  prepare(&a->owner,memory,0,0,0);start(&a->owner,17|VM,robust_worker);await(&a->owner.ready,1);
  CHECK(call(100,a->owner.child,(word)&head,(word)&length,0,0,0)==0);
  CHECK(length==24&&head==(mode==4?4:mode==8?0:(word)&a->head));
  unsigned original=a->node.value;
  if(mode<=2||mode==9){
   prepare(&a->release,memory,0,0,0);a->release.parent=call(172,0,0,0,0,0,0);
   start(&a->release,17|VM,robust_release);
   struct time64 limit={3,0};
   CHECK(futex((word)&a->node.value,WAIT,original,&limit,0)==0);
   CHECK(a->node.value==(mode==9?0:0xc0000000U));reap(&a->release);
  }else __atomic_store_n(&a->owner.go,1,__ATOMIC_RELEASE);
  reap(&a->owner);
  CHECK(a->clear==0&&a->clear_guard==0x2468ace0&&a->node.guard==0x13579bdf);
  CHECK(a->node.value==((mode<=2||mode==5||mode==6)?0xc0000000U:original));
 }
 // Each fork starts without its parent's robust registration, including VM clones.
 phase="robust-fork-reset";
 struct robust_head own={(word)&own,-8,0};CHECK(call(99,(word)&own,24,0,0,0,0)==0);
 long child=call(220,17,0,0,0,0,0);CHECK(child>=0);
 if(!child){CHECK(call(100,0,(word)&head,(word)&length,0,0,0)==0&&head==0&&length==24);quit(0);}
 int status=-1;CHECK(call(260,child,(word)&status,0,0,0,0)==child&&status==0);
 CHECK(call(99,0,24,0,0,0,0)==0);unmap(memory,1);
}

void __attribute__((noreturn)) futex_entry(word *stack)
{
 robust_self=(const char *)stack[1];
 if(stack[0]==2){
  word head=123,length=0;CHECK(call(100,0,(word)&head,(word)&length,0,0,0)==0&&head==0&&length==24);quit(0);
 }
 CHECK(stack[0]==1);robust_tests();robust_exec_tests();word area=map(1);abi_tests(area);timeout_tests(area);queue_tests(area);requeue_tests(area);
 shared_and_isolation();shared_anon_and_sysv();discard_test();signal_tests(area);clear_test();unmap(area,1);
 print("linux_futextest: PASS ABI/timeouts/masks/shared/private/discard/EINTR/clear-TID/REQUEUE/robust\n");quit(0);
}
