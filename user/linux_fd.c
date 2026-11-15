// Linux descriptor flags and close-on-exec; one standard ELF, without libc.
#include "syscall_arch.h"
#include "kernel/param.h"

typedef unsigned long word;
enum { AT_FDCWD = -100, O_CLOEXEC = 0x80000, O_LARGEFILE = 0x8000,
       F_DUPFD = 0, F_GETFD = 1, F_SETFD = 2, F_DUPFD_CLOEXEC = 1030 };
#define PAGE 4096UL

#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0, $sp\n b fd_entry\n");
#else
// The default linker may relax ordinary data addresses into gp-relative ones.
__asm__(".global _start\n_start:\n .option push\n .option norelax\n"
        " lla gp, __global_pointer$\n .option pop\n mv a0, sp\n tail fd_entry\n");
#endif

static char directory[64], path[80];
static long owner;
static int created;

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
{ word n=0; while(s[n])n++; call(64,1,(word)s,n,0,0,0); }
static void __attribute__((noreturn)) quit(int status)
{ call(94,status,0,0,0,0,0); for(;;){} }
static int number(char *out, word value)
{
  char reverse[24]; int n=0, length;
  do { reverse[n++]='0'+value%10; value/=10; } while(value);
  length=n;
  for(int i=0;n;)out[i++]=reverse[--n];
  out[length]=0;
  return length;
}
static void cleanup(void)
{
  // A failed fork child must not remove the parent's still-live fixture.
  if(created && owner==call(172,0,0,0,0,0,0)) {
    call(35,AT_FDCWD,(word)path,0,0,0,0);
    call(35,AT_FDCWD,(word)directory,0x200,0,0,0);
  }
}
static void check(int ok, int line)
{
  if(ok)return;
  char digits[24]; number(digits,line);
  print("linux_fd: FAIL line=");print(digits);print("\n");
  cleanup();quit(1);
}
#define CHECK(x) check(!!(x),__LINE__)
static long ctl(long fd, int cmd, word arg)
{ return call(25,fd,cmd,arg,0,0,0); }
static long open_file(int flags)
{ return call(56,AT_FDCWD,(word)path,flags,0600,0,0); }
static void close_file(long fd)
{ CHECK(call(57,fd,0,0,0,0,0)==0); }
static void read_byte(long fd, char expected)
{ char c=0; CHECK(call(63,fd,(word)&c,1,0,0,0)==1 && c==expected); }
static long duplicate(long fd)
{ return call(23,fd,0,0,0,0,0); }
static long duplicate_to(long fd, long target, int flags)
{ return call(24,fd,target,flags,0,0,0); }
static long fork_child(void)
{ long pid=call(220,17,0,0,0,0,0);CHECK(pid>=0);return pid; }
static void wait_child(long pid)
{ int status=-1;CHECK(call(260,pid,(word)&status,0,0,0,0)==pid && status==0); }
static int fd_count(void)
{
  int count=0;
  for(int fd=0;fd<NOFILE;fd++) {
    long flags=ctl(fd,F_GETFD,0);
    CHECK(flags==0 || flags==1 || flags==-9);
    count+=flags>=0;
  }
  return count;
}

static void duplicate_tests(void)
{
  long fd=open_file(O_CLOEXEC|O_LARGEFILE);CHECK(fd>=0);
  CHECK(ctl(fd,F_GETFD,0)==1);
  long copy=duplicate(fd);CHECK(copy>=0 && ctl(copy,F_GETFD,0)==0);
  read_byte(fd,'a');read_byte(copy,'b'); // Shared open file description offset.
  CHECK(ctl(copy,F_SETFD,1)==0 && ctl(fd,F_GETFD,0)==1);
  CHECK(ctl(fd,F_SETFD,0)==0 && ctl(copy,F_GETFD,0)==1);
  CHECK(ctl(fd,F_SETFD,0x100)==0 && ctl(fd,F_GETFD,0)==0);
  CHECK(ctl(fd,F_SETFD,0x101)==0 && ctl(fd,F_GETFD,0)==1);
  CHECK(ctl(fd,F_SETFD,0)==0);

  CHECK(ctl(40,F_GETFD,0)==-9 && ctl(41,F_GETFD,0)==-9);
  long plain=ctl(fd,F_DUPFD,40), flagged=ctl(fd,F_DUPFD_CLOEXEC,40);
  CHECK(plain==40 && flagged==41);
  CHECK(ctl(plain,F_GETFD,0)==0 && ctl(flagged,F_GETFD,0)==1);
  read_byte(plain,'c');read_byte(flagged,'d');
  CHECK(ctl(fd,F_DUPFD,(word)-1)==-22 && ctl(fd,F_DUPFD,NOFILE)==-22);
  CHECK(ctl(fd,F_DUPFD,1UL<<32)==-22);
  CHECK(ctl(fd,F_DUPFD_CLOEXEC,(word)-1)==-22);
  CHECK(ctl(fd,F_DUPFD_CLOEXEC,NOFILE)==-22);
  CHECK(ctl(fd,F_DUPFD_CLOEXEC,1UL<<32)==-22);
  for(int cmd=F_DUPFD;cmd<=F_SETFD;cmd++)CHECK(ctl(-1,cmd,0)==-9);
  CHECK(ctl(-1,F_DUPFD_CLOEXEC,0)==-9);
  CHECK(ctl(NOFILE,F_GETFD,0)==-9);
  close_file(plain);CHECK(ctl(fd,F_DUPFD,40)==40);close_file(40);
  close_file(flagged);

  long target=open_file(O_CLOEXEC);CHECK(target>=0);
  CHECK(duplicate_to(fd,fd,0)==-22 && duplicate_to(fd,fd,O_CLOEXEC)==-22);
  CHECK(duplicate_to(-1,-1,0)==-22); // Equal descriptor numbers take precedence.
  CHECK(duplicate_to(fd,target,4)==-22 && ctl(target,F_GETFD,0)==1);
  CHECK(duplicate_to(-1,target,0)==-9 && ctl(target,F_GETFD,0)==1);
  CHECK(duplicate_to(fd,-1,0)==-9 && duplicate_to(fd,NOFILE,0)==-9);
  read_byte(target,'a'); // Failed replacement retained the old description.
  CHECK(duplicate_to(fd,target,O_CLOEXEC)==target && ctl(target,F_GETFD,0)==1);
  read_byte(target,'e'); // Successful replacement now shares fd's offset.
  CHECK(duplicate_to(fd,target,0)==target && ctl(target,F_GETFD,0)==0);
  read_byte(fd,'f');read_byte(target,'g');
  CHECK(ctl(target,F_SETFD,1)==0);close_file(target);
  CHECK(open_file(0)==target && ctl(target,F_GETFD,0)==0); // Clear stale fd flag.
  close_file(target);close_file(copy);close_file(fd);
}

