#include "syscall_arch.h"

// Optional Linux-ABI launcher. Official scripts and supplemental assertions
// are separate evidence; the host still validates all nine wrapper records.
typedef unsigned long word;
#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0, $sp\n b lua_entry\n");
#else
__asm__(".global _start\n_start:\n"
        " .option push\n .option norelax\n lla gp, __global_pointer$\n .option pop\n"
        " mv a0, sp\n tail lua_entry\n");
#endif

static long call(word nr, word x0, word x1, word x2, word x3, word x4)
{
  register word a0 asm(UREG("a0"))=x0, a1 asm(UREG("a1"))=x1;
  register word a2 asm(UREG("a2"))=x2, a3 asm(UREG("a3"))=x3;
  register word a4 asm(UREG("a4"))=x4, a7 asm(UREG("a7"))=nr;
  asm volatile(USER_SYSCALL : "+r"(a0) : "r"(a1), "r"(a2), "r"(a3),
               "r"(a4), "r"(a7) : "memory");
  return a0;
}

static word length(const char *s) { word n=0; while(s[n]) n++; return n; }
static int equal(const char *a,const char *b)
{ while(*a && *a==*b) {a++;b++;} return *a==*b; }
static char *copy(char *d,const char *s)
{ while((*d=*s++)) d++; return d; }
static char *decimal(char *out,word value)
{
  char reverse[24]; int n=0;
  do {reverse[n++]='0'+value%10;value/=10;} while(value);
  while(n) *out++=reverse[--n];
  *out=0; return out;
}
static int write_all(int fd,const char *s,word n)
{
  while(n) {
    long wrote=call(64,fd,(word)s,n,0,0);
    if(wrote==-4) continue;
    if(wrote<=0) return -1;
    s+=wrote;n-=wrote;
  }
  return 0;
}
static void print(const char *s) { write_all(1,s,length(s)); }
static void number(word n) { char s[24];decimal(s,n);print(s); }
static void __attribute__((noreturn)) finish(int status)
{ call(94,status,0,0,0,0);for(;;){} }
static long wait_status(long pid)
{
  int status=-1;long rc;
  do {rc=call(260,pid,(word)&status,0,0,0);} while(rc==-4);
  return rc==pid?status:-1;
}
static int exit_code(long status)
{ return status<0?255:(status&127)?128+(status&127):(status>>8)&255; }
static long run(char *program,char *const *argv,char **env,char *cwd)
{
  long pid=call(220,17,0,0,0,0);
  if(!pid) {
    if(cwd && call(49,(word)cwd,0,0,0,0)<0) finish(126);
    call(221,(word)program,(word)argv,(word)env,0,0);
    finish(127);
  }
  return pid<0?-1:wait_status(pid);
}

// The script names /bin/busybox. Install an ordinary link to the selected
// disk binary, preserving pre-existing objects and tracking only our creations.
struct stat64 {
  word dev,ino; unsigned int mode,nlink,uid,gid; word rdev,pad1;
  long size; int blksize,pad2;
  long blocks,atime,atime_ns,mtime,mtime_ns,ctime,ctime_ns;
  unsigned int unused[2];
};
_Static_assert(sizeof(struct stat64)==128 &&
               __builtin_offsetof(struct stat64,mode)==16,"Linux generic stat");
