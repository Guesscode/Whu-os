// Linux clone/TID, shared-context lifetime and real ppoll readiness, without libc.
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
#define CLONE_THREAD (1UL << 16)
#define CLONE_SYSVSEM (1UL << 18)
#define CLONE_SETTLS (1UL << 19)
#define CLONE_PARENT_SETTID (1UL << 20)
#define CLONE_DETACHED (1UL << 22)
#define WAIT_WCLONE 0x80000000UL
#define WAIT_WALL 0x40000000UL

#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0, $sp\n b task_entry\n");
__asm__(".global task_clone_start\ntask_clone_start:\n"
        " move $a2, $zero\n move $a3, $zero\n move $a4, $zero\n"
        " li.d $a7, 220\n syscall 0\n bnez $a0, 1f\n"
        " ld.d $t0, $sp, 0\n ld.d $a0, $sp, 8\n addi.d $sp, $sp, 16\n"
        " jirl $ra, $t0, 0\n li.d $a0, 125\n li.d $a7, 94\n syscall 0\n"
        "2: b 2b\n1: jirl $zero, $ra, 0\n");
__asm__(".global task_clone_tid_start\ntask_clone_tid_start:\n"
        " move $a3, $a2\n move $a2, $zero\n move $a4, $zero\n"
        " li.d $a7, 220\n syscall 0\n bnez $a0, 1f\n"
        " ld.d $t0, $sp, 0\n ld.d $a0, $sp, 8\n addi.d $sp, $sp, 16\n"
        " jirl $ra, $t0, 0\n li.d $a0, 125\n li.d $a7, 94\n syscall 0\n"
        "2: b 2b\n1: jirl $zero, $ra, 0\n");
#else
__asm__(".global _start\n_start:\n .option push\n .option norelax\n"
        " lla gp, __global_pointer$\n .option pop\n mv a0, sp\n tail task_entry\n");
__asm__(".global task_clone_start\ntask_clone_start:\n"
        " li a2, 0\n li a3, 0\n li a4, 0\n li a7, 220\n ecall\n"
        " bnez a0, 1f\n ld t0, 0(sp)\n ld a0, 8(sp)\n addi sp, sp, 16\n"
        " jalr t0\n li a0, 125\n li a7, 94\n ecall\n"
        "2: j 2b\n1: ret\n");
__asm__(".global task_clone_tid_start\ntask_clone_tid_start:\n"
        " mv a4, a2\n li a2, 0\n li a3, 0\n li a7, 220\n ecall\n"
        " bnez a0, 1f\n ld t0, 0(sp)\n ld a0, 8(sp)\n addi sp, sp, 16\n"
        " jalr t0\n li a0, 125\n li a7, 94\n ecall\n"
        "2: j 2b\n1: ret\n");
#endif

