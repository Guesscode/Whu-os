// FAT16 mount regression: standard Linux ELF, no libc or shared-mm threads.
// Run only on the test runner's private writable auxiliary disk.
#include "syscall_arch.h"
typedef unsigned long word;
enum { CWD=-100, RDONLY=0, WRONLY=1, RDWR=2, CREAT=0x40, EXCL=0x80,
       TRUNC=0x200, APPEND=0x400, DIRECTORY=0x10000, REMOVEDIR=0x200,
       NR_UMOUNT2=39, NR_MOUNT=40 };

#if defined(__loongarch__)
__asm__(".text\n.global _start\n_start:\n b mount_entry\n");
#else
__asm__(".text\n.global _start\n_start:\n.option push\n.option norelax\n"
        "lla gp,__global_pointer$\n.option pop\ntail mount_entry\n");
#endif

static long call(word nr,word x0,word x1,word x2,word x3,word x4,word x5)
{
  register word a0 asm(UREG("a0"))=x0,a1 asm(UREG("a1"))=x1;
  register word a2 asm(UREG("a2"))=x2,a3 asm(UREG("a3"))=x3;
  register word a4 asm(UREG("a4"))=x4,a5 asm(UREG("a5"))=x5;
  register word a7 asm(UREG("a7"))=nr;
  asm volatile(USER_SYSCALL : "+r"(a0) : "r"(a1),"r"(a2),"r"(a3),
               "r"(a4),"r"(a5),"r"(a7) : "memory");
  return a0;
}
void *memset(void *p,int c,word n)
{ volatile unsigned char *d=p;while(n--)*d++=c;return p; }
static word length(const char *s) { word n=0;while(s[n])n++;return n; }
static void copy(char *d,const char *s) { while((*d++=*s++)){} }
static int equal(const void *a,const void *b,word n)
{ const unsigned char *x=a,*y=b;while(n--)if(*x++!=*y++)return 0;return 1; }
static int same(const char *a,const char *b)
{ return length(a)==length(b)&&equal(a,b,length(a)); }
static void join(char *out,const char *a,const char *b)
{ copy(out,a);word n=length(a);out[n++]='/';copy(out+n,b); }
static void print(const char *s)
{
  word n=length(s);
  while(n){long r=call(64,1,(word)s,n,0,0,0);if(r<=0)return;s+=r;n-=r;}
}
static void number(word n)
{
  char buf[24];unsigned i=0;
  do{buf[i++]='0'+n%10;n/=10;}while(n);
  while(i){char digit[2]={buf[--i],0};print(digit);}
}
static void hex8(char *s,word value)
{ for(int i=7;i>=0;i--){s[i]="0123456789ABCDEF"[value&15];value>>=4;}s[8]=0; }
static void __attribute__((noreturn)) finish(int status)
{ call(94,status,0,0,0,0,0);for(;;){} }

static char point[32],covered[64],fixture[64],data_path[96],sub_path[96];
static int owned_point,owned_fixture,mounted,readonly_mount,child_process;
static int descriptors[16];
static const char *group="setup";
static long open_at(int dir,const char *path,int flags)
{ return call(56,dir,(word)path,flags,0600,0,0); }
static long open_path(const char *path,int flags)
{ return open_at(CWD,path,flags); }
static long unmount(void) { return call(NR_UMOUNT2,(word)point,0,0,0,0,0); }
static long mount_flags(word flags)
{ return call(NR_MOUNT,(word)"/dev/vda2",(word)point,(word)"vfat",flags,0,0); }
static long unlink_path(const char *path,int dir)
{ return call(35,CWD,(word)path,dir?REMOVEDIR:0,0,0,0); }

