// Run the unchanged disk script in its original cwd on the real auxiliary p3.
#include "syscall_arch.h"
#include "kernel/param.h"
typedef unsigned long word;
#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0,$sp\n b entry\n");
#define ALIAS_DIR "/lib64"
#define ALIAS_PATH "/lib64/ld-musl-loongarch-lp64d.so.1"
#define LOADER "ld-linux-loongarch-lp64d.so.1"
#else
__asm__(".global _start\n_start:\n .option push\n .option norelax\n lla gp,__global_pointer$\n .option pop\n mv a0,sp\n tail entry\n");
#define ALIAS_DIR "/lib"
#define ALIAS_PATH "/lib/ld-musl-riscv64-sf.so.1"
#define LOADER "ld-linux-riscv64-lp64d.so.1"
#endif
#define STAGE "/iozone-stage"
#define ALIAS_TARGET "/musl/lib/libc.so"
static long call(word n,word x,word y,word z,word w,word v)
{
 register word a0 asm(UREG("a0"))=x,a1 asm(UREG("a1"))=y,a2 asm(UREG("a2"))=z;
 register word a3 asm(UREG("a3"))=w,a4 asm(UREG("a4"))=v,a5 asm(UREG("a5"))=0,a7 asm(UREG("a7"))=n;
 asm volatile(USER_SYSCALL:"+r"(a0):"r"(a1),"r"(a2),"r"(a3),"r"(a4),"r"(a5),"r"(a7):"memory");return a0;
}
static int equal(const char*a,const char*b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
static word length(const char*s){word n=0;while(s[n])n++;return n;}
static char *copy(char*d,const char*s){while((*d=*s++))d++;return d;}
static char *number(char*out,long value)
{
 char r[24];int n=0;word v=value;if(value<0){*out++='-';v=0-v;}
 do{r[n++]='0'+v%10;v/=10;}while(v);while(n)*out++=r[--n];*out=0;return out;
}
static void __attribute__((noreturn)) finish(int n){call(94,n,0,0,0,0);for(;;){}}
static const char *libc,*root;
static void record(const char *stage,const char *detail)
{
 char line[384];char*p=copy(copy(copy(copy(copy(line,"linux-iozone: "),stage)," "),libc)," ");
 p=copy(p,detail);*p++='\n';char*at=line;
 while(at<p){long n=call(64,1,(word)at,p-at,0,0);if(n==-4)continue;if(n<=0)finish(1);at+=n;}
}
static int error(const char *stage,long rc)
{char b[160];number(copy(copy(copy(b,"stage="),stage)," rc="),rc);record("error",b);return -1;}
struct stat64 {
 word dev,ino;unsigned mode,nlink,uid,gid;word rdev,pad;
 long size;int blksize,pad2;long blocks,atime,atime_ns,mtime,mtime_ns,ctime,ctime_ns;unsigned unused[2];
};
_Static_assert(sizeof(struct stat64)==128,"Linux stat64");
struct owned {struct stat64 identity;int made;};
struct copied {const char *tail;struct owned file;};
static struct copied files[5];
static int file_count;
static struct owned staging,libdir,aliasdir,alias;
static struct stat64 volume;
static unsigned char buffer[4096],verify[4096];
static int mounted; // 0: none, 1: staging path, 2: original libc path.
#include "linux_runner_lifecycle.h"

static int path(char *out,const char *base,const char *tail)
{if(length(base)+length(tail)>=MAXPATH)return error("path-length",-36);copy(copy(out,base),tail);return 0;}
static long statpath(const char *p,struct stat64 *s)
{return call(79,-100,(word)p,(word)s,0x100,0);}
static int same(const struct stat64*a,const struct stat64*b)
{return a->dev==b->dev&&a->ino==b->ino&&(a->mode&0170000)==(b->mode&0170000);}
static int closefd(long fd)
{long rc=call(57,fd,0,0,0,0);return rc<0?error("close",rc):0;}
static int identity(const char *name,const struct owned *o)
{struct stat64 s;long rc=statpath(name,&s);return rc<0?error("identity-read",rc):!same(&s,&o->identity)?error("identity-changed",-17):0;}
static int directory(const char *name,struct owned *o,int exclusive)
{
 long rc=call(34,-100,(word)name,0755,0,0);
 if(rc<0&&(exclusive||rc!=-17))return error("directory-create",rc);
 o->made=rc==0;rc=statpath(name,&o->identity);
 if(rc<0||(o->identity.mode&0170000)!=0040000)return error("directory-type",rc<0?rc:-20);
 return 0;
}
static int remove_owned(const char *name,struct owned *o,int directory)
{
 if(!o->made)return 0;
 if(identity(name,o))return -1;
 long rc=call(35,-100,(word)name,directory?0x200:0,0,0);
 if(rc<0)return error("remove-owned",rc);
 o->made=0;return 0;
}
static int alias_prepare(void)
{
 if(directory(ALIAS_DIR,&aliasdir,0))return -1;
 long rc=call(36,(word)ALIAS_TARGET,-100,(word)ALIAS_PATH,0,0);
 if(rc<0&&rc!=-17)return error("alias-create",rc);
 alias.made=rc==0;rc=statpath(ALIAS_PATH,&alias.identity);
 if(rc<0||(alias.identity.mode&0170000)!=0120000)return error("alias-type",rc<0?rc:-17);
 char target[128];rc=call(78,-100,(word)ALIAS_PATH,(word)target,sizeof(target)-1,0);
 if(rc<0)return error("alias-read",rc);
 target[rc]=0;return equal(target,ALIAS_TARGET)?0:error("alias-target",-17);
}
static int mount_at(const char *target,int where)
{
 long rc=call(40,(word)"/dev/vda3",(word)target,(word)"ext4",0,0);
 if(rc<0)return error("mount",rc);
 mounted=where;struct stat64 s;rc=statpath(target,&s);
 if(rc<0||(s.mode&0170000)!=0040000)return error("mounted-root",rc<0?rc:-20);
 if(!volume.ino)volume=s;else if(!same(&s,&volume))return error("mounted-volume",-17);
 return 0;
}
static int unmount_at(const char *target)
{
 struct stat64 s;long rc=statpath(target,&s);
 if(rc<0||!same(&s,&volume))return error("unmount-identity",rc<0?rc:-17);
 rc=call(39,(word)target,0,0,0,0);
 if(rc<0)return error("unmount",rc);
 mounted=0;return 0;
}
// Start from an empty, leased filesystem (lost+found is the formatter's own
// preexisting directory). Never overwrite a previous workload or borrowed file.
static int root_entries(const char *base,int cleanup)
{
 long fd=call(56,-100,(word)base,0x90000,0,0);if(fd<0)return error("root-open",fd);
 int bad=0;long n;
 while((n=call(61,fd,(word)buffer,sizeof(buffer),0,0))>0&&!bad) {
  word offset=0;
  while(offset<(word)n){
   if((word)n-offset<24){bad=error("dirent-size",-5);break;}
   unsigned char*e=buffer+offset;unsigned size=e[16]|((unsigned)e[17]<<8);
   if(size<24||size%8||size>(word)n-offset){bad=error("dirent",-5);break;}
   char *name=(char*)e+19;unsigned max=size-19,i=0;while(i<max&&name[i])i++;
   if(i==max||i+length(base)+2>=MAXPATH){bad=error("dirent-name",-36);break;}
   for(unsigned j=0;j<i;j++)if(name[j]=='/')bad=-1;
   if(bad){error("dirent-slash",-5);break;}
   if(equal(name,".")||equal(name,"..")||equal(name,"lost+found")){offset+=size;continue;}
   if(!cleanup){bad=error("nonempty-volume",-17);break;}
   if(equal(name,"lib")||equal(name,"iozone")||equal(name,"busybox")||equal(name,"iozone_testcode.sh")){offset+=size;continue;}
   // Only the original workload has run in this initially empty mount. Any
   // remaining data file belongs to it; refuse links/directories/hidden names.
   char p[MAXPATH];copy(copy(copy(p,base),"/"),name);struct stat64 st;
   long rc=statpath(p,&st);
   if(rc<0||(st.mode&0170000)!=0100000||name[0]=='.'){bad=error("data-type",rc<0?rc:-95);break;}
   rc=call(35,-100,(word)p,0,0,0);if(rc<0){bad=error("data-remove",rc);break;}
   offset+=size;
  }
 }
 if(n<0)bad=error("root-read",n);
 if(closefd(fd))bad=-1;
 return bad;
}
static int copy_file(struct copied *f)
{
 char from[MAXPATH],to[MAXPATH];if(path(from,root,f->tail)||path(to,STAGE,f->tail))return -1;
 long in=call(56,-100,(word)from,0x80000,0,0);if(in<0)return error("copy-input",in);
 struct stat64 source;long rc=call(80,in,(word)&source,0,0,0);int bad=0;
 if(rc<0||(source.mode&0170000)!=0100000){closefd(in);return error("copy-input-type",rc<0?rc:-95);}
 long out=call(56,-100,(word)to,0x800c1,source.mode&0777,0);
 if(out<0){closefd(in);return error("copy-create",out);}
 f->file.made=1;rc=call(80,out,(word)&f->file.identity,0,0,0);
 if(rc<0)bad=error("copy-identity",rc);
 long n=0,total=0;
 while(!bad&&(n=call(63,in,(word)buffer,sizeof(buffer),0,0))>0){
  long done=0;while(done<n){rc=call(64,out,(word)(buffer+done),n-done,0,0);if(rc<=0){bad=error("copy-write",rc);break;}done+=rc;}
  total+=n;
 }
 if(!bad&&n<0)bad=error("copy-read",n);
 if(!bad&&(total!=source.size||(rc=call(82,out,0,0,0,0))<0))bad=error("copy-size-sync",rc<0?rc:-5);
 if(closefd(out))bad=-1;
 out=-1;
 if(!bad){out=call(56,-100,(word)to,0x80000,0,0);if(out<0)bad=error("copy-reopen",out);}
 struct stat64 target;
 if(!bad){rc=call(80,out,(word)&target,0,0,0);if(rc<0||target.size!=source.size||(target.mode&0777)!=(source.mode&0777)||!same(&target,&f->file.identity))bad=error("copy-metadata",rc<0?rc:-5);}
 if(!bad&&(rc=call(62,in,0,0,0,0))<0)bad=error("copy-rewind",rc);
 while(!bad&&(n=call(63,in,(word)buffer,sizeof(buffer),0,0))>0){
  rc=call(63,out,(word)verify,n,0,0);if(rc!=n){bad=error("copy-verify-read",rc<0?rc:-5);break;}
  for(long i=0;i<n;i++)if(buffer[i]!=verify[i]){bad=error("copy-verify-bytes",-5);break;}
 }
 if(!bad&&n<0)bad=error("copy-verify-input",n);
 if(out>=0&&closefd(out))bad=-1;
 if(closefd(in))bad=-1;
 return bad;
}
static int cleanup(void)
{
 if(!mounted&&libdir.made&&mount_at(STAGE,1))return -1;
 const char *base=mounted==2?root:STAGE;
 if(mounted){
  if(root_entries(base,1))return -1;
  for(int i=file_count-1;i>=0;i--){char p[MAXPATH];if(path(p,base,files[i].tail)||remove_owned(p,&files[i].file,0))return -1;}
  char p[MAXPATH];if(path(p,base,"/lib")||remove_owned(p,&libdir,1)||root_entries(base,0)||unmount_at(base))return -1;
 }
 if(remove_owned(ALIAS_PATH,&alias,0)||remove_owned(ALIAS_DIR,&aliasdir,1)||remove_owned(STAGE,&staging,1))return -1;
 return 0;
}
void __attribute__((noreturn)) entry(word *stack)
{
 if(stack[0]!=2)finish(2);
 libc=(const char*)stack[2];int musl=equal(libc,"musl");if(!musl&&!equal(libc,"glibc"))finish(2);
 root=musl?"/musl":"/glibc";
 record("begin",musl?"script=iozone_testcode.sh cwd=/musl device=/dev/vda3":"script=iozone_testcode.sh cwd=/glibc device=/dev/vda3");
 int failed=directory(STAGE,&staging,1),closed=1;
 if(!failed){long fd=call(56,-100,(word)root,0x90000,0,0);if(fd<0)failed=error("cover-open",fd);else failed=closefd(fd);}
 if(!failed)failed=mount_at(STAGE,1);
 if(!failed)failed=root_entries(STAGE,0);
 // A nonempty volume is never populated or cleared by this launcher.
 if(failed&&mounted){if(!unmount_at(STAGE))remove_owned(STAGE,&staging,1);record("end","status=1");finish(1);}
 if(!failed)failed=directory(STAGE "/lib",&libdir,1);
 files[0].tail="/iozone";files[1].tail="/busybox";files[2].tail="/iozone_testcode.sh";
 files[3].tail=musl?"/lib/libc.so":"/lib/libc.so.6";files[4].tail="/lib/" LOADER;file_count=musl?4:5;
 for(int i=0;!failed&&i<file_count;i++)failed=copy_file(&files[i]);
 if(!failed)failed=unmount_at(STAGE);
 if(!failed&&musl)failed=alias_prepare();
 if(!failed)failed=mount_at(root,2);
 record("prepare",failed?"status=failed":"status=ok");
 int before[PID_SNAPSHOT_CAPACITY],count=0;
 if(!failed&&process_snapshot(before,&count))failed=error("process-before",-5);
 long pid=-1,waited=-1;int raw=-1;
 if(!failed){
  pid=call(220,17,0,0,0,0);
  if(!pid){
   if(call(49,(word)root,0,0,0,0)<0)finish(126);
   char program[MAXPATH];copy(copy(program,root),"/busybox");char *argv[]={"busybox","ash","./iozone_testcode.sh",0};
   char *env[]={musl?"PATH=/musl":"PATH=/glibc",musl?"LD_LIBRARY_PATH=/musl/lib":"LD_LIBRARY_PATH=/glibc/lib","LC_ALL=C",0};
   long rc=call(221,(word)program,(word)argv,(word)env,0,0);error("child-exec",rc);finish(127);
  }
  if(pid<0)failed=error("clone",pid);
  else{do{waited=call(260,pid,(word)&raw,0,0,0);}while(waited==-4);if(waited!=pid||raw)failed=error("shell-status",raw);}
 }
 char detail[96];number(copy(number(copy(detail,"raw="),raw)," exit="),raw<0?255:(raw&127)?128+(raw&127):(raw>>8)&255);record("shell",detail);
 if(pid>0)closed=waited==pid&&!new_processes_closed(before,count);
 record("lifecycle",closed?"status=closed":"status=deferred");
 if(!closed)failed=1;
 int clean=closed?cleanup():-1;
 if(clean)failed=1;
 record("cleanup",!clean?"status=ok":closed?"status=failed":"status=deferred");
 record("end",failed?"status=1":"status=0");finish(failed?1:0);
}