// Only the parent returns through its old C frame. The child starts a fresh
// function on the new stack; it never restores parent-frame locals after clone.
long task_clone_start(word flags, word stack);
long task_clone_tid_start(word flags, word stack, word child_tid);
static void close_file(int fd);
static long start_worker(word flags, word stack, void (*entry)(word), word argument)
{
  word *frame=(word *)(stack-2*sizeof(word));
  frame[0]=(word)entry;frame[1]=argument;
  return task_clone_start(flags,(word)frame);
}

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
static long tid(void)
{ return call(178,0,0,0,0,0,0); }
static long ppid(void)
{ return call(173,0,0,0,0,0,0); }
static word now(void);
static void check_identity(long expected, long parent)
{ CHECK(expected>0 && parent>0 && pid()==expected && tid()==expected && ppid()==parent); }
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
static long clone_parent_tid(word flags, word stack, word ptid,
                             word ctid, word tls)
{
  // CLONE_PARENT_SETTID is in a2 on both raw Linux clone ABIs; the final
  // child_tid and TLS arguments are reversed on LoongArch.
#if defined(__loongarch__)
  return call(220,flags,stack,ptid,ctid,tls,0);
#else
  return call(220,flags,stack,ptid,tls,ctid,0);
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

struct clone_pressure_state { volatile int release, done[64]; };
struct clone_pressure_job { struct clone_pressure_state *state; int slot; };

static void clone_pressure_worker(word argument)
{
  struct clone_pressure_job *job=(void *)argument;
  while(!job->state->release)CHECK(call(124,0,0,0,0,0,0)==0);
  job->state->done[job->slot]=1;
  quit(0);
}

static void clone_resource_pressure_tests(void)
{
  word area=map_pages(66);
  struct clone_pressure_state *state=(void *)area;
  struct clone_pressure_job *jobs=(void *)(area+sizeof(*state));
  long children[64];int count=0,failure=0;
  state->release=0;
  for(int i=0;i<64;i++) {
    state->done[i]=0;jobs[i]=(struct clone_pressure_job){state,i};
    word stack=area+(word)(i+2)*PAGE;
    long child=start_worker(17|CLONE_VM,stack,clone_pressure_worker,(word)&jobs[i]);
    if(child<0){failure=child;break;}
    CHECK(child>0);children[count++]=child;
  }
  CHECK(count>=48 && count<64 && failure==-11); // Process slots fail with EAGAIN.
  state->release=1;
  for(int i=0;i<count;i++){wait_child(children[i]);CHECK(state->done[i]==1);}
  unmap_pages(area,66);
  // Use a separate address space here: clone with CLONE_VM and a zero stack
  // would let this short-lived child overwrite the parent's C call frame.
  long recovered=clone_tid(17,~0UL);CHECK(recovered>=0);
  if(!recovered)quit(0);
  wait_child(recovered);
}

static void clone_mmap_oom_tests(void)
{
#if defined(__loongarch__)
  const word chunk_pages=1536; // Keep total pressure below the 32 VMA slots.
#else
  const word chunk_pages=768;
#endif
  const word chunk_bytes=chunk_pages*PAGE;
  const char *path="/linux_task_clone_oom_file";
  long fd=call(56,(word)-100,(word)path,0x242,0600,0,0);CHECK(fd>=0);
  char marker='F';CHECK(call(64,fd,(word)&marker,1,0,0,0)==1);
  word file_mapping=call(222,0,PAGE,1,2,fd,0);CHECK(file_mapping<(word)-4095);
  CHECK(*(volatile char *)file_mapping=='F');close_file(fd);
  word regions[32];int count=0;
  for(;count<32;count++) {
    word address=call(222,0,chunk_bytes,3,0x22,~0UL,0);
    if(address>(word)-4096)break;
    regions[count]=address;
  }
  CHECK(count>=4);
  // Free one chunk so allocproc can finish. Cloning the remaining mappings
  // must then fail after partially copying the large anonymous VMA.
  CHECK(call(215,regions[count-1],chunk_bytes,0,0,0,0)==0);count--;
  volatile unsigned char *first=(void *)regions[0];*first=0x5a;
  CHECK(clone_tid(17,~0UL)==-12);
  CHECK(*first==0x5a);*first=0xa5;CHECK(*first==0xa5);
  CHECK(*(volatile char *)file_mapping=='F');
  for(int i=0;i<count;i++)CHECK(call(215,regions[i],chunk_bytes,0,0,0,0)==0);
  unmap_pages(file_mapping,1);
  fd=call(56,(word)-100,(word)path,2,0,0,0);CHECK(fd>=0);
  CHECK(call(46,fd,0,0,0,0,0)==0);close_file(fd);
  CHECK(call(35,(word)-100,(word)path,0,0,0,0)==0);
  long recovered=clone_tid(17,~0UL);CHECK(recovered>=0);
  if(!recovered)quit(0);
  wait_child(recovered);
}

static void tid_tests(void)
{
  long parent=pid();CHECK(parent>0 && call(178,0,0,0,0,0,0)==parent);
  volatile unsigned int marker=0xa1b2c3d4;
  CHECK(call(96,(word)&marker,0,0,0,0,0)==parent && marker==0xa1b2c3d4);
  CHECK(call(96,0,0,0,0,0,0)==parent && marker==0xa1b2c3d4);
  CHECK(call(96,~0UL,0,0,0,0,0)==parent && marker==0xa1b2c3d4);
  CHECK(clone_tid(17|CLONE_SIGHAND,0)==-22); // Requires CLONE_VM.
  CHECK(clone_tid(17|(1UL<<40),0)==-22);

  volatile struct { unsigned int before, tid, after; } parent_guard =
    {0x13579bdf,0xaabbccdd,0x2468ace0};
  volatile struct { unsigned int before, tid, after; } child_guard =
    {0x11223344,0x55667788,0x99aabbcc};
  long parent_tid_child=clone_parent_tid(17|CLONE_PARENT_SETTID|CHILD_SETTID|
      CHILD_CLEARTID,0,(word)&parent_guard.tid,(word)&child_guard.tid,~0UL);
  if(!parent_tid_child) {
    long own=pid();
    CHECK(child_guard.tid==(unsigned int)own &&
          child_guard.before==0x11223344 && child_guard.after==0x99aabbcc);
    quit(0);
  }
  CHECK(parent_tid_child>0 && parent_guard.tid==(unsigned int)parent_tid_child &&
        parent_guard.before==0x13579bdf && parent_guard.after==0x2468ace0 &&
        child_guard.tid==0x55667788);
  wait_child(parent_tid_child);
  parent_guard.tid=0xdeadbeef;
  long bad_parent_tid=clone_parent_tid(17|CLONE_PARENT_SETTID,0,~0UL,~0UL,~0UL);
  if(!bad_parent_tid)quit(0);
  CHECK(bad_parent_tid>0 && parent_guard.tid==0xdeadbeef);
  wait_child(bad_parent_tid);

  CHECK(clone_tid(10,~0UL)==-22); // Non-SIGCHLD signals await full wait semantics.
  long quiet_child=clone_tid(0,~0UL);CHECK(quiet_child>=0);
  if(!quiet_child)quit(0);
  int quiet_status=-1;
  CHECK(call(260,quiet_child,(word)&quiet_status,0,0,0,0)==-10);
  CHECK(call(260,quiet_child,(word)&quiet_status,WAIT_WCLONE,0,0,0)==quiet_child &&
        quiet_status==0);
  quiet_child=clone_tid(0,~0UL);CHECK(quiet_child>=0);
  if(!quiet_child)quit(0);
  quiet_status=-1;
  CHECK(call(260,quiet_child,(word)&quiet_status,WAIT_WALL,0,0,0)==quiet_child &&
        quiet_status==0);

  long exit_child=clone_tid(17,~0UL);CHECK(exit_child>=0);
  if(!exit_child){call(93,37,0,0,0,0,0);CHECK(0);}
  int exit_status=-1;
  CHECK(call(260,exit_child,(word)&exit_status,0,0,0,0)==exit_child &&
        exit_status==(37<<8));
  exit_child=clone_tid(17,~0UL);CHECK(exit_child>=0);
  if(!exit_child){call(94,41,0,0,0,0,0);CHECK(0);}
  exit_status=-1;
  CHECK(call(260,exit_child,(word)&exit_status,0,0,0,0)==exit_child &&
        exit_status==(41<<8));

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
  clone_resource_pressure_tests();
  clone_mmap_oom_tests();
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

static void bad_parent_pointer(word address)
{
  long child=clone_parent_tid(17|CLONE_PARENT_SETTID,0,address,~0UL,~0UL);
  CHECK(child>=0);
  if(!child)quit(0);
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
  bad_parent_pointer(0);bad_parent_pointer(1);bad_parent_pointer(~0UL);
  bad_parent_pointer(base+PAGE+32); // The destination page is read-only.
  CHECK(read_bytes(base+PAGE+32,4)==0x5a5a5a5a);
  CHECK(protect(base+2*PAGE,PAGE,0)==0);
  bad_parent_pointer(base+2*PAGE-2); // Copy crosses into PROT_NONE.
  CHECK(protect(base+2*PAGE,PAGE,3)==0);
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
  // These independent-mm observations do not inspect the internal clear_child_tid
  // record, its exec reset, or an exit-time futex wakeup.
}

static void make_pipe(int ends[2])
{ CHECK(call(59,(word)ends,0,0,0,0,0)==0); }
static void close_file(int fd)
{ CHECK(call(57,fd,0,0,0,0,0)==0); }
struct thread_group_job {
  int gate_fd, ready_fd, exit_status;
  volatile int ready, clear_tid;
  volatile long tid;
};
struct thread_wait_job {
  volatile int done, clear_tid;
  long child, result;
  int status;
};
struct futex_wait_job {
  volatile unsigned int word;
  volatile int ready, result, clear_tid, release_exit;
  word operation, expected, mask;
};
static void thread_group_worker(word argument)
{
  struct thread_group_job *job=(void *)argument;
  job->tid=tid();
  job->ready=1;
  if(job->ready_fd>=0) {
    char ready='r';
    CHECK(call(64,job->ready_fd,(word)&ready,1,0,0,0)==1);
  }
  char token;
  long n=call(63,job->gate_fd,(word)&token,1,0,0,0);
  if(n==1)CHECK(token=='x');
  call(93,job->exit_status,0,0,0,0,0);
  for(;;){}
}
static void thread_wait_worker(word argument)
{
  struct thread_wait_job *job=(void *)argument;
  long child=clone_tid(17,~0UL);
  CHECK(child>=0);
  if(!child){call(93,37,0,0,0,0,0);for(;;){}}
  int status=-1;
  long result=call(260,child,(word)&status,0,0,0,0);
  job->child=child;job->result=result;job->status=status;job->done=1;
  call(93,0,0,0,0,0,0);for(;;){}
}
static void futex_wait_worker(word argument)
{
  struct futex_wait_job *job=(void *)argument;
  job->ready=1;
  job->result=call(98,(word)&job->word,job->operation,job->expected,
                   0,0,job->mask);
  while(!job->release_exit)call(124,0,0,0,0,0,0);
  call(93,0,0,0,0,0,0);for(;;){}
}
struct thread_exec_job {
  int gate_fd, ready_fd;
  long process_id, parent_id;
  const char *self;
  volatile int ready;
  volatile long tid;
};
static void thread_exec_worker(word argument)
{
  struct thread_exec_job *job=(void *)argument;
  job->ready=1;
  if(job->ready_fd>=0) {
    char started='r';
    CHECK(call(64,job->ready_fd,(word)&started,1,0,0,0)==1);
  }
  char token;
  CHECK(call(63,job->gate_fd,(word)&token,1,0,0,0)==1 && token=='x');
  char process[24],parent[24];
  number(process,(word)job->process_id);number(parent,(word)job->parent_id);
  char *args[]={(char *)job->self,"thread-after-exec",process,parent,0};
  call(221,(word)job->self,(word)args,0,0,0,0);
  CHECK(0);
}
static long start_thread_worker(word flags, word stack, struct thread_group_job *job)
{
  word *frame=(word *)(stack-2*sizeof(word));
  frame[0]=(word)thread_group_worker;frame[1]=(word)job;
  return task_clone_tid_start(flags,(word)frame,(word)&job->clear_tid);
}
static long start_thread_exec_worker(word flags, word stack,
                                     struct thread_exec_job *job)
{
  word *frame=(word *)(stack-2*sizeof(word));
  frame[0]=(word)thread_exec_worker;frame[1]=(word)job;
  return task_clone_tid_start(flags,(word)frame,(word)&job->tid);
}
static long start_thread_wait_worker(word flags, word stack,
                                     struct thread_wait_job *job)
{
  word *frame=(word *)(stack-2*sizeof(word));
  frame[0]=(word)thread_wait_worker;frame[1]=(word)job;
  return task_clone_tid_start(flags,(word)frame,(word)&job->clear_tid);
}
static long start_futex_wait_worker(word flags, word stack,
                                    struct futex_wait_job *job)
{
  word *frame=(word *)(stack-2*sizeof(word));
  frame[0]=(word)futex_wait_worker;frame[1]=(word)job;
  return task_clone_tid_start(flags,(word)frame,(word)&job->clear_tid);
}
static void thread_group_tests(const char *self)
{
  const word thread_flags=CLONE_VM|CLONE_FS|CLONE_FILES|CLONE_SIGHAND|
                          CLONE_THREAD|CHILD_SETTID|CHILD_CLEARTID;
  long owner=pid(), owner_tid=tid(), parent=ppid();
  word wait_area=map_pages(2);
  struct thread_wait_job wait_job={0,1,0,0,-1};
  long waiter=start_thread_wait_worker(thread_flags,wait_area+2*PAGE,&wait_job);
  CHECK(waiter>0);
  while(!wait_job.done)CHECK(call(124,0,0,0,0,0,0)==0);
  CHECK(wait_job.child>0 && wait_job.result==wait_job.child &&
        wait_job.status==(37<<8));
  while(wait_job.clear_tid)CHECK(call(124,0,0,0,0,0,0)==0);
  unmap_pages(wait_area,2);

  word futex_area=map_pages(2);
  struct futex_wait_job futex_job={.word=7,.ready=0,.result=-999,.clear_tid=0,
                                  .release_exit=0,.operation=128,
                                  .expected=7,.mask=~0UL};
  long futex_tid=start_futex_wait_worker(thread_flags,futex_area+2*PAGE,&futex_job);
  CHECK(futex_tid>0);
  while(!futex_job.ready)CHECK(call(124,0,0,0,0,0,0)==0);
  // The shared-mm ticket makes the worker either enrolled and asleep here or
  // still ahead of the parent's next turn; the value check closes that race.
  futex_job.word=8;
  CHECK(call(98,(word)&futex_job.word,129,1,0,0,0)==1);
  while(futex_job.result==-999)CHECK(call(124,0,0,0,0,0,0)==0);
  CHECK(futex_job.result==0);
  CHECK(futex_job.clear_tid==futex_tid);
  // Exit clears child_tid and performs a shared-key futex wake before the
  // waiter is allowed to observe the now-zero slot.
  futex_job.release_exit=1;
  CHECK(call(98,(word)&futex_job.clear_tid,0,futex_tid,0,0,0)==0);
  CHECK(futex_job.clear_tid==0);
  CHECK(call(98,(word)&futex_job.word,128,7,0,0,0)==-11);
  struct timespec64 timeout={0,20000000};
  word start=now();
  CHECK(call(98,(word)&futex_job.word,128,8,(word)&timeout,0,0)==-110);
  CHECK(now()-start>=10000000UL && now()-start<1000000000UL);
  CHECK(call(98,(word)&futex_job.word+1,128,8,0,0,0)==-14);
  CHECK(call(98,(word)&futex_job.word,1,1,0,0,0)==0);

  futex_job.word=17;futex_job.ready=0;futex_job.result=-999;
  futex_job.clear_tid=0;futex_job.release_exit=0;
  futex_job.operation=393; // WAIT_BITSET | PRIVATE | CLOCK_REALTIME, NULL timeout.
  futex_job.expected=17;futex_job.mask=4;
  futex_tid=start_futex_wait_worker(thread_flags,futex_area+2*PAGE,&futex_job);
  CHECK(futex_tid>0);
  while(!futex_job.ready)CHECK(call(124,0,0,0,0,0,0)==0);
  futex_job.word=18;
  CHECK(call(98,(word)&futex_job.word,138,1,0,0,2)==0); // Nonmatching bitset.
  CHECK(call(98,(word)&futex_job.word,138,1,0,0,4)==1);
  while(futex_job.result==-999)CHECK(call(124,0,0,0,0,0,0)==0);
  CHECK(futex_job.result==0 && futex_job.clear_tid==futex_tid);
  futex_job.release_exit=1;
  CHECK(call(98,(word)&futex_job.clear_tid,0,futex_tid,0,0,0)==0);
  CHECK(futex_job.clear_tid==0);
  word absolute=now()+20000000UL;
  timeout=(struct timespec64){absolute/1000000000UL,absolute%1000000000UL};
  start=now();
  CHECK(call(98,(word)&futex_job.word,137,18,(word)&timeout,0,4)==-110);
  CHECK(now()-start>=10000000UL && now()-start<1000000000UL);
  CHECK(call(113,0,(word)&timeout,0,0,0,0)==0);
  timeout.sec+=1;
  start=now();
  CHECK(call(98,(word)&futex_job.word,393,18,(word)&timeout,0,4)==-110);
  CHECK(now()-start>=900000000UL && now()-start<2000000000UL);
  timeout=(struct timespec64){0,1000000000L};
  CHECK(call(98,(word)&futex_job.word,128,18,(word)&timeout,0,0)==-22);
  CHECK(call(98,(word)&futex_job.word,128,18,1,0,0)==-14);
  CHECK(call(98,(word)&futex_job.word,137,18,0,0,0)==-22);
  unmap_pages(futex_area,2);

  int gate[2];make_pipe(gate);
  word area=map_pages(2);
  struct thread_group_job job={gate[0],-1,23,0,0,0};
  long tid_value=start_thread_worker(thread_flags|10,area+2*PAGE,&job);
  if(tid_value<=0) {
    char digits[24];number(digits,(word)(-tid_value));
    print("linux_task: thread clone errno=");print(digits);print("\n");quit(1);
  }
  CHECK(tid_value>0 && tid_value!=owner);
  while(!job.ready)CHECK(call(124,0,0,0,0,0,0)==0);
  CHECK(job.tid==tid_value && pid()==owner && tid()==owner_tid && ppid()==parent);
  CHECK(call(260,tid_value,0,1,0,0,0)==-10); // Threads are not wait4 children.
  char *unavailable_argv[]={"/no-such-thread-exec",0};
  CHECK(call(221,(word)unavailable_argv[0],(word)unavailable_argv,0,0,0,0)==-2);
  CHECK(call(221,(word)self,~0UL,0,0,0,0)==-14);
  CHECK(pid()==owner && tid()==owner_tid && job.tid==tid_value);
  char token='x';CHECK(call(64,gate[1],(word)&token,1,0,0,0)==1);
  while(job.clear_tid)CHECK(call(124,0,0,0,0,0,0)==0);
  CHECK(job.clear_tid==0 && pid()==owner && tid()==owner_tid);
  CHECK(call(260,tid_value,0,1,0,0,0)==-10);
  close_file(gate[0]);close_file(gate[1]);unmap_pages(area,2);

  // The process event waits for the last member and reports its exit status,
  // even when the leader exits first.
  int block[2], ready[2];make_pipe(block);make_pipe(ready);
  long child=clone_tid(17,~0UL);CHECK(child>=0);
  if(!child) {
    word child_area=map_pages(2);
    struct thread_group_job child_job={block[0],ready[1],47,0,0,0};
    long worker=start_thread_worker(thread_flags,child_area+2*PAGE,&child_job);
    CHECK(worker>0);
    while(!child_job.ready)CHECK(call(124,0,0,0,0,0,0)==0);
    call(93,31,0,0,0,0,0);
    CHECK(0);
  }
  close_file(block[0]);close_file(ready[1]);
  char ready_byte=0;CHECK(call(63,ready[0],(word)&ready_byte,1,0,0,0)==1 && ready_byte=='r');
  struct timespec64 grace={0,100000000};
  CHECK(call(101,(word)&grace,0,0,0,0,0)==0);
  int status=-1;
  CHECK(call(260,child,(word)&status,1,0,0,0)==0); // WNOHANG while peer remains.
  token='x';CHECK(call(64,block[1],(word)&token,1,0,0,0)==1);
  CHECK(call(260,child,(word)&status,0,0,0,0)==child && status==(47<<8));
  close_file(block[1]);close_file(ready[0]);

  // A process-directed fatal signal must reach the group and wake a member
  // blocked in the kernel, then publish one process exit event.
  int held[2];make_pipe(held);
  child=clone_tid(17,~0UL);CHECK(child>=0);
  if(!child) {
    word child_area=map_pages(2);
    struct thread_group_job child_job={held[0],-1,47,0,0,0};
    long worker=start_thread_worker(thread_flags,child_area+2*PAGE,&child_job);
    CHECK(worker>0);
    while(!child_job.ready)CHECK(call(124,0,0,0,0,0,0)==0);
    for(;;)CHECK(call(124,0,0,0,0,0,0)==0);
  }
  // Wait until the peer has entered its blocking read before signaling.
  grace=(struct timespec64){0,100000000};
  CHECK(call(101,(word)&grace,0,0,0,0,0)==0);
  CHECK(call(129,child,15,0,0,0,0)==0); // kill(tgid, SIGTERM)
  int group_status=-1;
  CHECK(call(260,child,(word)&group_status,0,0,0,0)==child &&
        group_status==15); // Linux wait status reports the terminating signal.
  close_file(held[0]);close_file(held[1]);

  int stopped_pipe[2], started_pipe[2];
  make_pipe(stopped_pipe);make_pipe(started_pipe);
  child=clone_tid(17,~0UL);CHECK(child>=0);
  if(!child) {
    word child_area=map_pages(2);
    struct thread_group_job stop_job={stopped_pipe[0],started_pipe[1],47,0,0,0};
    CHECK(start_thread_worker(thread_flags,child_area+2*PAGE,&stop_job)>0);
    while(!stop_job.ready)CHECK(call(124,0,0,0,0,0,0)==0);
    for(;;)CHECK(call(124,0,0,0,0,0,0)==0);
  }
  close_file(stopped_pipe[0]);close_file(started_pipe[1]);
  ready_byte=0;
  CHECK(call(63,started_pipe[0],(word)&ready_byte,1,0,0,0)==1 && ready_byte=='r');
  grace=(struct timespec64){0,100000000};
  CHECK(call(101,(word)&grace,0,0,0,0,0)==0);
  CHECK(call(129,child,19,0,0,0,0)==0); // SIGSTOP is group-wide.
  group_status=-1;
  CHECK(call(260,child,(word)&group_status,2,0,0,0)==child &&
        group_status==((19<<8)|0x7f));
  CHECK(call(129,child,18,0,0,0,0)==0);
  CHECK(call(260,child,(word)&group_status,8,0,0,0)==child &&
        group_status==0xffff);
  CHECK(call(129,child,9,0,0,0,0)==0);
  CHECK(call(260,child,(word)&group_status,0,0,0,0)==child &&
        group_status==9);
  close_file(started_pipe[0]);close_file(stopped_pipe[1]);

  int pending_gate[2], pending_ready[2], control[2];
  make_pipe(pending_gate);make_pipe(pending_ready);make_pipe(control);
  child=clone_tid(17,~0UL);CHECK(child>=0);
  if(!child) {
    word child_area=map_pages(2);
    word blocked=1UL<<(10-1), pending=0;
    CHECK(call(135,0,(word)&blocked,0,8,0,0)==0); // Block SIGUSR1 before clone.
    struct thread_group_job pending_job={pending_gate[0],pending_ready[1],47,0,0,0};
    CHECK(start_thread_worker(thread_flags,child_area+2*PAGE,&pending_job)>0);
    while(!pending_job.ready)CHECK(call(124,0,0,0,0,0,0)==0);
    char token;
    CHECK(call(63,control[0],(word)&token,1,0,0,0)==1 && token=='u');
    CHECK(call(136,(word)&pending,8,0,0,0,0)==0 && (pending&blocked));
    CHECK(call(135,1,(word)&blocked,0,8,0,0)==0); // Unblock and take group pending.
    for(;;)CHECK(call(124,0,0,0,0,0,0)==0);
  }
  close_file(pending_gate[0]);close_file(pending_ready[1]);close_file(control[0]);
  ready_byte=0;
  CHECK(call(63,pending_ready[0],(word)&ready_byte,1,0,0,0)==1 && ready_byte=='r');
  CHECK(call(129,child,10,0,0,0,0)==0);
  token='u';CHECK(call(64,control[1],(word)&token,1,0,0,0)==1);
  group_status=-1;
  CHECK(call(260,child,(word)&group_status,0,0,0,0)==child &&
        group_status==10);
  close_file(pending_gate[1]);close_file(pending_ready[0]);close_file(control[1]);

}

static void thread_exec_test(const char *self)
{
  const word thread_flags=CLONE_VM|CLONE_FS|CLONE_FILES|CLONE_SIGHAND|
                          CLONE_THREAD|CHILD_SETTID|CHILD_CLEARTID;
  long owner=pid(),owner_tid=tid(),parent=ppid();
  int exec_gate[2];make_pipe(exec_gate);
  word exec_area=map_pages(2);
  struct thread_exec_job *exec_job=(void *)exec_area;
  *exec_job=(struct thread_exec_job){exec_gate[0],-1,owner,parent,self,0,0};
  long exec_tid=start_thread_exec_worker(thread_flags,exec_area+2*PAGE,exec_job);
  CHECK(exec_tid>0 && exec_tid!=owner_tid);
  while(!exec_job->ready)CHECK(call(124,0,0,0,0,0,0)==0);
  CHECK(exec_job->tid==exec_tid);
  char token='x';CHECK(call(64,exec_gate[1],(word)&token,1,0,0,0)==1);
  for(;;)CHECK(call(124,0,0,0,0,0,0)==0);
}

static void thread_exec_dead_leader_test(const char *self)
{
  const word thread_flags=CLONE_VM|CLONE_FS|CLONE_FILES|CLONE_SIGHAND|
                          CLONE_THREAD|CHILD_SETTID|CHILD_CLEARTID;
  int gate[2],ready[2];make_pipe(gate);make_pipe(ready);
  long child=clone_tid(17,~0UL);CHECK(child>=0);
  if(!child) {
    close_file(gate[1]);close_file(ready[0]);
    word exec_area=map_pages(2);
    struct thread_exec_job *job=(void *)exec_area;
    *job=(struct thread_exec_job){gate[0],ready[1],pid(),ppid(),self,0,0};
    CHECK(start_thread_exec_worker(thread_flags,exec_area+2*PAGE,job)>0);
    while(!job->ready)CHECK(call(124,0,0,0,0,0,0)==0);
    call(93,31,0,0,0,0,0); // Leave the worker as the group's sole live task.
    CHECK(0);
  }
  close_file(gate[0]);close_file(ready[1]);
  char started=0;
  CHECK(call(63,ready[0],(word)&started,1,0,0,0)==1 && started=='r');
  struct timespec64 grace={0,50000000};
  CHECK(call(101,(word)&grace,0,0,0,0,0)==0);
  char token='x';CHECK(call(64,gate[1],(word)&token,1,0,0,0)==1);
  int status=-1;
  CHECK(call(260,child,(word)&status,0,0,0,0)==child && status==0);
  print("linux_task: PASS de_thread_dead_leader\n");
  close_file(gate[1]);close_file(ready[0]);
}
static long poll_fds(struct pollfd64 *fds, word count, struct timespec64 *timeout)
{ return call(73,(word)fds,count,(word)timeout,0,0,0); }
static word now(void)
{
  struct timespec64 time;
  CHECK(call(113,1,(word)&time,0,0,0,0)==0 && time.sec>=0 &&
        time.nsec>=0 && time.nsec<1000000000L);
  return (word)time.sec*1000000000UL+time.nsec;
}

#ifdef XV6_MMAP_FAULT_COUNT
struct exec_rollback_job {
  const char *self;
  int done_fd;
  word delay;
  volatile long start, result;
  volatile long tid, candidate_tid;
  volatile long candidate_started;
  long parent_id;
};
static void exec_rollback_worker(word argument)
{
  struct exec_rollback_job *job=(void *)argument;
  while(job->start==0)CHECK(call(124,0,0,0,0,0,0)==0);
  for(word i=0;i<job->delay;i++)CHECK(call(124,0,0,0,0,0,0)==0);
  char process[24],parent[24];
  number(process,(word)pid());number(parent,(word)ppid());
  char *args[]={(char *)job->self,"thread-rollback-unexpected",process,parent,0};
  job->result=call(221,(word)job->self,(word)args,0,0,0,0);
  char done='d';
  CHECK(call(64,job->done_fd,(word)&done,1,0,0,0)==1);
  call(93,0,0,0,0,0,0);for(;;){}
}

static void exec_race_candidate(word argument)
{
  struct exec_rollback_job *job=(void *)argument;
  job->candidate_started=1;
  for(;;)CHECK(call(124,0,0,0,0,0,0)==0);
}

static void exec_writeback_rollback_test(const char *self,int race,word delay,
                                        int stop_ready,int continue_gate,
                                        word quiesce_notify)
{
  const char *path="/linux_task_exec_rollback";
  long fd=call(56,(word)-100,(word)path,0x242,0600,0,0);CHECK(fd>=0);
  char original[16];for(int i=0;i<16;i++)original[i]=0;original[0]='A';
  CHECK(call(64,fd,(word)original,sizeof(original),0,0,0)==sizeof(original));
  word file=call(222,0,PAGE,3,1,fd,0);CHECK(file<(word)-4095);
  close_file(fd);
  *(volatile char *)file='O';

  int ends[2];make_pipe(ends);
  long owner_pid=pid(),owner_tid=tid();
  CHECK(call(96,file+8,0,0,0,0,0)==owner_tid);
  *(volatile word *)(file+8)=(word)owner_tid;
  word area=map_pages(4);
  struct exec_rollback_job *job=(void *)area;
  *job=(struct exec_rollback_job){self,ends[1],delay,0,0,0,0,0,0};
  const word flags=CLONE_VM|CLONE_FS|CLONE_FILES|CLONE_SIGHAND|
                   CLONE_THREAD|CHILD_SETTID|CHILD_CLEARTID;
  word *frame=(word *)(area+2*PAGE-2*sizeof(word));
  frame[0]=(word)exec_rollback_worker;frame[1]=(word)job;
  CHECK(task_clone_tid_start(flags,(word)frame,(word)&job->tid)>0);
  if(stop_ready>=0) {
    char ready='r';
    CHECK(call(64,stop_ready,(word)&ready,1,0,0,0)==1);
    if(continue_gate>=0) {
      char go=0;
      CHECK(call(63,continue_gate,(word)&go,1,0,0,0)==1 && go=='g');
    }
  }
  if(race) {
    word *candidate_frame=(word *)(area+4*PAGE-2*sizeof(word));
    candidate_frame[0]=(word)exec_race_candidate;
    candidate_frame[1]=(word)job;
    long candidate=clone_parent_tid(flags|CLONE_PARENT_SETTID,
        (word)candidate_frame,(word)&job->start,quiesce_notify,~0UL);
    CHECK(candidate==-11 && job->candidate_tid==0 && !job->candidate_started);
  } else job->start=1;
  char done=0;
  CHECK(call(63,ends[0],(word)&done,1,0,0,0)==1 && done=='d');
  CHECK(job->result==-5 && pid()==owner_pid && tid()==owner_tid);
  while(job->tid)CHECK(call(124,0,0,0,0,0,0)==0);
  CHECK(*(volatile char *)file=='O' && *(volatile word *)(file+8)==(word)owner_tid);
  unmap_pages(file,1); // A second writeback must succeed after the injected EIO.
  fd=call(56,(word)-100,(word)path,0,0,0,0);CHECK(fd>=0);
  char persisted=0;CHECK(call(63,fd,(word)&persisted,1,0,0,0)==1 && persisted=='O');
  CHECK(call(62,fd,8,0,0,0,0)==8);
  word persisted_tid=0;CHECK(call(63,fd,(word)&persisted_tid,sizeof(persisted_tid),0,0,0)==
                            sizeof(persisted_tid));
  CHECK(persisted_tid==(word)owner_tid);
  close_file(fd);CHECK(call(35,(word)-100,(word)path,0,0,0,0)==0);
  close_file(ends[0]);close_file(ends[1]);
  unmap_pages(area,4);
  print(race ? "linux_task: PASS exec_clone_race_rollback\n" :
                "linux_task: PASS exec_writeback_rollback\n");
}

static void exec_race_stop_resume_test(const char *self)
{
  int ready[2],gate[2];make_pipe(ready);make_pipe(gate);
  long child=clone_tid(17,~0UL);CHECK(child>=0);
  if(!child) {
    close_file(ready[0]);close_file(gate[1]);
    exec_writeback_rollback_test(self,1,0,ready[1],gate[0],~0UL);
    close_file(ready[1]);close_file(gate[0]);
    quit(0);
  }
  close_file(ready[1]);close_file(gate[0]);
  char token=0;
  CHECK(call(63,ready[0],(word)&token,1,0,0,0)==1 && token=='r');
  CHECK(call(129,child,19,0,0,0,0)==0);
  int status=-1;
  CHECK(call(260,child,(word)&status,2,0,0,0)==child &&
        status==((19<<8)|0x7f));
  CHECK(call(129,child,18,0,0,0,0)==0);
  CHECK(call(260,child,(word)&status,8,0,0,0)==child && status==0xffff);
  token='g';CHECK(call(64,gate[1],(word)&token,1,0,0,0)==1);
  CHECK(call(260,child,(word)&status,0,0,0,0)==child && status==0);
  close_file(ready[0]);close_file(gate[1]);
  print("linux_task: PASS exec_clone_race_stop_continue\n");
}

struct exec_race_control {
  volatile word quiesced, acknowledge;
  volatile word commit_enable, committed, commit_acknowledge;
};
static volatile int exec_quiesce_signal_count;
static void exec_quiesce_signal_handler(int sig)
{ if(sig==10)exec_quiesce_signal_count++; }

static void exec_race_stop_quiesce_test(const char *self,int continue_while_quiesced)
{
  const char *path="/linux_task_exec_quiesce_ctl";
  long fd=call(56,(word)-100,(word)path,0x242,0600,0,0);CHECK(fd>=0);
  char zero[PAGE];for(int i=0;i<PAGE;i++)zero[i]=0;
  CHECK(call(64,fd,(word)zero,PAGE,0,0,0)==PAGE);
  word control_address=call(222,0,PAGE,3,1,fd,0);
  CHECK(control_address<(word)-4095);
  close_file(fd);
  struct exec_race_control *control=(void *)control_address;
  control->quiesced=control->acknowledge=0;

  int ready[2];make_pipe(ready);
  long child=clone_tid(17,~0UL);CHECK(child>=0);
  if(!child) {
    close_file(ready[0]);
    exec_writeback_rollback_test(self,1,0,ready[1],-1,
        control_address+__builtin_offsetof(struct exec_race_control,quiesced));
    close_file(ready[1]);
    quit(0);
  }
  close_file(ready[1]);
  char token=0;
  CHECK(call(63,ready[0],(word)&token,1,0,0,0)==1 && token=='r');
  print("linux_task: exec_quiesce_wait\n");
  word deadline=now()+5000000000UL;
  while(!control->quiesced && now()<deadline)
    CHECK(call(124,0,0,0,0,0,0)==0);
  CHECK(control->quiesced==1);
  print("linux_task: exec_quiesce_reached\n");
  CHECK(call(129,child,19,0,0,0,0)==0); // The private hook confirms QUIESCE.
  if(continue_while_quiesced)
    CHECK(call(129,child,18,0,0,0,0)==0);
  control->acknowledge=1;
  int status=-1;
  if(continue_while_quiesced) {
    deadline=now()+5000000000UL;
    for(;;) {
      long result=call(260,child,(word)&status,3,0,0,0);
      CHECK(result>=0);
      if(result==child) {
        CHECK(status!=((19<<8)|0x7f)); // CONT canceled the pending group stop.
        CHECK(status==0);
        break;
      }
      CHECK(now()<deadline);
      CHECK(call(124,0,0,0,0,0,0)==0);
    }
  } else {
    CHECK(call(260,child,(word)&status,2,0,0,0)==child &&
          status==((19<<8)|0x7f));
    CHECK(call(129,child,18,0,0,0,0)==0);
    CHECK(call(260,child,(word)&status,8,0,0,0)==child && status==0xffff);
    CHECK(call(260,child,(word)&status,0,0,0,0)==child && status==0);
  }
  close_file(ready[0]);
  unmap_pages(control_address,1);
  CHECK(call(35,(word)-100,(word)path,0,0,0,0)==0);
  print(continue_while_quiesced ?
      "linux_task: PASS exec_clone_race_cont_in_quiesce\n" :
      "linux_task: PASS exec_clone_race_stop_in_quiesce\n");
}

static void exec_race_kill_quiesce_test(const char *self)
{
  const char *path="/linux_task_exec_kill_ctl";
  long fd=call(56,(word)-100,(word)path,0x242,0600,0,0);CHECK(fd>=0);
  char zero[PAGE];for(int i=0;i<PAGE;i++)zero[i]=0;
  CHECK(call(64,fd,(word)zero,PAGE,0,0,0)==PAGE);
  word control_address=call(222,0,PAGE,3,1,fd,0);
  CHECK(control_address<(word)-4095);
  close_file(fd);
  struct exec_race_control *control=(void *)control_address;
  control->quiesced=control->acknowledge=0;

  int ready[2];make_pipe(ready);
  long child=clone_tid(17,~0UL);CHECK(child>=0);
  if(!child) {
    close_file(ready[0]);
    exec_writeback_rollback_test(self,1,0,ready[1],-1,
        control_address+__builtin_offsetof(struct exec_race_control,quiesced));
    close_file(ready[1]);
    quit(0);
  }
  close_file(ready[1]);
  char token=0;
  CHECK(call(63,ready[0],(word)&token,1,0,0,0)==1 && token=='r');
  word deadline=now()+5000000000UL;
  while(!control->quiesced && now()<deadline)
    CHECK(call(124,0,0,0,0,0,0)==0);
  CHECK(control->quiesced==1);
  CHECK(call(129,child,9,0,0,0,0)==0); // SIGKILL while all exec peers are parked.
  control->acknowledge=1;
  int status=-1;
  CHECK(call(260,child,(word)&status,0,0,0,0)==child && status==9);
  CHECK(call(260,child,0,1,0,0,0)==-10); // The group produced one reap event.
  close_file(ready[0]);
  unmap_pages(control_address,1);
  CHECK(call(35,(word)-100,(word)path,0,0,0,0)==0);
  print("linux_task: PASS exec_clone_race_kill_in_quiesce\n");
}

static void exec_race_signal_quiesce_test(const char *self)
{
  const char *path="/linux_task_exec_signal_ctl";
  long fd=call(56,(word)-100,(word)path,0x242,0600,0,0);CHECK(fd>=0);
  char zero[PAGE];for(int i=0;i<PAGE;i++)zero[i]=0;
  CHECK(call(64,fd,(word)zero,PAGE,0,0,0)==PAGE);
  word control_address=call(222,0,PAGE,3,1,fd,0);
  CHECK(control_address<(word)-4095);
  close_file(fd);
  struct exec_race_control *control=(void *)control_address;
  control->quiesced=control->acknowledge=0;

  int ready[2];make_pipe(ready);
  long child=clone_tid(17,~0UL);CHECK(child>=0);
  if(!child) {
    close_file(ready[0]);
    struct { word handler, flags, mask; } action={
      (word)exec_quiesce_signal_handler,0,0
    };
    exec_quiesce_signal_count=0;
    CHECK(call(134,10,(word)&action,0,8,0,0)==0);
    exec_writeback_rollback_test(self,1,0,ready[1],-1,
        control_address+__builtin_offsetof(struct exec_race_control,quiesced));
    CHECK(exec_quiesce_signal_count==1);
    close_file(ready[1]);
    quit(0);
  }
  close_file(ready[1]);
  char token=0;
  CHECK(call(63,ready[0],(word)&token,1,0,0,0)==1 && token=='r');
  word deadline=now()+5000000000UL;
  while(!control->quiesced && now()<deadline)
    CHECK(call(124,0,0,0,0,0,0)==0);
  CHECK(control->quiesced==1);
  CHECK(call(129,child,10,0,0,0,0)==0); // Queue SIGUSR1 while all peers are parked.
  control->acknowledge=1;
  int status=-1;
  CHECK(call(260,child,(word)&status,0,0,0,0)==child && status==0);
  close_file(ready[0]);
  unmap_pages(control_address,1);
  CHECK(call(35,(word)-100,(word)path,0,0,0,0)==0);
  print("linux_task: PASS exec_clone_race_signal_in_quiesce\n");
}

static void exec_signal_success_worker(word argument)
{
  struct exec_rollback_job *job=(void *)argument;
  while(job->start==0)CHECK(call(124,0,0,0,0,0,0)==0);
  char process[24],parent[24];
  number(process,(word)pid());number(parent,(word)job->parent_id);
  char *args[]={(char *)job->self,"thread-after-exec",process,parent,0};
  call(221,(word)job->self,(word)args,0,0,0,0);
  CHECK(0); // Successful exec never returns; pending signal should survive it.
}

static void exec_race_signal_success_test(const char *self,int scenario)
{
  const char *path=scenario==4 ? "/linux_task_exec_cleartid_ctl" :
                                "/linux_task_exec_signal_success_ctl";
  const char *tid_path="/linux_task_exec_cleartid_data";
  long fd=call(56,(word)-100,(word)path,0x242,0600,0,0);CHECK(fd>=0);
  char zero[PAGE];for(int i=0;i<PAGE;i++)zero[i]=0;
  CHECK(call(64,fd,(word)zero,PAGE,0,0,0)==PAGE);
  word control_address=call(222,0,PAGE,3,1,fd,0);
  CHECK(control_address<(word)-4095);
  close_file(fd);
  struct exec_race_control *control=(void *)control_address;
  control->quiesced=control->acknowledge=0;
  if(scenario==4) {
    control->commit_enable=1;
    control->committed=control->commit_acknowledge=0;
  }
  long tid_fd=-1;
  if(scenario==4) {
    tid_fd=call(56,(word)-100,(word)tid_path,0x242,0600,0,0);CHECK(tid_fd>=0);
    CHECK(call(64,tid_fd,(word)zero,PAGE,0,0,0)==PAGE);
  }

  int ready[2];make_pipe(ready);
  long child=clone_tid(17,~0UL);CHECK(child>=0);
  if(!child) {
    close_file(ready[0]);
    if(scenario==4) {
      long registered=pid();
      word tid_map=call(222,0,PAGE,3,1,tid_fd,0);
      CHECK(tid_map<(word)-4095);
      word marker_offset=5*sizeof(word);
      CHECK(call(62,tid_fd,marker_offset,0,0,0,0)==marker_offset);
      CHECK(call(64,tid_fd,(word)&registered,sizeof(registered),0,0,0)==
            sizeof(registered));
      CHECK(*(volatile word *)(tid_map+marker_offset)==registered);
      CHECK(call(96,tid_map+marker_offset,0,0,0,0,0)==registered);
    }
    word area=map_pages(4);
    struct exec_rollback_job *job=(void *)area;
    *job=(struct exec_rollback_job){self,ready[1],0,0,0,0,0,0,ppid()};
    const word flags=CLONE_VM|CLONE_FS|CLONE_FILES|CLONE_SIGHAND|
                     CLONE_THREAD|CHILD_SETTID|CHILD_CLEARTID;
    word *frame=(word *)(area+2*PAGE-2*sizeof(word));
    frame[0]=(word)exec_signal_success_worker;frame[1]=(word)job;
    CHECK(task_clone_tid_start(flags,(word)frame,(word)&job->tid)>0);
    char started='r';
    CHECK(call(64,ready[1],(word)&started,1,0,0,0)==1);
    word *candidate_frame=(word *)(area+4*PAGE-2*sizeof(word));
    candidate_frame[0]=(word)exec_race_candidate;
    candidate_frame[1]=(word)job;
    long candidate=clone_parent_tid(flags|CLONE_PARENT_SETTID,
        (word)candidate_frame,(word)&job->start,
        control_address+__builtin_offsetof(struct exec_race_control,quiesced),~0UL);
    CHECK(candidate==-11 && job->candidate_tid==0 && !job->candidate_started);
    job->start=1;
    for(;;)CHECK(call(124,0,0,0,0,0,0)==0);
  }
  close_file(ready[1]);
  char token=0;
  CHECK(call(63,ready[0],(word)&token,1,0,0,0)==1 && token=='r');
  if(scenario==4) {
    word marker=~0UL,offset=5*sizeof(word);
    CHECK(call(62,tid_fd,offset,0,0,0,0)==offset);
    CHECK(call(63,tid_fd,(word)&marker,sizeof(marker),0,0,0)==sizeof(marker));
    CHECK(marker==(word)child);
  }
  word deadline=now()+5000000000UL;
  while(!control->quiesced && now()<deadline)
    CHECK(call(124,0,0,0,0,0,0)==0);
  CHECK(control->quiesced==1);
  int stop=scenario==1;
  if(scenario==2) {
    CHECK(call(129,child,19,0,0,0,0)==0);
    CHECK(call(129,child,18,0,0,0,0)==0);
  } else if(scenario==4) {
    // Let successful de_thread retire the old process leader; its clear-TID
    // write targets the shared file mapping before the old mm is discarded.
  } else {
    int signal=stop?19:scenario==3?15:10;
    CHECK(call(129,child,signal,0,0,0,0)==0); // Signal old group leader while parked.
  }
  control->acknowledge=1;
  int status=-1;
  if(stop) {
    CHECK(call(260,child,(word)&status,2,0,0,0)==child &&
          status==((19<<8)|0x7f));
    CHECK(call(129,child,18,0,0,0,0)==0);
    CHECK(call(260,child,(word)&status,8,0,0,0)==child && status==0xffff);
    CHECK(call(260,child,(word)&status,0,0,0,0)==child && status==0);
  } else if(scenario==2) {
    long event=call(260,child,(word)&status,2,0,0,0);
    int stopped=event==child && status==((19<<8)|0x7f);
    if(stopped) {
      CHECK(call(129,child,18,0,0,0,0)==0);
      CHECK(call(260,child,(word)&status,8,0,0,0)==child && status==0xffff);
      CHECK(call(260,child,(word)&status,0,0,0,0)==child && status==0);
    } else CHECK(event==child && status==0);
    CHECK(!stopped);
  } else if(scenario==4) {
    deadline=now()+5000000000UL;
    while(!control->committed && now()<deadline)
      CHECK(call(124,0,0,0,0,0,0)==0);
    CHECK(control->committed==2);
    word persisted=~0UL;
    word tid_offset=5*sizeof(word);
    control->commit_acknowledge=1;
    CHECK(call(260,child,(word)&status,0,0,0,0)==child && status==0);
    persisted=~0UL;
    CHECK(call(62,tid_fd,tid_offset,0,0,0,0)==tid_offset);
    CHECK(call(63,tid_fd,(word)&persisted,sizeof(persisted),0,0,0)==sizeof(persisted));
    CHECK(persisted==0);
    close_file(tid_fd);
    CHECK(call(35,(word)-100,(word)tid_path,0,0,0,0)==0);
  } else {
    int expected_status=scenario==3?15:10;
    CHECK(call(260,child,(word)&status,0,0,0,0)==child &&
          status==expected_status);
  }
  close_file(ready[0]);
  unmap_pages(control_address,1);
  CHECK(call(35,(word)-100,(word)path,0,0,0,0)==0);
  print(scenario==1 ? "linux_task: PASS exec_clone_race_stop_success\n" :
        scenario==2 ? "linux_task: PASS exec_clone_race_cont_success\n" :
        scenario==3 ? "linux_task: PASS exec_clone_race_term_success\n" :
        scenario==4 ? "linux_task: PASS exec_clone_race_cleartid_writeback\n" :
                      "linux_task: PASS exec_clone_race_signal_success\n");
}

static void exec_race_kill_commit_test(const char *self)
{
  const char *path="/linux_task_exec_kill_commit_ctl";
  long fd=call(56,(word)-100,(word)path,0x242,0600,0,0);CHECK(fd>=0);
  char zero[PAGE];for(int i=0;i<PAGE;i++)zero[i]=0;
  CHECK(call(64,fd,(word)zero,PAGE,0,0,0)==PAGE);
  word control_address=call(222,0,PAGE,3,1,fd,0);
  CHECK(control_address<(word)-4095);
  close_file(fd);
  struct exec_race_control *control=(void *)control_address;
  control->quiesced=control->acknowledge=0;
  control->commit_enable=1;
  control->committed=control->commit_acknowledge=0;

  int ready[2];make_pipe(ready);
  long child=clone_tid(17,~0UL);CHECK(child>=0);
  if(!child) {
    close_file(ready[0]);
    word area=map_pages(4);
    struct exec_rollback_job *job=(void *)area;
    *job=(struct exec_rollback_job){self,ready[1],0,0,0,0,0,0,ppid()};
    const word flags=CLONE_VM|CLONE_FS|CLONE_FILES|CLONE_SIGHAND|
                     CLONE_THREAD|CHILD_SETTID|CHILD_CLEARTID;
    word *frame=(word *)(area+2*PAGE-2*sizeof(word));
    frame[0]=(word)exec_signal_success_worker;frame[1]=(word)job;
    CHECK(task_clone_tid_start(flags,(word)frame,(word)&job->tid)>0);
    char started='r';
    CHECK(call(64,ready[1],(word)&started,1,0,0,0)==1);
    word *candidate_frame=(word *)(area+4*PAGE-2*sizeof(word));
    candidate_frame[0]=(word)exec_race_candidate;
    candidate_frame[1]=(word)job;
    long candidate=clone_parent_tid(flags|CLONE_PARENT_SETTID,
        (word)candidate_frame,(word)&job->start,
        control_address+__builtin_offsetof(struct exec_race_control,quiesced),~0UL);
    CHECK(candidate==-11 && job->candidate_tid==0 && !job->candidate_started);
    for(;;)CHECK(call(124,0,0,0,0,0,0)==0);
  }

  close_file(ready[1]);
  char token=0;
  CHECK(call(63,ready[0],(word)&token,1,0,0,0)==1 && token=='r');
  word deadline=now()+5000000000UL;
  while(!control->quiesced && now()<deadline)
    CHECK(call(124,0,0,0,0,0,0)==0);
  CHECK(control->quiesced==1);
  control->acknowledge=1;
  while(!control->committed && now()<deadline)
    CHECK(call(124,0,0,0,0,0,0)==0);
  CHECK(control->committed==2); // proc_group_exec_commit has crossed its point of no return.
  CHECK(call(129,child,9,0,0,0,0)==0);
  control->commit_acknowledge=1;
  int status=-1;
  CHECK(call(260,child,(word)&status,0,0,0,0)==child && status==9);
  CHECK(call(260,child,(word)&status,1,0,0,0)==-10);
  close_file(ready[0]);
  unmap_pages(control_address,1);
  CHECK(call(35,(word)-100,(word)path,0,0,0,0)==0);
  print("linux_task: PASS exec_clone_race_kill_commit\n");
}
#endif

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

  shared=map_pages(2);
  volatile unsigned int *clear_tid=(void *)shared;
  volatile unsigned int *release_child=(void *)(shared+sizeof(*clear_tid));
  *clear_tid=0;*release_child=0;
  long child=clone_tid_stack(17|CLONE_VM|CHILD_SETTID|CHILD_CLEARTID,
                             shared+2*PAGE,(word)clear_tid);
  CHECK(child>=0);
  if(!child) {
    CHECK(*clear_tid==(unsigned int)pid());
    while(!*release_child)CHECK(call(124,0,0,0,0,0,0)==0);
    quit(0);
  }
  while(!*clear_tid)CHECK(call(124,0,0,0,0,0,0)==0);
  CHECK(*clear_tid==(unsigned int)child);
  *release_child=1;
  wait_child(child);
  CHECK(*clear_tid==0); // CLONE_CHILD_CLEARTID is visible in a shared mm.
  unmap_pages(shared,2);

  int ends[2];make_pipe(ends);
  child=clone_tid(17|CLONE_FILES,~0UL);CHECK(child>=0);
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

static word argument_number(const char *s)
{
  word value=0;CHECK(*s);
  for(;*s;s++) {
    CHECK(*s>='0' && *s<='9' && value<=(~0UL-(*s-'0'))/10);
    value=value*10+*s-'0';
  }
  return value;
}

struct identity_job { int gate; long parent; const char *self; };

static void identity_worker(word argument)
{
  struct identity_job *job=(void *)argument;
  long expected=0;
  CHECK(call(63,job->gate,(word)&expected,sizeof(expected),0,0,0)==sizeof(expected));
  CHECK(expected!=job->parent);
  check_identity(expected,job->parent);
  for(int i=0;i<3;i++) {
    CHECK(call(124,0,0,0,0,0,0)==0);
    check_identity(expected,job->parent);
  }
  char *missing[]={"/linux_task_identity_missing",0};
  CHECK(call(221,(word)missing[0],(word)missing,0,0,0,0)==-2);
  check_identity(expected,job->parent);
  CHECK(call(221,(word)job->self,~0UL,0,0,0,0)==-14);
  check_identity(expected,job->parent);
  char digits[24],parent[24];number(digits,expected);number(parent,job->parent);
  char *args[]={(char *)job->self,"identity-after-exec",digits,parent,0};
  call(221,(word)job->self,(word)args,0,0,0,0);CHECK(0);
}

static void identity_tests(const char *self)
{
  long parent=pid(),ancestor=ppid();check_identity(parent,ancestor);
  // These groups remain independent even when all existing contexts are shared.
  const word flags[]={17,17|CLONE_VM,
                     17|CLONE_VM|CLONE_FILES|CLONE_FS|CLONE_SIGHAND};
  word area=map_pages(3);struct identity_job *job=(void *)area;
  for(int round=0;round<6;round++) {
    for(int i=0;i<sizeof(flags)/sizeof(flags[0]);i++) {
      int ends[2];make_pipe(ends);
      *job=(struct identity_job){ends[0],parent,self};
      long child=start_worker(flags[i],area+3*PAGE,identity_worker,(word)job);
      CHECK(child>0 && child!=parent);
      // Send the real parent-side clone result, rather than trusting the child's
      // two ID calls to agree with each other while both return a wrong ID.
      CHECK(call(64,ends[1],(word)&child,sizeof(child),0,0,0)==sizeof(child));
      close_file(ends[1]);wait_child(child);close_file(ends[0]);
      CHECK(call(260,child,0,1,0,0,0)==-10);
      check_identity(parent,ancestor);
    }
  }
  unmap_pages(area,3);
  CHECK(clone_tid(17|CLONE_VM|CLONE_THREAD,0)==-22);
  CHECK(clone_tid(17|CLONE_SIGHAND|CLONE_THREAD,0)==-22);
  long legacy=clone_tid(17|CLONE_SYSVSEM|CLONE_DETACHED,0);CHECK(legacy>=0);
  if(!legacy)quit(0);
  wait_child(legacy);
}

static void shared_files_exec_tests(const char *self)
{
  int ends[2];make_pipe(ends);
  CHECK(call(25,ends[0],2,1,0,0,0)==0); // F_SETFD(FD_CLOEXEC).
  long child=clone_tid(17|CLONE_FILES,~0UL);CHECK(child>=0);
  if(!child) {
    char closed[24],retained[24];number(closed,ends[0]);number(retained,ends[1]);
    char *args[]={(char *)self,"files-after-exec",closed,retained,0};
    call(221,(word)self,(word)args,0,0,0,0);CHECK(0);
  }
  wait_child(child);
  // The child closed CLOEXEC during exec and explicitly closed its retained
  // writer afterwards. Neither action may remove either parent's shared slot.
  CHECK(call(25,ends[0],1,0,0,0,0)==1);
  CHECK(call(25,ends[1],1,0,0,0,0)==0);
  CHECK(call(64,ends[1],(word)"E",1,0,0,0)==1);
  char byte=0;CHECK(call(63,ends[0],(word)&byte,1,0,0,0)==1 && byte=='E');
  close_file(ends[0]);close_file(ends[1]);

  make_pipe(ends);CHECK(call(25,ends[0],2,1,0,0,0)==0);
  child=clone_tid(17|CLONE_FILES,~0UL);CHECK(child>=0);
  if(!child) {
    char *bad[]={"/linux_task_missing_exec",0};
    CHECK(call(221,(word)bad[0],(word)bad,0,0,0,0)==-2);
    CHECK(call(25,ends[0],1,0,0,0,0)==1);
    CHECK(call(25,ends[1],1,0,0,0,0)==0);
    close_file(ends[1]);quit(0);
  }
  wait_child(child);
  // Failed exec must keep the shared table: the child's later close is visible.
  CHECK(call(25,ends[0],1,0,0,0,0)==1);
  CHECK(call(25,ends[1],1,0,0,0,0)==-9);
  CHECK(call(63,ends[0],(word)&byte,1,0,0,0)==0);close_file(ends[0]);
}

struct pipe_reuse_job { int fd, gate, rounds; };
static void pipe_reuse_worker(word argument)
{
  const struct pipe_reuse_job *job=(void *)argument;
  char byte;CHECK(call(63,job->gate,(word)&byte,1,0,0,0)==1);
  for(int round=0;round<job->rounds;round++) {
    long result;
    do {
      result=call(24,1,job->fd,0,0,0,0);
      if(result==-16)CHECK(call(124,0,0,0,0,0,0)==0);
    } while(result==-16); // A pipe2 reservation can legitimately win the slot.
    CHECK(result==job->fd);
    // A failed pipe2 may undo its own reservation, never this replacement.
    CHECK(call(25,job->fd,1,0,0,0,0)==0);
    close_file(job->fd);
  }
  quit(0);
}

static void pipe_rollback_round(int bad_pointer)
{
  int gate[2];make_pipe(gate);
  word stack=map_pages(2);
  int held[NOFILE],count=0;long fd;
  while((fd=call(23,1,0,0,0,0,0))>=0) {
    CHECK(count<NOFILE);held[count++]=fd;
  }
  CHECK(fd==-24 && count>=2 && held[count-1]==NOFILE-1 &&
        held[count-2]==NOFILE-2);
  const int reused=NOFILE-2;
  close_file(reused);
  if(bad_pointer)close_file(NOFILE-1);
  struct pipe_reuse_job job={reused,gate[0],6000};
  long child=start_worker(17|CLONE_FILES,stack+2*PAGE,pipe_reuse_worker,(word)&job);
  CHECK(child>=0);
  CHECK(call(64,gate[1],(word)"G",1,0,0,0)==1);
  for(int round=0;round<job.rounds;round++) {
    int output[2]={-101,-102};
    long result=call(59,bad_pointer?~0UL:(word)output,0x80000,0,0,0,0);
    if(bad_pointer)CHECK(result==-14 || result==-24);
    else CHECK(result==-24 && output[0]==-101 && output[1]==-102);
  }
  wait_child(child);
  // Refill exactly the vacated slots: no pipe fd may leak after either error.
  CHECK(call(23,1,0,0,0,0,0)==reused);
  if(bad_pointer)CHECK(call(23,1,0,0,0,0,0)==NOFILE-1);
  CHECK(call(23,1,0,0,0,0,0)==-24);
  for(int i=0;i<count;i++)close_file(held[i]);
  close_file(gate[0]);close_file(gate[1]);unmap_pages(stack,2);
  // Real data/EOF also checks pipe endpoints and allocation after the pressure.
  int ends[2];make_pipe(ends);
  CHECK(call(64,ends[1],(word)"R",1,0,0,0)==1);
  char byte=0;CHECK(call(63,ends[0],(word)&byte,1,0,0,0)==1 && byte=='R');
  close_file(ends[1]);CHECK(call(63,ends[0],(word)&byte,1,0,0,0)==0);
  close_file(ends[0]);
}

static void pipe_rollback_tests(void)
{
  for(int bad_pointer=0;bad_pointer<2;bad_pointer++) {
    // The controller owns a private table, while its worker shares that table
    // in a different mm. They can enter the fd paths on different CPUs.
    long child=clone_tid(17,~0UL);CHECK(child>=0);
    if(!child){pipe_rollback_round(bad_pointer);quit(0);}
    wait_child(child);
  }
}

#define MM_LIFETIME_WORKERS 3
struct mm_lifetime_job {
  const char *self;word expected;volatile word seen;word file_marker;int exec;
};
static void mm_lifetime_worker(word argument)
{
  struct mm_lifetime_job *job=(void *)argument;
  volatile word *file_marker=(void *)job->file_marker;
  word ready=job->expected^1;
  CHECK(job->seen==job->expected && *file_marker==job->expected);
  *file_marker=ready;job->seen=ready;
  for(int turn=0;turn<4;turn++) {
    CHECK(job->seen==ready && *file_marker==ready);
    CHECK(call(124,0,0,0,0,0,0)==0);
  }
  *file_marker=~job->expected;job->seen=~job->expected;
  if(job->exec) {
    char digits[24];number(digits,pid());
    char *args[]={(char *)job->self,"after-exec",digits,0};
    call(221,(word)job->self,(word)args,0,0,0,0);CHECK(0);
  }
  quit(0);
}

static void mm_lifetime_controller(const char *self, int round)
{
  word area=map_pages(1+2*MM_LIFETIME_WORKERS);
  struct mm_lifetime_job *jobs=(void *)area;
  char path[64];const char *prefix="/linux_task_mm_";
  volatile char *path_bytes=path;
  for(int i=0;prefix[i];i++)path_bytes[i]=prefix[i];
  number(path+sizeof("/linux_task_mm_")-1,pid());
  long fd=call(56,(word)-100,(word)path,0x242,0600,0,0);CHECK(fd>=0);
  word initial[MM_LIFETIME_WORKERS];
  for(int i=0;i<MM_LIFETIME_WORKERS;i++)initial[i]=0x71640000UL+(word)round*MM_LIFETIME_WORKERS+i;
  CHECK(call(64,fd,(word)initial,sizeof(initial),0,0,0)==sizeof(initial));
  word file_page=call(222,0,PAGE,3,1,fd,0);CHECK(file_page<(word)-4095);
  close_file(fd); // Only VMA references now keep the writable file open.
  char digits[MM_LIFETIME_WORKERS][24],round_text[24];number(round_text,round);
  char *args[]={(char *)self,"mm-after-exec",digits[0],digits[1],digits[2],path,round_text,0};
  for(int i=0;i<MM_LIFETIME_WORKERS;i++) {
    word marker=initial[i];
    jobs[i].self=self;
    jobs[i].expected=marker;
    jobs[i].seen=marker;
    jobs[i].file_marker=file_page+i*sizeof(word);
    jobs[i].exec=i==MM_LIFETIME_WORKERS-1;
    word stack=area+(1+2*(i+1))*PAGE;
    long child=start_worker(17|CLONE_VM|CLONE_FILES|CLONE_FS|CLONE_SIGHAND,
                            stack,mm_lifetime_worker,(word)&jobs[i]);
    CHECK(child>=0);number(digits[i],child);
  }
  while(jobs[0].seen==jobs[0].expected)CHECK(call(124,0,0,0,0,0,0)==0);
  CHECK(jobs[0].seen==(jobs[0].expected^1) || jobs[0].seen==~jobs[0].expected);
  // This task leaves the shared mm. One sibling also execs, the others exit;
  // the new image reaps every sibling before its controller can be reaped.
  call(221,(word)self,(word)args,0,0,0,0);CHECK(0);
}

static void mm_lifetime_tests(const char *self)
{
  for(int round=0;round<24;round++) {
    long child=clone_tid(17,~0UL);CHECK(child>=0);
    if(!child)mm_lifetime_controller(self,round);
    wait_child(child);
  }
}

static void lifecycle_tests(const char *self, const char *selected)
{
  if(!selected || same(selected,"lifecycle")) thread_group_tests(self);
  if(!selected || same(selected,"lifecycle") || same(selected,"lifecycle-files")) {
    shared_files_exec_tests(self);print("linux_task: lifecycle files-exec PASS\n");
  }
  if(!selected || same(selected,"lifecycle") || same(selected,"lifecycle-pipe")) {
    pipe_rollback_tests();print("linux_task: lifecycle pipe-rollback PASS\n");
  }
  if(!selected || same(selected,"lifecycle") || same(selected,"lifecycle-mm")) {
    mm_lifetime_tests(self);print("linux_task: lifecycle mm-reap PASS\n");
  }
  if(!selected || same(selected,"lifecycle")) {
    thread_exec_dead_leader_test(self);
    thread_exec_test(self);
  }
}

void __attribute__((noreturn)) task_entry(word *initial)
{
  char **arguments=(void *)(initial+1);
#ifdef XV6_MMAP_FAULT_COUNT
  if(initial[0]==2 && same(arguments[1],"exec-rollback")) {
    exec_writeback_rollback_test(arguments[0],0,0,-1,-1,~0UL);
    quit(0);
  }
  if(initial[0]==2 && same(arguments[1],"exec-race")) {
    exec_writeback_rollback_test(arguments[0],1,0,-1,-1,~0UL);
    quit(0);
  }
  if(initial[0]==2 && same(arguments[1],"exec-race-repeat")) {
    for(int i=0;i<XV6_MMAP_FAULT_COUNT;i++)
      exec_writeback_rollback_test(arguments[0],1,(word)i,-1,-1,~0UL);
    print("linux_task: PASS exec_clone_race_rollback_repeat\n");
    quit(0);
  }
  if(initial[0]==2 && same(arguments[1],"exec-race-stress")) {
    word state=0xF7A50001UL;
    uint delay_mask=0;
    for(int i=0;i<XV6_MMAP_FAULT_COUNT;i++) {
      state^=state<<13;state^=state>>7;state^=state<<17;
      word delay=state&15;
      delay_mask|=1U<<delay;
      exec_writeback_rollback_test(arguments[0],1,delay,-1,-1,~0UL);
    }
    int buckets=0;
    for(int i=0;i<16;i++)if(delay_mask&(1U<<i))buckets++;
    CHECK(buckets>=8);
    print("linux_task: PASS exec_clone_race_rollback_stress\n");
    quit(0);
  }
  if(initial[0]==2 && same(arguments[1],"exec-race-stop")) {
    exec_race_stop_resume_test(arguments[0]);
    quit(0);
  }
  if(initial[0]==2 && same(arguments[1],"exec-race-stop-quiesce")) {
    exec_race_stop_quiesce_test(arguments[0],0);
    quit(0);
  }
  if(initial[0]==2 && same(arguments[1],"exec-race-cont-quiesce")) {
    exec_race_stop_quiesce_test(arguments[0],1);
    quit(0);
  }
  if(initial[0]==2 && same(arguments[1],"exec-race-kill-quiesce")) {
    exec_race_kill_quiesce_test(arguments[0]);
    quit(0);
  }
  if(initial[0]==2 && same(arguments[1],"exec-race-signal-quiesce")) {
    exec_race_signal_quiesce_test(arguments[0]);
    quit(0);
  }
  if(initial[0]==2 && same(arguments[1],"exec-race-signal-success")) {
    exec_race_signal_success_test(arguments[0],0);
    quit(0);
  }
  if(initial[0]==2 && same(arguments[1],"exec-race-stop-success")) {
    exec_race_signal_success_test(arguments[0],1);
    quit(0);
  }
  if(initial[0]==2 && same(arguments[1],"exec-race-cont-success")) {
    exec_race_signal_success_test(arguments[0],2);
    quit(0);
  }
  if(initial[0]==2 && same(arguments[1],"exec-race-term-success")) {
    exec_race_signal_success_test(arguments[0],3);
    quit(0);
  }
  if(initial[0]==2 && same(arguments[1],"exec-race-cleartid")) {
    exec_race_signal_success_test(arguments[0],4);
    quit(0);
  }
  if(initial[0]==2 && same(arguments[1],"exec-race-kill-commit")) {
    exec_race_kill_commit_test(arguments[0]);
    quit(0);
  }
  if(initial[0]==4 && same(arguments[1],"thread-rollback-unexpected")) {
    print("linux_task: FAIL exec_writeback_rollback exec unexpectedly succeeded\n");
    quit(1);
  }
#endif
  if(initial[0]==4 && same(arguments[1],"thread-after-exec")) {
    long expected=argument_number(arguments[2]);
    long parent=argument_number(arguments[3]);
    CHECK(expected>0 && pid()==expected && tid()==expected && ppid()==parent);
    print("linux_task: PASS de_thread\n");
    quit(0);
  }
  if(initial[0]==4 && same(arguments[1],"identity-after-exec")) {
    long expected=argument_number(arguments[2]),parent=argument_number(arguments[3]);
    check_identity(expected,parent);
    CHECK(call(124,0,0,0,0,0,0)==0);check_identity(expected,parent);quit(0);
  }
  if(initial[0]==4 && same(arguments[1],"files-after-exec")) {
    int closed=argument_number(arguments[2]),retained=argument_number(arguments[3]);
    CHECK(closed>=0 && closed<NOFILE && retained>=0 && retained<NOFILE && closed!=retained);
    CHECK(call(25,closed,1,0,0,0,0)==-9);
    CHECK(call(25,retained,1,0,0,0,0)==0);
    close_file(retained);quit(0);
  }
  if(initial[0]==4+MM_LIFETIME_WORKERS && same(arguments[1],"mm-after-exec")) {
    for(int i=0;i<MM_LIFETIME_WORKERS;i++)wait_child(argument_number(arguments[i+2]));
    const char *path=arguments[2+MM_LIFETIME_WORKERS];
    word round=argument_number(arguments[3+MM_LIFETIME_WORKERS]);
    long fd=call(56,(word)-100,(word)path,0,0,0,0);CHECK(fd>=0);
    word contents[MM_LIFETIME_WORKERS];
    CHECK(call(63,fd,(word)contents,sizeof(contents),0,0,0)==sizeof(contents));
    close_file(fd);
    for(int i=0;i<MM_LIFETIME_WORKERS;i++)
      CHECK(contents[i]==~(0x71640000UL+round*MM_LIFETIME_WORKERS+i));
    // A stale last-live decision can leave the old VMA's mmap_refs behind.
    fd=call(56,(word)-100,(word)path,0x202,0,0,0);CHECK(fd>=0);
    close_file(fd);CHECK(call(35,(word)-100,(word)path,0,0,0,0)==0);
    quit(0);
  }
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
  const char *selected=initial[0]==2?arguments[1]:0;
  CHECK(initial[0]==1 || (initial[0]==2 &&
        (same(selected,"identity") || same(selected,"lifecycle") || same(selected,"lifecycle-files") ||
         same(selected,"lifecycle-pipe") || same(selected,"lifecycle-mm"))));
  const char *argument=(void *)initial[1];char self[128];int n=0;
  if(argument[0]!='/')self[n++]='/';
  for(int i=0;;i++){CHECK(n<sizeof(self));self[n++]=argument[i];if(!argument[i])break;}
  if(selected) {
    if(same(selected,"identity")) {
      tid_tests();identity_tests(self);exec_tests(self);
      print("linux_task: PASS identity\n");quit(0);
    }
    lifecycle_tests(self,selected);print("linux_task: PASS lifecycle\n");quit(0);
  }
  tid_tests();tid_pointer_tests();exec_tests(self);identity_tests(self);
  print("linux_task: clone/TID PASS\n");
  poll_pipe_tests();poll_pointer_tests();poll_time_tests();
  shared_context_tests();
  shared_sighand_tests(self);
  lifecycle_tests(self,0);
  print("linux_task: PASS clone/TID/ppoll/shared-context/sighand/lifecycle\n");quit(0);
}
