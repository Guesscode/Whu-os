#include "syscall_arch.h"

// Optional standard-Linux launcher for the five original stage-8 invocations.
// A successful launcher is lifecycle evidence, never a substitute for Pass!.
typedef unsigned long word;
#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0, $sp\n b libctest_entry\n");
#define ALIAS_DIR "/lib64"
#define ALIAS_PATH "/lib64/ld-musl-loongarch-lp64d.so.1"
#else
__asm__(".global _start\n_start:\n"
        " .option push\n .option norelax\n lla gp, __global_pointer$\n .option pop\n"
        " mv a0, sp\n tail libctest_entry\n");
#define ALIAS_DIR "/lib"
#define ALIAS_PATH "/lib/ld-musl-riscv64-sf.so.1"
#endif
#define ALIAS_TARGET "/musl/lib/libc.so"

static long call(word nr,word x0,word x1,word x2,word x3,word x4)
{
  register word a0 asm(UREG("a0"))=x0,a1 asm(UREG("a1"))=x1;
  register word a2 asm(UREG("a2"))=x2,a3 asm(UREG("a3"))=x3;
  register word a4 asm(UREG("a4"))=x4,a7 asm(UREG("a7"))=nr;
  asm volatile(USER_SYSCALL : "+r"(a0) : "r"(a1),"r"(a2),"r"(a3),
               "r"(a4),"r"(a7) : "memory");
  return a0;
}
static int equal(const char *a,const char *b)
{ while(*a && *a==*b) {a++;b++;} return *a==*b; }
static char *copy(char *d,const char *s)
{ while((*d=*s++)) d++;return d; }
static void clear(void *data,word size)
{ volatile unsigned char *p=data;while(size--) *p++=0; }
static char *number(char *out,long value)
{
  char reverse[24];int n=0;word v=value;
  if(value<0) {*out++='-';v=0-v;}
  do {reverse[n++]='0'+v%10;v/=10;} while(v);
  while(n) *out++=reverse[--n];
  *out=0;return out;
}
static void __attribute__((noreturn)) finish(int status)
{ call(94,status,0,0,0,0);for(;;){} }
static char line[512],*cursor;
static const char *libc,*mode,*test;
static void record(const char *stage)
{
  cursor=copy(line,"linux-libctest: ");cursor=copy(cursor,stage);
  cursor=copy(cursor," ");cursor=copy(cursor,libc);
  cursor=copy(cursor," ");cursor=copy(cursor,mode);
  cursor=copy(cursor," ");cursor=copy(cursor,test);
}
static void field(const char *key,const char *value)
{ cursor=copy(cursor," ");cursor=copy(cursor,key);cursor=copy(cursor,"=");cursor=copy(cursor,value); }
static void numeric(const char *key,long value)
{ cursor=copy(cursor," ");cursor=copy(cursor,key);cursor=copy(cursor,"=");cursor=number(cursor,value); }
static void emit(void)
{
  *cursor++='\n';char *p=line;
  while(p<cursor) {
    long n=call(64,1,(word)p,cursor-p,0,0);
    if(n==-4) continue;
    if(n<=0) finish(1);
    p+=n;
  }
}
static void error(const char *stage,long rc)
{ record("error");field("stage",stage);numeric("rc",rc);emit(); }

struct stat64 {
  word dev,ino;unsigned int mode,nlink,uid,gid;word rdev,pad1;
  long size;int blksize,pad2;
  long blocks,atime,atime_ns,mtime,mtime_ns,ctime,ctime_ns;
  unsigned int unused[2];
};
_Static_assert(sizeof(struct stat64)==128 &&
               __builtin_offsetof(struct stat64,mode)==16,"Linux generic stat");
