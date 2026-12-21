// Real guest coverage for the writable auxiliary partition, on a private disk.
#include "syscall_arch.h"
#include "kernel/syscall.h"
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
// PROT_READ | PROT_EXEC has been supported on p3 since 22c429e.
// Read the actual first byte, including after a private COW write.
static void check_shared_rx(long fd)
{
  unsigned char expected;
  EXPECT(call(LINUX_SYS_pread64, fd, (word)&expected, 1, 0, 0, 0), 1);
  word mapped = call(LINUX_SYS_mmap, 0, PAGE, 5, 1, fd, 0);
  CHECK(mapped < (word)-4095 && mapped % PAGE == 0);
  CHECK(*(volatile unsigned char *)mapped == expected);
  EXPECT(call(LINUX_SYS_munmap, mapped, PAGE, 0, 0, 0, 0), 0);
  print("linux_ext4test: p3 shared RX map, read and unmap PASS\n");
}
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

static long setmask(word mask)
{
  return call(LINUX_SYS_umask, mask, 0, 0, 0, 0, 0);
}

static void mask_mode(const char *path, unsigned expected)
{
  struct stat64 st;
  EXPECT(call(LINUX_SYS_newfstatat,-100,(word)path,(word)&st,0x100,0,0),0);
  EXPECT(st.mode,expected);
}

static void mask_creation(void)
{
  const char *file=POINT "/file", *dir=POINT "/dir", *link=POINT "/link";
  EXPECT(setmask(0027),0022);
  long fd=openfile(file,0xc2);
  CHECK(fd>=0);
  closefile(fd);
  EXPECT(call(LINUX_SYS_mkdirat,-100,(word)dir,0777,0,0,0),0);
  mask_mode(file,0100640);
  mask_mode(dir,0040750);
  EXPECT(setmask(~0UL),0027);
  fd=openfile(file,0x42); // O_CREAT on an existing inode retains its mode.
  CHECK(fd>=0);
  closefile(fd);
  mask_mode(file,0100640);
  EXPECT(openfile(file,0xc2),-17);
  EXPECT(makelink("file",link),0);
  mask_mode(link,0120777);
  EXPECT(removefile(file,0),0);
  fd=openfile(file,0xc2);
  CHECK(fd>=0);
  closefile(fd);
  mask_mode(file,0100000);
  EXPECT(removefile(link,0),0);
  EXPECT(removefile(file,0),0);
  EXPECT(removefile(dir,1),0);
  EXPECT(setmask(0022),0777);
}

static void mask_inheritance(int share)
{
  EXPECT(setmask(0063),0022);
  long pid=call(LINUX_SYS_clone,17|(share?0x200:0),0,0,0,0,0);
  CHECK(pid>=0);
  if(!pid){
    EXPECT(setmask(0077),0063);
    char *args[]={"/linux_ext4test","umask-exec",0},*env[]={0};
    call(LINUX_SYS_execve,(word)args[0],(word)args,(word)env,0,0,0);
    quit(127);
  }
  int status=-1;
  EXPECT(call(LINUX_SYS_wait4,pid,(word)&status,0,0,0,0),pid);
  EXPECT(status,0);
  EXPECT(setmask(0022),share?0077:0063);
}

static void umask_tests(void)
{
  EXPECT(setmask(0022),0022);
  mask_inheritance(0);
  mask_inheritance(1);
  EXPECT(call(LINUX_SYS_mkdirat,-100,(word)POINT,0700,0,0,0),0);
  mask_creation();
  EXPECT(mount(),0);
  mask_creation();
  EXPECT(unmount(),0);
  EXPECT(removefile(POINT,1),0);
  print("linux_ext4test: PASS umask native p3 fork CLONE_FS exec\n");
}
#define OWNER_UID 0xfedcba98U
#define OWNER_GID 0x87654321U
#define OWNER_NOFOLLOW 0x100
#define OWNER_EMPTY 0x1000

static long owner_change(long dir, const char *name, unsigned uid, unsigned gid, int flags)
{
  return call(LINUX_SYS_fchownat, dir, (word)name, uid, gid, flags, 0);
}

static void owner_check(long dir, const char *name, int flags, unsigned uid, unsigned gid)
{
  struct stat64 st;
  struct {
    unsigned mask, blksize;
    word attributes;
    unsigned nlink, uid, gid;
    unsigned char rest[228];
  } sx;
  _Static_assert(sizeof(sx)==256, "Linux statx layout");
  EXPECT(call(LINUX_SYS_newfstatat, dir, (word)name, (word)&st, flags, 0, 0), 0);
  EXPECT(st.uid, uid);
  EXPECT(st.gid, gid);
  EXPECT(call(LINUX_SYS_statx, dir, (word)name, flags, 0x18, (word)&sx, 0), 0);
  EXPECT(sx.mask & 0x18, 0x18);
  EXPECT(sx.uid, uid);
  EXPECT(sx.gid, gid);
  if(flags & OWNER_EMPTY){
    statfile(dir, &st);
    EXPECT(st.uid, uid);
    EXPECT(st.gid, gid);
  }
}

static long change_mode(long dir, const char *name, word mode)
{
  // asm-generic syscall 53 has three arguments. A caller's unused a3 is arbitrary.
  return call(LINUX_SYS_fchmodat, dir, (word)name, mode, 0xbad0100, 0, 0);
}

static void owner_mode(long dir, const char *name, int flags, unsigned expected)
{
  struct stat64 st;
  EXPECT(call(LINUX_SYS_newfstatat, dir, (word)name, (word)&st, flags, 0, 0), 0);
  EXPECT(st.mode, expected);
}

