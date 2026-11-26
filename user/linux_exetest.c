#include "syscall_arch.h"
#include "kernel/param.h"
typedef unsigned long word;
#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0,$sp\n b exe_entry\n");
#else
__asm__(".global _start\n_start:\n .option push\n .option norelax\n"
        " lla gp,__global_pointer$\n .option pop\n mv a0,sp\n tail exe_entry\n");
#endif
static long call(word n,word a,word b,word c,word d,word e,word f)
{
  register word a0 asm(UREG("a0"))=a,a1 asm(UREG("a1"))=b,a2 asm(UREG("a2"))=c;
  register word a3 asm(UREG("a3"))=d,a4 asm(UREG("a4"))=e,a5 asm(UREG("a5"))=f;
  register word a7 asm(UREG("a7"))=n;
  asm volatile(USER_SYSCALL:"+r"(a0):"r"(a1),"r"(a2),"r"(a3),"r"(a4),"r"(a5),"r"(a7):"memory");
  return a0;
}
static word length(const char *s){word n=0;while(s[n])n++;return n;}
static void copy(char *d,const char *s){while((*d++=*s++)){}}
static int equal(const char *a,const char *b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
static int number(char *s,word n)
{char r[24];int k=0,i=0;do{r[k++]='0'+n%10;n/=10;}while(n);while(k)s[i++]=r[--k];s[i]=0;return i;}
static void print(const char *s){call(64,1,(word)s,length(s),0,0,0);}
static void __attribute__((noreturn)) quit(int n){call(94,n,0,0,0,0,0);for(;;){}}
static void check(int ok,int line)
{if(ok)return;char n[24];number(n,line);print("linux_exetest: FAIL line=");print(n);print("\n");quit(1);}
#define CHECK(x) check(!!(x),__LINE__)
struct stat64 {
  word dev,ino;unsigned mode,nlink,uid,gid;word rdev,pad;
  long size;int blksize,pad2;long blocks,atime,ans,mtime,mns,ctime,cns;unsigned tail[2];
};
_Static_assert(sizeof(struct stat64)==128,"Linux stat size");
static char image[MAXPATH],moved[MAXPATH],script[MAXPATH];
static unsigned char bytes[512];
static const char *directory;
static long openfile(const char *p,int flags){return call(56,-100,(word)p,flags,0755,0,0);}
static void closefile(long fd){CHECK(call(57,fd,0,0,0,0,0)==0);}
static void makepath(char *out,const char *leaf)
{copy(out,directory);copy(out+length(out),"/");copy(out+length(out),leaf);}
static long forkchild(void){return call(220,17,0,0,0,0,0);}
static void waitfor(long pid)
{int status=-1;CHECK(pid>0&&call(260,pid,(word)&status,0,0,0,0)==pid&&status==0);}
static void execute(const char *path,const char *mode)
{char *args[]={(char *)path,(char *)directory,(char *)mode,0};call(221,(word)path,(word)args,0,0,0,0);quit(127);}
static void expect_link(const char *path,const char *expected)
{
  char target[MAXPATH+16];
  for(unsigned i=0;i<sizeof(target);i++)target[i]=0x55;
  long n=call(78,-100,(word)path,(word)target,sizeof(target)-1,0,0);
  CHECK(n==(long)length(expected)&&target[n]==0x55);target[n]=0;CHECK(equal(target,expected));
}
static void identity(struct stat64 *st)
{long fd=openfile("/proc/self/exe",0);CHECK(fd>=0&&call(80,fd,(word)st,0,0,0,0)==0);closefile(fd);}
static void elf_open(const char *path)
{
  long a=openfile(path,0),b=openfile(path,0);CHECK(a>=0&&b>=0);
  unsigned char first[4],second[4];
  CHECK(call(63,a,(word)first,4,0,0,0)==4&&call(63,b,(word)second,4,0,0,0)==4);
  CHECK(first[0]==0x7f&&first[1]=='E'&&first[2]=='L'&&first[3]=='F');
  for(int i=0;i<4;i++)CHECK(first[i]==second[i]);
  closefile(a);closefile(b);
}
static void errors_and_identity(const char *expected)
{
  char numeric[64],pid[24];number(pid,call(172,0,0,0,0,0,0));
  copy(numeric,"/proc/");copy(numeric+length(numeric),pid);copy(numeric+length(numeric),"/exe");
  expect_link("/proc/self",pid);expect_link("/proc/self/exe",expected);expect_link(numeric,expected);
  long directory_fd=openfile("/proc/self",0x10000);CHECK(directory_fd>=0);
  long relative=call(56,directory_fd,(word)"exe",0,0,0,0);CHECK(relative>=0);
  unsigned char header[4];CHECK(call(63,relative,(word)header,4,0,0,0)==4&&header[0]==0x7f);
  closefile(relative);closefile(directory_fd);
  char small[4]={0x55,0x55,0x55,0x55};
  CHECK(call(78,-100,(word)"/proc/self/exe",(word)small,3,0,0)==3&&small[3]==0x55);
  for(int i=0;i<3;i++)CHECK(small[i]==expected[i]);
  CHECK(call(78,-100,(word)"/proc/self/exe",(word)small,0,0,0)==-22);
  CHECK(call(78,-100,(word)"/proc/self/exe",~0UL,8,0,0)==-14);
  CHECK(call(78,-100,(word)"/proc/self/stat",(word)small,3,0,0)==-22);
  CHECK(call(78,-100,(word)"/proc/1/exe",(word)small,3,0,0)==-95);
  CHECK(openfile("/proc/self/exe",0x20000)==-40);
  CHECK(openfile("/proc/self/exe",0x10000)==-20);
  CHECK(openfile("/proc/self/exe/",0)==-20&&openfile("/proc/self/exe/child",0)==-20);
  CHECK(openfile("/proc/self/exe",1)==-26);
  struct stat64 a,b,link;
  identity(&a);
  CHECK(call(79,-100,(word)numeric,(word)&b,0,0,0)==0&&a.dev==b.dev&&a.ino==b.ino);
  CHECK(call(79,-100,(word)"/proc/self/exe",(word)&link,0x100,0,0)==0);
  CHECK((link.mode&0170000)==0120000&&link.size==(long)length(expected));
  CHECK(call(79,-100,(word)"/proc/self",(word)&link,0x100,0,0)==0&&(link.mode&0170000)==0120000);
  elf_open("/proc/self/exe");elf_open(numeric);
}
static void copyself(void)
{
  long in=openfile("/proc/self/exe",0),out=openfile(image,0x241);CHECK(in>=0&&out>=0);
  long n;while((n=call(63,in,(word)bytes,sizeof(bytes),0,0,0))>0)
    CHECK(call(64,out,(word)bytes,n,0,0,0)==n);
  CHECK(n==0);closefile(in);closefile(out);
}
static void textfile(const char *path,const char *text)
{
  long fd=openfile(path,0x241);CHECK(fd>=0);
  CHECK(call(64,fd,(word)text,length(text),0,0,0)==(long)length(text));closefile(fd);
}
static void failed_exec_keeps(const char *expected)
{
  char *args[]={"/absent-exe-object",0};
  CHECK(call(221,(word)args[0],(word)args,0,0,0,0)==-2);
  expect_link("/proc/self/exe",expected);elf_open("/proc/self/exe");
}
static void full_file_table(void)
{
  int ready[2],release[2];
  CHECK(call(59,(word)ready,0,0,0,0,0)==0);
  CHECK(call(59,(word)release,0,0,0,0,0)==0);
  char token='R';
  long holder=forkchild();CHECK(holder>=0);
  if(!holder) {
    closefile(ready[0]);closefile(release[1]);
    // Hold distinct OFDs outside the parent's descriptor table.
    for(int i=0;i<8;i++)CHECK(openfile("/dev/null",0)>=0);
    CHECK(call(64,ready[1],(word)&token,1,0,0,0)==1);
    CHECK(call(63,release[0],(word)&token,1,0,0,0)==1);
    quit(0);
  }
  closefile(ready[1]);closefile(release[0]);
  CHECK(call(63,ready[0],(word)&token,1,0,0,0)==1);
  closefile(ready[0]);
  int fds[NOFILE],count=0;long fd;
  while((fd=openfile("/dev/null",0))>=0){CHECK(count<NOFILE);fds[count++]=fd;}
  CHECK(fd==-23);
  char *args[]={"/proc/self/exe",(char *)directory,"unexpected",0};
  CHECK(call(221,(word)args[0],(word)args,0,0,0,0)==-23);
  expect_link("/proc/self/exe","/linux_exetest");
  while(count)closefile(fds[--count]);
  CHECK(call(64,release[1],(word)&token,1,0,0,0)==1);
  closefile(release[1]);waitfor(holder);
  elf_open("/proc/self/exe");
}
static void lower_fallback(const char *busybox)
{
  long child=forkchild();CHECK(child>=0);
  if(!child){
    char *args[]={"busybox","ash","-c",script,0};
    call(221,(word)busybox,(word)args,0,0,0,0);quit(127);
  }
  waitfor(child);
}
void __attribute__((noreturn)) exe_entry(word *stack)
{
  CHECK(stack[0]==3);directory=(char *)stack[2];const char *mode=(char *)stack[3];
  CHECK(length(directory)<MAXPATH-16);
  makepath(image,"image");makepath(moved,"moved");makepath(script,"script");
  char **env=(char **)(stack+stack[0]+2);while(*env)env++;
  word *aux=(word *)(env+1);const char *execfn=0;
  for(int i=0;i<32&&aux[2*i];i++)if(aux[2*i]==31)execfn=(char *)aux[2*i+1];
  const char *expected_fn=equal(mode,"rename")&&equal((char *)stack[1],"image")?image:(char *)stack[1];
  CHECK(execfn&&equal(execfn,expected_fn)); // Ordinary path normalized; proc magic operand preserved.
  if(equal(mode,"fork-check")){errors_and_identity("/linux_exetest");quit(0);}
  if(equal(mode,"deleted-child")){
    char expected[MAXPATH+16];copy(expected,moved);copy(expected+length(expected)," (deleted)");
    expect_link("/proc/self/exe",expected);elf_open("/proc/self/exe");quit(0);
  }
  if(equal(mode,"deleted")){
    char expected[MAXPATH+16];copy(expected,moved);copy(expected+length(expected)," (deleted)");
    errors_and_identity(expected);struct stat64 st;identity(&st);CHECK(st.nlink==0);
    char *args[]={(char *)moved,0};CHECK(call(221,(word)moved,(word)args,0,0,0,0)==-8);
    expect_link("/proc/self/exe",expected);
    long child=forkchild();CHECK(child>=0);if(!child)execute("/proc/self/exe","deleted-child");waitfor(child);
    CHECK(call(35,-100,(word)moved,0,0,0,0)==0);quit(0);
  }
  if(equal(mode,"rename")){
    errors_and_identity(image);struct stat64 before,after;identity(&before);
    CHECK(call(38,-100,(word)image,-100,(word)moved,0,0)==0);
    errors_and_identity(moved);
    CHECK(call(35,-100,(word)moved,0,0,0,0)==0);textfile(moved,"bad\n");
    identity(&after);CHECK(after.dev==before.dev&&after.ino==before.ino&&after.nlink==0);
    execute("/proc/self/exe","deleted");
  }
  CHECK(equal(mode,"normal"));errors_and_identity("/linux_exetest");failed_exec_keeps("/linux_exetest");
  full_file_table();
  for(int i=0;i<8;i++){
    long child=forkchild();CHECK(child>=0);if(!child)execute("/proc/self/exe","fork-check");waitfor(child);
  }
  copyself();long child=forkchild();CHECK(child>=0);
  if(!child){CHECK(call(49,(word)directory,0,0,0,0,0)==0);execute("image","rename");}
  waitfor(child);
  CHECK(openfile(image,0)==-2&&openfile(moved,0)==-2);
  textfile(script,"exit 0\n");
  lower_fallback("/musl/busybox");lower_fallback("/glibc/busybox");
  CHECK(call(35,-100,(word)script,0,0,0,0)==0);
  print("linux_exetest: self/numeric/open/readlink/fork/exec/rename/unlink/NFILE/fallback PASS\n");quit(0);
}
