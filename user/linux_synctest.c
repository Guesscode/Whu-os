// Optional raw Linux ABI test. Use only a private writable auxiliary disk.
// prepare intentionally leaves another process's dirty mapping alive: stop
// QEMU after PREPARED, then run verify on the same disk in a new QEMU process.
#include "syscall_arch.h"
typedef unsigned long word;
#define PAGE 4096UL
#define SIZE (2*PAGE)
#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0,$sp\n b sync_entry\n");
#else
__asm__(".global _start\n_start:\n .option push\n .option norelax\n"
        " lla gp,__global_pointer$\n .option pop\n mv a0,sp\n tail sync_entry\n");
#endif
static long call(word n,word a,word b,word c,word d,word e,word f)
{
  register word a0 asm(UREG("a0"))=a,a1 asm(UREG("a1"))=b,a2 asm(UREG("a2"))=c;
  register word a3 asm(UREG("a3"))=d,a4 asm(UREG("a4"))=e,a5 asm(UREG("a5"))=f;
  register word a7 asm(UREG("a7"))=n;
  asm volatile(USER_SYSCALL:"+r"(a0):"r"(a1),"r"(a2),"r"(a3),"r"(a4),"r"(a5),"r"(a7):"memory");
  return a0;
}
static void print(const char *s)
{word n=0;while(s[n])n++;call(64,1,(word)s,n,0,0,0);}
static int same(const char *a,const char *b)
{while(*a&&*a==*b){a++;b++;}return *a==*b;}
static void __attribute__((noreturn)) quit(int n)
{call(94,n,0,0,0,0,0);for(;;){}}
static void check(int ok,int line)
{
  if(ok)return;
  char out[20];int n=0;do{out[n++]='0'+line%10;line/=10;}while(line);
  print("linux_synctest: FAIL line=");
  while(n)call(64,1,(word)&out[--n],1,0,0,0);
  print("\n");quit(1);
}
#define CHECK(x) check(!!(x),__LINE__)
struct stat64 {
  word dev,ino;
  unsigned mode,nlink,uid,gid;
  word rdev,pad1;
  long size;
  int blksize,pad2;
  long blocks,atime,atime_ns,mtime,mtime_ns,ctime,ctime_ns;
  unsigned unused[2];
};
_Static_assert(sizeof(struct stat64)==128,"Linux stat layout");
static unsigned char buffer[SIZE];
static long opened(const char *path,int flags)
{long fd=call(56,-100,(word)path,flags,0600,0,0);CHECK(fd>=0);return fd;}
static void closefd(long fd){CHECK(call(57,fd,0,0,0,0,0)==0);}
static void unlinkfile(const char *path)
{CHECK(call(35,-100,(word)path,0,0,0,0)==0);}
static void statfd(long fd,struct stat64 *s)
{CHECK(call(80,fd,(word)s,0,0,0,0)==0);}
static unsigned char pattern(word at,unsigned round)
{return (at*29+round*17+11)&255;}
static void check_pattern(long fd,unsigned round)
{
  CHECK(call(67,fd,(word)buffer,SIZE,0,0,0)==SIZE);
  for(word i=0;i<SIZE;i++)CHECK(buffer[i]==pattern(i,round));
}
static void sendbyte(long fd)
{CHECK(call(64,fd,(word)"G",1,0,0,0)==1);}
static void recvbyte(long fd)
{char c;CHECK(call(63,fd,(word)&c,1,0,0,0)==1&&c=='G');}
static void waitchild(long pid)
{int status=-1;CHECK(call(260,pid,(word)&status,0,0,0,0)==pid&&status==0);}