struct object {int owned,verified;word dev,ino,type;};
struct alias_state {struct object dir,link,tmp;};
static long identity(const char *path,struct stat64 *st)
{ return call(79,-100,(word)path,(word)st,0x100,0); }
static int matches_target(void)
{
  char target[128];long n=call(78,-100,(word)ALIAS_PATH,(word)target,sizeof(target)-1,0);
  if(n<0) return 0;
  target[n]=0;return equal(target,ALIAS_TARGET);
}
static int remember(struct object *obj,const char *path,word type)
{
  struct stat64 st;long rc=identity(path,&st);
  if(rc<0) {error("identity",rc);return -1;}
  if((st.mode&0170000)!=type) {error("object-type",-17);return -1;}
  obj->dev=st.dev;obj->ino=st.ino;obj->type=type;obj->verified=1;
  return 0;
}
static int directory_prepare(struct object *obj,const char *path,int mode)
{
  long rc=call(34,-100,(word)path,mode,0,0);
  if(rc<0 && rc!=-17) {error("directory-create",rc);return -1;}
  obj->owned=rc==0;
  return remember(obj,path,0040000);
}
static int alias_prepare(struct alias_state *state)
{
  if(directory_prepare(&state->dir,ALIAS_DIR,0755)<0) return -1;
  long rc=call(36,(word)ALIAS_TARGET,-100,(word)ALIAS_PATH,0,0);
  if(rc<0 && rc!=-17) {error("link-create",rc);return -1;}
  state->link.owned=rc==0;
  if(remember(&state->link,ALIAS_PATH,0120000)<0) return -1;
  if(!matches_target()) {error("link-target",-17);return -1;}
  return 0;
}
static int remove_owned(struct object *obj,const char *path,int directory)
{
  if(!obj->owned) return 0;
  struct stat64 st;
  // This check is bounded to the private single-workload VM. It is not an
  // atomic defense against another writer renaming the object before unlink.
  if(!obj->verified || identity(path,&st)<0 || st.dev!=obj->dev ||
     st.ino!=obj->ino || (st.mode&0170000)!=obj->type ||
     (!directory && !matches_target())) {error("cleanup-identity",-17);return -1;}
  long rc=call(35,-100,(word)path,directory?0x200:0,0,0);
  if(rc<0) {error("cleanup-remove",rc);return -1;}
  obj->owned=0;return 0;
}
static int alias_cleanup(struct alias_state *state)
{
  int failed=remove_owned(&state->link,ALIAS_PATH,0)<0;
  if(!failed && remove_owned(&state->dir,ALIAS_DIR,1)<0) failed=1;
  if(remove_owned(&state->tmp,"/tmp",1)<0) failed=1;
  return failed?-1:0;
}
static const char *ownership(struct object *obj)
{ return obj->owned?"new":obj->verified?"borrowed":"none"; }
static void prepared(struct alias_state *state,int ok,int alias)
{
  record("prepare");field("status",ok?"ok":"failed");
  field("dir",ownership(&state->dir));numeric("dir_dev",state->dir.dev);
  numeric("dir_ino",state->dir.ino);numeric("dir_type",state->dir.type);
  field("link",ownership(&state->link));numeric("link_dev",state->link.dev);
  numeric("link_ino",state->link.ino);numeric("link_type",state->link.type);
  field("target",alias?ALIAS_TARGET:"none");
  field("tmp",ownership(&state->tmp));numeric("tmp_dev",state->tmp.dev);
  numeric("tmp_ino",state->tmp.ino);numeric("tmp_type",state->tmp.type);emit();
}
static int supported(const char *name)
{
  // Scope validation only; all five use the same unmodified runner path.
  static const char *names[]={"argv","clock_gettime","env","fdopen","string"};
  for(unsigned i=0;i<sizeof(names)/sizeof(names[0]);i++)
    if(equal(name,names[i])) return 1;
  return 0;
}