struct alias_state { int bin,link; word bin_dev,bin_ino,link_dev,link_ino; };
static int link_matches(char *program)
{
  char target[128];
  long n=call(78,-100,(word)"/bin/busybox",(word)target,sizeof(target)-1,0);
  if(n<0) return 0;
  target[n]=0;return equal(target,program);
}
static const char *alias_prepare(struct alias_state *owned,char *program)
{
  struct stat64 st;
  long rc=call(34,-100,(word)"/bin",0755,0,0);
  if(rc<0 && rc!=-17) return "bin-mkdir";
  if(rc==0) owned->bin=1;
  if(call(79,-100,(word)"/bin",(word)&st,0x100,0)<0 ||
     (st.mode&0170000)!=0040000) return "bin-conflict";
  if(owned->bin) {owned->bin_dev=st.dev;owned->bin_ino=st.ino;owned->bin=2;}
  rc=call(36,(word)program,-100,(word)"/bin/busybox",0,0);
  if(rc<0 && rc!=-17) return "alias-create";
  if(rc==0) owned->link=1;
  if(call(79,-100,(word)"/bin/busybox",(word)&st,0x100,0)<0 ||
     (st.mode&0170000)!=0120000) return "alias-conflict";
  if(owned->link) {owned->link_dev=st.dev;owned->link_ino=st.ino;owned->link=2;}
  if(!link_matches(program)) return "alias-target";
  return 0;
}
static const char *alias_cleanup(struct alias_state *owned,char *program)
{
  // run() waits synchronously, but a failed wait must never remove a live
  // child's interpreter. Reap any remaining zombies before checking ECHILD.
  long child;
  do {child=call(260,-1,0,1,0,0);} while(child>0 || child==-4);
  if(child!=-10) return "alias-children";
  struct stat64 st;
  if(owned->link) {
    if(owned->link!=2 ||
       call(79,-100,(word)"/bin/busybox",(word)&st,0x100,0)<0 ||
       st.dev!=owned->link_dev || st.ino!=owned->link_ino ||
       (st.mode&0170000)!=0120000 || !link_matches(program)) return "alias-changed";
    if(call(35,-100,(word)"/bin/busybox",0,0,0)<0) return "alias-unlink";
    owned->link=0;
  }
  if(owned->bin) {
    if(owned->bin!=2 || call(79,-100,(word)"/bin",(word)&st,0x100,0)<0 ||
       st.dev!=owned->bin_dev || st.ino!=owned->bin_ino ||
       (st.mode&0170000)!=0040000) return "bin-changed";
    if(call(35,-100,(word)"/bin",0x200,0,0)<0) return "bin-rmdir";
    owned->bin=0;
  }
  return 0;
}

// All numeric work remains in the actual disk Lua/libm. The timestamp is
// returned to the parent, which checks it against real clock_gettime calls.
static const char checks[]=
  "local t=os.time(); assert(type(t)=='number')\n"
  "local d=assert(os.date('*t',t)); assert(d.year>=1970 and d.month>=1 and d.month<=12)\n"
  "assert(d.day>=1 and d.day<=31 and d.hour>=0 and d.hour<24 and d.min>=0 and d.min<60 and d.sec>=0 and d.sec<=60)\n"
  "assert(os.time(d)==t); assert(os.date('!%Y-%m-%d %H:%M:%S',t)==os.date('%Y-%m-%d %H:%M:%S',t))\n"
  "local f=assert(io.open('data','wb')); assert(f:write('whu\\0lua\\n')); assert(f:close())\n"
  "f=assert(io.open('data','rb')); assert(f:read('*a')=='whu\\0lua\\n'); assert(f:close())\n"
  "assert(os.remove('data')); local absent,msg,err=io.open('data','rb'); assert(absent==nil and err==2)\n"
  "assert(math.max(2,3,2,14,2,30,-3)==30 and math.min(2,3,2,14,2,30,-3)==-3)\n"
  "math.randomseed(t); local first=math.random(); assert(first>=0 and first<1)\n"
  "for i=1,32 do local r=math.random(); assert(r>=0 and r<1); r=math.random(-3,3); assert(r>=-3 and r<=3 and r==math.floor(r)) end\n"
  "math.randomseed(t); assert(math.random()==first)\n"
  "assert(math.floor(5.6)==5 and math.ceil(5.6)==6 and math.floor(-5.6)==-6 and math.ceil(-5.6)==-5)\n"
  "assert(math.abs(math.sin(math.rad(30))-0.5)<=1e-12)\n"
  "local a={20,10,2,3,4,89,20,33,2,3}; local b={2,2,3,3,4,10,20,20,33,89}; table.sort(a)\n"
  "assert(#a==#b); for i=1,#b do assert(a[i]==b[i]) end\n"
  "assert(string.len('Jelly Think')==11 and string.rep('ab',2)=='abab')\n"
  "assert(string.lower('Jelly Think')=='jelly think' and string.upper('Jelly Think')=='JELLY THINK')\n"
  "local ok=pcall(assert,false); assert(ok==false)\n"
  "f=assert(io.open('time','w')); assert(f:write(string.format('%.0f\\n',t))); assert(f:close()); os.exit(0)\n";

struct timespec64 { long sec,nsec; };
static int realtime(struct timespec64 *t)
{ return call(113,0,(word)t,0,0,0)==0 && t->sec>=0 && t->nsec>=0 && t->nsec<1000000000L; }

