// Real guest coverage for the writable auxiliary partition, on a private disk.
#include "syscall_arch.h"
typedef unsigned long word;
#define PAGE 4096UL
#define POINT "/rwtest"
#if defined(__loongarch__)
#define TOP (1UL<<46)
__asm__(".global _start\n_start:\n move $a0,$sp\n b entry\n");
__asm__(".balign 4\nmapped_signal_return:\n jirl $zero,$ra,0\n");
#else
#define TOP (1UL<<38)
__asm__(".global _start\n_start:\n .option push\n .option norelax\n lla gp,__global_pointer$\n .option pop\n mv a0,sp\n tail entry\n");
__asm__(".balign 4\nmapped_signal_return:\n .option push\n .option norvc\n ret\n .option pop\n");
#endif
extern const char mapped_signal_return[];
static long call(word n,word a,word b,word c,word d,word e,word f)
{
  register word a0 asm(UREG("a0"))=a,a1 asm(UREG("a1"))=b,a2 asm(UREG("a2"))=c;
  register word a3 asm(UREG("a3"))=d,a4 asm(UREG("a4"))=e,a5 asm(UREG("a5"))=f;
  register word a7 asm(UREG("a7"))=n;
  asm volatile(USER_SYSCALL:"+r"(a0):"r"(a1),"r"(a2),"r"(a3),"r"(a4),"r"(a5),"r"(a7):"memory");return a0;
}
static word length(const char *s){word n=0;while(s[n])n++;return n;}
static int same(const char *a,const char *b){while(*a && *a==*b){a++;b++;}return *a==*b;}
static void print(const char *s){call(64,1,(word)s,length(s),0,0,0);}
static void __attribute__((noreturn)) quit(int n){call(94,n,0,0,0,0,0);for(;;){}}
static void check(int ok,int line)
{if(ok)return;char buf[20];int n=0;do{buf[n++]='0'+line%10;line/=10;}while(line);print("linux_ext4test: FAIL line=");while(n)call(64,1,(word)&buf[--n],1,0,0,0);print("\n");quit(1);}
#define CHECK(x) check(!!(x),__LINE__)
static void expect(long got,long wanted,int line)
{
  if(got!=wanted){char buf[24];int n=0;word v=got<0?-(word)got:got;
    print("linux_ext4test: actual=");if(got<0)print("-");
    do{buf[n++]='0'+v%10;v/=10;}while(v);while(n)call(64,1,(word)&buf[--n],1,0,0,0);print("\n");}
  check(got==wanted,line);
}
#define EXPECT(got,wanted) expect((got),(wanted),__LINE__)
static long openfile(const char *s,int flags){return call(56,-100,(word)s,flags,0666,0,0);}
static void closefile(long fd){CHECK(call(57,fd,0,0,0,0,0)==0);}
static long seek(long fd,word p,int whence){return call(62,fd,p,whence,0,0,0);}
static long unmount(void){return call(39,(word)POINT,0,0,0,0,0);}
static long mount(void){return call(40,(word)"/dev/vda3",(word)POINT,(word)"ext4",0,0,0);}
static long removefile(const char *s,int dir){return call(35,-100,(word)s,dir?0x200:0,0,0,0);}
static long makelink(const char *target, const char *path)
{return call(36,(word)target,-100,(word)path,0,0,0);}
struct stat64 {
  word dev,ino;unsigned mode,nlink,uid,gid;word rdev,pad,size;
  int blksize,pad2;word blocks,atime,atime_ns,mtime,mtime_ns,ctime,ctime_ns;unsigned unused[2];
};
struct space64 {word type,bsize,blocks,bfree,bavail,files,ffree;int fsid[2];word namelen,frsize,flags,spare[4];};
static unsigned char data[2*PAGE] __attribute__((aligned(PAGE)));
static unsigned char buffer[2*PAGE];
static unsigned char pattern(word at){return (at*13+7)&255;}
static struct space64 space(long fd)
{struct space64 s;CHECK(call(44,fd,(word)&s,0,0,0,0)==0);return s;}
static void statfile(long fd,struct stat64 *s){CHECK(call(80,fd,(word)s,0,0,0,0)==0);}
static void fill(word offset,word n){for(word i=0;i<n;i++)data[i]=pattern(offset+i);}
static void verify(long fd,word offset,word n)
{
  CHECK(call(67,fd,(word)buffer,n,offset,0,0)==(long)n);
  for(word i=0;i<n;i++)CHECK(buffer[i]==pattern(offset+i));
}
static void persistence(int writing)
{
  long fd=openfile(POINT "/persist.bin",writing?0x242:0);CHECK(fd>=0);
  if(writing){
    fill(0,sizeof(data));
    CHECK(call(64,fd,(word)data,sizeof(data),0,0,0)==sizeof(data));
    CHECK(makelink("persist.bin",POINT "/persist.link")==0);
    CHECK(call(81,0,0,0,0,0,0)==0);
  }
  verify(fd,0,sizeof(data));closefile(fd);
  fd=openfile(POINT "/persist.link",0);CHECK(fd>=0);
  verify(fd,0,sizeof(data));closefile(fd);
}
static void temporary_file(void)
{
  print("linux_ext4test: large open-unlink IO\n");
  const char *path=POINT "/long-temporary-file-name.bin";
  long fd=openfile(path,0xc2);CHECK(fd>=0);
  CHECK(openfile(path,0xc2)==-17);
  long alias=call(23,fd,0,0,0,0,0);CHECK(alias>=0);
  CHECK(removefile(path,0)==0 && openfile(path,0)==-2);
  struct stat64 st;statfile(fd,&st);CHECK(st.nlink==0 && st.size==0);
  for(word at=0;at<5000000;) {
    word n=5000000-at;if(n>sizeof(data))n=sizeof(data);fill(at,n);
    CHECK(call(64,fd,(word)data,n,0,0,0)==(long)n);at+=n;
  }
  CHECK(seek(alias,0,1)==5000000);statfile(fd,&st);CHECK(st.size==5000000 && st.blocks>0);
  CHECK(seek(fd,0,0)==0);
  for(word at=0;at<5000000;) {
    word n=5000000-at;if(n>sizeof(buffer))n=sizeof(buffer);
    CHECK(call(63,alias,(word)buffer,n,0,0,0)==(long)n);
    for(word i=0;i<n;i++)CHECK(buffer[i]==pattern(at+i));
    at+=n;
  }
  CHECK(call(63,fd,(word)buffer,1,0,0,0)==0);
  verify(fd,4091,sizeof(buffer));CHECK(seek(fd,0,1)==5000000);
  CHECK(call(68,fd,(word)"abc",3,37,0,0)==3 && seek(fd,0,1)==5000000);
  CHECK(call(67,fd,(word)buffer,3,37,0,0)==3 && buffer[0]=='a' && buffer[2]=='c');
  CHECK(call(68,fd,TOP,4,0,0,0)==-14 && seek(fd,0,1)==5000000);
  word memory=call(222,0,2*PAGE,3,0x22,-1,0);CHECK(memory<(word)-4095);
  CHECK(call(226,memory+PAGE,PAGE,0,0,0,0)==0);
  CHECK(call(67,fd,memory+PAGE-4,8,0,0,0)==4);
  CHECK(call(68,fd,memory+PAGE-4,8,0,0,0)==4);
  CHECK(call(215,memory,2*PAGE,0,0,0,0)==0);
  word map=call(222,0,PAGE,3,2,fd,0);CHECK(map<(word)-4095);
  CHECK(*(volatile unsigned char*)map==pattern(0));*(volatile char*)map=99;
  verify(fd,0,1);CHECK(call(46,fd,0,0,0,0,0)==-16);
  CHECK(call(215,map,PAGE,0,0,0,0)==0);
  CHECK(call(46,fd,2*PAGE+37,0,0,0,0)==0 && seek(fd,0,1)==5000000);
  CHECK(call(46,fd,3*PAGE,0,0,0,0)==0);
  CHECK(call(67,fd,(word)buffer,100,2*PAGE+37,0,0)==100);
  for(int i=0;i<100;i++)CHECK(buffer[i]==0);
  CHECK(call(82,fd,0,0,0,0,0)==0 && call(83,fd,0,0,0,0,0)==0);
  CHECK(unmount()==-16);closefile(alias);closefile(fd);
}
static void namespace_tests(void)
{
  print("linux_ext4test: namespace/append/cwd\n");
  CHECK(call(34,-100,(word)(POINT "/sub"),0755,0,0,0)==0);
  long dir=openfile(POINT "/sub",0x10000);CHECK(dir>=0);
  long fd=call(56,dir,(word)"data",0xc2,0666,0,0);CHECK(fd>=0);
  CHECK(call(64,fd,(word)"before",6,0,0,0)==6);
  CHECK(call(38,-100,(word)(POINT "/sub"),-100,(word)(POINT "/renamed"),0,0)==0);
  EXPECT(call(45,(word)(POINT "/renamed/data"),3,0,0,0,0),0);
  CHECK(seek(fd,0,2)==3);
  long other=openfile(POINT "/renamed/data",0x401);CHECK(other>=0);
  CHECK(call(68,other,(word)"END",3,0,0,0)==3);closefile(other);
  CHECK(seek(fd,0,2)==6);
  CHECK(call(49,(word)(POINT "/renamed"),0,0,0,0,0)==0);
  CHECK(call(17,(word)buffer,sizeof(buffer),0,0,0,0)>0 && same((char *)buffer,POINT "/renamed"));
  CHECK(unmount()==-16 && removefile(POINT "/renamed",1)==-16);
  CHECK(call(49,(word)"/",0,0,0,0,0)==0);
  CHECK(call(61,dir,(word)buffer,sizeof(buffer),0,0,0)>0);
  closefile(dir);closefile(fd);
  CHECK(removefile(POINT "/renamed/data",0)==0);
  CHECK(removefile(POINT "/renamed",1)==0);
}
static void writable_links(void)
{
  const char *file = POINT "/link-target";
  const char *link = POINT "/link";
  const char *alias = POINT "/alias";
  const char *cycle = POINT "/cycle";
  const char *long_target =
    "././././././././././././././././././././././././././././././././link-target";
  struct stat64 st;
  EXPECT(call(166,077,0,0,0,0,0),022);
  long fd = openfile(file, 0xc2);
  CHECK(fd >= 0);
  statfile(fd,&st);CHECK((st.mode&0777)==0600);
  EXPECT(call(166,022,0,0,0,0,0),077);
  CHECK(call(64,fd,(word)"ok",2,0,0,0)==2);
  closefile(fd);
  EXPECT(makelink("link-target", link),0);
  EXPECT(makelink("other", link),-17);
  EXPECT(makelink("other", file),-17);
  EXPECT(makelink("other", POINT "/missing/"),-2);
  EXPECT(call(78,-100,(word)file,(word)buffer,sizeof(buffer),0,0),-22);
  buffer[4]='!';
  EXPECT(call(78,-100,(word)link,(word)buffer,4,0,0),4);
  CHECK(buffer[0]=='l' && buffer[3]=='k' && buffer[4]=='!');
  EXPECT(call(79,-100,(word)link,(word)&st,0x100,0,0),0);
  CHECK((st.mode&0177777)==0120777 && st.size==length("link-target") && st.nlink==1);
  EXPECT(call(79,-100,(word)link,(word)&st,0,0,0),0);
  CHECK((st.mode&0170000)==0100000 && st.size==2);
  EXPECT(openfile(link,0x20000),-40);
  EXPECT(removefile(link,1),-20);
  EXPECT(removefile(POINT "/link/",0),-20);
  EXPECT(makelink("absent", alias),0);
  EXPECT(openfile(alias,0),-2);
  EXPECT(call(276,-100,(word)link,-100,(word)alias,1,0),-17);
  EXPECT(call(38,-100,(word)link,-100,(word)alias,0,0),0);
  EXPECT(openfile(link,0),-2);
  fd=openfile(alias,0);CHECK(fd>=0);closefile(fd);
  EXPECT(removefile(alias,0),0);
  EXPECT(makelink("cycle",cycle),0);
  EXPECT(openfile(cycle,0),-40);
  EXPECT(removefile(cycle,0),0);
  EXPECT(makelink(long_target, link),0);
  EXPECT(call(78,-100,(word)link,(word)buffer,sizeof(buffer),0,0),(long)length(long_target));
  fd=openfile(link,0);CHECK(fd>=0);closefile(fd);
  EXPECT(removefile(link,0),0);
  EXPECT(makelink("/",link),0);
  fd=openfile(POINT "/link/",0x10000);CHECK(fd>=0);closefile(fd);
  EXPECT(removefile(link,0),0);
  EXPECT(removefile(file,0),0);
  print("linux_ext4test: writable symlinks PASS\n");
}
static void native_links(void)
{
  long fd=openfile("/p4_link_data",0xc2);CHECK(fd>=0);
  CHECK(call(64,fd,(word)"old",3,0,0,0)==3);closefile(fd);
  CHECK(call(36,(word)"/p4_link_data",-100,(word)"/p4_link",0,0,0)==0);
  EXPECT(call(78,-100,(word)"/p4_link",(word)buffer,sizeof(buffer),0,0),13);
  fd=openfile("/p4_link",0);CHECK(fd>=0);closefile(fd);
  CHECK(removefile("/p4_link",0)==0 && removefile("/p4_link_data",0)==0);
}
static void concurrent_append(const char *path)
{
  long fd=openfile(path,0xc2);CHECK(fd>=0);closefile(fd);
  long a=openfile(path,0x401),b=openfile(path,0x401);CHECK(a>=0 && b>=0);
  long child=call(220,17,0,0,0,0,0);CHECK(child>=0);
  unsigned char *record=data+PAGE-128;
  for(int i=0;i<512;i++)record[i]=child?1:2;
  for(int i=0;i<64;i++)CHECK(call(64,child?a:b,(word)record,512,0,0,0)==512);
  if(!child){closefile(a);closefile(b);quit(0);}
  int status=-1;CHECK(call(260,child,(word)&status,0,0,0,0)==child && !status);
  closefile(a);closefile(b);fd=openfile(path,0);CHECK(fd>=0);
  CHECK(seek(fd,0,2)==128*512);int counts[3]={0};
  for(int i=0;i<128;i++) {
    CHECK(call(67,fd,(word)buffer,512,i*512,0,0)==512);
    CHECK(buffer[0]==1 || buffer[0]==2);counts[buffer[0]]++;
    for(int j=1;j<512;j++)CHECK(buffer[j]==buffer[0]);
  }
  CHECK(counts[1]==64 && counts[2]==64);closefile(fd);CHECK(removefile(path,0)==0);
}
static void exhaustion(void)
{
  print("linux_ext4test: ENOSPC and reclamation\n");
  long fd=openfile(POINT "/fill",0xc2);CHECK(fd>=0);
  struct space64 before=space(fd);word total=0;long n;
  fill(0,sizeof(data));
  while((n=call(64,fd,(word)data,sizeof(data),0,0,0))>0){total+=n;CHECK(total<=before.blocks*before.bsize);}
  CHECK(n==-28 && total>5000000);
  CHECK(call(64,fd,(word)data,1,0,0,0)==-28);
  struct space64 full=space(fd);CHECK(full.bfree<before.bfree);
  CHECK(call(46,fd,0,0,0,0,0)==0);
  struct space64 after=space(fd);CHECK(after.bfree==before.bfree);
  CHECK(seek(fd,0,0)==0 && call(64,fd,(word)"ok",2,0,0,0)==2);closefile(fd);CHECK(removefile(POINT "/fill",0)==0);
}
static void exec_tests(void)
{
  const char *path=POINT "/executable";
  long from=openfile("/linux_ext4test",0),to=call(56,-100,(word)path,0xc2,0755,0,0);CHECK(from>=0 && to>=0);
  long n;while((n=call(63,from,(word)buffer,sizeof(buffer),0,0,0))>0)CHECK(call(64,to,(word)buffer,n,0,0,0)==n);
  CHECK(n==0);closefile(from);
  char *args[]={"ext4-exec","exec-pin",0},*env[]={0};
  CHECK(call(221,(word)path,(word)args,(word)env,0,0,0)==-26);closefile(to);
  long child=call(220,17,0,0,0,0,0);CHECK(child>=0);
  if(!child){call(221,(word)path,(word)args,(word)env,0,0,0);quit(127);}
  int status=-1;CHECK(call(260,child,(word)&status,0,0,0,0)==child && status==0);
  CHECK(openfile(path,0)==-2);
  print("linux_ext4test: exec/ETXTBSY/unlink/proc-exe/pin release PASS\n");
}
static void mapping_tests(void)
{
  const char *path=POINT "/mapping";
  long fd=openfile(path,0xc2);CHECK(fd>=0);
  fill(0,sizeof(data));CHECK(call(64,fd,(word)data,sizeof(data),0,0,0)==sizeof(data));
  word p=call(222,0,2*PAGE,3,2,fd,0);CHECK(p<(word)-4095);
  word tail=call(222,0,3*PAGE,1,2,fd,0);CHECK(tail<(word)-4095);
  CHECK(call(64,1,tail+2*PAGE,1,0,0,0)==-14);
  long bus=call(220,17,0,0,0,0,0);CHECK(bus>=0);
  if(!bus){volatile char byte=*(volatile char*)(tail+2*PAGE);(void)byte;quit(99);}
  int bus_status=-1;CHECK(call(260,bus,(word)&bus_status,0,0,0,0)==bus && bus_status==7);
  CHECK(call(226,tail+2*PAGE,PAGE,0,0,0,0)==0 && call(226,tail+2*PAGE,PAGE,1,0,0,0)==0);
  CHECK(call(46,fd,4*PAGE,0,0,0,0)==-16 && call(68,fd,(word)"x",1,2*PAGE,0,0)==-16);
  long append=openfile(path,0x402);CHECK(append>=0);
  CHECK(call(64,append,(word)"x",1,0,0,0)==-16);closefile(append);
  CHECK(call(215,tail,3*PAGE,0,0,0,0)==0 && call(46,fd,3*PAGE,0,0,0,0)==0);
  CHECK(call(46,fd,2*PAGE,0,0,0,0)==0);
  CHECK(call(46,fd,0,0,0,0,0)==-16);
  // A kernel copy must resolve an untouched file page as well as a user load.
  CHECK(call(67,fd,p+PAGE,1,0,0,0)==1);
  CHECK(*(volatile unsigned char *)(p+PAGE)==pattern(0));
  CHECK(call(233,p+PAGE,PAGE,4,0,0,0)==0);
  CHECK(*(volatile unsigned char *)(p+PAGE)==pattern(PAGE));
  word source=call(222,0,PAGE,1,2,fd,0);CHECK(source<(word)-4095);
  int pipefd[2];
  EXPECT(call(59,(word)pipefd,0,0,0,0,0),0);
  EXPECT(call(64,pipefd[1],source+8,2,0,0,0),2);
  EXPECT(call(63,pipefd[0],p+16,2,0,0,0),2);
  CHECK(*(volatile unsigned char *)(p+16)==pattern(8));
  closefile(pipefd[0]); closefile(pipefd[1]);
  EXPECT(call(215,source,PAGE,0,0,0,0),0);
  CHECK(*(volatile unsigned char*)p==pattern(0));*(volatile char*)p=31;verify(fd,0,1);
  CHECK(call(226,p+PAGE,PAGE,1,0,0,0)==0);
  closefile(fd);CHECK(removefile(path,0)==0 && unmount()==-16);
  long child=call(220,17,0,0,0,0,0);CHECK(child>=0);
  if(!child){CHECK(*(volatile char*)p==31);*(volatile char*)p=37;quit(0);}
  int status=-1;CHECK(call(260,child,(word)&status,0,0,0,0)==child && status==0 && *(volatile char*)p==31);
  CHECK(call(215,p,PAGE,0,0,0,0)==0 && unmount()==-16);
  CHECK(call(215,p+PAGE,PAGE,0,0,0,0)==0);
  fd=openfile(path,0xc2);CHECK(fd>=0 && call(46,fd,0,0,0,0,0)==0);closefile(fd);CHECK(removefile(path,0)==0);
  print("linux_ext4test: PRIVATE EOF/SIGBUS/size pin/source/close/unlink/fork/split/release PASS\n");
}