// The caller never maps this inode. Its child gets an independent mm and
// alone owns the SHARED cache references when the caller synchronizes the fd.
static void remote_mapping(long fd,unsigned round,int hold)
{
  int ready[2],release[2];
  CHECK(call(59,(word)ready,0,0,0,0,0)==0);
  CHECK(call(59,(word)release,0,0,0,0,0)==0);
  long pid=call(220,17,0,0,0,0,0);CHECK(pid>=0);
  if(!pid){
    closefd(ready[0]);closefd(release[1]);
    word address=call(222,0,SIZE,3,1,fd,0);CHECK(address<(word)-4095);
    volatile unsigned char *p=(void *)address;
    for(word i=0;i<SIZE;i++)p[i]=pattern(i,round);
    sendbyte(ready[1]);recvbyte(release[0]);
    if(!(round&1))CHECK(call(215,address,SIZE,0,0,0,0)==0);
    closefd(ready[1]);closefd(release[0]);quit(0);
  }
  closefd(ready[1]);closefd(release[0]);recvbyte(ready[0]);
  CHECK(call(round&1?83:82,fd,0,0,0,0,0)==0);
  if(hold){
    print("linux_synctest: PREPARED child-mapping-live\n");
    // Neither task can reach munmap/exit before the host stops this QEMU.
    recvbyte(ready[0]);quit(1);
  }
  check_pattern(fd,round);
  sendbyte(release[1]);
  // Race subsequent syncs against explicit munmap and last-mm exit cleanup.
  for(int i=0;i<4;i++)CHECK(call(i&1?83:82,fd,0,0,0,0,0)==0);
  waitchild(pid);closefd(ready[0]);closefd(release[1]);
}

static void readonly_mapping(void)
{
  const char *path="/sync_ro";
  long fd=opened(path,0xc2);
  CHECK(call(46,fd,SIZE,0,0,0,0)==0);
  struct {long sec,nsec;} times[2]={{123,456},{123,789}};
  CHECK(call(88,-100,(word)path,(word)times,0,0,0)==0);
  struct stat64 before,after;statfd(fd,&before);
  CHECK(before.size==SIZE&&before.blocks==0);
  closefd(fd);fd=opened(path,0);
  word address=call(222,0,SIZE,1,1,fd,0);CHECK(address<(word)-4095);
  volatile unsigned char *p=(void *)address;
  CHECK(p[0]==0&&p[PAGE-1]==0&&p[PAGE]==0&&p[SIZE-1]==0);
  CHECK(call(82,fd,0,0,0,0,0)==0&&call(83,fd,0,0,0,0,0)==0);
  statfd(fd,&after);
  CHECK(after.blocks==before.blocks&&after.size==before.size);
  CHECK(after.mtime==before.mtime&&after.mtime_ns==before.mtime_ns);
  CHECK(call(46,fd,0,0,0,0,0)==-22&&call(46,fd,~0UL,0,0,0,0)==-22);
  CHECK(call(215,address,SIZE,0,0,0,0)==0);closefd(fd);unlinkfile(path);
}

static void fat_errors(void)
{
  const char *point="/sync_fat",*path="/sync_fat/RO.BIN";
  CHECK(call(34,-100,(word)point,0700,0,0,0)==0);
  CHECK(call(40,(word)"/dev/vda2",(word)point,(word)"vfat",0,0,0)==0);
  long fd=opened(path,0xc2);
  CHECK(call(46,fd,32,0,0,0,0)==0&&call(46,fd,~0UL,0,0,0,0)==-22);
  closefd(fd);fd=opened(path,0);
  CHECK(call(46,fd,0,0,0,0,0)==-22&&call(46,fd,~0UL,0,0,0,0)==-22);
  CHECK(call(82,fd,0,0,0,0,0)==0);closefd(fd);unlinkfile(path);
  CHECK(call(39,(word)point,0,0,0,0,0)==0);
  CHECK(call(35,-100,(word)point,0x200,0,0,0)==0);
}