static void mode_namespace(long dir, long fd)
{
  struct stat64 before, after;
  statfile(fd, &before);
  long delay[2]={0, 30000000};
  EXPECT(call(LINUX_SYS_nanosleep, (word)delay, 0, 0, 0, 0, 0), 0);
  EXPECT(setmask(0777), 0022);
  // File-type bits above the low twelve are ignored. The symlink stays 0777.
  EXPECT(change_mode(dir, "owner.link", 0040000 | 07751), 0);
  EXPECT(setmask(0022), 0777);
  owner_mode(dir, "owned", 0, 0107751);
  owner_mode(dir, "owner.link", OWNER_NOFOLLOW, 0120777);
  owner_check(fd, "", OWNER_EMPTY, OWNER_UID, OWNER_GID);
  statfile(fd, &after);
  EXPECT(before.mtime, after.mtime);
  EXPECT(before.mtime_ns, after.mtime_ns);
  CHECK(after.ctime>before.ctime ||
        (after.ctime==before.ctime && after.ctime_ns>before.ctime_ns));
  // Ownership changes clear setuid and executable setgid, retaining sticky.
  EXPECT(owner_change(fd, "", -1, OWNER_GID, OWNER_EMPTY), 0);
  owner_mode(dir, "owned", 0, 0101751);
  EXPECT(change_mode(dir, "owned", 06640), 0);
  EXPECT(owner_change(dir, "owned", OWNER_UID, -1, 0), 0);
  owner_mode(dir, "owned", 0, 0102640); // non-group-executable setgid survives.

  EXPECT(call(LINUX_SYS_mkdirat, dir, (word)"mode.dir", 0700, 0, 0, 0), 0);
  EXPECT(change_mode(dir, "mode.dir", 06771), 0);
  EXPECT(owner_change(dir, "mode.dir", 123456, OWNER_GID, 0), 0);
  owner_mode(dir, "mode.dir", 0, 0046771);
  EXPECT(call(LINUX_SYS_unlinkat, dir, (word)"mode.dir", 0x200, 0, 0, 0), 0);
  EXPECT(change_mode(-1, "owned", 0700), -9);
  EXPECT(change_mode(fd, "child", 0700), -20);
  EXPECT(change_mode(dir, "missing.mode", 0700), -2);
  EXPECT(change_mode(dir, "", 0700), -2);
  EXPECT(change_mode(dir, (char *)TOP, 0700), -14);
  EXPECT(call(LINUX_SYS_symlinkat, (word)"missing.mode", dir, (word)"dangling.mode", 0, 0, 0), 0);
  EXPECT(change_mode(dir, "dangling.mode", 0700), -2);
  EXPECT(call(LINUX_SYS_unlinkat, dir, (word)"dangling.mode", 0, 0, 0, 0), 0);
}

static void owner_namespace(long dir)
{
  long fd=call(LINUX_SYS_openat, dir, (word)"owned", 0xc2, 0600, 0, 0);
  CHECK(fd>=0);
  EXPECT(owner_change(dir, "owned", OWNER_UID, OWNER_GID, 0), 0);
  owner_check(dir, "owned", 0, OWNER_UID, OWNER_GID);
  owner_check(fd, "", OWNER_EMPTY, OWNER_UID, OWNER_GID);
  EXPECT(call(LINUX_SYS_symlinkat, (word)"owned", dir, (word)"owner.link", 0, 0, 0), 0);
  mode_namespace(dir, fd);
  EXPECT(owner_change(dir, "owner.link", 67890, 123456, OWNER_NOFOLLOW), 0);
  owner_check(dir, "owner.link", OWNER_NOFOLLOW, 67890, 123456);
  EXPECT(owner_change(dir, "owner.link", -1, 123457, 0), 0);
  owner_check(fd, "", OWNER_EMPTY, OWNER_UID, 123457);
  EXPECT(owner_change(dir, "owned", 87654, -1, 0), 0);
  EXPECT(owner_change(dir, "owned", -1, -1, 0), 0);
  owner_check(dir, "owner.link", 0, 87654, 123457);
  owner_check(dir, "owner.link", OWNER_NOFOLLOW, 67890, 123456);

  EXPECT(call(LINUX_SYS_renameat, dir, (word)"owned", dir, (word)"owner.renamed", 0, 0), 0);
  EXPECT(owner_change(dir, "owner.link", 1, 1, 0), -2);
  EXPECT(owner_change(dir, "owner.link", -1, 654321, OWNER_NOFOLLOW), 0);
  owner_check(dir, "owner.link", OWNER_NOFOLLOW, 67890, 654321);
  long replacement=call(LINUX_SYS_openat, dir, (word)"owned", 0xc2, 0600, 0, 0);
  CHECK(replacement>=0);
  EXPECT(owner_change(fd, "", OWNER_UID, -1, OWNER_EMPTY), 0);
  owner_check(dir, "owner.renamed", 0, OWNER_UID, 123457);
  EXPECT(call(LINUX_SYS_unlinkat, dir, (word)"owner.renamed", 0, 0, 0, 0), 0);
  EXPECT(owner_change(fd, "", -1, OWNER_GID, OWNER_EMPTY), 0);
  owner_check(fd, "", OWNER_EMPTY, OWNER_UID, OWNER_GID);
  owner_check(replacement, "", OWNER_EMPTY, 0, 0);
  EXPECT(owner_change(dir, "owner.renamed", 1, 1, 0), -2);
  EXPECT(owner_change(dir, "owned", 1, 1, 0x4000), -22);
  EXPECT(owner_change(fd, "", 1, 1, 0), -2);
  EXPECT(owner_change(-1, "", 1, 1, OWNER_EMPTY), -9);
  EXPECT(owner_change(replacement, "child", 1, 1, 0), -20);
  EXPECT(owner_change(dir, (char *)TOP, 1, 1, 0), -14);
  owner_check(dir, "owned", 0, 0, 0);
  closefile(replacement);
  closefile(fd);
  EXPECT(call(LINUX_SYS_unlinkat, dir, (word)"owner.link", 0, 0, 0, 0), 0);
  EXPECT(call(LINUX_SYS_unlinkat, dir, (word)"owned", 0, 0, 0, 0), 0);
}