// Failure cleanup touches only our exclusively created native/FAT directories.
// Never recursively scan a pre-existing FAT root or rewrite its boot sector.
static void cleanup(void)
{
  call(49,(word)"/",0,0,0,0,0);
  for(int i=0;i<16;i++)if(descriptors[i]){call(57,i,0,0,0,0,0);descriptors[i]=0;}
  if(owned_fixture) {
    if(mounted&&readonly_mount&&unmount()==0)mounted=0;
    if(!mounted&&mount_flags(0)==0){mounted=1;readonly_mount=0;}
    if(mounted&&!readonly_mount) {
      unlink_path(data_path,0);unlink_path(sub_path,1);
      char extra[96];join(extra,fixture,"APPEND.TXT");unlink_path(extra,0);
      unlink_path(fixture,1);
    }
  }
  if(mounted&&unmount()==0)mounted=0;
  if(owned_point&&!mounted){unlink_path(covered,0);unlink_path(point,1);}
}
static void check(int ok,int line)
{
  if(ok)return;
  print("linux_mounttest: FAIL group=");print(group);print(" line=");number(line);print("\n");
  if(!child_process)cleanup();
  finish(1);
}
#define CHECK(x) check(!!(x),__LINE__)
static long tracked(long fd)
{ CHECK(fd>=0&&fd<16);descriptors[fd]=1;return fd; }
static long opened(const char *path,int flags) { return tracked(open_path(path,flags)); }
static void close_fd(long fd)
{ CHECK(call(57,fd,0,0,0,0,0)==0);descriptors[fd]=0; }
static long seek(long fd,long off,int how) { return call(62,fd,off,how,0,0,0); }
static void write_bytes(long fd,const void *buf,word n)
{ CHECK(call(64,fd,(word)buf,n,0,0,0)==(long)n); }
static void read_bytes(long fd,void *buf,word n)
{ CHECK(call(63,fd,(word)buf,n,0,0,0)==(long)n); }
static void mkdir_path(const char *path)
{ CHECK(call(34,CWD,(word)path,0700,0,0,0)==0); }
static void mount_ok(word flags)
{ CHECK(mount_flags(flags)==0);mounted=1;readonly_mount=!!(flags&1); }
static void umount_ok(void) { CHECK(unmount()==0);mounted=0; }
static void covered_is_visible(void)
{
  char text[7];long fd=opened(covered,RDONLY);read_bytes(fd,text,sizeof(text));
  CHECK(equal(text,"covered",sizeof(text)));close_fd(fd);
}

static void arguments_and_blocks(void)
{
  group="arguments/blocks";print("linux_mounttest: arguments/blocks\n");
  CHECK(mount_flags(2)==-22);
  CHECK(call(NR_MOUNT,(word)"/dev/vda2",(word)point,(word)"vfat",0,1,0)==-95);
  CHECK(call(NR_MOUNT,(word)"/dev/vda2",(word)point,(word)"unknownfs",0,0,0)==-19);
  // ext4 is now registered, but only the auxiliary p3 is admitted; p2 is FAT.
  CHECK(call(NR_MOUNT,(word)"/dev/vda2",(word)point,(word)"ext4",0,0,0)==-22);
  CHECK(call(NR_MOUNT,(word)"/dev/vda1",(word)point,(word)"vfat",0,0,0)==-22);
  CHECK(call(NR_MOUNT,(word)covered,(word)point,(word)"vfat",0,0,0)==-15);
  CHECK(call(NR_MOUNT,(word)"/dev/vda2",(word)covered,(word)"vfat",0,0,0)==-20);
  CHECK(call(NR_MOUNT,(word)"/dev/missing",(word)point,(word)"vfat",0,0,0)==-2);
  CHECK(call(NR_UMOUNT2,(word)point,2,0,0,0,0)==-22);
  CHECK(unmount()==-22);
  long fd=opened("/dev/vda2",RDWR);
  long size=seek(fd,0,2);CHECK(size>512&&size%512==0);
  char buf[4]={1,2,3,4};
  CHECK(call(63,fd,(word)buf,sizeof(buf),0,0,0)==0);
  CHECK(call(64,fd,(word)buf,1,0,0,0)==-28);
  CHECK(seek(fd,size-1,0)==size-1);
  CHECK(call(63,fd,(word)buf,sizeof(buf),0,0,0)==1&&buf[1]==2);
  CHECK(seek(fd,size+1,0)==size+1);
  CHECK(call(63,fd,(word)buf,1,0,0,0)==0);
  CHECK(call(64,fd,(word)buf,1,0,0,0)==-28);close_fd(fd);

  // This stage deliberately rejects native dirfd/cwd coverage rather than
  // redirecting those old directory identities into the newly mounted FAT.
  fd=opened(point,DIRECTORY);CHECK(mount_flags(0)==-16);close_fd(fd);
  CHECK(call(49,(word)point,0,0,0,0,0)==0);CHECK(mount_flags(0)==-16);
  CHECK(call(49,(word)"/",0,0,0,0,0)==0);
}