void __attribute__((noreturn)) libctest_entry(word *stack)
{
  if(stack[0]!=4) finish(2);
  libc=(char *)stack[2];mode=(char *)stack[3];test=(char *)stack[4];
  if((!equal(libc,"musl") && !equal(libc,"glibc")) ||
     (!equal(mode,"static") && !equal(mode,"dynamic")) || !supported(test)) finish(2);
  int musl=equal(libc,"musl"),dynamic=equal(mode,"dynamic"),alias=musl&&dynamic;
  char *directory=musl?"/musl":"/glibc";
  char *program=musl?"/musl/runtest.exe":"/glibc/runtest.exe";
  char *argv[]={"./runtest.exe","-w",dynamic?"entry-dynamic.exe":"entry-static.exe",(char *)test,0};
  char *empty[]={0},*glibc_env[]={"LD_LIBRARY_PATH=/glibc/lib",0};
  char **env=(!musl&&dynamic)?glibc_env:empty;
  struct alias_state state;clear(&state,sizeof(state));
  record("begin");field("env",env==empty?"empty":"LD_LIBRARY_PATH=/glibc/lib");
  field("alias",alias?ALIAS_PATH:"none");emit();
  // All selected invocations receive the same real temporary directory. This
  // is runtime preparation, not a per-test success branch or a kernel alias.
  int failed=directory_prepare(&state.tmp,"/tmp",0777)<0;
  if(!failed && alias && alias_prepare(&state)<0) failed=1;
  prepared(&state,!failed,alias);
  int pipes[2]={-1,-1},raw=-1,children=0;
  long writer_flags=-1;
  long pid=-1,rc;
  if(!failed) {
    // No CLOEXEC: the original runner and its single entry retain the writer.
    // Fixed argv/clock_gettime/env/fdopen/string and entry.c do not close unknown
    // fds or spawn background work. EOF after runner wait covers even its
    // waitpid-error path (which also returns 1); ECHILD alone cannot do that.
    rc=call(59,(word)pipes,0,0,0,0);
    if(rc<0) {error("lifetime-pipe",rc);failed=1;}
    else {
      writer_flags=call(25,pipes[1],1,0,0,0); // F_GETFD, not F_GETFL.
      if(writer_flags!=0) {error("lifetime-flags",writer_flags);failed=1;}
    }
  }
  record("lifetime");numeric("writer",pipes[1]);
  numeric("cloexec",writer_flags);emit();
  if(!failed) {
    pid=call(220,17,0,0,0,0);
    if(pid==0) {
      rc=call(57,pipes[0],0,0,0,0);
      if(rc<0) {error("child-close",rc);finish(126);}
      rc=call(49,(word)directory,0,0,0,0);
      if(rc<0) {error("child-cwd",rc);finish(126);}
      rc=call(221,(word)program,(word)argv,(word)env,0,0);
      error("child-exec",rc);finish(127);
    }
    if(pid<0) {error("runner-clone",pid);failed=1;}
  }
  if(pipes[1]>=0) {
    rc=call(57,pipes[1],0,0,0,0);
    if(rc<0) {error("parent-close",rc);failed=1;}
  }
  if(pid>0) {
    do {rc=call(260,pid,(word)&raw,0,0,0);} while(rc==-4);
    if(rc!=pid) {error("runner-wait",rc);failed=1;raw=-1;}
    if(raw!=256) failed=1;
    if(!failed) {
      char byte;do {rc=call(63,pipes[0],(word)&byte,1,0,0);} while(rc==-4);
      if(rc==0) children=1;
      else {error("lifetime-drain",rc);failed=1;}
    }
  }
  if(pipes[0]>=0) {
    rc=call(57,pipes[0],0,0,0,0);
    if(rc<0) {error("lifetime-close",rc);failed=1;}
  }
  record("runner");numeric("raw",raw);
  numeric("exit",raw<0?255:(raw&127)?128+(raw&127):(raw>>8)&255);emit();
  // Abnormal runner/wait/pipe paths cannot prove all descendants have stopped.
  // Leave aliases intact and let the host terminate this private VM.
  const char *cleanup="deferred";
  if(pid<=0 || children) cleanup=alias_cleanup(&state)<0?"failed":"ok";
  if(!equal(cleanup,"ok")) failed=1;
  record("cleanup");field("status",cleanup);
  field("children",children?"closed":pid<=0?"not-started":"deferred");emit();
  record("end");numeric("status",failed?1:0);emit();finish(failed?1:0);
}