static void shared_mapping_tests(void)
{
  const char *path = POINT "/shared-mapping";
  long fd = openfile(path, 0xc2), reader = openfile(path, 0);
  CHECK(fd >= 0 && reader >= 0);
  EXPECT(call(46,fd,2*PAGE,0,0,0,0),0);
  word a = call(222,0,3*PAGE,1,1,fd,0), b = call(222,0,3*PAGE,1,1,reader,0);
  CHECK(a < (word)-4095 && b < (word)-4095 && a != b);
  volatile unsigned char *write = (void *)a, *read = (void *)b;
  CHECK(write[PAGE] == 0 && read[PAGE] == 0);
  EXPECT(call(226,b,PAGE,3,0,0,0),-13);
  EXPECT(call(226,a,3*PAGE,3,0,0,0),0);
  write[3] = 'a';
  CHECK(read[3] == 'a');
  EXPECT(call(67,reader,(word)buffer,1,3,0,0),1);
  CHECK(buffer[0] == 'a');
  EXPECT(call(68,fd,(word)"b",1,3,0,0),1);
  CHECK(write[3] == 'b' && read[3] == 'b');
  EXPECT(call(227,a+1,PAGE,4,0,0,0),-22);
  EXPECT(call(227,a,PAGE,5,0,0,0),-22);
  EXPECT(call(227,b,4*PAGE,4,0,0,0),-12);
  EXPECT(call(227,b,PAGE,4,0,0,0),0);
  EXPECT(call(233,b,PAGE,4,0,0,0),0);
  CHECK(read[3] == 'b');

  int ready[2], proceed[2];
  EXPECT(call(59,(word)ready,0,0,0,0,0),0);
  EXPECT(call(59,(word)proceed,0,0,0,0,0),0);
  long child = call(220,17,0,0,0,0,0);
  CHECK(child >= 0);
  if (!child) {
    closefile(ready[0]); closefile(proceed[1]);
    CHECK(read[3] == 'b' && read[PAGE] == 0);
    write[3] = 'c';
    EXPECT(call(64,ready[1],(word)"1",1,0,0,0),1);
    word timeout[] = {3, 0};
    EXPECT(call(98,b+64,0,0,(word)timeout,0,0),0);
    EXPECT(call(63,proceed[0],(word)buffer,1,0,0,0),1);
    unsigned char byte = read[PAGE];
    quit(byte ? 98 : 99);
  }
  closefile(ready[1]); closefile(proceed[0]);
  EXPECT(call(63,ready[0],(word)buffer,1,0,0,0),1);
  CHECK(write[3] == 'c' && read[3] == 'c');
  long woke = 0;
  word retry[] = {0, 1000000};
  for (int i = 0; i < 1000 && !woke; i++) {
    woke = call(98,a+64,1,1,0,0,0);
    if (!woke) call(101,(word)retry,0,0,0,0,0);
  }
  EXPECT(woke,1);
  EXPECT(call(46,fd,4,0,0,0,0),0);
  EXPECT(call(64,proceed[1],(word)"1",1,0,0,0),1);
  int status = -1;
  CHECK(call(260,child,(word)&status,0,0,0,0)==child && status==7);
  closefile(ready[0]); closefile(proceed[1]);
  CHECK(read[3] == 'c' && read[4] == 0);
  write[4] = 42; // A store past EOF cannot survive an extension of the file.
  EXPECT(call(46,fd,3*PAGE,0,0,0,0),0);
  CHECK(read[4] == 0 && read[PAGE] == 0 && read[2*PAGE] == 0);
  long truncated = openfile(path, 0x202);
  CHECK(truncated >= 0);
  closefile(truncated);
  EXPECT(call(46,fd,3*PAGE,0,0,0,0),0);
  CHECK(read[3] == 0);
  write[PAGE+3] = 'd';
  EXPECT(call(227,b+PAGE,PAGE,4,0,0,0),0);
  EXPECT(call(215,a,3*PAGE,0,0,0,0),0);
  EXPECT(call(215,b,3*PAGE,0,0,0,0),0);
  closefile(reader); closefile(fd);
  EXPECT(unmount(),0);
  EXPECT(mount(),0);
  fd = openfile(path, 0);
  CHECK(fd >= 0);
  EXPECT(call(67,fd,(word)buffer,1,PAGE+3,0,0),1);
  CHECK(buffer[0] == 'd');
  closefile(fd);
  EXPECT(removefile(path,0),0);
  print("linux_ext4test: SHARED coherence/futex/fork/truncate/SIGBUS/msync PASS\n");
}