static unsigned char pattern[6000],contents[9000];
static void read_directory(void)
{
  long fd=opened(fixture,DIRECTORY);char entries[512];int data=0,sub=0,append=0,iterations=0;
  for(;;) {
    CHECK(iterations++<32);
    long n=call(61,fd,(word)entries,sizeof(entries),0,0,0);CHECK(n>=0);
    if(!n)break;
    for(long offset=0;offset<n;) {
      CHECK(n-offset>=20);
      unsigned size=(unsigned char)entries[offset+16]|((unsigned char)entries[offset+17]<<8);
      CHECK(size>=24&&size%8==0&&size<=(word)(n-offset));
      const char *name=entries+offset+19;unsigned room=size-19,i=0;
      while(i<room&&name[i])i++;
      CHECK(i<room);
      if(same(name,"DATA.BIN")){data++;CHECK((unsigned char)entries[offset+18]==8);}
      if(same(name,"SUB")){sub++;CHECK((unsigned char)entries[offset+18]==4);}
      if(same(name,"APPEND.TXT"))append++;
      offset+=size;
    }
  }
  CHECK(data==1&&sub==1&&append==1);close_fd(fd);
}
static void file_operations(void)
{
  group="FAT I/O/readdir";print("linux_mounttest: FAT I/O/readdir\n");
  long raw=opened("/dev/vda2",RDWR);
  mount_ok(0);CHECK(mount_flags(0)==-16);
  CHECK(open_path(covered,RDONLY)==-2);
  CHECK(open_path(point,CREAT|RDONLY)==-21);
  mkdir_path(fixture);owned_fixture=1;mkdir_path(sub_path);
  long fd=opened(data_path,CREAT|EXCL|RDWR);
  for(unsigned i=0;i<sizeof(pattern);i++)pattern[i]=(i*31+7)%251;
  write_bytes(fd,pattern,sizeof(pattern));CHECK(seek(fd,0,0)==0);
  CHECK(call(82,fd,0,0,0,0,0)==0&&call(83,fd,0,0,0,0,0)==0);
  read_bytes(fd,contents,sizeof(pattern));CHECK(equal(contents,pattern,sizeof(pattern)));
  unsigned char replacement='X';
  CHECK(seek(fd,0,1)==sizeof(pattern));
  CHECK(call(68,fd,(word)&replacement,1,100,0,0)==1&&seek(fd,0,1)==sizeof(pattern));
  CHECK(call(67,fd,(word)contents,1,100,0,0)==1&&contents[0]=='X'&&seek(fd,0,1)==sizeof(pattern));
  CHECK(call(68,fd,(word)(pattern+100),1,100,0,0)==1&&seek(fd,0,1)==sizeof(pattern));
  CHECK(seek(fd,8193,0)==8193);write_bytes(fd,"Z",1);CHECK(seek(fd,6000,0)==6000);
  memset(contents,99,2194);read_bytes(fd,contents,2194);
  for(int i=0;i<2193;i++)CHECK(contents[i]==0);
  CHECK(contents[2193]=='Z');
  CHECK(seek(fd,0,1)==8194&&call(46,fd,64,0,0,0,0)==0&&seek(fd,0,1)==8194);
  CHECK(call(67,fd,(word)contents,1,63,0,0)==1&&contents[0]==pattern[63]);
  CHECK(call(67,fd,(word)contents,1,64,0,0)==0);
  CHECK(call(46,fd,128,0,0,0,0)==0);
  CHECK(call(67,fd,(word)contents,64,64,0,0)==64);
  for(int i=0;i<64;i++)CHECK(contents[i]==0);
  CHECK(call(68,fd,(word)"Q",1,100,0,0)==1);
  CHECK(call(45,(word)data_path,80,0,0,0,0)==0);
  CHECK(call(67,fd,(word)contents,1,79,0,0)==1&&contents[0]==0);
  CHECK(call(67,fd,(word)contents,1,80,0,0)==0);
  CHECK(seek(fd,0,0)==0);write_bytes(fd,pattern,sizeof(pattern));
  CHECK(seek(fd,8193,0)==8193);write_bytes(fd,"Z",1);
  CHECK(call(222,0,4096,1,2,fd,0)==-95);
  CHECK(unmount()==-16);CHECK(unlink_path(data_path,0)==-16);close_fd(fd);

  char extra[96];join(extra,fixture,"APPEND.TXT");
  fd=opened(extra,CREAT|EXCL|WRONLY);write_bytes(fd,"A",1);close_fd(fd);
  fd=opened(extra,WRONLY|APPEND);CHECK(seek(fd,0,0)==0);write_bytes(fd,"B",1);close_fd(fd);
  fd=opened(extra,RDONLY);read_bytes(fd,contents,2);CHECK(equal(contents,"AB",2));close_fd(fd);
  read_directory();

  // A raw writer opened before mount must still reject mounted FAT writes.
  // On a broken implementation this writes the same existing byte, so the
  // regression never deliberately corrupts the BPB to detect the failure.
  read_bytes(raw,contents,1);CHECK(seek(raw,0,0)==0);
  CHECK(call(64,raw,(word)contents,1,0,0,0)==-16);close_fd(raw);
}