static void pipe_tests(void)
{
  int before=fd_count(), ends[2];
  for(int flagged=0;flagged<2;flagged++) {
    CHECK(call(59,(word)ends,flagged?O_CLOEXEC:0,0,0,0,0)==0);
    CHECK(ends[0]!=ends[1] && ctl(ends[0],F_GETFD,0)==flagged &&
          ctl(ends[1],F_GETFD,0)==flagged);
    CHECK(call(64,ends[1],(word)"P",1,0,0,0)==1);read_byte(ends[0],'P');
    close_file(ends[0]);close_file(ends[1]);
  }
  CHECK(call(59,(word)ends,4,0,0,0,0)==-22 && fd_count()==before);
  for(int i=0;i<4;i++)CHECK(call(59,0,O_CLOEXEC,0,0,0,0)==-14);
  CHECK(fd_count()==before);
  word page=call(222,0,2*PAGE,3,0x22,(word)-1,0);
  CHECK(page<(word)-4095 && call(215,page+PAGE,PAGE,0,0,0,0)==0);
  // The first integer is writable, the second is in an unmapped page.
  CHECK(call(59,page+PAGE-sizeof(int),O_CLOEXEC,0,0,0,0)==-14);
  CHECK(fd_count()==before && call(215,page,PAGE,0,0,0,0)==0);
}

static void capacity_tests(void)
{
  long fd=open_file(0);CHECK(fd>=0);
  long allocated[NOFILE];int used=0;
  while(used<NOFILE) {
    long next=ctl(fd,F_DUPFD_CLOEXEC,0);
    if(next==-24)break;
    CHECK(next>=0 && next<NOFILE && ctl(next,F_GETFD,0)==1);
    allocated[used++]=next;
  }
  CHECK(used>0 && used<NOFILE && fd_count()==NOFILE);
  CHECK(ctl(fd,F_DUPFD,0)==-24 && ctl(fd,F_DUPFD_CLOEXEC,0)==-24);
  CHECK(duplicate(fd)==-24);
  int ends[2];CHECK(call(59,(word)ends,O_CLOEXEC,0,0,0,0)==-24);
  long spare=allocated[--used];close_file(spare);
  CHECK(call(59,(word)ends,O_CLOEXEC,0,0,0,0)==-24); // One slot: partial rollback.
  CHECK(ctl(spare,F_GETFD,0)==-9 && fd_count()==NOFILE-1);
  CHECK(ctl(fd,F_DUPFD,spare)==spare && ctl(spare,F_GETFD,0)==0);
  close_file(spare);
  while(used)close_file(allocated[--used]);
  close_file(fd);
}

static void fork_tests(void)
{
  long fd=open_file(O_CLOEXEC);CHECK(fd>=0);
  long copy=duplicate(fd);CHECK(copy>=0);
  long pid=fork_child();
  if(!pid) {
    CHECK(ctl(fd,F_GETFD,0)==1 && ctl(copy,F_GETFD,0)==0);
    CHECK(ctl(fd,F_SETFD,0)==0 && ctl(copy,F_SETFD,1)==0);
    read_byte(fd,'a');quit(0);
  }
  wait_child(pid);
  CHECK(ctl(fd,F_GETFD,0)==1 && ctl(copy,F_GETFD,0)==0);
  read_byte(copy,'b');close_file(copy);close_file(fd);
}

