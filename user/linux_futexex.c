// Raw Linux futex ABI regression. Private modes use an extracted-source
// diagnostic overlay; the public/private user ELF must remain byte-identical.
#include "syscall_arch.h"
#include "../kernel/param.h"
typedef unsigned long word;
enum { PAGE=4096, VM=1<<8, FS=1<<9, FILES=1<<10, SIGHAND=1<<11,
       THREAD=1<<16, PARENT_TID=1<<20, CLEAR_TID=1<<21, CHILD_TID=1<<24 };
#define MAGIC 0x4655584558454338UL
#define NS 1000000UL
#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0,$sp\n b matrix_entry\n"
        ".global matrix_clone\nmatrix_clone:\n li.d $a7,220\n syscall 0\n"
        " bnez $a0,1f\n ld.d $t0,$sp,0\n ld.d $a0,$sp,8\n"
        " addi.d $sp,$sp,16\n jirl $ra,$t0,0\n li.d $a0,125\n"
        " li.d $a7,93\n syscall 0\n2: b 2b\n1: jirl $zero,$ra,0\n");
#else
__asm__(".global _start\n_start:\n .option push\n .option norelax\n"
        " lla gp,__global_pointer$\n .option pop\n mv a0,sp\n tail matrix_entry\n"
        ".global matrix_clone\nmatrix_clone:\n li a7,220\n ecall\n"
        " bnez a0,1f\n ld t0,0(sp)\n ld a0,8(sp)\n addi sp,sp,16\n"
        " jalr t0\n li a0,125\n li a7,93\n ecall\n2: j 2b\n1: ret\n");