static const char *semantics(char *program,char *directory,char **env)
{
  // Verify a real nonzero Lua exit before relying on its assertion result.
  static char *const negative[]={"lua","-e","os.exit(7)",0};
  if(run(program,negative,env,directory)!=0x700) return "exit7";
  if(call(49,(word)directory,0,0,0,0)<0) return "directory";
  char name[48],*suffix=decimal(copy(name,".lua-"),call(172,0,0,0,0,0));
  *suffix++='-';long made=-17;
  for(unsigned attempt=0;attempt<32 && made==-17;attempt++) {
    decimal(suffix,attempt);made=call(34,-100,(word)name,0700,0,0);
  }
  if(made<0) return "mkdir";
  const char *failure=0;int entered=0;long fd=-1;
  if(call(49,(word)name,0,0,0,0)<0) {failure="cwd";goto cleanup;}
  entered=1;
  fd=call(56,-100,(word)"checks.lua",0x800c1,0600,0);
  if(fd<0) {failure="script-open";goto cleanup;}
  int wrote=write_all(fd,checks,sizeof(checks)-1);
  long closed=call(57,fd,0,0,0,0);fd=-1;
  if(wrote<0 || closed<0) {failure="script-write";goto cleanup;}
  struct timespec64 before,after;
  if(!realtime(&before)) {failure="clock-before";goto cleanup;}
  static char *const argv[]={"lua","checks.lua",0};
  if(run(program,argv,env,0)!=0) {failure="lua-assertions";goto cleanup;}
  if(!realtime(&after)) {failure="clock-after";goto cleanup;}
  fd=call(56,-100,(word)"time",0x80000,0,0);
  if(fd<0) {failure="time-open";goto cleanup;}
  char stamp[24];word used=0;long n=0;
  while(used<sizeof(stamp)) {
    n=call(63,fd,(word)(stamp+used),sizeof(stamp)-used,0,0);
    if(n==-4) continue;
    if(n<=0) break;
    used+=n;
  }
  closed=call(57,fd,0,0,0,0);fd=-1;
  if(n<0 || closed<0 || used<2 || used==sizeof(stamp) || stamp[used-1]!='\n') {
    failure="time-read";goto cleanup;
  }
  word seconds=0;
  for(word i=0;i+1<used;i++) {
    if(stamp[i]<'0' || stamp[i]>'9' || seconds>(~0UL-(stamp[i]-'0'))/10) {
      failure="time-format";goto cleanup;
    }
    seconds=seconds*10+stamp[i]-'0';
  }
  if(seconds<(word)before.sec || seconds>(word)after.sec) failure="time-source";

cleanup:
  if(fd>=0 && call(57,fd,0,0,0,0)<0 && !failure) failure="close";
  if(entered) {
    const char *files[]={"data","time","checks.lua"};
    for(unsigned i=0;i<sizeof(files)/sizeof(files[0]);i++) {
      long rc=call(35,-100,(word)files[i],0,0,0);
      if(rc<0 && rc!=-2 && !failure) failure="unlink";
    }
    if(call(49,(word)directory,0,0,0,0)<0) return "cleanup-cwd";
  }
  if(call(35,-100,(word)name,0x200,0,0)<0 && !failure) failure="rmdir";
  return failure;
}

void __attribute__((noreturn)) lua_entry(word *stack)
{
  if(stack[0]!=2 || (!equal((char *)stack[2],"musl") && !equal((char *)stack[2],"glibc"))) {
    print("usage: linux_lua <musl|glibc>\n");finish(2);
  }
  int musl=equal((char *)stack[2],"musl");char *libc=musl?"musl":"glibc";
  char *directory=musl?"/musl":"/glibc";
  char *busybox=musl?"/musl/busybox":"/glibc/busybox";
  char *lua=musl?"/musl/lua":"/glibc/lua";
  char *env[]={musl?"PATH=/musl/bin:/musl":"PATH=/glibc/bin:/glibc","LC_ALL=C","TZ=UTC0",0};
  static char *const argv[]={"busybox","sh","./lua_testcode.sh",0};
  struct alias_state owned={0,0,0,0,0,0};
  const char *failure=alias_prepare(&owned,busybox);
  long status=-1;
  if(!failure) {
    status=run(busybox,argv,env,directory);
    if(status==0) failure=semantics(lua,directory,env);
  }
  const char *cleanup=alias_cleanup(&owned,busybox);
  if(!failure) failure=cleanup;
  if(status==0) {
    print("linux-lua: ");print(libc);print(" semantics ");
    if(failure) {print("FAIL stage=");print(failure);}
    else print("PASS date file maxmin random round sin sort strings exit");
    print("\n");
  } else if(failure) {
    print("linux-lua: ");print(libc);print(" launcher FAIL stage=");print(failure);print("\n");
  }
  print("linux-lua: ");print(libc);print(" exit=");number(exit_code(status));print("\n");
  finish(status==0 && !failure?0:1);
}