static void mapped_syscall_outputs(void)
{
  const char *path = POINT "/syscall-output";
  long fd = openfile(path, 0xc2);
  CHECK(fd >= 0);
  fill(0,sizeof(data));
  EXPECT(call(64,fd,(word)data,sizeof(data),0,0,0),sizeof(data));

  word map = call(222,0,2*PAGE,3,2,fd,0);
  CHECK(map < (word)-4095);
  long child = call(220,17,0,0,0,0,0);
  CHECK(child >= 0);
  if (!child) quit(42);
  word status = map + PAGE - 2;
  EXPECT(call(260,child,status,0,0,0,0),child);
  volatile unsigned char *bytes = (void *)status;
  CHECK(bytes[0] == 0 && bytes[1] == 42 && bytes[2] == 0 && bytes[3] == 0);
  EXPECT(call(215,map,2*PAGE,0,0,0,0),0);

  map = call(222,0,2*PAGE,3,2,fd,0);
  CHECK(map < (word)-4095);
  child = call(220,0x100000|17,0,map,0,0,0);
  CHECK(child >= 0);
  if (!child) quit(0);
  CHECK(*(volatile int *)map == child);
  EXPECT(call(260,child,0,0,0,0,0),child);

  EXPECT(call(261,0,3,0,map+PAGE,0,0),0);
  volatile word *limits = (void *)(map+PAGE);
  CHECK(limits[0] >= PAGE && limits[0] <= limits[1]);
  EXPECT(call(233,map+PAGE,PAGE,4,0,0,0),0);
  EXPECT(call(134,10,0,map+PAGE,8,0,0),0);
  CHECK(limits[0] == 0);
  EXPECT(call(215,map,2*PAGE,0,0,0,0),0);

  EXPECT(call(68,fd,(word)mapped_signal_return,4,0,0,0),4);
  map = call(222,0,PAGE,5,2,fd,0);
  CHECK(map < (word)-4095);
  word action[] = {map,0,0};
  EXPECT(call(134,10,(word)action,0,8,0,0),0);
  EXPECT(call(129,call(172,0,0,0,0,0,0),10,0,0,0,0),0);
  action[0] = 0;
  EXPECT(call(134,10,(word)action,0,8,0,0),0);
  EXPECT(call(215,map,PAGE,0,0,0,0),0);

  closefile(fd);
  EXPECT(removefile(path,0),0);
  print("linux_ext4test: untouched mapped syscall buffers and signal code PASS\n");
}