static void owner_filesystem(int writing)
{
  long dir=openfile(POINT, 0x10000);
  CHECK(dir>=0);
  if(writing){
    owner_namespace(dir);
    long fd=call(LINUX_SYS_openat, dir, (word)"owner.keep", 0xc2, 0600, 0, 0);
    CHECK(fd>=0);
    EXPECT(owner_change(fd, "", OWNER_UID, OWNER_GID, OWNER_EMPTY), 0);
    owner_check(fd, "", OWNER_EMPTY, OWNER_UID, OWNER_GID);
    closefile(fd);
  }
  if(writing) EXPECT(change_mode(dir, "owner.keep", 06754), 0);
  owner_mode(dir, "owner.keep", 0, 0106754);
  owner_check(dir, "owner.keep", 0, OWNER_UID, OWNER_GID);
  if(!writing)
    EXPECT(call(LINUX_SYS_unlinkat, dir, (word)"owner.keep", 0, 0, 0, 0), 0);
  closefile(dir);
}

static void owner_tests(int writing)
{
  long old=openfile("/legacyowner", 0);
  CHECK(old>=0);
  if(writing){
    // This executable and data inode were packed by the previous native v3 mkfs.
    owner_check(old, "", OWNER_EMPTY, 0, 0);
    EXPECT(owner_change(-100, "/legacyowner", OWNER_UID, OWNER_GID, 0), 0);
    EXPECT(call(LINUX_SYS_mkdirat, -100, (word)POINT, 0700, 0, 0, 0), 0);
    long ro=openfile("/musl/date.lua", 0);
    CHECK(ro>=0);
    EXPECT(change_mode(-100, "/musl/date.lua", 0600), -30);
    EXPECT(owner_change(-100, "/musl/date.lua", 1, 2, 0), -30);
    EXPECT(owner_change(ro, "", 1, 2, OWNER_EMPTY), -30);
    closefile(ro);
  }
  owner_check(old, "", OWNER_EMPTY, OWNER_UID, OWNER_GID);
  closefile(old);
  owner_filesystem(writing);
  EXPECT(mount(), 0);
  owner_filesystem(writing);
  EXPECT(call(LINUX_SYS_sync, 0, 0, 0, 0, 0, 0), 0);
  EXPECT(unmount(), 0);
  if(!writing){
    EXPECT(owner_change(-100, "/legacyowner", 0, 0, 0), 0);
    EXPECT(removefile(POINT, 1), 0);
  }
  EXPECT(call(LINUX_SYS_sync, 0, 0, 0, 0, 0, 0), 0);
  print(writing ? "linux_ext4test: PASS chown write native-v3 p3\n" :
                  "linux_ext4test: PASS chown reboot native-v3 p3\n");
}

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
  check_shared_rx(fd);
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
static void removed_cwd(int shared)
{
  const char *dir=POINT "/oldcwd";
  EXPECT(call(LINUX_SYS_mkdirat,-100,(word)dir,0700,0,0,0),0);
  EXPECT(call(LINUX_SYS_chdir,(word)dir,0,0,0,0,0),0);
  long pid=call(LINUX_SYS_clone,17|(shared?0x200:0),0,0,0,0,0);
  CHECK(pid>=0);
  if(!pid){
    EXPECT(removefile(dir,1),0);
    EXPECT(call(LINUX_SYS_mkdirat,-100,(word)dir,0700,0,0,0),0);
    EXPECT(call(LINUX_SYS_getcwd,(word)buffer,sizeof(buffer),0,0,0,0),-2);
    EXPECT(openfile("child",0xc2),-2);
    quit(0);
  }
  int status=-1;
  EXPECT(call(LINUX_SYS_wait4,pid,(word)&status,0,0,0,0),pid);
  EXPECT(status,0);
  EXPECT(call(LINUX_SYS_getcwd,(word)buffer,sizeof(buffer),0,0,0,0),-2);
  EXPECT(openfile("parent",0xc2),-2);
  EXPECT(openfile(POINT "/oldcwd/child",0),-2);
  EXPECT(openfile(POINT "/oldcwd/parent",0),-2);
  EXPECT(unmount(),-16);
  EXPECT(call(LINUX_SYS_chdir,(word)"/",0,0,0,0,0),0);
  EXPECT(removefile(dir,1),0);
}