static int parse_number(const char *s)
{
  int value=0;CHECK(*s);
  while(*s) { CHECK(*s>='0' && *s<='9');value=value*10+*s++-'0';CHECK(value<NOFILE); }
  return value;
}
static void after_exec(word *initial)
{
  CHECK(initial[0]==5);
  const char *mode=(void *)initial[2], expected[]="after-exec";
  for(int i=0;i<sizeof(expected);i++)CHECK(mode[i]==expected[i]);
  int keep=parse_number((void *)initial[3]);
  int closed=parse_number((void *)initial[4]);
  int high=parse_number((void *)initial[5]);
  CHECK(ctl(keep,F_GETFD,0)==0 && ctl(closed,F_GETFD,0)==-9 &&
        ctl(high,F_GETFD,0)==-9);
  read_byte(keep,'a');
  long copy=duplicate(keep);CHECK(copy==closed && ctl(copy,F_GETFD,0)==0);
  read_byte(copy,'b');read_byte(keep,'c');close_file(copy);close_file(keep);
  quit(0);
}

static void exec_tests(const char *self)
{
  long keep=open_file(0), closed=open_file(O_CLOEXEC);CHECK(keep>=0 && closed>=0);
  CHECK(ctl(NOFILE-1,F_GETFD,0)==-9);
  long high=ctl(keep,F_DUPFD_CLOEXEC,NOFILE-1);CHECK(high==NOFILE-1);
  int before=fd_count();
  char missing[96];int n=0;while(path[n]){missing[n]=path[n];n++;}
  const char suffix[]="/absent";for(int i=0;i<sizeof(suffix);i++)missing[n+i]=suffix[i];
  char *badargs[]={missing,0};
  CHECK(call(221,(word)missing,(word)badargs,0,0,0,0)<0);
  badargs[0]=path; // Existing, non-ELF file also fails without closing descriptors.
  CHECK(call(221,(word)path,(word)badargs,0,0,0,0)<0);
  CHECK(ctl(keep,F_GETFD,0)==0 && ctl(closed,F_GETFD,0)==1 &&
        ctl(high,F_GETFD,0)==1 && fd_count()==before);
  int ends[2];CHECK(call(59,(word)ends,O_CLOEXEC,0,0,0,0)==0);
  CHECK(ctl(ends[0],F_GETFD,0)==1 && ctl(ends[1],F_GETFD,0)==1);
  long pid=fork_child();
  if(!pid) {
    char kept[24], gone[24], upper[24];
    number(kept,keep);number(gone,closed);number(upper,high);
    char *args[]={(char *)self,"after-exec",kept,gone,upper,0};
    call(221,(word)self,(word)args,0,0,0,0);CHECK(0);
  }
  close_file(ends[1]);
  wait_child(pid);
  // A slot removed without fileclose would leave the writer reference alive.
  char byte;CHECK(call(63,ends[0],(word)&byte,1,0,0,0)==0);close_file(ends[0]);
  CHECK(ctl(keep,F_GETFD,0)==0 && ctl(closed,F_GETFD,0)==1 && ctl(high,F_GETFD,0)==1);
  read_byte(keep,'d');read_byte(closed,'a');
  close_file(high);close_file(closed);close_file(keep);
}

void __attribute__((noreturn)) fd_entry(word *initial)
{
  if(initial[0]==5)after_exec(initial);
  CHECK(initial[0]==1);
  const char *argument=(void *)initial[1];char self[128];int offset=0;
  if(argument[0]!='/')self[offset++]='/';
  for(int i=0;;i++) { CHECK(offset<sizeof(self));self[offset++]=argument[i];if(!argument[i])break; }
  int initial_fds=fd_count();
  owner=call(172,0,0,0,0,0,0);CHECK(owner>0);
  const char prefix[]="/fdtest-";int n=0;
  while(prefix[n]){directory[n]=prefix[n];n++;}
  n+=number(directory+n,owner);
  CHECK(call(34,AT_FDCWD,(word)directory,0700,0,0,0)==0);created=1;
  for(int i=0;i<n;i++)path[i]=directory[i];
  const char suffix[]="/file";for(int i=0;i<sizeof(suffix);i++)path[n+i]=suffix[i];
  long fd=open_file(0xc2|O_LARGEFILE);CHECK(fd>=0);
  const char data[]="abcdefghijklmnopqrstuvwxyz";
  CHECK(call(64,fd,(word)data,sizeof(data)-1,0,0,0)==sizeof(data)-1);close_file(fd);
  duplicate_tests();pipe_tests();capacity_tests();fork_tests();exec_tests(self);
  CHECK(fd_count()==initial_fds);
  CHECK(call(35,AT_FDCWD,(word)path,0,0,0,0)==0);
  CHECK(call(35,AT_FDCWD,(word)directory,0x200,0,0,0)==0);created=0;
  print("linux_fd: PASS flags/dup/pipe/fork/exec\n");quit(0);
}