void entry(word *stack)
{
  if(stack[0]==2 && same((char*)stack[2],"exec-pin")) {
    CHECK(openfile(POINT "/executable",2)==-26);
    long fd=openfile("/proc/self/exe",0);CHECK(fd>=0);
    CHECK(unmount()==-16 && removefile(POINT "/executable",0)==0);
    char link[128];long n=call(78,-100,(word)"/proc/self/exe",(word)link,sizeof(link)-1,0,0);
    CHECK(n>10);link[n]=0;CHECK(same(link,POINT "/executable (deleted)"));
    closefile(fd);char *args[]={"ext4-proc-exec","after-proc",0},*env[]={0};
    call(221,(word)"/proc/self/exe",(word)args,(word)env,0,0,0);quit(127);
  }
  if(stack[0]==2 && same((char*)stack[2],"after-proc"))quit(0);
  int verify_only=stack[0]==2 && same((char *)stack[2],"verify");
  long rc=call(34,-100,(word)POINT,0755,0,0,0);CHECK(rc==0 || rc==-17);
  long raw=openfile("/dev/vda3",2);CHECK(raw>=0);
  CHECK(call(40,(word)"/dev/vda2",(word)POINT,(word)"ext4",0,0,0)==-22);
  long marker=openfile(POINT "/covered-native-file",0x42);CHECK(marker>=0);closefile(marker);
  CHECK(mount()==0);exec_tests();mapping_tests();shared_mapping_tests();mapped_syscall_outputs();
  writable_links();
  if(stack[0]==2 && same((char*)stack[2],"interfaces")){
    CHECK(call(81,0,0,0,0,0,0)==0 && unmount()==0);closefile(raw);
    CHECK(removefile(POINT "/covered-native-file",0)==0 && removefile(POINT,1)==0);
    print("linux_ext4test: PASS interfaces\n");quit(0);
  }
  CHECK(call(68,raw,(word)"x",1,0,0,0)==-16); // fd predates mount.
  CHECK(openfile(POINT "/covered-native-file",0)==-2);
  if(verify_only)persistence(0);
  else {temporary_file();namespace_tests();native_links();concurrent_append(POINT "/append");concurrent_append("/p4_append");exhaustion();persistence(1);}
  CHECK(unmount()==0);closefile(raw);
  marker=openfile(POINT "/covered-native-file",0);CHECK(marker>=0);closefile(marker);
  CHECK(removefile(POINT "/covered-native-file",0)==0);
  CHECK(mount()==0);persistence(0);CHECK(unmount()==0);
  print("linux_ext4test: PASS\n");quit(0);
}