#endif
void *memset(void *dst,int value,word n)
{volatile unsigned char *p=dst;while(n--)*p++=value;return dst;}
long matrix_clone(word flags,word stack,word parent,word slot3,word slot4);
static long call(word nr,word x0,word x1,word x2,word x3,word x4,word x5)
{
  register word a0 asm(UREG("a0"))=x0,a1 asm(UREG("a1"))=x1,a2 asm(UREG("a2"))=x2;
  register word a3 asm(UREG("a3"))=x3,a4 asm(UREG("a4"))=x4,a5 asm(UREG("a5"))=x5;
  register word a7 asm(UREG("a7"))=nr;
  asm volatile(USER_SYSCALL:"+r"(a0):"r"(a1),"r"(a2),"r"(a3),"r"(a4),"r"(a5),"r"(a7):"memory");
  return a0;
}
static word length(const char *s){word n=0;while(s[n])n++;return n;}
static void print(const char *s){call(64,1,(word)s,length(s),0,0,0);}
static void number(word value)
{char a[24],b[24];int n=0,k=0;do{a[n++]='0'+value%10;value/=10;}while(value);while(n)b[k++]=a[--n];call(64,1,(word)b,k,0,0,0);}
static void signed_number(long value){if(value<0){print("-");number(-value);}else number(value);}
static int same(const char *a,const char *b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
static word parse(const char *s){word n=0;while(*s){if(*s<'0'||*s>'9')return ~0UL;n=n*10+*s++-'0';}return n;}
static void decimal(char *out,word n)
{char r[24];int i=0,j=0;do{r[i++]='0'+n%10;n/=10;}while(n);while(i)out[j++]=r[--i];out[j]=0;}
static void __attribute__((noreturn)) finish(int n)
{call(94,n,0,0,0,0,0);for(;;){}}
static void __attribute__((noreturn)) task_exit(int n)
{call(93,n,0,0,0,0,0);for(;;){}}
static void check(int ok,int line)
{if(ok)return;print("linux_futexex: FAIL line=");number(line);print("\n");finish(1);}
#define CHECK(x) check(!!(x),__LINE__)
static long pid(void){return call(172,0,0,0,0,0,0);}
static long tid(void){return call(178,0,0,0,0,0,0);}
static long ppid(void){return call(173,0,0,0,0,0,0);}
static word now(void)
{struct{long sec,nsec;}ts;CHECK(call(113,1,(word)&ts,0,0,0,0)==0);return (word)ts.sec*1000000000UL+ts.nsec;}
static void yield(void){CHECK(call(124,0,0,0,0,0,0)==0);}
static word map(word pages)
{word p=call(222,0,pages*PAGE,3,0x22,~0UL,0);CHECK(p<(word)-4095);return p;}
static void closefd(int fd){CHECK(call(57,fd,0,0,0,0,0)==0);}
static char self[48];
enum { ABORT_WAKE=1, ABORT_TIME100=2, ABORT_TIME200=3, COMMIT=4,
       STOP_WAKE=5, STOP_TIME200=6, PUBLIC_WAKE=7, PUBLIC_TIME100=8, PUBLIC_TIME200=9,
       ABORT_REQUEUE_WAKE=10, ABORT_REQUEUE_TIME200=11, COMMIT_REQUEUE=12,
       STOP_REQUEUE_WAKE=13, STOP_REQUEUE_TIME200=14 };
// Word indices are checked against both private overlays. Only low 32 bits
// of word are passed to futex98. The source stays zero; the target deliberately
// differs from the original expected value, so migration must not re-enroll.
struct control {
  volatile word magic,scenario,arm,enrolled,waiter_tid,exec_tid,group,parent;
  volatile word reached,ack,reached_commit,ack_commit,fault_hit,ready,go,release;
  volatile word waiter_result,waiter_done,wait_start,wait_end,exec_done,exec_result;
  volatile word word,guard,original_deadline,waiter_cookie;
  volatile word leader_clear,waiter_clear,exec_clear,parked,target_word,original_node;
};
_Static_assert(__builtin_offsetof(struct control,word)==22*sizeof(word),"private futex word ABI");
_Static_assert(__builtin_offsetof(struct control,parked)==29*sizeof(word),"private cut ABI");
_Static_assert(__builtin_offsetof(struct control,target_word)==30*sizeof(word),"private requeue target ABI");
_Static_assert(__builtin_offsetof(struct control,original_node)==31*sizeof(word),"private node witness ABI");
#define TARGET_WORD 0xa5a5a5a510203040UL
static int is_exec(int mode)
{return mode<=COMMIT||(mode>=ABORT_REQUEUE_WAKE&&mode<=COMMIT_REQUEUE);}
static int is_commit(int mode){return mode==COMMIT||mode==COMMIT_REQUEUE;}
static int is_stop(int mode)
{return mode==STOP_WAKE||mode==STOP_TIME200||mode==STOP_REQUEUE_WAKE||mode==STOP_REQUEUE_TIME200;}
static int is_requeue(int mode){return mode>=ABORT_REQUEUE_WAKE&&mode<=STOP_REQUEUE_TIME200;}
struct job {struct control *c;void (*entry)(word);};
static void wait_value(struct control *c,volatile word *value,word expected,long child)
{
  word deadline=now()+5000*NS;
  while(__atomic_load_n(value,__ATOMIC_ACQUIRE)!=expected){
    if(now()>=deadline){
      c->ack=c->ack_commit=1;call(129,child,9,0,0,0,0);
      print("linux_futexex: timeout expected=");number(expected);print(" observed=");number(*value);print("\n");CHECK(0);
    }
    yield();
  }
}
static int wait_event(long child,int options)
{
  word deadline=now()+5000*NS;
  for(;;){
    int status=-1;long r=call(260,child,(word)&status,options|1,0,0,0);
    if(r==child)return status;
    CHECK(r==0||r==-4);CHECK(now()<deadline);yield();
  }
}
static word meminfo(const char *key)
{
  static char data[2048];long fd=call(56,-100,(word)"/proc/meminfo",0,0,0,0);CHECK(fd>=0);
  long n=call(63,fd,(word)data,sizeof(data)-1,0,0,0);CHECK(n>0&&n<(long)sizeof(data));closefd(fd);data[n]=0;
  word k=length(key);
  for(long i=0;i+k<(word)n;i++)if(!i||data[i-1]=='\n'){
    word j=0;while(j<k&&data[i+j]==key[j])j++;
    if(j==k){i+=k;while(data[i]==' '||data[i]=='\t')i++;word v=0;int digits=0;
      while(data[i]>='0'&&data[i]<='9'){v=v*10+data[i++]-'0';digits++;}CHECK(digits);return v;}
  }
  CHECK(0);return 0;
}
struct space {long type,bsize;word blocks,bfree,bavail,files,ffree;int fsid[2];long namelen,frsize,flags,spare[4];};
_Static_assert(sizeof(struct space)==120,"Linux statfs LP64 ABI");
static struct space disk_space(void)
{struct space s;CHECK(call(43,(word)"/",(word)&s,0,0,0,0)==0);return s;}
static int slot_capacity(void)
{
  int fds[2];CHECK(call(59,(word)fds,0,0,0,0,0)==0);
  long children[NPROC];int count=0;
  for(;;){
    long child=call(220,17,0,0,0,0,0);
    if(child==-11)break;
    CHECK(child>=0&&count<NPROC);
    if(!child){
      closefd(fds[1]);char byte;CHECK(call(63,fds[0],(word)&byte,1,0,0,0)==0);
      closefd(fds[0]);task_exit(0);
    }
    children[count++]=child;
  }
  closefd(fds[1]);closefd(fds[0]);CHECK(count>0);
  for(int i=0;i<count;i++){CHECK(wait_event(children[i],0)==0);CHECK(call(260,children[i],0,1,0,0,0)==-10);}
  return count;
}
static word duration_ms(int mode)
{return mode==ABORT_TIME100||mode==PUBLIC_TIME100?100:
        mode==ABORT_TIME200||mode==STOP_TIME200||mode==PUBLIC_TIME200||
        mode==ABORT_REQUEUE_TIME200||mode==STOP_REQUEUE_TIME200?200:2000;}
static int is_timeout(int mode)
{return mode==ABORT_TIME100||mode==ABORT_TIME200||mode==STOP_TIME200||mode==PUBLIC_TIME100||
        mode==PUBLIC_TIME200||mode==ABORT_REQUEUE_TIME200||mode==STOP_REQUEUE_TIME200;}
static void waiter(word argument)
{
  struct control *c=((struct job *)argument)->c;
  while(!__atomic_load_n(&c->arm,__ATOMIC_ACQUIRE))yield();
  CHECK(tid()==(long)c->waiter_tid&&pid()==(long)c->group);
  struct{long sec,nsec;}timeout={duration_ms(c->scenario)/1000,(duration_ms(c->scenario)%1000)*NS};
  c->wait_start=now();
  long result=call(98,(word)&c->word,0,0,is_commit(c->scenario)?0:(word)&timeout,0,0);
  c->wait_end=now();c->waiter_result=(word)result;
  __atomic_store_n(&c->waiter_done,1,__ATOMIC_RELEASE);
  while(!__atomic_load_n(&c->release,__ATOMIC_ACQUIRE))yield();
  task_exit(0);
}
static void executor(word argument)
{
  struct control *c=((struct job *)argument)->c;
  while(!__atomic_load_n(&c->go,__ATOMIC_ACQUIRE))yield();
  CHECK(pid()==(long)c->group&&tid()==(long)c->exec_tid&&ppid()==(long)c->parent);
  char group[24],parent[24],old_tid[24],waiter_tid[24];
  decimal(group,c->group);decimal(parent,c->parent);decimal(old_tid,c->exec_tid);decimal(waiter_tid,c->waiter_tid);
  const char *argv[]={self,"after",group,parent,old_tid,waiter_tid,0};
  long result=call(221,(word)self,(word)argv,0,(word)c,0,0);
  CHECK(is_exec(c->scenario)&&!is_commit(c->scenario)&&result==-5);
  CHECK(pid()==(long)c->group&&tid()==(long)c->exec_tid&&ppid()==(long)c->parent);
  c->exec_result=(word)result;__atomic_store_n(&c->exec_done,1,__ATOMIC_RELEASE);
  while(!__atomic_load_n(&c->release,__ATOMIC_ACQUIRE))yield();
  task_exit(0);
}
static long start(struct control *c,void (*entry)(word),word ptid,word ctid)
{
  word area=map(3);struct job *job=(void *)area;job->c=c;job->entry=entry;
  word *frame=(void *)(area+3*PAGE-16);frame[0]=(word)entry;frame[1]=(word)job;
  word flags=VM|FS|FILES|SIGHAND|THREAD|PARENT_TID|CHILD_TID|CLEAR_TID;
#if defined(__loongarch__)
  return matrix_clone(flags,(word)frame,ptid,ctid,0);
#else
  return matrix_clone(flags,(word)frame,ptid,0,ctid);
#endif
}
static void child_driver(struct control *c)
{
  c->group=pid();c->leader_clear=0x1122334400000000UL|(unsigned)tid();
  CHECK(call(96,(word)&c->leader_clear,0,0,0,0,0)==tid());
  c->waiter_clear=0x5566778800000000UL;
  long w=start(c,waiter,(word)&c->waiter_tid,(word)&c->waiter_clear);CHECK(w>0&&c->waiter_tid==(unsigned)w);
  if(is_exec(c->scenario)){
    c->exec_clear=0x99aabbcc00000000UL;
    long e=start(c,executor,(word)&c->exec_tid,(word)&c->exec_clear);CHECK(e>0&&c->exec_tid==(unsigned)e);
  }
  __atomic_store_n(&c->ready,1,__ATOMIC_RELEASE);
  while(!__atomic_load_n(&c->release,__ATOMIC_ACQUIRE))yield();
  task_exit(0);
}
static long wake_at(struct control *c,int target)
{
  CHECK(c->word==0&&c->guard==0x13579bdf2468ace0UL&&c->target_word==TARGET_WORD);
  return call(98,target?(word)&c->target_word:(word)&c->word,1,1,0,0,0);
}
static long wake(struct control *c){return wake_at(c,0);}
static void requeue(struct control *c)
{
  CHECK(c->enrolled==1&&c->original_node&&c->waiter_done==0&&c->word==0&&c->target_word==TARGET_WORD);
  // The observer and child have different mm objects but share this inode.
  // a3 is the integer requeue count, never a user timespec pointer.
  CHECK(call(98,(word)&c->word,3,0,1,(word)&c->target_word,0x98765432)==1);
  CHECK(wake(c)==0&&c->waiter_done==0);
  print("FX8-REQUEUE moved=1 source_wake=0 target_unchanged=1\n");
}
static void hold_deadline(struct control *c)
{
  CHECK(c->wait_start&&c->waiter_done==0);
  word until=c->wait_start+(duration_ms(c->scenario)+150)*NS;
  while(now()<until)yield();
  CHECK(c->waiter_done==0&&wake(c)==0);
  if(is_requeue(c->scenario))CHECK(wake_at(c,1)==0);
}
static void report_pair(const char *label,word a,word b)
{print(label);number(a);print("/");number(b);}
static void matrix(int scenario)
{
  int capacity_before=slot_capacity();
  // Reuse a real root directory slot before the disk baseline is sampled.
  long warm=call(56,-100,(word)"/futex_ctl",0x800c2,0600,0,0);CHECK(warm>=0);closefd(warm);
  CHECK(call(35,-100,(word)"/futex_ctl",0,0,0,0)==0);
  struct space space_before=disk_space();
  long fd=call(56,-100,(word)"/futex_ctl",0x800c2,0600,0,0);CHECK(fd>=0);
  static char zero[PAGE];CHECK(call(64,fd,(word)zero,PAGE,0,0,0)==PAGE);
  word address=call(222,0,PAGE,3,1,fd,0);CHECK(address<(word)-4095);
  struct control *c=(void *)address;memset(c,0,sizeof(*c));c->magic=MAGIC;c->scenario=scenario;c->parent=pid();
  c->guard=0x13579bdf2468ace0UL;c->target_word=TARGET_WORD;
  word free_before=meminfo("MemFree:"),cache_before=meminfo("Cached:");
  long child=call(220,17,0,0,0,0,0);CHECK(child>=0);
  if(!child)child_driver(c);
  wait_value(c,&c->ready,1,child);CHECK(c->group==(word)child&&c->waiter_tid!=(word)child);
  word resume=0;
  if(is_exec(scenario)){
    CHECK(c->exec_tid!=(word)child&&c->exec_tid!=c->waiter_tid);
    c->go=1;wait_value(c,&c->reached,1,child);
    CHECK(c->enrolled==1&&c->parked==1&&c->waiter_done==0);
    if(is_requeue(scenario))requeue(c);
    if(scenario==ABORT_WAKE||scenario==ABORT_REQUEUE_WAKE)
      CHECK(wake_at(c,is_requeue(scenario))==1&&c->waiter_done==0);
    else if(is_timeout(scenario))hold_deadline(c);
    resume=now();c->ack=1;
    if(is_commit(scenario)){
      wait_value(c,&c->reached_commit,2,child);
      CHECK(c->waiter_done==0&&wake(c)==0);
      if(is_requeue(scenario))CHECK(wake_at(c,1)==0);
      CHECK(call(130,c->waiter_tid,0,0,0,0,0)==-3);
      CHECK((unsigned)c->leader_clear==0&&(unsigned)c->waiter_clear==0);
      // The executor is now the final live task in the old mm. Its own
      // clear-child word is intentionally not stored under this contract.
      CHECK(c->exec_clear==(0x99aabbcc00000000UL|(unsigned)c->exec_tid));
      c->ack_commit=1;
    }else{
      wait_value(c,&c->exec_done,1,child);CHECK((long)c->exec_result==-5&&c->fault_hit==1);
      wait_value(c,&c->waiter_done,1,child);
      CHECK(c->leader_clear==(0x1122334400000000UL|(unsigned)child));
      CHECK(c->waiter_clear==(0x5566778800000000UL|(unsigned)c->waiter_tid));
      CHECK(c->exec_clear==(0x99aabbcc00000000UL|(unsigned)c->exec_tid));
    }
  }else if(is_stop(scenario)){
    c->arm=1;wait_value(c,&c->enrolled,1,child);
    CHECK(call(129,child,19,0,0,0,0)==0&&wait_event(child,2)==((19<<8)|0x7f));
    CHECK(c->waiter_done==0);
    if(is_requeue(scenario))requeue(c);
    if(scenario==STOP_WAKE||scenario==STOP_REQUEUE_WAKE)
      CHECK(wake_at(c,is_requeue(scenario))==1&&c->waiter_done==0);
    else hold_deadline(c);
    resume=now();CHECK(call(129,child,18,0,0,0,0)==0&&wait_event(child,8)==0xffff);
    wait_value(c,&c->waiter_done,1,child);
  }else{
    c->arm=1;
    if(scenario==PUBLIC_WAKE){
      word limit=now()+5000*NS;long n;
      do{n=wake(c);CHECK(n==0||n==1);CHECK(now()<limit);if(!n)yield();}while(!n);
    }
    wait_value(c,&c->waiter_done,1,child);
  }
  word elapsed=0,latency=0;long result=0;
  if(!is_commit(scenario)){
    result=(long)c->waiter_result;elapsed=c->wait_end-c->wait_start;
    CHECK(c->waiter_done==1&&result==(is_timeout(scenario)?-110:0));
    if(is_timeout(scenario)){
      CHECK(elapsed>=duration_ms(scenario)*NS);
      if(resume){CHECK(c->wait_end>=resume);latency=c->wait_end-resume;CHECK(latency<duration_ms(scenario)*NS);}
    }
    CHECK(call(260,child,0,3,0,0,0)==0);c->release=1;
  }
  CHECK(wait_event(child,2)==0&&call(260,child,0,1,0,0,0)==-10);
  CHECK(call(130,c->waiter_tid,0,0,0,0,0)==-3);
  if(is_exec(scenario))CHECK(call(130,c->exec_tid,0,0,0,0,0)==-3);
  CHECK(c->word==0&&c->target_word==TARGET_WORD&&c->guard==0x13579bdf2468ace0UL);
  CHECK((c->leader_clear>>32)==0x11223344UL&&(c->waiter_clear>>32)==0x55667788UL);
  if(is_exec(scenario))CHECK((c->exec_clear>>32)==0x99aabbccUL);
  word free_after=meminfo("MemFree:"),cache_after=meminfo("Cached:");
  CHECK(free_before==free_after&&cache_before==cache_after);
  CHECK(call(215,address,PAGE,0,0,0,0)==0);closefd(fd);
  CHECK(call(35,-100,(word)"/futex_ctl",0,0,0,0)==0);
  struct space space_after=disk_space();int capacity_after=slot_capacity();
  CHECK(space_before.bfree==space_after.bfree&&space_before.ffree==space_after.ffree&&capacity_before==capacity_after);
  print("FX8-USER mode=");number(scenario);print(" result=");signed_number(result);
  print(" elapsed_ns=");number(elapsed);print(" resume_ns=");number(latency);print("\n");
  print("FX8-RES");report_pair(" free=",free_before,free_after);report_pair(" cache=",cache_before,cache_after);
  report_pair(" slots=",capacity_before,capacity_after);report_pair(" bfree=",space_before.bfree,space_after.bfree);
  report_pair(" ifree=",space_before.ffree,space_after.ffree);print("\n");
  print("linux_futexex: PASS scenario=");number(scenario);print("\n");
}
void __attribute__((noreturn)) matrix_entry(word *stack)
{
  const char **argv=(void *)(stack+1);
  if(stack[0]==6&&same(argv[1],"after")){
    CHECK(pid()==(long)parse(argv[2])&&tid()==pid()&&ppid()==(long)parse(argv[3]));
    CHECK(call(130,parse(argv[4]),0,0,0,0,0)==-3&&call(130,parse(argv[5]),0,0,0,0,0)==-3);
    finish(0);
  }
  CHECK(stack[0]==2);word n=0;if(argv[0][0]!='/')self[n++]='/';
  for(word i=0;;i++){CHECK(n<sizeof(self));self[n++]=argv[0][i];if(!argv[0][i])break;}
  int scenario=same(argv[1],"abort-wake")?ABORT_WAKE:same(argv[1],"abort-time100")?ABORT_TIME100:
    same(argv[1],"abort-time200")?ABORT_TIME200:same(argv[1],"commit")?COMMIT:
    same(argv[1],"stop-wake")?STOP_WAKE:same(argv[1],"stop-time200")?STOP_TIME200:
    same(argv[1],"public-wake")?PUBLIC_WAKE:same(argv[1],"public-time100")?PUBLIC_TIME100:
    same(argv[1],"public-time200")?PUBLIC_TIME200:
    same(argv[1],"abort-requeue-wake")?ABORT_REQUEUE_WAKE:
    same(argv[1],"abort-requeue-time200")?ABORT_REQUEUE_TIME200:
    same(argv[1],"commit-requeue")?COMMIT_REQUEUE:
    same(argv[1],"stop-requeue-wake")?STOP_REQUEUE_WAKE:
    same(argv[1],"stop-requeue-time200")?STOP_REQUEUE_TIME200:0;
  CHECK(scenario);matrix(scenario);finish(0);
}
