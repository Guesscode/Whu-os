#include "syscall_arch.h"
#include "kernel/param.h"

// Standard-Linux launcher for the five stage-8 invocations or the complete
// unchanged disk script. Full-suite lifecycle checks require a private VM
// with one workload and stable native parent/watchdog processes.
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
struct alias_state {struct object dir,link,tmp,dev,shm;
  struct object unwind_parent,unwind_dir,unwind_link;};
static long identity(const char *path,struct stat64 *st)
{ return call(79,-100,(word)path,(word)st,0x100,0); }
static int link_matches(const char *path,const char *expected)
{
  char target[128];long n=call(78,-100,(word)path,(word)target,sizeof(target)-1,0);
  if(n<0) return 0;
  target[n]=0;return equal(target,expected);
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

// Installed source-built unwind runtime, exposed through ordinary file links.
#define UNWIND_SOURCE "/libgcc_s.so.1"
#if defined(__loongarch__)
#define UNWIND_PARENT "/usr"
#define UNWIND_DIR "/usr/lib64"
#define UNWIND_PATH "/usr/lib64/libgcc_s.so.1"
#define UNWIND_MACHINE 258
#define UNWIND_ABI_MASK 0x3ffU
#define UNWIND_ABI 0x43U
#else
#define UNWIND_DIR "/lib"
#define UNWIND_PATH "/lib/libgcc_s.so.1"
#define UNWIND_MACHINE 243
#define UNWIND_ABI_MASK 0x7U
#define UNWIND_ABI 0x5U
#endif
static unsigned int unwind_u16(const unsigned char *p)
{ return (unsigned int)p[0] | (unsigned int)p[1]<<8; }
static unsigned int unwind_u32(const unsigned char *p)
{ return unwind_u16(p) | (unsigned int)unwind_u16(p+2)<<16; }
static int unwind_source_check(void)
{
  struct stat64 named,opened;
  long rc=identity(UNWIND_SOURCE,&named);
  if(rc<0) {error("unwind-source",rc);return -1;}
  if((named.mode&0170000)!=0100000 || named.size<64 || named.size>268*1024) {
    error("unwind-source-type",-8);return -1;
  }
  long fd=call(56,-100,(word)UNWIND_SOURCE,0x80000,0,0);
  if(fd<0) {error("unwind-source-open",fd);return -1;}
  int failed=0;
  rc=call(80,fd,(word)&opened,0,0,0);
  if(rc<0) {error("unwind-source-stat",rc);failed=1;}
  else if(opened.dev!=named.dev || opened.ino!=named.ino ||
          (opened.mode&0170000)!=0100000 || opened.size!=named.size) {
    error("unwind-source-identity",-17);failed=1;
  }
  unsigned char header[64];word used=0;
  while(!failed && used<sizeof(header)) {
    rc=call(63,fd,(word)(header+used),sizeof(header)-used,0,0);
    if(rc==-4)continue;
    if(rc<=0) {error("unwind-source-read",rc<0?rc:-8);failed=1;break;}
    used+=rc;
  }
  rc=call(57,fd,0,0,0,0);
  if(rc<0) {error("unwind-source-close",rc);failed=1;}
  if(failed)return -1;
  if(header[0]!=0x7f || header[1]!='E' || header[2]!='L' || header[3]!='F' ||
     header[4]!=2 || header[5]!=1 || header[6]!=1 ||
     (header[7]!=0 && header[7]!=3) || unwind_u16(header+16)!=3 ||
     unwind_u16(header+18)!=UNWIND_MACHINE || unwind_u32(header+20)!=1 ||
     (unwind_u32(header+48)&UNWIND_ABI_MASK)!=UNWIND_ABI) {
    error("unwind-source-elf",-8);return -1;
  }
  return 0;
}
static int unwind_prepare(struct alias_state *state)
{
  if(!equal(libc,"glibc"))return 0;
  if(unwind_source_check()<0)return -1;
#ifdef UNWIND_PARENT
  if(directory_prepare(&state->unwind_parent,UNWIND_PARENT,0755)<0)return -1;
#endif
  if(directory_prepare(&state->unwind_dir,UNWIND_DIR,0755)<0)return -1;
  long rc=call(36,(word)UNWIND_SOURCE,-100,(word)UNWIND_PATH,0,0);
  if(rc<0 && rc!=-17) {error("unwind-link-create",rc);return -1;}
  state->unwind_link.owned=rc==0;
  if(remember(&state->unwind_link,UNWIND_PATH,0120000)<0)return -1;
  if(!link_matches(UNWIND_PATH,UNWIND_SOURCE)) {
    error("unwind-link-target",-17);return -1;
  }
  return 0;
}

static int alias_prepare(struct alias_state *state)
{
  if(directory_prepare(&state->dir,ALIAS_DIR,0755)<0) return -1;
  long rc=call(36,(word)ALIAS_TARGET,-100,(word)ALIAS_PATH,0,0);
  if(rc<0 && rc!=-17) {error("link-create",rc);return -1;}
  state->link.owned=rc==0;
  if(remember(&state->link,ALIAS_PATH,0120000)<0) return -1;
  if(!link_matches(ALIAS_PATH,ALIAS_TARGET)) {error("link-target",-17);return -1;}
  return 0;
}
static int resources_prepare(struct alias_state *state)
{
  // Ordinary writable runtime directories. shm_open resolves names beneath
  // /dev/shm; it does not require a new anonymous shared-memory model here.
  // Use the same real filesystem, identity checks and owned-only cleanup as tmp.
  if(directory_prepare(&state->tmp,"/tmp",0777)<0 ||
     directory_prepare(&state->dev,"/dev",0755)<0 ||
     directory_prepare(&state->shm,"/dev/shm",01777)<0)return -1;
  return unwind_prepare(state);
}
static int remove_owned(struct object *obj,const char *path,int directory,const char *target)
{
  if(!obj->owned) return 0;
  struct stat64 st;
  // This check is bounded to the private single-workload VM. It is not an
  // atomic defense against another writer renaming the object before unlink.
  if(!obj->verified || identity(path,&st)<0 || st.dev!=obj->dev ||
     st.ino!=obj->ino || (st.mode&0170000)!=obj->type ||
     (obj->type==0120000 && (!target || !link_matches(path,target)))) {error("cleanup-identity",-17);return -1;}
  long rc=call(35,-100,(word)path,directory?0x200:0,0,0);
  if(rc<0) {error("cleanup-remove",rc);return -1;}
  obj->owned=0;return 0;
}

#include "linux_libctest_locale.h"

static int unwind_cleanup(struct alias_state *state)
{
  // Reached only after the existing child-lifetime proof; installed source is
  // persistent. Never remove borrowed or unverified/changed objects.
  if(remove_owned(&state->unwind_link,UNWIND_PATH,0,UNWIND_SOURCE)<0)return -1;
  if(remove_owned(&state->unwind_dir,UNWIND_DIR,1,0)<0)return -1;
#ifdef UNWIND_PARENT
  if(remove_owned(&state->unwind_parent,UNWIND_PARENT,1,0)<0)return -1;
#endif
  return 0;
}

static int alias_cleanup(struct alias_state *state)
{
  int failed=remove_owned(&state->link,ALIAS_PATH,0,ALIAS_TARGET)<0;
  if(!failed && remove_owned(&state->dir,ALIAS_DIR,1,0)<0) failed=1;
  if(unwind_cleanup(state)<0) failed=1;
  if(remove_owned(&state->tmp,"/tmp",1,0)<0) failed=1;
  if(remove_owned(&state->shm,"/dev/shm",1,0)<0) failed=1;
  if(remove_owned(&state->dev,"/dev",1,0)<0) failed=1;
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

static int
shell_prepare(struct alias_state *state,const char *busybox)
{
  if(directory_prepare(&state->dir,"/bin",0755)<0) return -1;
  long rc=call(36,(word)busybox,-100,(word)"/bin/sh",0,0);
  if(rc<0 && rc!=-17) {error("shell-link-create",rc);return -1;}
  state->link.owned=rc==0;
  if(remember(&state->link,"/bin/sh",0120000)<0) return -1;
  if(!link_matches("/bin/sh",busybox)) {error("shell-link-target",-17);return -1;}
  return 0;
}

static void
shell_prepared(struct alias_state *state,const char *busybox,int ok)
{
  record("suite-interpreter");field("status",ok?"ok":"failed");
  field("path","/bin/sh");field("target",busybox);
  field("dir",ownership(&state->dir));numeric("dir_dev",state->dir.dev);
  numeric("dir_ino",state->dir.ino);numeric("dir_type",state->dir.type);
  field("link",ownership(&state->link));numeric("link_dev",state->link.dev);
  numeric("link_ino",state->link.ino);numeric("link_type",state->link.type);emit();
}

static int
shell_cleanup(struct alias_state *state,const char *busybox)
{
  if(remove_owned(&state->link,"/bin/sh",0,busybox)<0) return -1;
  return remove_owned(&state->dir,"/bin",1,0);
}

// A newly opened /proc contains one bounded PID snapshot. Unlike the selected
// five-case pipe, this does not assume arbitrary tests keep inherited fds open.
#define PID_SNAPSHOT_CAPACITY 128
static unsigned char proc_entries[4096];
static int
process_snapshot(int *pids,int *count)
{
  *count=0;
  long fd=call(56,-100,(word)"/proc",0x90000,0,0);
  if(fd<0) return -1;
  int failed=0;
  for(;;) {
    long n=call(61,fd,(word)proc_entries,sizeof(proc_entries),0,0);
    if(n==-4) continue;
    if(n<0 || n>(long)sizeof(proc_entries)) {failed=1;break;}
    if(!n) break;
    word offset=0;
    while(offset<(word)n) {
      if((word)n-offset<24) {failed=1;break;}
      unsigned char *entry=proc_entries+offset;
      unsigned size=entry[16]|((unsigned)entry[17]<<8);
      if(size<24 || size%8 || size>(word)n-offset) {failed=1;break;}
      char *name=(char *)entry+19;unsigned limit=size-19,used=0;
      while(used<limit && name[used]) used++;
      if(used==limit) {failed=1;break;}
      if(name[0]>='0' && name[0]<='9') {
        unsigned pid=0;
        for(unsigned i=0;i<used;i++) {
          if(name[i]<'0' || name[i]>'9' || pid>(2147483647U-(name[i]-'0'))/10) {
            failed=1;break;
          }
          pid=pid*10+name[i]-'0';
        }
        if(failed || !pid || *count>=PID_SNAPSHOT_CAPACITY) {failed=1;break;}
        for(int i=0;i<*count;i++) if(pids[i]==(int)pid) failed=1;
        if(failed) break;
        pids[(*count)++]=pid;
      }
      offset+=size;
    }
    if(failed) break;
  }
  // proc root bounds its enumeration to NPROC candidates. A full candidate
  // list can be truncated under continuous fork/exit; do not accept it as a
  // complete lifecycle observation.
  if(*count>=NPROC) failed=1;
  if(call(57,fd,0,0,0,0)<0) failed=1;
  return failed?-1:0;
}

static int
new_processes_closed(const int *before,int count)
{
  int proven[PID_SNAPSHOT_CAPACITY],proven_count=0;
  // A task can fork after one directory snapshot and exit before its stat is
  // read. Reopen /proc after proving each newly observed task closed; only a
  // subsequent scan containing no unproved task establishes the boundary.
  // This relies on current monotonic PIDs, fork publishing children before
  // returning, and the private VM's stable parent/watchdog not spawning work.
  for(int round=0;round<PID_SNAPSHOT_CAPACITY;round++) {
    int after[PID_SNAPSHOT_CAPACITY],n,added=0;
    if(process_snapshot(after,&n)<0) return -1;
    for(int i=0;i<n;i++) {
      int known=0;
      for(int j=0;j<count;j++) if(after[i]==before[j]) known=1;
      for(int j=0;j<proven_count;j++) if(after[i]==proven[j]) known=1;
      if(known) continue;
      if(proven_count>=PID_SNAPSHOT_CAPACITY) return -1;
      char path[64];copy(number(copy(path,"/proc/"),after[i]),"/stat");
      long fd=call(56,-100,(word)path,0x80000,0,0);
      // ENOENT proves this previously observed PID has already been reaped.
      if(fd!=-2) {
        if(fd<0) return -1;
        char text[1024];long used=0,got;
        do {
          got=call(63,fd,(word)(text+used),sizeof(text)-1-used,0,0);
          if(got>0) used+=got;
        } while(got==-4 || (got>0 && used<(long)sizeof(text)-1));
        long closed=call(57,fd,0,0,0,0);
        if(got<0 || closed<0 || !used || used==(long)sizeof(text)-1) return -1;
        text[used]=0;
        char *end=0;
        for(char *p=text;*p;p++) if(*p==')') end=p;
        // Zombies have already closed resources; init can reap them later.
        if(!end || end[1]!=' ' || end[2]!='Z' || end[3]!=' ') return -1;
      }
      proven[proven_count++]=after[i];added=1;
    }
    if(!added) return 0;
  }
  return -1;
}

static void __attribute__((noreturn))
run_suite(void)
{
  mode="suite";test="all";
  int musl=equal(libc,"musl");
  char *directory=musl?"/musl":"/glibc";
  char *busybox=musl?"/musl/busybox":"/glibc/busybox";
  // The LA musl image maps "sh" to hush, which rejects no-shebang run-*.sh.
  // Both fixed images provide the real ash applet; select it explicitly while
  // retaining this libc's disk binary, original scripts, cwd and environment.
  char *argv[]={"busybox","ash","./libctest_testcode.sh",0};
  char *env[]={musl?"PATH=/musl/bin:/musl":"PATH=/glibc/bin:/glibc",
               "LC_ALL=C",musl?"LD_LIBRARY_PATH=/musl/lib":"LD_LIBRARY_PATH=/glibc/lib",0};
  struct locale_resources locale;clear(&locale,sizeof(locale));
  struct alias_state state,shell;clear(&state,sizeof(state));clear(&shell,sizeof(shell));
  record("suite-begin");field("script","libctest_testcode.sh");
  field("path",env[0]+5);field("library_path",env[2]+16);
  field("alias",musl?ALIAS_PATH:"none");
  field("dispatcher",busybox);field("applet","ash");emit();
  int failed=resources_prepare(&state)<0;
  if(!failed && !musl && locale_prepare(&locale,env)<0) failed=1;
  if(!failed && musl && alias_prepare(&state)<0) failed=1;
  prepared(&state,!failed,musl);
  if(!failed && shell_prepare(&shell,busybox)<0) failed=1;
  shell_prepared(&shell,busybox,!failed);
  int before[PID_SNAPSHOT_CAPACITY],count=0;
  if(!failed && process_snapshot(before,&count)<0) {error("process-before",-1);failed=1;}
  long pid=-1,rc=-1;
  int raw=-1; // Linux wait4 writes a four-byte int, including on RV64/LA64.
  if(!failed) {
    pid=call(220,17,0,0,0,0);
    if(!pid) {
      rc=call(49,(word)directory,0,0,0,0);
      if(rc<0) {error("suite-cwd",rc);finish(126);}
      rc=call(221,(word)busybox,(word)argv,(word)env,0,0);
      error("suite-exec",rc);finish(127);
    }
    if(pid<0) {error("suite-clone",pid);failed=1;}
    else {
      do {rc=call(260,pid,(word)&raw,0,0,0);} while(rc==-4);
      if(rc!=pid) {error("suite-wait",rc);failed=1;}
      if(raw!=0) failed=1;
    }
  }
  record("suite-shell");numeric("raw",raw);
  numeric("exit",raw<0?255:(raw&127)?128+(raw&127):(raw>>8)&255);emit();
  int closed=pid<=0 || (rc==pid && new_processes_closed(before,count)==0);
  if(!closed) failed=1;
  record("suite-lifecycle");field("status",closed?"closed":"deferred");emit();
  const char *cleanup="deferred";
  if(closed) {
    int shell_failed=shell_cleanup(&shell,busybox)<0;
    int locale_failed=locale_cleanup(&locale)<0;
    cleanup=alias_cleanup(&state)<0 || locale_failed || shell_failed?"failed":"ok";
  }
  if(!equal(cleanup,"ok")) failed=1;
  record("suite-cleanup");field("status",cleanup);emit();
  // The original shell's zero exit is transport evidence only. Its 217
  // original Pass!/FAIL bodies are judged independently by the host/scorer.
  record("suite-end");numeric("status",failed?1:0);emit();finish(failed?1:0);
}

void __attribute__((noreturn)) libctest_entry(word *stack)
{
  if(stack[0]==3 && equal((char *)stack[3],"suite")) {
    libc=(char *)stack[2];
    if(!equal(libc,"musl") && !equal(libc,"glibc")) finish(2);
    run_suite();
  }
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
  int failed=resources_prepare(&state)<0;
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