// Keep either one FAT file or one FAT cwd alive solely in an independent child.
// Pipes provide a deterministic rendezvous; no scheduling delay is assumed.
static void child_pin(int cwd)
{
  int ready[2],release[2];long held=-1;
  if(cwd)CHECK(call(49,(word)sub_path,0,0,0,0,0)==0);
  else held=opened(data_path,RDONLY);
  CHECK(call(59,(word)ready,0,0,0,0,0)==0);
  CHECK(call(59,(word)release,0,0,0,0,0)==0);
  for(int i=0;i<2;i++){tracked(ready[i]);tracked(release[i]);}
  long pid=call(220,17,0,0,0,0,0);CHECK(pid>=0);
  if(!pid) {
    child_process=1;close_fd(ready[0]);close_fd(release[1]);
    write_bytes(ready[1],"R",1);char byte;read_bytes(release[0],&byte,1);
    CHECK(byte=='X');finish(0); // exit must drop inherited files and FAT cwd
  }
  close_fd(ready[1]);close_fd(release[0]);
  if(cwd)CHECK(call(49,(word)"/",0,0,0,0,0)==0);else close_fd(held);
  char byte;read_bytes(ready[0],&byte,1);CHECK(byte=='R');CHECK(unmount()==-16);
  if(cwd) {
    char alias[96];join(alias,fixture,"sub");
    CHECK(unlink_path(alias,1)==-16); // actual FAT identity is case insensitive
  }
  write_bytes(release[1],"X",1);close_fd(ready[0]);close_fd(release[1]);
  int status=-1;CHECK(call(260,pid,(word)&status,0,0,0,0)==pid&&status==0);
}
static void lifecycle_and_remount(void)
{
  group="refs/remount";print("linux_mounttest: refs/remount\n");
  child_pin(0);child_pin(1);umount_ok();covered_is_visible();
  CHECK(open_path(data_path,RDONLY)==-2);
  mount_ok(0);long fd=opened(data_path,RDONLY);
  read_bytes(fd,contents,sizeof(pattern));CHECK(equal(contents,pattern,sizeof(pattern)));
  CHECK(seek(fd,8193,0)==8193);read_bytes(fd,contents,1);CHECK(contents[0]=='Z');close_fd(fd);
  read_directory();umount_ok();

  mount_ok(1);fd=opened(data_path,RDONLY);read_bytes(fd,contents,sizeof(pattern));
  CHECK(equal(contents,pattern,sizeof(pattern)));close_fd(fd);
  CHECK(open_path(data_path,WRONLY)==-30);
  CHECK(unlink_path(data_path,0)==-30);
  char extra[96];join(extra,fixture,"READONLY");
  CHECK(call(34,CWD,(word)extra,0700,0,0,0)==-30);umount_ok();

  mount_ok(0);CHECK(unlink_path(data_path,0)==0);CHECK(unlink_path(sub_path,1)==0);
  join(extra,fixture,"APPEND.TXT");CHECK(unlink_path(extra,0)==0);
  CHECK(unlink_path(fixture,1)==0);owned_fixture=0;umount_ok();covered_is_visible();
}
void __attribute__((noreturn)) mount_entry(void)
{
  CHECK(call(49,(word)"/",0,0,0,0,0)==0);
  word pid=call(172,0,0,0,0,0,0);CHECK(pid>0&&pid<=0x7fffffffUL);
  char name[9];hex8(name,pid);copy(point,"/mt");copy(point+3,name);
  join(covered,point,"covered");join(fixture,point,name);
  join(data_path,fixture,"DATA.BIN");join(sub_path,fixture,"SUB");
  mkdir_path(point);owned_point=1;
  long fd=opened(covered,CREAT|EXCL|WRONLY);write_bytes(fd,"covered",7);close_fd(fd);
  arguments_and_blocks();file_operations();lifecycle_and_remount();
  CHECK(unlink_path(covered,0)==0);CHECK(unlink_path(point,1)==0);owned_point=0;
  print("linux_mounttest: PASS\n");finish(0);
}
