#include "syscall_arch.h"
#include "kernel/param.h"
// Private single-workload VM launcher. Original ELF/script/output are unchanged.
typedef unsigned long word;
#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0,$sp\n b entry\n");
#else
__asm__(".global _start\n_start:\n .option push\n .option norelax\n lla gp,__global_pointer$\n .option pop\n mv a0,sp\n tail entry\n");
#endif
static long call(word n,word x,word y,word z,word w,word v)
{
 register word a0 asm(UREG("a0"))=x,a1 asm(UREG("a1"))=y;
 register word a2 asm(UREG("a2"))=z,a3 asm(UREG("a3"))=w;
 register word a4 asm(UREG("a4"))=v,a5 asm(UREG("a5"))=0,a7 asm(UREG("a7"))=n;
 asm volatile(USER_SYSCALL:"+r"(a0):"r"(a1),"r"(a2),"r"(a3),"r"(a4),"r"(a5),"r"(a7):"memory");return a0;
}
static int equal(const char *a,const char *b)
{while(*a && *a==*b){a++;b++;}return *a==*b;}
static char *copy(char *d,const char *s)
{while((*d=*s++))d++;return d;}
static char *number(char *out,long value)
{
 char reverse[24];int n=0;word v=value;
 if(value<0){*out++='-';v=0-v;}
 do{reverse[n++]='0'+v%10;v/=10;}while(v);
 while(n)*out++=reverse[--n];
 *out=0;return out;
}
static void __attribute__((noreturn)) finish(int status)
{call(94,status,0,0,0,0);for(;;){}}
static const char *libc;
static void record(const char *stage,const char *detail)
{
 char line[384];char *p=copy(copy(copy(copy(copy(line,"linux-libcbench: "),stage)," "),libc)," ");
 p=copy(p,detail);*p++='\n';char *at=line;
 while(at<p){long rc=call(64,1,(word)at,p-at,0,0);if(rc==-4)continue;if(rc<=0)finish(1);at+=rc;}
}
static void error(const char *stage,long rc)
{char detail[128];number(copy(copy(copy(detail,"stage="),stage)," rc="),rc);record("error",detail);}
struct stat64 {
 word dev,ino;unsigned mode,nlink,uid,gid;word rdev,pad;
 long size;int blksize,pad2;long blocks,atime,atime_ns,mtime,mtime_ns,ctime,ctime_ns;unsigned unused[2];
};
_Static_assert(sizeof(struct stat64)==128,"Linux generic stat");
static long identity(struct stat64 *st)
{return call(79,-100,(word)"/tmp",(word)st,0x100,0);}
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


void __attribute__((noreturn)) entry(word *stack)
{
 if(stack[0]!=2)finish(2);
 libc=(const char *)stack[2];
 int musl=equal(libc,"musl");if(!musl && !equal(libc,"glibc"))finish(2);
 record("begin",musl?"script=libcbench_testcode.sh cwd=/musl path=/musl device=/dev/vda3 mount=/tmp":"script=libcbench_testcode.sh cwd=/glibc path=/glibc device=/dev/vda3 mount=/tmp");
 int failed=0,owned=0,verified=0,mounted=0,root_verified=0;
 struct stat64 base,root,current;
 long rc=call(34,-100,(word)"/tmp",0755,0,0);
 if(rc<0){error("directory-exclusive",rc);failed=1;}
 else {
  owned=1;rc=identity(&base);
  if(rc<0 || (base.mode&0170000)!=0040000){error("directory-identity",rc<0?rc:-20);failed=1;}
  else verified=1;
 }
 if(!failed){
  rc=call(40,(word)"/dev/vda3",(word)"/tmp",(word)"ext4",0,0);
  if(rc<0){error("mount",rc);failed=1;}
  else {
   mounted=1;rc=identity(&root);
   if(rc<0 || (root.mode&0170000)!=0040000 || (base.dev==root.dev && base.ino==root.ino)){
    error("mounted-identity",rc<0?rc:-17);failed=1;
   }else root_verified=1;
  }
 }
 record("prepare",failed?"status=failed":"status=ok");
 int before[PID_SNAPSHOT_CAPACITY],count=0;
 if(!failed && process_snapshot(before,&count)<0){error("process-before",-1);failed=1;}
 long pid=-1,waited=-1;int raw=-1;
 if(!failed){
  pid=call(220,17,0,0,0,0);
  if(!pid){
   char *directory=musl?"/musl":"/glibc",*program=musl?"/musl/busybox":"/glibc/busybox";
   char *argv[]={"busybox","ash","./libcbench_testcode.sh",0};
   char *env[]={musl?"PATH=/musl":"PATH=/glibc","LC_ALL=C",0};
   rc=call(49,(word)directory,0,0,0,0);
   if(rc<0){error("child-cwd",rc);finish(126);}
   rc=call(221,(word)program,(word)argv,(word)env,0,0);
   error("child-exec",rc);finish(127);
  }
  if(pid<0){error("clone",pid);failed=1;}
  else {
   do{waited=call(260,pid,(word)&raw,0,0,0);}while(waited==-4);
   if(waited!=pid){error("wait",waited);failed=1;}
   if(raw)failed=1;
  }
 }
 char detail[96];char *p=number(copy(detail,"raw="),raw);
 number(copy(p," exit="),raw<0?255:(raw&127)?128+(raw&127):(raw>>8)&255);
 record("shell",detail);
 int closed=pid<=0 || (waited==pid && new_processes_closed(before,count)==0);
 if(!closed)failed=1;
 record("lifecycle",closed?"status=closed":"status=deferred");
 const char *cleanup="deferred";
 if(closed){
  int bad=0;
  if(mounted){
   if(!root_verified || identity(&current)<0 || current.dev!=root.dev || current.ino!=root.ino || (current.mode&0170000)!=0040000){
    error("cleanup-mounted-identity",-17);bad=1;
   }else {
    rc=call(39,(word)"/tmp",0,0,0,0);
    if(rc<0){error("unmount",rc);bad=1;}else mounted=0;
   }
  }
  // Never remove a borrowed path or a replacement of our original directory.
  if(!bad && owned){
   if(!verified || identity(&current)<0 || current.dev!=base.dev || current.ino!=base.ino || (current.mode&0170000)!=0040000){
    error("cleanup-directory-identity",-17);bad=1;
   }else {
    rc=call(35,-100,(word)"/tmp",0x200,0,0);
    if(rc<0){error("directory-remove",rc);bad=1;}
   }
  }
  cleanup=bad?"failed":"ok";
 }
 if(!equal(cleanup,"ok"))failed=1;
 record("cleanup",equal(cleanup,"ok")?"status=ok":equal(cleanup,"failed")?"status=failed":"status=deferred");
 record("end",failed?"status=1":"status=0");finish(failed?1:0);
}
