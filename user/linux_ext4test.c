// Real guest coverage for the writable auxiliary partition, on a private disk.
#include "syscall_arch.h"
typedef unsigned long word;
#define PAGE 4096UL
#define POINT "/rwtest"
#if defined(__loongarch__)
#define TOP (1UL<<46)
__asm__(".global _start\n_start:\n move $a0,$sp\n b entry\n");
#else
#define TOP (1UL<<38)
__asm__(".global _start\n_start:\n .option push\n .option norelax\n lla gp,__global_pointer$\n .option pop\n mv a0,sp\n tail entry\n");
#endif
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
  if(writing){fill(0,sizeof(data));CHECK(call(64,fd,(word)data,sizeof(data),0,0,0)==sizeof(data));CHECK(call(82,fd,0,0,0,0,0)==0);}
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
  CHECK(call(222,0,PAGE,1,2,fd,0)==(word)-95);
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
  // This first public profile does not expose symlink mutation: B's current
  // unlink/stat APIs only open ordinary files/directories. Check refusal and
  // retain positive legacy link coverage on the native backend below.
  EXPECT(call(36,(word)"data",-100,(word)(POINT "/renamed/link"),0,0,0),-95);
  CHECK(openfile(POINT "/renamed/link",0)==-2);
  CHECK(call(49,(word)(POINT "/renamed"),0,0,0,0,0)==0);
  CHECK(call(17,(word)buffer,sizeof(buffer),0,0,0,0)>0 && same((char *)buffer,POINT "/renamed"));
  CHECK(unmount()==-16 && removefile(POINT "/renamed",1)==-16);
  CHECK(call(49,(word)"/",0,0,0,0,0)==0);
  CHECK(call(61,dir,(word)buffer,sizeof(buffer),0,0,0)>0);
  closefile(dir);closefile(fd);
  CHECK(removefile(POINT "/renamed/data",0)==0);
  CHECK(removefile(POINT "/renamed",1)==0);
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
void entry(word *stack)
{
  int verify_only=stack[0]==2 && same((char *)stack[2],"verify");
  long rc=call(34,-100,(word)POINT,0755,0,0,0);CHECK(rc==0 || rc==-17);
  long raw=openfile("/dev/vda3",2);CHECK(raw>=0);
  CHECK(call(40,(word)"/dev/vda2",(word)POINT,(word)"ext4",0,0,0)==-22);
  long marker=openfile(POINT "/covered-native-file",0x42);CHECK(marker>=0);closefile(marker);
  CHECK(mount()==0);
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