static void removed_directory_fd(void)
{
  const char *path = POINT "/open-directory";
  long root = openfile(POINT, 0x10000);
  CHECK(root >= 0);
  struct space64 before_space = space(root);
  struct stat64 before, removed, replacement;
  EXPECT(call(LINUX_SYS_mkdirat, -100, (word)path, 0700, 0, 0, 0), 0);
  long old = openfile(path, 0x10000);
  CHECK(old >= 0);
  statfile(old, &before);
  EXPECT(removefile(path, 1), 0);
  EXPECT(openfile(path, 0x10000), -2);
  EXPECT(call(LINUX_SYS_getdents64, old, (word)buffer, sizeof(buffer), 0, 0, 0), -2);
  statfile(old, &removed);
  CHECK(removed.ino == before.ino && removed.mode == before.mode && removed.nlink == 0 && removed.size == 0);
  EXPECT(call(LINUX_SYS_fchdir, old, 0, 0, 0, 0, 0), 0);
  EXPECT(call(LINUX_SYS_getcwd, (word)buffer, sizeof(buffer), 0, 0, 0, 0), -2);
  EXPECT(call(LINUX_SYS_chdir, (word)"/", 0, 0, 0, 0, 0), 0);

  EXPECT(call(LINUX_SYS_mkdirat, -100, (word)path, 0700, 0, 0, 0), 0);
  long live = openfile(path, 0x10000);
  CHECK(live >= 0);
  statfile(live, &replacement);
  CHECK(replacement.nlink > 0 && replacement.ino != before.ino);
  EXPECT(call(LINUX_SYS_openat, old, (word)"wrong", 0xc2, 0600, 0, 0), -2);
  CHECK(call(LINUX_SYS_getdents64, live, (word)buffer, sizeof(buffer), 0, 0, 0) > 0);
  closefile(old);
  closefile(live);
  EXPECT(removefile(path, 1), 0);
  struct space64 after_space = space(root);
  CHECK(after_space.bfree == before_space.bfree && after_space.ffree == before_space.ffree);
  closefile(root);
}

static void cwd_rmdir_tests(void)
{
  const char *src=POINT "/src", *dst=POINT "/dst", *child=POINT "/dst/child";
  EXPECT(call(LINUX_SYS_mkdirat,-100,(word)POINT,0700,0,0,0),0);
  EXPECT(mount(),0);
  EXPECT(removefile(POINT,1),-16);
  removed_directory_fd();
  removed_cwd(0);
  removed_cwd(1);
  EXPECT(call(LINUX_SYS_mkdirat,-100,(word)src,0700,0,0,0),0);
  EXPECT(call(LINUX_SYS_mkdirat,-100,(word)dst,0700,0,0,0),0);
  EXPECT(call(LINUX_SYS_chdir,(word)dst,0,0,0,0,0),0);
  long fd=openfile(dst,0x10000);CHECK(fd>=0);
  long moved = openfile(src, 0x10000);
  CHECK(moved >= 0);
  long alias = call(23, moved, 0, 0, 0, 0, 0);
  CHECK(alias >= 0);
  closefile(moved);
  EXPECT(call(LINUX_SYS_renameat,-100,(word)src,-100,(word)dst,0,0),0);
  EXPECT(call(LINUX_SYS_getcwd,(word)buffer,sizeof(buffer),0,0,0,0),-2);
  EXPECT(openfile("wrong",0xc2),-2);
  EXPECT(call(LINUX_SYS_openat,fd,(word)"wrong",0xc2,0600,0,0),-2);
  EXPECT(openfile(POINT "/dst/wrong",0),-2);
  EXPECT(call(LINUX_SYS_fchdir, alias, 0, 0, 0, 0, 0), 0);
  closefile(alias);
  CHECK(call(LINUX_SYS_getcwd, (word)buffer, sizeof(buffer), 0, 0, 0, 0) > 0 &&
        same((char *)buffer, dst));
  long marker = openfile("marker", 0xc2);
  CHECK(marker >= 0);
  closefile(marker);
  EXPECT(removefile(POINT "/dst/marker", 0), 0);
  EXPECT(call(LINUX_SYS_fchdir, fd, 0, 0, 0, 0, 0), 0);
  EXPECT(call(LINUX_SYS_getcwd, (word)buffer, sizeof(buffer), 0, 0, 0, 0), -2);
  EXPECT(openfile("wrong", 0xc2), -2);
  EXPECT(openfile(POINT "/dst/wrong", 0), -2);
  CHECK(call(LINUX_SYS_getdents64,fd,(word)buffer,sizeof(buffer),0,0,0)>0);
  closefile(fd);
  EXPECT(call(LINUX_SYS_chdir,(word)dst,0,0,0,0,0),0);
  fd=openfile("child",0xc2);CHECK(fd>=0);closefile(fd);
  EXPECT(removefile(dst,1),-39);
  CHECK(call(LINUX_SYS_getcwd,(word)buffer,sizeof(buffer),0,0,0,0)>0 &&
        same((char *)buffer,dst));
  EXPECT(removefile(child,0),0);
  EXPECT(call(LINUX_SYS_chdir,(word)"/",0,0,0,0,0),0);
  EXPECT(removefile(dst,1),0);
  EXPECT(call(LINUX_SYS_sync,0,0,0,0,0,0),0);
  EXPECT(unmount(),0);
  EXPECT(removefile(POINT,1),0);
  print("linux_ext4test: PASS p3 cwd rmdir, replacement and mount lifetime\n");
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
  long fd = openfile(file, 0xc2);
  CHECK(fd >= 0);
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
  // Only the existing last page can be overwritten on the full volume.
  EXPECT(seek(fd,total-PAGE,0),(long)(total-PAGE));
  data[0]^=0xff;
  EXPECT(call(64,fd,(word)data,2*PAGE,0,0,0),PAGE);
  EXPECT(seek(fd,0,1),(long)total);
  EXPECT(call(64,fd,(word)data,PAGE,0,0,0),-28);
  EXPECT(call(67,fd,(word)buffer,PAGE,total-PAGE,0,0),PAGE);
  for(word i=0;i<PAGE;i++)CHECK(buffer[i]==data[i]);
  print("linux_ext4test: full p3 write=4096/8192 retry=-28 prefix verified\n");
  struct space64 full=space(fd);CHECK(full.bfree<before.bfree);
  CHECK(call(46,fd,0,0,0,0,0)==0);
  struct space64 after=space(fd);CHECK(after.bfree==before.bfree);
  CHECK(seek(fd,0,0)==0 && call(64,fd,(word)"ok",2,0,0,0)==2);closefile(fd);CHECK(removefile(POINT "/fill",0)==0);
}