static void protect_mapping(void)
{
  const char *path="/sync_prot";long fd=opened(path,0xc2);
  CHECK(call(46,fd,PAGE+17,0,0,0,0)==0);
  word address=call(222,0,SIZE,1,1,fd,0);CHECK(address<(word)-4095);
  CHECK(call(226,address,SIZE,3,0,0,0)==0);
  volatile unsigned char *p=(void *)address;
  p[0]='M';p[PAGE+16]='T';p[PAGE+17]='!';
  CHECK(call(82,fd,0,0,0,0,0)==0);
  struct stat64 s;statfd(fd,&s);CHECK(s.size==PAGE+17);
  CHECK(call(67,fd,(word)buffer,1,0,0,0)==1&&buffer[0]=='M');
  CHECK(call(67,fd,(word)buffer,2,PAGE+16,0,0)==1&&buffer[0]=='T');
  CHECK(call(226,address,SIZE,1,0,0,0)==0);
  CHECK(call(215,address,SIZE,0,0,0,0)==0);
  CHECK(call(46,fd,0,0,0,0,0)==0);closefd(fd);unlinkfile(path);
}

static void sparse_exec(void)
{
  const char *path="/sync_exec";long fd=opened(path,0xc2);
  CHECK(call(46,fd,SIZE,0,0,0,0)==0);
  struct stat64 s;statfd(fd,&s);CHECK(s.blocks==0);
  long pid=call(220,17,0,0,0,0,0);CHECK(pid>=0);
  if(!pid){
    word address=call(222,0,SIZE,3,1,fd,0);CHECK(address<(word)-4095);
    volatile unsigned char *p=(void *)address;
    for(word i=0;i<SIZE;i++)p[i]=pattern(i,51);
    closefd(fd);
    const char *argv[]={"/linux_synctest","after-exec",0};
    call(221,(word)argv[0],(word)argv,0,0,0,0);quit(127);
  }
  waitchild(pid);check_pattern(fd,51);statfd(fd,&s);CHECK(s.blocks>0);
  CHECK(call(46,fd,0,0,0,0,0)==0);closefd(fd);unlinkfile(path);
}

void __attribute__((noreturn)) sync_entry(word *stack)
{
  CHECK(stack[0]<=2);
  const char *mode=stack[0]==2?(const char *)stack[2]:"normal";
  const char *persist="/sync_hold";
  if(same(mode,"prepare")){
    long fd=opened(persist,0xc2);CHECK(call(46,fd,SIZE,0,0,0,0)==0);
    remote_mapping(fd,37,1);quit(1);
  }
  if(same(mode,"verify")){
    long fd=opened(persist,0);struct stat64 s;statfd(fd,&s);
    CHECK(s.size==SIZE);check_pattern(fd,37);
    closefd(fd);unlinkfile(persist);
    print("linux_synctest: PASS reboot-persisted-remote-SHARED\n");quit(0);
  }
  if(same(mode,"after-exec")){
    long fd=opened("/sync_exec",0);check_pattern(fd,51);closefd(fd);quit(0);
  }
  CHECK(same(mode,"normal"));
  const char *path="/sync_test";long fd=opened(path,0xc2);
  for(unsigned round=0;round<12;round++){
    CHECK(call(46,fd,SIZE,0,0,0,0)==0);remote_mapping(fd,round,0);
    // No EBUSY proves the child released every VMA reference. No allocated
    // file blocks may survive truncation; repeat to exercise cache retirement.
    CHECK(call(46,fd,0,0,0,0,0)==0);
    struct stat64 s;statfd(fd,&s);CHECK(s.size==0&&s.blocks==0);
  }
  closefd(fd);unlinkfile(path);readonly_mapping();protect_mapping();sparse_exec();fat_errors();
  CHECK(call(46,-1,0,0,0,0,0)==-9&&call(46,-1,~0UL,0,0,0,0)==-22);
  print("linux_synctest: PASS remote-SHARED/sync-unmap-exit/readonly-sparse/protect/sparse-exec/FAT-errors\n");quit(0);
}