static void print_count(word value)
{
  char number[24];
  char *p=number+sizeof(number);
  *--p=0;
  do{*--p='0'+value%10;value/=10;}while(value);
  print(p);
}

static struct space64 fstime_space(const char *stage)
{
  long root=openfile(POINT,0x10000);
  CHECK(root>=0);
  struct space64 s=space(root);
  closefile(root);
  CHECK(s.type==0xef53 && s.bsize==PAGE);
  print("fstime-resources: ");print(stage);
  print(" blocks=");print_count(s.blocks);print(" free=");print_count(s.bfree);
  print(" inodes=");print_count(s.files);print(" ifree=");print_count(s.ffree);
  print("\n");
  return s;
}

// fstime's -m counts KiB. Both files are relative to cwd, and the copy
// workload can grow each to 2,000 full 4 KiB buffers before rewinding.
#define FSTIME_BLOCKS 2000
#define FSTIME_DIR POINT "/unixbench-u0"
static void fstime_file(const char *path,unsigned tag,int writing)
{
  long fd=openfile(path,writing?0xc2:0);
  CHECK(fd>=0);
  struct space64 s=space(fd);
  CHECK(s.type==0xef53 && s.bsize==PAGE);
  for(unsigned block=0;block<FSTIME_BLOCKS;block++){
    for(unsigned n=0;n<PAGE;n++)
      data[n]=(unsigned char)((block>>8)+block*17+n*13+tag);
    data[0]=(unsigned char)block;
    data[1]=(unsigned char)(block>>8);
    data[2]=(unsigned char)tag;
    if(writing){
      EXPECT(call(64,fd,(word)data,PAGE,0,0,0),PAGE);
    }else{
      EXPECT(call(63,fd,(word)buffer,PAGE,0,0,0),PAGE);
      for(unsigned n=0;n<PAGE;n++)CHECK(buffer[n]==data[n]);
    }
  }
  if(writing)EXPECT(call(82,fd,0,0,0,0,0),0);
  else EXPECT(call(63,fd,(word)buffer,1,0,0,0),0);
  struct stat64 st;
  statfile(fd,&st);
  CHECK(st.size==FSTIME_BLOCKS*PAGE);
  closefile(fd);
}

static void fstime_resources(void)
{
  EXPECT(call(34,-100,(word)POINT,0700,0,0,0),0);
  EXPECT(mount(),0);
  struct space64 initial=fstime_space("before");
  CHECK(initial.blocks==32768); // The private 128 MiB submission p3.
  EXPECT(call(34,-100,(word)FSTIME_DIR,0700,0,0,0),0);
  EXPECT(call(49,(word)FSTIME_DIR,0,0,0,0,0),0);
  fstime_file("dummy0",0,1);
  fstime_file("dummy1",101,1);
  struct space64 peak=fstime_space("coexisting");
  CHECK(initial.bfree>=peak.bfree+2*FSTIME_BLOCKS && initial.ffree==peak.ffree+3);
  EXPECT(call(81,0,0,0,0,0,0),0);
  EXPECT(call(49,(word)"/",0,0,0,0,0),0);
  EXPECT(unmount(),0);
  EXPECT(mount(),0);
  EXPECT(call(49,(word)FSTIME_DIR,0,0,0,0,0),0);
  fstime_file("dummy0",0,0);
  fstime_file("dummy1",101,0);
  print("fstime-resources: two 8192000-byte files verified after sync/remount\n");
  exhaustion();
  EXPECT(removefile("dummy0",0),0);
  EXPECT(removefile("dummy1",0),0);
  EXPECT(call(49,(word)"/",0,0,0,0,0),0);
  EXPECT(removefile(FSTIME_DIR,1),0);
  EXPECT(call(81,0,0,0,0,0,0),0);
  EXPECT(unmount(),0);
  EXPECT(mount(),0);
  struct space64 final=fstime_space("clean");
  CHECK(final.bfree==initial.bfree && final.ffree==initial.ffree);
  EXPECT(openfile(FSTIME_DIR,0),-2);
  EXPECT(unmount(),0);
  EXPECT(removefile(POINT,1),0);
  print("linux_ext4test: PASS fstime_resources\n");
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
  EXPECT(call(LINUX_SYS_ftruncate,fd,0,0,0,0,0),-16);
  check_shared_rx(fd);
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
static void shared_cache_collision(void)
{
  const char *path = POINT "/cache-alias";
  const word span = 4 * PAGE, collision = 2048 * PAGE;
  long writer = openfile(path, 0xc2);
  CHECK(writer >= 0);
  EXPECT(call(46, writer, collision + span, 0, 0, 0, 0), 0);
  for (int i = 0; i < 4; i++) {
    for (word j = 0; j < PAGE; j++) buffer[j] = 'a' + i;
    EXPECT(call(68, writer, (word)buffer, PAGE, i * PAGE, 0, 0), PAGE);
  }
  long reader = openfile(path, 0);
  CHECK(reader >= 0);
  word addr = call(222, 0, span, 1, 1, reader, 0);
  CHECK(addr < (word)-4095);
  volatile unsigned char *view = (void *)addr;
  for (int i = 0; i < 4; i++) CHECK(view[i * PAGE] == 'a' + i);
  // A different offset hashes to the same slot. Its contents must never
  // replace a mapped page, including during a backend refill.
  for (word j = 0; j < PAGE; j++) buffer[j] = 'x';
  for (int i = 0; i < 4; i++) {
    word pos = collision + i * PAGE;
    EXPECT(call(68, writer, (word)buffer, PAGE, pos, 0, 0), PAGE);
    EXPECT(call(67, reader, (word)buffer, PAGE, pos, 0, 0), PAGE);
    CHECK(buffer[0] == 'x' && view[i * PAGE] == 'a' + i);
  }
  word alias = call(222, 0, span, 3, 1, writer, 0);
  CHECK(alias < (word)-4095);
  ((volatile unsigned char *)alias)[2 * PAGE] = 'z';
  CHECK(view[2 * PAGE] == 'z');
  EXPECT(call(227, alias, span, 4, 0, 0, 0), 0);
  EXPECT(call(215, alias, span, 0, 0, 0, 0), 0);
  EXPECT(call(215, addr, span, 0, 0, 0, 0), 0);
  EXPECT(call(67, reader, (word)buffer, PAGE, 2 * PAGE, 0, 0), PAGE);
  CHECK(buffer[0] == 'z' && buffer[1] == 'c');
  // Keep a dirty frame after its writable mapping goes away. Repeated
  // read-only faults must see both that frame and its clean neighbours.
  alias = call(222, 0, span, 3, 1, writer, 0);
  CHECK(alias < (word)-4095);
  ((volatile unsigned char *)alias)[PAGE] = 'y';
  EXPECT(call(215, alias, span, 0, 0, 0, 0), 0);
  for (int pass = 0; pass < 3; ++pass) {
    addr = call(222, 0, span, 1, 1, reader, 0);
    CHECK(addr < (word)-4095);
    view = (void *)addr;
    CHECK(view[0] == 'a' && view[PAGE] == 'y' &&
          view[2 * PAGE] == 'z' && view[3 * PAGE] == 'd');
    EXPECT(call(215, addr, span, 0, 0, 0, 0), 0);
  }
  closefile(reader);
  closefile(writer);
  EXPECT(removefile(path, 0), 0);
  print("linux_ext4test: mapped cache collision and writable alias PASS\n");
}

static void shared_read_tests(void)
{
  const char *path=POINT "/shared";
  const char *alias=POINT "/shared-link";
  const word extent=256*PAGE;
  long writer=openfile(path,0xc2);CHECK(writer>=0);
  EXPECT(call(46,writer,extent,0,0,0,0),0);
  EXPECT(makelink("shared",alias),0);
  long reader=openfile(alias,0);CHECK(reader>=0);
  word first=call(222,0,extent+PAGE,1,1,reader,0);
  word second=call(222,0,PAGE,0,1,writer,PAGE);
  CHECK(first<(word)-4095 && second<(word)-4095);
  EXPECT(call(227,first,extent+PAGE,2,0,0,0),0);
  EXPECT(call(227,first,0,2,0,0,0),0);
  EXPECT(call(227,first+1,PAGE,2,0,0,0),-22);
  EXPECT(call(227,first,PAGE,5,0,0,0),-22);
  EXPECT(call(227,first,PAGE,8,0,0,0),-22);
  EXPECT(call(226,second,PAGE,1,0,0,0),0);
  EXPECT(call(LINUX_SYS_mprotect, second, PAGE, 5, 0, 0, 0), 0);
  EXPECT(call(LINUX_SYS_mprotect, second, PAGE, 1, 0, 0, 0), 0);
  print("linux_ext4test: p3 shared RX mprotect and restore PASS\n");
  EXPECT(call(226,first,PAGE,3,0,0,0),-13);
  EXPECT(call(222,second,PAGE,1,0x11,-1,0),-9);
  EXPECT(call(68,writer,second,1,8,0,0),1); // Kernel copy from a cold mapping.
  CHECK(*(volatile unsigned char *)second == 0);
  EXPECT(call(68,writer,(word)path,length(path)+1,2*PAGE,0,0),length(path)+1);
  long via_map=call(56,-100,first+2*PAGE,0,0,0,0);CHECK(via_map>=0);
  closefile(via_map);
  volatile unsigned char *a=(void *)(word)first, *b=(void *)(word)second;
  CHECK(a[PAGE]==0 && a[extent-1]==0 && b[0]==0);
  EXPECT(call(68,writer,(word)"abc",3,PAGE,0,0),3);
  CHECK(a[PAGE]=='a' && b[0]=='a' && b[2]=='c');

  word source=call(222,0,2*PAGE,3,0x22,-1,0);CHECK(source<(word)-4095);
  *(volatile char *)(source+PAGE-1)='q';
  EXPECT(call(226,source+PAGE,PAGE,0,0,0,0),0);
  EXPECT(call(68,writer,source+PAGE-1,2,PAGE,0,0),1);
  CHECK(a[PAGE]=='q' && b[0]=='q' && b[1]=='b');
  EXPECT(call(215,source,2*PAGE,0,0,0,0),0);
  EXPECT(call(46,writer,0,0,0,0,0),-16);

  long child=call(220,17,0,0,0,0,0);CHECK(child>=0);
  if(!child) {
    CHECK(a[PAGE]=='q' && b[0]=='q');
    EXPECT(call(68,writer,(word)"z",1,PAGE,0,0),1);
    quit(0);
  }
  int status=-1;
  EXPECT(call(260,child,(word)&status,0,0,0,0),child);
  CHECK(!status && a[PAGE]=='z' && b[0]=='z');
  child=call(220,17,0,0,0,0,0);CHECK(child>=0);
  if(!child)quit(a[extent]);
  EXPECT(call(260,child,(word)&status,0,0,0,0),child);
  CHECK(status==7);

  closefile(reader);closefile(writer);
  EXPECT(removefile(alias,0),0);EXPECT(removefile(path,0),0);
  EXPECT(unmount(),-16);
  EXPECT(call(215,first,extent+PAGE,0,0,0,0),0);
  EXPECT(call(227,first,extent+PAGE,2,0,0,0),-12);
  CHECK(b[0]=='z');
  EXPECT(call(215,second,PAGE,0,0,0,0),0);
  print("linux_ext4test: shared read aliases/fork/write-prefix/EOF/release PASS\n");
}
static void shared_write_tests(void)
{
  const char *path=POINT "/shared-writable";
  long writer=openfile(path,0xc2);CHECK(writer>=0);
  EXPECT(call(46,writer,PAGE+3,0,0,0,0),0);
  long reader=openfile(path,0);CHECK(reader>=0);
  EXPECT(call(222,0,PAGE,3,1,reader,0),-13);
  word first=call(222,0,2*PAGE,3,1,writer,0);
  word second=call(222,0,2*PAGE,1,1,reader,0);
  CHECK(first<(word)-4095 && second<(word)-4095);
  volatile unsigned char *a=(void *)(word)first, *b=(void *)(word)second;
  EXPECT(call(68,writer,(word)"v",1,0,0,0),1);
  EXPECT(call(67,reader,first+4,1,0,0,0),1); // Cold writable user buffer.
  CHECK(b[4]=='v');
  a[5]='w';a[PAGE+1]='t';a[PAGE+4]='!';
  CHECK(b[5]=='w' && b[PAGE+1]=='t');
  EXPECT(call(67,reader,(word)buffer,1,5,0,0),1);CHECK(buffer[0]=='w');
  long child=call(220,17,0,0,0,0,0);CHECK(child>=0);
  if(!child) {
    CHECK(b[5]=='w' && b[PAGE+1]=='t');
    a[7]='f';
    quit(0);
  }
  int status=-1;
  EXPECT(call(260,child,(word)&status,0,0,0,0),child);
  CHECK(!status && b[7]=='f');
  EXPECT(call(46,writer,PAGE+5,0,0,0,0),-16);
  EXPECT(call(227,first+PAGE,PAGE,6,0,0,0),0);
  EXPECT(call(226,first,PAGE,1,0,0,0),0);
  EXPECT(call(226,first,PAGE,3,0,0,0),0);
  EXPECT(call(215,first,2*PAGE,0,0,0,0),0);
  EXPECT(call(215,second,2*PAGE,0,0,0,0),0);

  child=call(220,17,0,0,0,0,0);CHECK(child>=0);
  if(!child) {
    word map=call(222,0,PAGE,3,1,writer,0);CHECK(map<(word)-4095);
    *(volatile unsigned char *)(map+6)='e';
    char *args[]={"ext4-exec","after-proc",0};
    call(221,(word)"/linux_ext4test",(word)args,0,0,0,0);
    quit(127);
  }
  status=-1;
  EXPECT(call(260,child,(word)&status,0,0,0,0),child);
  EXPECT(status,0);
  EXPECT(call(67,reader,(word)buffer,4,4,0,0),4);
  CHECK(buffer[0]=='v' && buffer[1]=='w' && buffer[2]=='e' && buffer[3]=='f');
  EXPECT(call(82,writer,0,0,0,0,0),0);
  closefile(reader);closefile(writer);
  EXPECT(unmount(),0);
  EXPECT(mount(),0);
  reader=openfile(path,0);CHECK(reader>=0);
  EXPECT(call(67,reader,(word)buffer,4,4,0,0),4);
  CHECK(buffer[0]=='v' && buffer[1]=='w' && buffer[2]=='e' && buffer[3]=='f');
  EXPECT(call(67,reader,(word)buffer,8,PAGE,0,0),3);
  CHECK(buffer[0]==0 && buffer[1]=='t' && buffer[2]==0);
  closefile(reader);
  EXPECT(removefile(path,0),0);
  print("linux_ext4test: shared write coherence/msync/exec/remount PASS\n");
}
static long sync_range(long fd, word offset, word size, int flags)
{
  return call(LINUX_SYS_sync_file_range, fd, offset, size, flags, 0, 0);
}

static void range_on_file(const char *path)
{
  long fd = openfile(path, 0xc2);
  CHECK(fd >= 0);
  EXPECT(call(LINUX_SYS_ftruncate, fd, 2 * PAGE, 0, 0, 0, 0), 0);
  EXPECT(call(LINUX_SYS_fsync, fd, 0, 0, 0, 0, 0), 0);
  word mapping = call(LINUX_SYS_mmap, 0, 2 * PAGE, 3, 1, fd, 0);
  CHECK(mapping < (word)-4095);
  volatile char *bytes = (void *)mapping;
  bytes[17] = 'a';
  bytes[PAGE + 19] = 'b';
  EXPECT(sync_range(fd, 17, 1, 7), 0);
  EXPECT(sync_range(fd, PAGE + 19, 0, 2), 0);
  EXPECT(sync_range(fd, PAGE + 19, 0, 4), 0);
  EXPECT(sync_range(fd, (1UL << 63) - 1, 1, 2), -22);
  EXPECT(sync_range(-1, -1, -1, 8), -9);
  EXPECT(seek(fd, 0, 1), 0);
  EXPECT(call(LINUX_SYS_munmap, mapping, 2 * PAGE, 0, 0, 0, 0), 0);
  closefile(fd);
}

static void check_synced_file(const char *path)
{
  long fd = openfile(path, 0);
  CHECK(fd >= 0);
  EXPECT(call(LINUX_SYS_pread64, fd, (word)buffer, 2 * PAGE, 0, 0, 0), 2 * PAGE);
  CHECK(buffer[17] == 'a' && buffer[PAGE + 19] == 'b');
  closefile(fd);
  EXPECT(removefile(path, 0), 0);
}

static void sync_range_tests(void)
{
  EXPECT(call(LINUX_SYS_mkdirat, -100, (word)POINT, 0700, 0, 0, 0), 0);
  const char *path = POINT "/sync-range";
  range_on_file(path);
  check_synced_file(path);
  EXPECT(mount(), 0);
  range_on_file(path);
  EXPECT(unmount(), 0);
  EXPECT(mount(), 0);
  check_synced_file(path);
  EXPECT(unmount(), 0);
  EXPECT(removefile(POINT, 1), 0);
  print("linux_ext4test: PASS native and p3 bounded sync and wait\n");
}

static long memory_advice(word address, word size, int advice)
{
  return call(LINUX_SYS_madvise, address, size, advice, 0, 0, 0);
}

static long advice_fork(void)
{
  long pid = call(LINUX_SYS_clone, 17, 0, 0, 0, 0, 0);
  CHECK(pid >= 0);
  return pid;
}

static void advice_wait(long pid, int wanted)
{
  int status = -1;
  EXPECT(call(LINUX_SYS_wait4, pid, (word)&status, 0, 0, 0, 0), pid);
  EXPECT(status, wanted);
}

static void fork_advice_tests(void)
{
  enum { NORMAL = 0, DONTFORK = 10, DOFORK = 11, WIPE = 18, KEEP = 19 };
  int stack_word = 7;
  EXPECT(memory_advice((word)&stack_word & ~(PAGE - 1), PAGE, NORMAL), 0);
  word base = call(LINUX_SYS_mmap, 0, 4 * PAGE, 3, 0x22, -1, 0);
  CHECK(base < (word)-4095);
  volatile char *data = (void *)base;
  for (word page = 0; page < 4; page++) data[page * PAGE] = page + 4;
  EXPECT(memory_advice(base + 1, 0, WIPE), -22);
  EXPECT(memory_advice(base, 0, WIPE), 0);
  EXPECT(memory_advice(base + PAGE, PAGE + 1, WIPE), 0);
  EXPECT(memory_advice(base + 2 * PAGE, 1, KEEP), 0);
  EXPECT(memory_advice(base + 3 * PAGE, 1, DONTFORK), 0);
  long child = advice_fork();
  if (!child) {
    CHECK(data[0] == 4 && data[PAGE] == 0 && data[2 * PAGE] == 6);
    EXPECT(memory_advice(base + 3 * PAGE, PAGE, NORMAL), -12);
    data[PAGE] = 9;
    long grandchild = advice_fork();
    if (!grandchild) {
      CHECK(data[PAGE] == 0);
      quit(0);
    }
    advice_wait(grandchild, 0);
    CHECK(data[PAGE] == 9);
    quit(0);
  }
  advice_wait(child, 0);
  CHECK(data[PAGE] == 5 && data[3 * PAGE] == 7);
  EXPECT(memory_advice(base + 3 * PAGE, 1, DOFORK), 0);
  child = advice_fork();
  if (!child) {
    CHECK(data[3 * PAGE] == 7);
    quit(0);
  }
  advice_wait(child, 0);
  EXPECT(call(LINUX_SYS_munmap, base + PAGE, PAGE, 0, 0, 0, 0), 0);
  EXPECT(memory_advice(base, 4 * PAGE, WIPE), -12);
  child = advice_fork();
  if (!child) {
    CHECK(data[0] == 0 && data[2 * PAGE] == 0 && data[3 * PAGE] == 0);
    EXPECT(memory_advice(base + PAGE, PAGE, NORMAL), -12);
    quit(0);
  }
  advice_wait(child, 0);
  CHECK(data[0] == 4 && data[2 * PAGE] == 6);
  EXPECT(call(LINUX_SYS_munmap, base, 4 * PAGE, 0, 0, 0, 0), 0);
  base = call(LINUX_SYS_mmap, 0, PAGE, 3, 0x21, -1, 0);
  CHECK(base < (word)-4095);
  EXPECT(memory_advice(base, PAGE, WIPE), -22);
  EXPECT(memory_advice(base, PAGE, KEEP), 0);
  EXPECT(call(LINUX_SYS_munmap, base, PAGE, 0, 0, 0, 0), 0);
  print("linux_ext4test: PASS fork advice range gaps, restoration and child inheritance\n");
}

void entry(word *stack)
{
  if (stack[0] == 2 && same((char *)stack[2], "sync-range")) {
    sync_range_tests();
    quit(0);
  }
  if (stack[0] == 2 && same((char *)stack[2], "fork-advice")) {
    fork_advice_tests();
    quit(0);
  }
  if(stack[0]==2 && same((char*)stack[2],"cwd-rmdir")){
    cwd_rmdir_tests();
    quit(0);
  }
  if(stack[0]==2 && (same((char*)stack[2],"chown-write") || same((char*)stack[2],"chown-reboot"))){
    owner_tests(same((char*)stack[2],"chown-write"));
    quit(0);
  }
  if(stack[0]==2 && same((char*)stack[2],"umask-exec")){
    EXPECT(setmask(0077),0077);
    quit(0);
  }
  if(stack[0]==2 && same((char*)stack[2],"umask")){
    umask_tests();
    quit(0);
  }
  if(stack[0]==2 && same((char*)stack[2],"fstime_resources")){
    fstime_resources();
    quit(0);
  }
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
  CHECK(mount()==0);exec_tests();mapping_tests();shared_cache_collision();shared_read_tests();shared_write_tests();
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
