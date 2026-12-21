// Linux file/OFD, metadata and namespace regression: one standard ELF, no libc.
#include "syscall_arch.h"
#include "kernel/syscall.h"

typedef unsigned long word;
enum { CWD=-100, RDONLY=0, WRONLY=1, RDWR=2, CREAT=0x40, EXCL=0x80,
       TRUNC=0x200, APPEND=0x400, NONBLOCK=0x800, DIRECTORY=0x10000,
       NOFOLLOW=0x20000, CLOEXEC=0x80000, EMPTY_PATH=0x1000,
       SYMLINK_NOFOLLOW=0x100, REMOVEDIR=0x200 };
#define PAGE 4096UL
#define UTIME_NOW 1073741823L
#define UTIME_OMIT 1073741822L
#define GUARD 0x1234fedc8765abcdUL

#if defined(__loongarch__)
__asm__(".text\n.global _start\n_start:\n move $a0,$sp\n b file_entry\n");
#else
__asm__(".text\n.global _start\n_start:\n .option push\n .option norelax\n"
        " lla gp,__global_pointer$\n .option pop\n mv a0,sp\n tail file_entry\n");
#endif

struct timespec64 { long sec,nsec; };
struct iovec64 { word base,len; };
struct pollfd64 { int fd;short events,revents; };
struct stat64 {
  word dev,ino;
  unsigned int mode,nlink,uid,gid;
  word rdev,pad1;
  long size;
  int blksize,pad2;
  long blocks,atime,atime_ns,mtime,mtime_ns,ctime,ctime_ns;
  unsigned int unused[2];
};
struct statx_time { long sec;unsigned int nsec;int reserved; };
struct statx64 {
  unsigned int mask,blksize;word attributes;
  unsigned int nlink,uid,gid;unsigned short mode,pad;
  word ino,size,blocks,attributes_mask;
  struct statx_time atime,btime,ctime,mtime;
  unsigned int rdev_major,rdev_minor,dev_major,dev_minor;
  word mnt_id;unsigned int dio_mem_align,dio_offset_align;word spare[12];
};
_Static_assert(sizeof(struct stat64)==128 &&
               __builtin_offsetof(struct stat64,atime)==72,"generic Linux stat");
_Static_assert(sizeof(struct statx64)==256 &&
               __builtin_offsetof(struct statx64,atime)==64,"Linux statx");
_Static_assert(sizeof(struct iovec64)==16 && sizeof(struct timespec64)==16 &&
               sizeof(struct pollfd64)==8,"Linux I/O wire sizes");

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
static word length(const char *s) { word n=0;while(s[n])n++;return n; }
static void print(const char *s) { call(64,1,(word)s,length(s),0,0,0); }
static int equal(const void *a,const void *b,word n)
{ const unsigned char *x=a,*y=b;for(word i=0;i<n;i++)if(x[i]!=y[i])return 0;return 1; }
static int same(const char *a,const char *b)
{ return length(a)==length(b) && equal(a,b,length(a)); }
static void fill(void *p,unsigned char c,word n)
{ unsigned char *d=p;for(word i=0;i<n;i++)d[i]=c; }
// GCC may lower aggregate initializers to memset even with -fno-builtin.
void *memset(void *p,int c,word n)
{ volatile unsigned char *d=p;while(n--)*d++=c;return p; }
static void copy(char *d,const char *s)
{ while((*d++=*s++)){} }
static void decimal(char *out,word value)
{
  char reverse[24];int n=0,i=0;
  do {reverse[n++]='0'+value%10;value/=10;}while(value);
  while(n)out[i++]=reverse[--n];
  out[i]=0;
}
static void join(char out[128],const char *a,const char *b)
{
  word n=length(a);copy(out,a);out[n++]='/';copy(out+n,b);
}
static void __attribute__((noreturn)) quit(int status)
{ call(94,status,0,0,0,0,0);for(;;){} }
static long pid(void) { return call(172,0,0,0,0,0,0); }
static char directory[64];
static long owner;
static int fixture;
static const char *group="entry";

// Only walk our exclusive directory, using lstat so cleanup never follows a
// test symlink into its target. Every directory fd is closed before removal.
static int remove_tree(int parent,const char *name,int depth)
{
  struct stat64 st;
  long rc=call(79,parent,(word)name,(word)&st,SYMLINK_NOFOLLOW,0,0);
  if(rc==-2)return 0;
  if(rc<0 || depth>8)return -1;
  if((st.mode&0170000)!=0040000)return call(35,parent,(word)name,0,0,0,0);
  long fd=call(56,parent,(word)name,DIRECTORY|NOFOLLOW,0,0,0);
  if(fd<0)return -1;
  char entries[1024];int failed=0;
  for(;;) {
    long bytes=call(61,fd,(word)entries,sizeof(entries),0,0,0);
    if(bytes<0){failed=1;break;}
    if(!bytes)break;
    for(long off=0;off<bytes;) {
      unsigned short size;
      // Linux dirent64 has an unaligned two-byte reclen at offset 16.
      size=(unsigned char)entries[off+16]|((unsigned char)entries[off+17]<<8);
      if(size<20 || off+size>bytes){failed=1;break;}
      const char *child=entries+off+19;
      if(!same(child,".") && !same(child,"..") && remove_tree(fd,child,depth+1))failed=1;
      off+=size;
    }
    if(failed)break;
  }
  if(call(57,fd,0,0,0,0,0)<0)failed=1;
  if(!failed && call(35,parent,(word)name,REMOVEDIR,0,0,0)<0)failed=1;
  return failed?-1:0;
}
static int cleanup(void)
{
  if(!fixture || owner!=pid())return 0;
  call(49,(word)"/",0,0,0,0,0);
  int rc=remove_tree(CWD,directory,0);
  if(!rc)fixture=0;
  return rc;
}
static void check(int ok,int line)
{
  if(ok)return;
  char number[24];decimal(number,line);
  print("linux_filetest: FAIL group=");print(group);print(" line=");print(number);print("\n");
  cleanup();quit(1);
}
#define CHECK(x) check(!!(x),__LINE__)
static long open_at(int dir,const char *name,int flags,int mode)
{ return call(56,dir,(word)name,flags,mode,0,0); }
static long open_file(const char *name,int flags,int mode)
{ long fd=open_at(CWD,name,flags,mode);CHECK(fd>=0);return fd; }
static void close_fd(long fd) { CHECK(call(57,fd,0,0,0,0,0)==0); }
static long ctl(long fd,int cmd,word arg) { return call(25,fd,cmd,arg,0,0,0); }
static long seek(long fd,long off,int whence) { return call(62,fd,off,whence,0,0,0); }
static void write_bytes(long fd,const void *data,word n)
{ CHECK(call(64,fd,(word)data,n,0,0,0)==(long)n); }
static void read_bytes(long fd,void *data,word n)
{ CHECK(call(63,fd,(word)data,n,0,0,0)==(long)n); }
static void read_text(long fd,const char *expected)
{ char data[64];word n=length(expected);CHECK(n<=sizeof(data));read_bytes(fd,data,n);CHECK(equal(data,expected,n)); }
static void file_text(const char *name,const char *text,int mode)
{ long fd=open_file(name,CREAT|EXCL|RDWR,mode);write_bytes(fd,text,length(text));close_fd(fd); }
static void unlink_file(const char *name) { CHECK(call(35,CWD,(word)name,0,0,0,0)==0); }
static void mkdir_at(int dir,const char *name,int mode)
{ CHECK(call(34,dir,(word)name,mode,0,0,0)==0); }
static void mkdir_name(const char *name) { mkdir_at(CWD,name,0777); }
static void chdir_name(const char *name) { CHECK(call(49,(word)name,0,0,0,0,0)==0); }
static void cwd_is(const char *expected)
{ char current[128];CHECK(call(17,(word)current,sizeof(current),0,0,0,0)==(long)length(expected)+1 && same(current,expected)); }
static void stat_fd(long fd,struct stat64 *st)
{ CHECK(call(80,fd,(word)st,0,0,0,0)==0); }
static void stat_at(int dir,const char *name,int flags,struct stat64 *st)
{ CHECK(call(79,dir,(word)name,(word)st,flags,0,0)==0); }
static void stat_name(const char *name,struct stat64 *st) { stat_at(CWD,name,0,st); }
static long times_at(int dir,const char *name,const struct timespec64 t[2],int flags)
{ return call(88,dir,(word)name,(word)t,flags,0,0); }
static void pipe_new(int fd[2]) { CHECK(call(59,(word)fd,0,0,0,0,0)==0); }
static void byte_send(int fd) { write_bytes(fd,"x",1); }
static void byte_get(int fd) { char c=0;read_bytes(fd,&c,1);CHECK(c=='x'); }
static long fork_child(void)
{ long child=call(220,17,0,0,0,0,0);CHECK(child>=0);return child; }
static int wait_status(long child)
{ int status=-1;CHECK(call(260,child,(word)&status,0,0,0,0)==child);return status; }
static void wait_ok(long child) { CHECK(wait_status(child)==0); }
static void delay(long nsec)
{ struct timespec64 t={0,nsec};CHECK(call(101,(word)&t,0,0,0,0,0)==0); }
static void realtime(struct timespec64 *t)
{ CHECK(call(113,0,(word)t,0,0,0,0)==0); }
static int time_le(long sec,long ns,long sec2,long ns2)
{ return sec<sec2 || (sec==sec2 && ns<=ns2); }

static void ofd_tests(void)
{
  group="ofd";print("linux_filetest: ofd\n");
  long a=open_file("ofd",RDWR|CREAT|EXCL|TRUNC|APPEND|CLOEXEC,0666);
  long b=open_file("ofd",RDWR|APPEND,0);
  CHECK((ctl(a,3,0)&(3|APPEND|CREAT|EXCL|TRUNC|CLOEXEC))==(RDWR|APPEND));
  CHECK(ctl(a,1,0)==1 && ctl(b,1,0)==0);
  write_bytes(a,"A",1);write_bytes(b,"B",1);
  CHECK(seek(a,0,0)==0);write_bytes(a,"C",1);
  CHECK(seek(b,0,0)==0);read_text(b,"ABC");
  long d=call(23,a,0,0,0,0,0);CHECK(d>=0 && ctl(d,1,0)==0);
  CHECK(ctl(d,4,WRONLY|APPEND|NONBLOCK|CREAT|TRUNC|CLOEXEC)==0);
  CHECK((ctl(a,3,0)&(3|APPEND|NONBLOCK|CREAT|TRUNC|CLOEXEC))==(RDWR|APPEND|NONBLOCK));
  CHECK(ctl(b,3,0)==(RDWR|APPEND));
  CHECK(ctl(a,4,0x2000)==-22); // ASYNC is not silently accepted.
  long child=fork_child();
  if(!child) {
    CHECK(ctl(d,4,NONBLOCK)==0 && ctl(d,2,1)==0 && ctl(a,2,0)==0);
    CHECK(seek(d,2,0)==2);quit(0);
  }
  wait_ok(child);
  CHECK((ctl(a,3,0)&(3|APPEND|NONBLOCK))==(RDWR|NONBLOCK));
  CHECK(ctl(a,1,0)==1 && ctl(d,1,0)==0 && seek(a,0,1)==2);
  CHECK(seek(d,-1,1)==1 && seek(a,0,1)==1);
  CHECK(seek(d,-1,2)==2);read_text(a,"C");
  CHECK(seek(a,-1,0)==-22 && seek(a,0,1)==3);
  CHECK(seek(a,(long)(1UL<<63),1)==-22 && seek(a,0,1)==3);
  CHECK(seek(a,0x7fffffffffffffffL,0)==0x7fffffffffffffffL);
  CHECK(seek(a,1,1)==-75 && seek(a,0,1)==0x7fffffffffffffffL);
  CHECK(seek(a,0x100000000UL,0)==0x100000000UL);
  CHECK(call(63,a,1,1,0,0,0)==0 && seek(a,0,1)==0x100000000UL);
  CHECK(seek(a,0xffffffffUL,0)==0xffffffffUL);
  CHECK(seek(a,1,1)==0x100000000UL && seek(a,0,1)==0x100000000UL);
  CHECK(call(64,a,(word)"gap",3,0,0,0)==-22);
  CHECK(seek(a,-1,1)==0xffffffffUL && seek(a,0,3)==-22);
  CHECK(seek(a,4,0)==4 && call(64,a,(word)"gap",3,0,0,0)==-22);
  CHECK(seek(a,0,2)==3);struct stat64 st;stat_fd(a,&st);CHECK(st.size==3);
  long console=open_file("/console",RDONLY,0);
  CHECK(seek(console,0,0)==-29 && ctl(console,4,NONBLOCK)==-95);close_fd(console);
  CHECK(open_at(CWD,"/console",RDONLY|NONBLOCK,0)==-95);
  close_fd(d);close_fd(b);close_fd(a);unlink_file("ofd");
}

static void vector_tests(void)
{
  group="vector";print("linux_filetest: vector\n");
  long fd=open_file("vector",RDWR|CREAT|EXCL,0600);
  struct iovec64 out[3]={{(word)"ab",2},{~0UL,0},{(word)"CDE",3}};
  CHECK(call(66,fd,(word)out,3,0,0,0)==5 && seek(fd,0,1)==5);
  char x[2]={0},y[4]={0};
  struct iovec64 in[3]={{(word)x,2},{~0UL,0},{(word)y,3}};
  CHECK(seek(fd,0,0)==0 && call(65,fd,(word)in,3,0,0,0)==5);
  CHECK(equal(x,"ab",2) && equal(y,"CDE",3) && y[3]==0);
  CHECK(call(65,fd,~0UL,0,0,0,0)==0 && call(66,fd,~0UL,0,0,0,0)==0);
  CHECK(call(66,fd,(word)out,1025,0,0,0)==-22);
  struct iovec64 overflow[2]={{0,0x7fffffffffffffffUL},{0,1}};
  CHECK(call(66,fd,(word)overflow,2,0,0,0)==-22);
  word map=call(222,0,2*PAGE,3,0x22,~0UL,0);CHECK(map<(word)-4095);
  CHECK(call(215,map+PAGE,PAGE,0,0,0,0)==0);
  struct iovec64 *edge=(void *)(map+PAGE-sizeof(*edge));
  *edge=(struct iovec64){(word)"Z",1};
  CHECK(seek(fd,0,0)==0 && call(66,fd,(word)edge,2,0,0,0)==-14);
  CHECK(seek(fd,0,1)==0);read_text(fd,"abCDE");
  x[0]='!';edge->base=(word)x;
  CHECK(seek(fd,0,0)==0 && call(65,fd,(word)edge,2,0,0,0)==-14);
  CHECK(x[0]=='!' && seek(fd,0,1)==0);
  struct iovec64 partial[2]={{(word)"XY",2},{~0UL,1}};
  CHECK(call(66,fd,(word)partial,2,0,0,0)==2 && seek(fd,0,1)==2);
  CHECK(seek(fd,0,0)==0);read_text(fd,"XYCDE");
  x[0]=x[1]=0;partial[0].base=(word)x;
  CHECK(seek(fd,0,0)==0 && call(65,fd,(word)partial,2,0,0,0)==2);
  CHECK(equal(x,"XY",2) && seek(fd,0,1)==2);
  partial[0].base=~0UL;
  CHECK(call(65,fd,(word)partial,1,0,0,0)==-14 && seek(fd,0,1)==2);
  CHECK(call(66,fd,(word)partial,1,0,0,0)==-14 && seek(fd,0,1)==2);
  CHECK(call(215,map,PAGE,0,0,0,0)==0);
  close_fd(fd);unlink_file("vector");
}

static volatile int pipe_signals;
static void pipe_handler(int sig) { if(sig==13)pipe_signals++; }
enum { FIONREAD = 0x541b, F_SETPIPE_SZ = 1031, F_GETPIPE_SZ = 1032 };
static int
unread_pipe(int fd)
{
  int count = -1;
  CHECK(call(29, fd, FIONREAD, (word)&count, 0, 0, 0) == 0);
  return count;
}

static void pipe_tests(void)
{
  group="pipe";print("linux_filetest: pipe\n");
  static char data[PAGE+1],received[PAGE+1];fill(data,'p',sizeof(data));
  int fd[2];pipe_new(fd);
  // Before resizing or promoting to a ring, exercise inline stream I/O.
  for (int i=0; i<32; i++) {
    write_bytes(fd[1],"inline",6);
    CHECK(unread_pipe(fd[0])==6);
    CHECK(call(63,fd[0],0,8,0,0,0)==-14);
    CHECK(unread_pipe(fd[0])==6);
    CHECK(call(63,fd[0],(word)received,8,0,0,0)==6);
    CHECK(equal(received,"inline",6) && unread_pipe(fd[0])==0);
  }
  write_bytes(fd[1],"abcdef",6);
  read_bytes(fd[0],received,2);
  CHECK(unread_pipe(fd[0])==4);
  read_bytes(fd[0],received+2,4);
  CHECK(equal(received,"abcdef",6));
  // Reuse a promoted ring, consume part of a shared page, then resize.
  enum { span=8*PAGE };
  word mapping=call(222,0,2*span+PAGE,3,0x8022,~0UL,0);
  CHECK(mapping<(word)-4095);
  unsigned char *src=(void *)mapping,*dst=src+span+128;
  CHECK(ctl(fd[1],F_SETPIPE_SZ,16*PAGE)==16*PAGE);
  for(int pass=0;pass<2;pass++){
    for(int i=0;i<span;i++)src[i]=(unsigned char)(i+i/PAGE+pass);
    write_bytes(fd[1],src,span);
    src[span-1]^=1;
    CHECK(call(63,fd[0],0,span,0,0,0)==-14);
    read_bytes(fd[0],dst,PAGE+7);
    if(pass)CHECK(ctl(fd[1],F_SETPIPE_SZ,span)==span);
    read_bytes(fd[0],dst+PAGE+7,span-PAGE-7);
    for(int i=0;i<span;i++)CHECK(dst[i]==(unsigned char)(i+i/PAGE+pass));
  }
  CHECK(call(215,mapping,2*span+PAGE,0,0,0,0)==0);
  CHECK(ctl(fd[0], F_GETPIPE_SZ, 0) >= PAGE);
  CHECK(ctl(fd[1], F_SETPIPE_SZ, PAGE) == PAGE);
  CHECK(unread_pipe(fd[0]) == 0 && unread_pipe(fd[1]) == 0);
  CHECK(call(29, fd[1], FIONREAD, 0, 0, 0, 0) == -14);
  CHECK(ctl(fd[0],4,NONBLOCK)==0 && ctl(fd[1],4,NONBLOCK)==0);
  CHECK(call(63,fd[0],(word)received,1,0,0,0)==-11);
  CHECK(seek(fd[0],0,0)==-29);
  write_bytes(fd[1],data,PAGE);
  CHECK(unread_pipe(fd[0]) == PAGE && unread_pipe(fd[1]) == PAGE);
  CHECK(call(64,fd[1],(word)data,1,0,0,0)==-11);
  read_bytes(fd[0],received,100);
  CHECK(unread_pipe(fd[0]) == PAGE-100 && unread_pipe(fd[1]) == PAGE-100);
  CHECK(call(64,fd[1],(word)data,1,0,0,0)==-11); // The head slot is still occupied.
  read_bytes(fd[0],received,PAGE-100);CHECK(equal(data,received,PAGE-100));
  CHECK(call(64,fd[1],(word)data,PAGE+1,0,0,0)==PAGE);
  struct iovec64 v[2]={{(word)received,128},{(word)(received+128),PAGE+1-128}};
  CHECK(call(65,fd[0],(word)v,2,0,0,0)==PAGE && equal(data,received,PAGE));
  write_bytes(fd[1],data,PAGE-1);read_bytes(fd[0],received,100);
  CHECK(call(64,fd[1],(word)"z!",2,0,0,0)==-11);
  CHECK(call(64,fd[1],(word)"z",1,0,0,0)==1);
  CHECK(call(64,fd[1],(word)data,PAGE+1,0,0,0)==-11);
  read_bytes(fd[0],received,PAGE-100);
  CHECK(equal(data,received,PAGE-101) && received[PAGE-101]=='z');
  close_fd(fd[1]);CHECK(call(63,fd[0],(word)received,1,0,0,0)==0);close_fd(fd[0]);

  // Two occupied slots cannot shrink to one page, even with few unread bytes.
  pipe_new(fd);
  CHECK(ctl(fd[1],F_SETPIPE_SZ,2*PAGE)==2*PAGE);
  write_bytes(fd[1],data,PAGE-1);read_bytes(fd[0],received,PAGE-2);
  write_bytes(fd[1],"ab",2);
  CHECK(unread_pipe(fd[0])==3 && ctl(fd[1],F_SETPIPE_SZ,PAGE)==-16);
  CHECK(ctl(fd[1],F_SETPIPE_SZ,4*PAGE)==4*PAGE);
  read_bytes(fd[0],received,1);CHECK(received[0]=='p');
  CHECK(ctl(fd[1],F_SETPIPE_SZ,PAGE)==PAGE);
  read_bytes(fd[0],received,2);CHECK(equal(received,"ab",2));
  close_fd(fd[1]);close_fd(fd[0]);

  // Keep a writer open: exhaustion after one iovec must return progress.
  // A delayed fallback makes a broken second-iovec wait fail instead of hang.
  pipe_new(fd);write_bytes(fd[1],"abc",3);
  long child=fork_child();
  if(!child) {close_fd(fd[0]);delay(500000000);write_bytes(fd[1],"z",1);close_fd(fd[1]);quit(0);}
  v[0]=(struct iovec64){(word)received,3};v[1]=(struct iovec64){(word)(received+3),3};
  CHECK(call(65,fd[0],(word)v,2,0,0,0)==3 && equal(received,"abc",3));
  wait_ok(child);read_bytes(fd[0],received,1);CHECK(received[0]=='z');
  close_fd(fd[1]);close_fd(fd[0]);

  pipe_new(fd);close_fd(fd[0]);
  struct {word handler,flags,mask;} action={(word)pipe_handler,0,0};
  CHECK(call(134,13,(word)&action,0,8,0,0)==0);
  word blocked=1UL<<12;CHECK(call(135,0,(word)&blocked,0,8,0,0)==0);
  CHECK(call(64,fd[1],(word)data,1,0,0,0)==-32);
  v[0]=(struct iovec64){(word)data,1};
  CHECK(call(66,fd[1],(word)v,1,0,0,0)==-32 && pipe_signals==0);
  word pending=0;CHECK(call(136,(word)&pending,8,0,0,0,0)==0 && (pending&blocked));
  CHECK(call(135,1,(word)&blocked,0,8,0,0)==0 && pipe_signals==1);
  close_fd(fd[1]);action.handler=0;CHECK(call(134,13,(word)&action,0,8,0,0)==0);
}

static void atomic_pipe_tests(void)
{
  group="pipe-atomic";print("linux_filetest: pipe-atomic\n");
  int stream[2],gate[2],ready[2];pipe_new(stream);pipe_new(gate);pipe_new(ready);
  long children[2];
  for(int writer=0;writer<2;writer++) {
    children[writer]=fork_child();
    if(!children[writer]) {
      close_fd(stream[0]);close_fd(gate[1]);close_fd(ready[0]);
      byte_send(ready[1]);close_fd(ready[1]);byte_get(gate[0]);close_fd(gate[0]);
      unsigned char record[512];
      for(int seq=0;seq<8;seq++) {
        record[0]='A'+writer;record[1]=seq;
        for(int i=2;i<512;i++)record[i]=(record[0]+seq+i)&255;
        if(writer) {
          struct iovec64 v[3]={{(word)record,17},{(word)(record+17),111},
                              {(word)(record+128),384}};
          CHECK(call(66,stream[1],(word)v,3,0,0,0)==512);
        } else write_bytes(stream[1],record,512);
      }
      close_fd(stream[1]);quit(0);
    }
  }
  close_fd(stream[1]);close_fd(gate[0]);close_fd(ready[1]);
  byte_get(ready[0]);byte_get(ready[0]);close_fd(ready[0]);
  write_bytes(gate[1],"xx",2);close_fd(gate[1]);
  unsigned int seen[2]={0};unsigned char record[512];
  for(int n=0;n<16;n++) {
    for(int done=0;done<512;) {
      int want=512-done;if(want>37)want=37;
      long got=call(63,stream[0],(word)(record+done),want,0,0,0);
      CHECK(got>0 && got<=want);done+=got;
    }
    int writer=record[0]-'A',seq=record[1];
    CHECK(writer>=0 && writer<2 && seq<8 && !(seen[writer]&(1U<<seq)));
    seen[writer]|=1U<<seq;
    for(int i=2;i<512;i++)CHECK(record[i]==((record[0]+seq+i)&255));
  }
  CHECK(seen[0]==255 && seen[1]==255);close_fd(stream[0]);
  wait_ok(children[0]);wait_ok(children[1]);
}

static void exclusive_create_tests(void)
{
  group="exclusive-create";
  int gate[2],ready[2];pipe_new(gate);pipe_new(ready);long children[4];
  for(int i=0;i<4;i++) {
    children[i]=fork_child();
    if(!children[i]) {
      close_fd(gate[1]);close_fd(ready[0]);byte_send(ready[1]);close_fd(ready[1]);
      byte_get(gate[0]);close_fd(gate[0]);
      long fd=open_at(CWD,"exclusive",RDWR|CREAT|EXCL,0600);
      if(fd==-17)quit(17);
      CHECK(fd>=0);char value='0'+i;write_bytes(fd,&value,1);close_fd(fd);quit(0);
    }
  }
  close_fd(gate[0]);close_fd(ready[1]);
  for(int i=0;i<4;i++)byte_get(ready[0]);
  close_fd(ready[0]);write_bytes(gate[1],"xxxx",4);close_fd(gate[1]);
  int winners=0;
  for(int i=0;i<4;i++) {
    int status=wait_status(children[i]);CHECK(status==0 || status==(17<<8));
    winners+=status==0;
  }
  CHECK(winners==1);long fd=open_file("exclusive",RDONLY,0);char value=0;
  read_bytes(fd,&value,1);CHECK(value>='0' && value<='3');close_fd(fd);unlink_file("exclusive");
}

static int same_times(const struct stat64 *a,const struct stat64 *b)
{
  return a->atime==b->atime && a->atime_ns==b->atime_ns &&
         a->mtime==b->mtime && a->mtime_ns==b->mtime_ns &&
         a->ctime==b->ctime && a->ctime_ns==b->ctime_ns;
}
static void check_times(const struct stat64 *st,const struct timespec64 t[2])
{ CHECK(st->atime==t[0].sec && st->atime_ns==t[0].nsec && st->mtime==t[1].sec && st->mtime_ns==t[1].nsec); }
static void check_now(const struct stat64 *st,const struct timespec64 *before,
                      const struct timespec64 *after)
{
  CHECK(time_le(before->sec,before->nsec,st->atime,st->atime_ns));
  CHECK(st->atime==st->mtime && st->atime_ns==st->mtime_ns);
  CHECK(time_le(st->mtime,st->mtime_ns,st->ctime,st->ctime_ns));
  CHECK(time_le(st->ctime,st->ctime_ns,after->sec,after->nsec));
}
static void fchmod_tests(void)
{
  struct stat64 held, replacement;
  file_text("chmod-fd", "old", 0600);
  long fd = open_file("chmod-fd", RDONLY, 0);
  long alias = call(23, fd, 0, 0, 0, 0, 0); // dup
  CHECK(alias >= 0);
  unlink_file("chmod-fd");
  file_text("chmod-fd", "new", 0644);
  CHECK(call(52, alias, 0166751, 0, 0, 0, 0) == 0);
  stat_fd(fd, &held);
  stat_name("chmod-fd", &replacement);
  CHECK(held.mode == 0106751 && held.nlink == 0);
  CHECK(replacement.ino != held.ino && replacement.mode == 0100644);
  read_text(fd, "old");
  close_fd(fd);
  CHECK(call(52, fd, 0777, 0, 0, 0, 0) == -9);
  CHECK(call(52, alias, 0, 0, 0, 0, 0) == 0);
  stat_fd(alias, &held);
  CHECK(held.mode == 0100000);
  close_fd(alias);
  unlink_file("chmod-fd");

  fd = open_file("/musl/busybox", RDONLY, 0);
  stat_fd(fd, &held);
  CHECK(call(52, fd, 0, 0, 0, 0, 0) == -30);
  stat_fd(fd, &replacement);
  CHECK(replacement.ino == held.ino && replacement.mode == held.mode);
  close_fd(fd);
}

static void metadata_tests(void)
{
  group="metadata";print("linux_filetest: metadata\n");
  long fd=open_file("metadata",RDWR|CREAT|EXCL,0666);
  struct {struct stat64 value;word guard;} boxed={{0},GUARD};
  stat_fd(fd,&boxed.value);
  CHECK(boxed.guard==GUARD && (boxed.value.mode&0177777)==0100644 &&
        boxed.value.size==0 && boxed.value.blocks==0 && boxed.value.nlink==1);
  write_bytes(fd,"M",1);stat_fd(fd,&boxed.value);
  CHECK(boxed.value.size==1 && boxed.value.blocks==2 && boxed.value.blksize==1024);
  struct timespec64 explicit[2]={{-123456789,123456789},{234567890,987654321}};
  CHECK(times_at(CWD,"metadata",explicit,0)==0);
  struct stat64 old,st;stat_fd(fd,&old);check_times(&old,explicit);
  CHECK(seek(fd,0,0)==0);read_text(fd,"M");stat_fd(fd,&st);
  CHECK(same_times(&old,&st)); // The native filesystem explicitly uses noatime.
  CHECK(call(64,fd,~0UL,0,0,0,0)==0 && call(63,fd,~0UL,0,0,0,0)==0);
  stat_fd(fd,&st);CHECK(same_times(&old,&st));
  struct timespec64 omit[2]={{0,UTIME_OMIT},{0,UTIME_OMIT}};
  CHECK(times_at(CWD,"metadata",omit,0)==0);
  CHECK(call(88,-999,~0UL,(word)omit,~0UL,0,0)==0);
  stat_fd(fd,&st);CHECK(same_times(&old,&st));
  struct timespec64 invalid[2]={{17,19},{23,1000000000}};
  CHECK(times_at(CWD,"metadata",invalid,0)==-22);
  invalid[1].nsec=-1;CHECK(times_at(CWD,"metadata",invalid,0)==-22);
  CHECK(call(88,CWD,(word)"metadata",~0UL,0,0,0)==-14);
  CHECK(times_at(CWD,"metadata",explicit,4)==-22);
  stat_fd(fd,&st);CHECK(same_times(&old,&st));

  struct timespec64 before,after;realtime(&before);
  CHECK(times_at(fd,0,0,0)==0);realtime(&after);stat_fd(fd,&st);
  check_now(&st,&before,&after);
  CHECK(times_at(fd,"",explicit,EMPTY_PATH)==0);
  struct timespec64 mixed[2]={{99,UTIME_NOW},{99,UTIME_OMIT}};
  realtime(&before);CHECK(times_at(CWD,"metadata",mixed,0)==0);realtime(&after);
  stat_fd(fd,&st);
  CHECK(st.mtime==explicit[1].sec && st.mtime_ns==explicit[1].nsec &&
        time_le(before.sec,before.nsec,st.atime,st.atime_ns) &&
        time_le(st.atime,st.atime_ns,after.sec,after.nsec));
  mixed[0].nsec=UTIME_OMIT;mixed[1].nsec=UTIME_NOW;old=st;
  CHECK(times_at(CWD,"metadata",mixed,0)==0);stat_fd(fd,&st);
  CHECK(st.atime==old.atime && st.atime_ns==old.atime_ns && st.mtime>explicit[1].sec);
  CHECK(times_at(CWD,"metadata",explicit,0)==0);stat_fd(fd,&old);
  stat_at(fd,"",EMPTY_PATH,&st);CHECK(st.ino==old.ino && same_times(&old,&st));
  CHECK(call(79,fd,(word)"",(word)&st,0,0,0)==-2);
  struct {struct statx64 value;word guard;} sx={{0},GUARD};
  CHECK(call(291,fd,(word)"",EMPTY_PATH,0x7ff,(word)&sx.value,0)==0);
  CHECK(sx.guard==GUARD && (sx.value.mask&0x7ff)==0x7ff &&
        sx.value.mode==old.mode && sx.value.ino==old.ino && sx.value.blocks==2 &&
        sx.value.atime.sec==explicit[0].sec && sx.value.atime.nsec==explicit[0].nsec &&
        sx.value.mtime.sec==explicit[1].sec && sx.value.mtime.nsec==explicit[1].nsec);
  CHECK(call(79,CWD,(word)"metadata",~0UL,0,0,0)==-14);
  CHECK(call(291,CWD,(word)"metadata",0,0x80000000UL,(word)&sx.value,0)==-22);
  close_fd(fd);

  // Reuse more inode identities than the 50-entry native cache. The target
  // has no live fd while these independent creations replace cached entries.
  for(int i=0;i<60;i++) {
    char name[24];copy(name,"evict-");decimal(name+6,i);
    long other=open_file(name,RDWR|CREAT|EXCL,0640);close_fd(other);
  }
  fd=open_file("metadata",RDWR,0);stat_fd(fd,&st);
  CHECK(st.mode==old.mode && st.ino==old.ino && same_times(&old,&st));read_text(fd,"M");
  for(int i=0;i<60;i++) {
    char name[24];copy(name,"evict-");decimal(name+6,i);unlink_file(name);
  }
  // Thirteen native data blocks also require one indirect block: stat counts
  // allocated 512-byte units, rather than rounding only the logical length.
  char block[1024];fill(block,'m',sizeof(block));CHECK(seek(fd,0,0)==0);
  realtime(&before);for(int i=0;i<13;i++)write_bytes(fd,block,sizeof(block));
  realtime(&after);stat_fd(fd,&st);
  CHECK(st.size==13*1024 && st.blocks==28 && st.atime==explicit[0].sec &&
        time_le(before.sec,before.nsec,st.mtime,st.mtime_ns) &&
        time_le(st.ctime,st.ctime_ns,after.sec,after.nsec));
  close_fd(fd);
  realtime(&before);fd=open_file("metadata",RDWR|TRUNC,0);realtime(&after);stat_fd(fd,&st);
  CHECK(st.size==0 && st.blocks==0 && time_le(before.sec,before.nsec,st.mtime,st.mtime_ns) &&
        time_le(st.ctime,st.ctime_ns,after.sec,after.nsec));close_fd(fd);

  file_text("no-exec","x",0000);file_text("executable","x",0711);
  CHECK(call(48,CWD,(word)"no-exec",0,~0UL,0,0)==0);
  CHECK(call(48,CWD,(word)"no-exec",6,~0UL,0,0)==0);
  CHECK(call(48,CWD,(word)"no-exec",1,0,0,0)==-13);
  CHECK(call(48,CWD,(word)"executable",1,~0UL,0,0)==0);
  CHECK(call(48,CWD,(word)"executable",8,0,0,0)==-22);
  CHECK(call(48,CWD,(word)"absent",0,0,0,0)==-2);
  mkdir_at(CWD,"metadata-dir",0777);long dir=open_file("metadata-dir",DIRECTORY,0);
  stat_fd(dir,&st);CHECK((st.mode&0177777)==0040755);
  long nested=open_at(dir,"inside",CREAT|EXCL|RDWR,06777);CHECK(nested>=0);
  stat_fd(nested,&st);CHECK((st.mode&07777)==06755);close_fd(nested);
  CHECK(times_at(dir,"inside",explicit,0)==0);stat_at(dir,"inside",0,&st);check_times(&st,explicit);
  CHECK(times_at(dir,"",explicit,EMPTY_PATH)==0);stat_fd(dir,&st);check_times(&st,explicit);
  CHECK(call(48,dir,(word)".",1,~0UL,0,0)==0);
  close_fd(dir);
  fchmod_tests();
  exclusive_create_tests();
}

static void link_at(const char *target,int dir,const char *name)
{ CHECK(call(36,(word)target,dir,(word)name,0,0,0)==0); }
static long rename_at(int olddir,const char *old,int newdir,const char *new)
{ return call(38,olddir,(word)old,newdir,(word)new,0,0); }
static long rename_flags(int olddir,const char *old,int newdir,const char *new,int flags)
{ return call(276,olddir,(word)old,newdir,(word)new,flags,0); }
static void path_copy_tests(void)
{
  struct stat64 st;
  // The NUL may be the last readable byte. The following page is unmapped.
  word map = call(222, 0, 2 * PAGE, 3, 0x22, ~0UL, 0);
  CHECK(map < (word)-4095);
  CHECK(call(215, map + PAGE, PAGE, 0, 0, 0, 0) == 0);
  char *path = (char *)(map + PAGE - 128);
  fill(path, '/', 127);
  path[127] = 0;
  CHECK(call(79, CWD, (word)path, (word)&st, 0, 0, 0) == 0);
  CHECK((st.mode & 0170000) == 0040000);
  path[127] = '/';
  CHECK(call(79, CWD, (word)path, (word)&st, 0, 0, 0) == -36);
  CHECK(call(79, CWD, (word)(path + 1), (word)&st, 0, 0, 0) == -14);
  CHECK(call(37, CWD, (word)path, CWD, ~0UL, 0, 0) == -36);
  CHECK(call(37, CWD, (word)".", CWD, (word)path, 0, 0) == -36);
  CHECK(call(215, map, PAGE, 0, 0, 0, 0) == 0);
}

static void namespace_tests(void)
{
  group="namespace";print("linux_filetest: namespace\n");
  path_copy_tests();
  mkdir_name("left");mkdir_name("right");
  long left=open_file("left",DIRECTORY,0),right=open_file("right",DIRECTORY,0);
  file_text("left/target","TARGET",0600);link_at("target",left,"relative");
  link_at("../left/target",right,"up");link_at("left",CWD,"directory-link");
  char absolute[128];join(absolute,directory,"left/target");link_at(absolute,CWD,"absolute");
  const char *paths[]={"left/relative","right/up","directory-link/target","absolute"};
  for(int i=0;i<4;i++){long fd=open_file(paths[i],RDONLY,0);read_text(fd,"TARGET");close_fd(fd);}
  struct stat64 target,st;stat_name("left/target",&target);
  stat_at(left,"relative",SYMLINK_NOFOLLOW,&st);
  CHECK((st.mode&0170000)==0120000 && st.size==6 && st.ino!=target.ino);
  stat_at(left,"relative",0,&st);CHECK(st.ino==target.ino);
  char text[32];fill(text,'!',sizeof(text));
  CHECK(call(78,left,(word)"relative",(word)text,sizeof(text),0,0)==6 &&
        equal(text,"target",6) && text[6]=='!');
  fill(text,'!',sizeof(text));
  CHECK(call(78,left,(word)"relative",(word)text,3,0,0)==3 &&
        equal(text,"tar",3) && text[3]=='!');
  CHECK(call(78,left,(word)"relative",(word)text,0,0,0)==-22);
  CHECK(call(78,left,(word)"target",(word)text,sizeof(text),0,0)==-22);
  CHECK(call(78,left,(word)"relative",~0UL,6,0,0)==-14);
  CHECK(open_at(left,"relative",RDONLY|NOFOLLOW,0)==-40);
  link_at("../left",right,"directory");
  CHECK(call(35,right,(word)"directory/",REMOVEDIR,0,0,0)==-20);
  CHECK(rename_at(right,"directory/",right,"bad-tail")==-20);
  stat_at(right,"directory",SYMLINK_NOFOLLOW,&st);CHECK((st.mode&0170000)==0120000);
  stat_name("right/directory/../right",&st);struct stat64 parent;stat_fd(right,&parent);
  CHECK(st.ino==parent.ino);
  chdir_name("right/directory/..");cwd_is(directory);
  link_at("loop-b",CWD,"loop-a");link_at("loop-a",CWD,"loop-b");
  CHECK(open_at(CWD,"loop-a",RDONLY,0)==-40);
  CHECK(call(79,CWD,(word)"loop-a",(word)&st,0,0,0)==-40);
  stat_at(CWD,"loop-a",SYMLINK_NOFOLLOW,&st);CHECK((st.mode&0170000)==0120000);
  link_at("missing",CWD,"dangling");
  CHECK(open_at(CWD,"dangling",RDONLY,0)==-2);
  CHECK(open_at(CWD,"dangling",RDWR|CREAT|EXCL,0600)==-17);
  long made=open_file("dangling",RDWR|CREAT,0600);write_bytes(made,"created",7);close_fd(made);
  unlink_file("dangling");made=open_file("missing",RDONLY,0);read_text(made,"created");close_fd(made);

  long held=open_file("left/target",RDONLY,0);
  CHECK(rename_at(left,"target",right,"moved")==0);
  CHECK(call(79,left,(word)"target",(word)&st,0,0,0)==-2);
  stat_at(right,"moved",0,&st);CHECK(st.ino==target.ino && st.nlink==1);
  file_text("right/replaced","OLD",0600);long replaced=open_file("right/replaced",RDONLY,0);
  CHECK(rename_at(right,"moved",right,"replaced")==0);
  stat_fd(replaced,&st);CHECK(st.nlink==0);read_text(replaced,"OLD");
  stat_at(right,"replaced",0,&st);CHECK(st.ino==target.ino && st.nlink==1);
  read_text(held,"TARGET");unlink_file("right/replaced");stat_fd(held,&st);CHECK(st.nlink==0);
  CHECK(seek(held,0,0)==0);read_text(held,"TARGET");close_fd(replaced);close_fd(held);
  file_text("left/source","SOURCE",0600);file_text("right/destination","DEST",0600);
  CHECK(rename_flags(left,"source",left,"source",1)==-17);
  CHECK(rename_at(left,"source",left,"source")==0);
  CHECK(rename_flags(left,"source",right,"destination",1)==-17);
  made=open_file("left/source",RDONLY,0);read_text(made,"SOURCE");close_fd(made);
  made=open_file("right/destination",RDONLY,0);read_text(made,"DEST");close_fd(made);
  CHECK(rename_flags(left,"source",right,"unused",2)==-22);
  CHECK(rename_flags(left,"source",right,"unused",4)==-22);
  CHECK(rename_flags(left,"source",right,"new-source",1)==0);

  mkdir_name("left/tree");mkdir_name("left/tree/sub");file_text("left/tree/item","item",0600);
  long tree=open_file("left/tree",DIRECTORY,0);
  CHECK(rename_at(left,"tree",right,"tree")==0);
  stat_at(tree,"..",0,&st);CHECK(st.ino==parent.ino);
  CHECK(call(79,left,(word)"tree",(word)&st,0,0,0)==-2);
  chdir_name("right/tree/sub");
  char oldpath[128],newpath[128],expected[128];
  join(oldpath,directory,"right/tree");join(newpath,directory,"right/moved-tree");
  CHECK(rename_at(CWD,oldpath,CWD,newpath)==0);
  join(expected,directory,"right/moved-tree/sub");cwd_is(expected);
  chdir_name("..");cwd_is(newpath);stat_name("..",&st);CHECK(st.ino==parent.ino);
  chdir_name(directory);
  CHECK(rename_at(right,"moved-tree",right,"moved-tree/sub/inner")==-22);
  mkdir_name("left/nonempty");file_text("left/nonempty/file","x",0600);
  CHECK(rename_at(right,"moved-tree",left,"nonempty")==-39);
  CHECK(rename_at(right,"new-source",left,"nonempty")==-21);
  CHECK(rename_at(right,"moved-tree",right,"destination")==-20);
  mkdir_name("left/empty");CHECK(rename_at(right,"moved-tree",left,"empty")==0);
  struct stat64 left_st;stat_fd(left,&left_st);stat_at(tree,"..",0,&st);CHECK(st.ino==left_st.ino);
  stat_name("left/empty/item",&st);CHECK(st.size==4);
  long alias = call(23, tree, 0, 0, 0, 0, 0);
  CHECK(alias >= 0);
  close_fd(tree);
  CHECK(call(50, tree, 0, 0, 0, 0, 0) == -9);
  CHECK(call(50, alias, 0, 0, 0, 0, 0) == 0);
  join(expected, directory, "left/empty");
  cwd_is(expected);
  long item = open_file("item", RDONLY, 0);
  read_text(item, "item");
  CHECK(call(50, item, 0, 0, 0, 0, 0) == -20);
  cwd_is(expected);
  close_fd(item);
  close_fd(alias);
  chdir_name(directory);
  // A directory fd/cwd remains tied to the replaced inode, not to a new
  // directory installed at its old pathname. Deleted bases return ENOENT.
  mkdir_name("disconnected");mkdir_name("replacement");
  long disconnected=open_file("disconnected",DIRECTORY,0);
  chdir_name("disconnected");
  join(oldpath,directory,"replacement");join(newpath,directory,"disconnected");
  CHECK(rename_at(CWD,oldpath,CWD,newpath)==0);
  CHECK(call(17,(word)text,sizeof(text),0,0,0,0)==-2);
  CHECK(open_at(CWD,"child",RDWR|CREAT,0600)==-2);
  CHECK(open_at(disconnected,"child",RDWR|CREAT,0600)==-2);
  chdir_name(directory);
  CHECK(call(50, disconnected, 0, 0, 0, 0, 0) == 0);
  CHECK(call(17, (word)text, sizeof(text), 0, 0, 0, 0) == -2);
  CHECK(open_at(CWD, "child", RDWR | CREAT, 0600) == -2);
  chdir_name(directory);close_fd(disconnected);
  // Both profiles supply this real read-only lower-layer file. Cross-backend
  // rename must reject before either namespace is changed.
  stat_name("/musl/busybox",&st);word external_ino=st.ino;
  CHECK(rename_at(CWD,"/musl/busybox",CWD,"cross-backend")==-18);
  stat_name("/musl/busybox",&st);CHECK(st.ino==external_ino);
  CHECK(call(79,CWD,(word)"cross-backend",(word)&st,0,0,0)==-2);
  long lower = open_file("/musl", DIRECTORY, 0);
  CHECK(call(50, lower, 0, 0, 0, 0, 0) == 0);
  close_fd(lower);
  cwd_is("/musl");
  item = open_file("busybox", RDONLY, 0);
  stat_fd(item, &st);
  CHECK(st.ino == external_ino);
  close_fd(item);
  chdir_name(directory);
  close_fd(left);close_fd(right);
}

static void persistence(int prepare)
{
  group="persistence";
  const char *dir="/linux_filetest-persist",*name="/linux_filetest-persist/record";
  const char *data="WHU persistent metadata\n";
  struct timespec64 t[2]={{123456789,123456789},{234567890,987654321}};
  if(prepare) {
    mkdir_at(CWD,dir,0700);
    long fd=open_file(name,CREAT|EXCL|RDWR,0641);write_bytes(fd,data,length(data));close_fd(fd);
    CHECK(times_at(CWD,name,t,0)==0);
  }
  long fd=open_file(name,RDONLY,0);struct stat64 st;stat_fd(fd,&st);
  CHECK((st.mode&0177777)==0100641 && st.size==(long)length(data) && st.blocks==2);
  check_times(&st,t);read_text(fd,data);close_fd(fd);
  print(prepare?"linux_filetest: PERSIST PREPARED\n":"linux_filetest: PERSIST PASS\n");
  // Deliberately retained only in these explicit two-boot modes.
  quit(0);
}

static long
sem_value(int id, int index)
{
  return call(LINUX_SYS_semctl, id, index, 12, 0, 0, 0);
}

static void
semundo_tests(void)
{
  static const short undo_decrement[][3] = {{0, -1, 0x1000}};
  static const short rollback[][3] = {{0, -1, 0x1000}, {1, -1, 04000}};
  long sem = call(LINUX_SYS_semget, 0, 2, 0600, 0, 0, 0);
  CHECK(sem >= 0 && call(LINUX_SYS_semctl, sem, 0, 16, 2, 0, 0) == 0);
  CHECK(call(LINUX_SYS_semop, sem, (word)rollback, 2, 0, 0, 0) == -11 &&
        sem_value(sem, 0) == 2);

  long child = fork_child();
  if (!child) {
    CHECK(call(LINUX_SYS_semop, sem, (word)undo_decrement, 1, 0, 0, 0) == 0);
    CHECK(sem_value(sem, 0) == 1);
    quit(0);
  }
  wait_ok(child);
  CHECK(sem_value(sem, 0) == 2);

  int parent_gate[2], child_gate[2];
  pipe_new(parent_gate);
  pipe_new(child_gate);
  child = fork_child();
  if (!child) {
    close_fd(parent_gate[0]);
    close_fd(child_gate[1]);
    CHECK(call(LINUX_SYS_semop, sem, (word)undo_decrement, 1, 0, 0, 0) == 0);
    byte_send(parent_gate[1]);
    byte_get(child_gate[0]);
    quit(0);
  }
  close_fd(parent_gate[1]);
  close_fd(child_gate[0]);
  byte_get(parent_gate[0]);
  CHECK(sem_value(sem, 0) == 1 && call(LINUX_SYS_semctl, sem, 0, 16, 5, 0, 0) == 0);
  byte_send(child_gate[1]);
  wait_ok(child);
  close_fd(parent_gate[0]);
  close_fd(child_gate[1]);
  CHECK(sem_value(sem, 0) == 5);

  child = fork_child();
  if (!child) {
    long peer = call(LINUX_SYS_clone, 0x40000 | 17, 0, 0, 0, 0, 0);
    CHECK(peer >= 0);
    if (!peer) {
      CHECK(call(LINUX_SYS_semop, sem, (word)undo_decrement, 1, 0, 0, 0) == 0);
      quit(0);
    }
    wait_ok(peer);
    CHECK(sem_value(sem, 0) == 4);
    quit(0);
  }
  wait_ok(child);
  CHECK(sem_value(sem, 0) == 5 && call(LINUX_SYS_semctl, sem, 0, 0, 0, 0, 0) == 0);
  print("linux_filetest: PASS semaphore undo atomicity, SETVAL, fork and CLONE_SYSVSEM\n");
  quit(0);
}

static void
pidfd_tests(void)
{
  CHECK(call(LINUX_SYS_pidfd_open, -1, 0, 0, 0, 0, 0) == -22);
  CHECK(call(LINUX_SYS_pidfd_open, pid(), 1, 0, 0, 0, 0) == -22);
  int gate[2];
  pipe_new(gate);
  long child = fork_child();
  if (!child) {
    close_fd(gate[1]);
    byte_get(gate[0]);
    close_fd(gate[0]);
    quit(0);
  }
  close_fd(gate[0]);
  long fd = call(LINUX_SYS_pidfd_open, child, NONBLOCK, 0, 0, 0, 0);
  CHECK(fd >= 0 && ctl(fd, 1, 0) == 1 && ctl(fd, 3, 0) == (NONBLOCK | RDWR));
  char c;
  CHECK(call(LINUX_SYS_read, fd, (word)&c, 1, 0, 0, 0) == -22);
  CHECK(call(LINUX_SYS_pread64, fd, (word)&c, 1, 0, 0, 0) == -29);
  struct pollfd64 ready = {fd, 1, 0};
  struct timespec64 nowait = {0, 0}, deadline = {1, 0};
  int info[32];
  CHECK(call(LINUX_SYS_waitid, 3, -1, (word)info, 4, 0, 0) == -22);
  CHECK(call(LINUX_SYS_waitid, 3, gate[1], (word)info, 4, 0, 0) == -9);
  CHECK(call(LINUX_SYS_waitid, 3, fd, (word)info, 4, 0, 0) == -11);
  CHECK(call(LINUX_SYS_waitid, 3, fd, (word)info, 5, 0, 0) == 0 && info[0] == 0 && info[4] == 0);
  CHECK(call(LINUX_SYS_ppoll, (word)&ready, 1, (word)&nowait, 0, 8, 0) == 0);
  byte_send(gate[1]);
  close_fd(gate[1]);
  CHECK(call(LINUX_SYS_ppoll, (word)&ready, 1, (word)&deadline, 0, 8, 0) == 1 &&
        ready.revents == 1);
  CHECK(call(LINUX_SYS_waitid, 3, fd, (word)info, 4 | 0x1000000, 0, 0) == 0 &&
        info[0] == 17 && info[2] == 1 && info[4] == child && info[6] == 0);
  CHECK(call(LINUX_SYS_waitid, 3, fd, (word)info, 4, 0, 0) == 0 && info[4] == child);
  CHECK(call(LINUX_SYS_waitid, 3, fd, (word)info, 4, 0, 0) == -10);
  CHECK(call(LINUX_SYS_ppoll, (word)&ready, 1, (word)&nowait, 0, 8, 0) == 1 &&
        ready.revents == (1 | 0x10));
  CHECK(call(LINUX_SYS_pidfd_open, child, 0, 0, 0, 0, 0) == -3);
  close_fd(fd);
  print("linux_filetest: PASS pidfd descriptor flags, exit readiness and reap identity\n");
  print("linux_filetest: PASS pidfd waitid nonblocking, WNOWAIT and stale reference\n");
  quit(0);
}

struct pidfd_signal_info {
  int signo,error,code,pad,sender,uid;
  word value;
  unsigned char reserved[96];
};
_Static_assert(sizeof(struct pidfd_signal_info)==128,"Linux signal info size");

static long fd_signal(int fd,int sig,const struct pidfd_signal_info *info,int flags)
{
  return call(LINUX_SYS_pidfd_send_signal,fd,sig,(word)info,flags,0,0);
}

static void pidfd_signal_tests(void)
{
  group="pidfd-signal";
  const int sig=10;
  word blocked=1UL<<(sig-1),oldmask=0;
  CHECK(call(LINUX_SYS_rt_sigprocmask,0,(word)&blocked,(word)&oldmask,8,0,0)==0);
  long handles[2]={call(LINUX_SYS_pidfd_open,pid(),0,0,0,0,0),
                   open_file("/proc/self",RDONLY|DIRECTORY|CLOEXEC,0)};
  CHECK(handles[0]>=0 && handles[1]>=0);
  struct pidfd_signal_info info={.signo=sig,.code=-1,.sender=pid(),.value=GUARD};
  struct pidfd_signal_info received;
  const struct timespec64 deadline={1,0};
  for (int i=0;i<2;i++) {
    CHECK(fd_signal(handles[i],0,0,0)==0);
    CHECK(fd_signal(handles[i],sig,&info,1)==-22);
    CHECK(fd_signal(handles[i],sig+2,&info,0)==-22);
    CHECK(fd_signal(handles[i],sig,(void *)1,0)==-14);
    CHECK(fd_signal(handles[i],65,0,0)==-22);
    CHECK(fd_signal(handles[i],sig,&info,0)==0);
    CHECK(call(LINUX_SYS_rt_sigtimedwait,(word)&blocked,(word)&received,
               (word)&deadline,8,0,0)==sig);
    CHECK(received.signo==sig && received.code==-1 && received.sender==pid() &&
          received.uid==0 && received.value==GUARD);
    close_fd(handles[i]);
  }
  int root=open_file("/proc",RDONLY|DIRECTORY,0);
  CHECK(fd_signal(root,0,0,0)==-9 && fd_signal(-1,0,0,0)==-9);
  close_fd(root);
  CHECK(call(LINUX_SYS_rt_sigprocmask,2,(word)&oldmask,0,8,0,0)==0);

  int gate[2];pipe_new(gate);
  long child=fork_child();
  if (!child) {close_fd(gate[1]);byte_get(gate[0]);close_fd(gate[0]);quit(0);}
  close_fd(gate[0]);
  char path[40];copy(path,"/proc/");decimal(path+6,child);
  int legacy=open_file(path,RDONLY|DIRECTORY,0);
  int modern=call(LINUX_SYS_pidfd_open,child,0,0,0,0,0);
  int legacy_alias=call(LINUX_SYS_dup,legacy,0,0,0,0,0);
  CHECK(modern>=0 && legacy_alias>=0);
  close_fd(legacy);
  CHECK(fd_signal(legacy_alias,0,0,0)==0 && fd_signal(modern,0,0,0)==0);
  info.code=0;
  CHECK(fd_signal(legacy_alias,sig,&info,0)==-1 && fd_signal(modern,sig,&info,0)==-1);
  byte_send(gate[1]);close_fd(gate[1]);
  CHECK(call(LINUX_SYS_waitid,3,modern,(word)&received,4|0x1000000,0,0)==0);
  CHECK(fd_signal(legacy_alias,0,0,0)==0 && fd_signal(modern,0,0,0)==0);
  wait_ok(child);
  CHECK(fd_signal(legacy_alias,0,0,0)==-3 && fd_signal(modern,0,0,0)==-3);
  close_fd(legacy_alias);close_fd(modern);
  print("linux_filetest: PASS pidfd signals queued data, fd identity, errors and reap\n");
  quit(0);
}

static void
noreplace_tests(void)
{
  const word anon_private = 0x22, noreplace = 0x100000;
  long base = call(LINUX_SYS_mmap, 0, 3 * PAGE, 0, anon_private, -1, 0);
  CHECK(base > 0);
  CHECK(call(LINUX_SYS_mprotect, base, PAGE, 2, 0, 0, 0) == 0);
  volatile unsigned char *data = (void *)base;
  *data = 49;
  CHECK(call(LINUX_SYS_mmap, base, PAGE, 2, anon_private | noreplace, -1, 0) == -17);
  CHECK(*data == 49);
  CHECK(call(LINUX_SYS_munmap, base + PAGE, PAGE, 0, 0, 0, 0) == 0);
  CHECK(call(LINUX_SYS_mmap, base + PAGE, 2 * PAGE, 2, anon_private | noreplace, -1, 0) == -17);
  CHECK(call(LINUX_SYS_mmap, base + PAGE, PAGE, 2, anon_private | noreplace, -1, 0) == base + PAGE);
  data[PAGE] = 87;
  CHECK(data[PAGE] == 87 && *data == 49);
  CHECK(call(LINUX_SYS_munmap, base, 3 * PAGE, 0, 0, 0, 0) == 0);
  print("linux_filetest: PASS fixed no-replace overlap, hole and write access\n");
  quit(0);
}

static void
openat2_tests(void)
{
  struct { word flags, mode, resolve, tail; } how = {RDONLY | DIRECTORY | CLOEXEC, 0, 0, 0};
  const char path[] = ".";
  long fd = call(LINUX_SYS_openat2, CWD, (word)path, (word)&how, sizeof(how), 0, 0);
  CHECK(fd >= 0 && ctl(fd, 1, 0) == 1);
  struct stat64 status;
  stat_fd(fd, &status);
  CHECK((status.mode & 0170000) == 0040000);
  close_fd(fd);
  CHECK(call(LINUX_SYS_openat2, CWD, (word)path, (word)&how, 23, 0, 0) == -22);
  CHECK(call(LINUX_SYS_openat2, CWD, (word)path, ~0UL, PAGE + 1, 0, 0) == -7);
  how.tail = 1;
  CHECK(call(LINUX_SYS_openat2, CWD, (word)path, (word)&how, sizeof(how), 0, 0) == -7);
  how.resolve = 0x18;
  CHECK(call(LINUX_SYS_openat2, CWD, (word)path, (word)&how, 24, 0, 0) == -22);
  how.resolve = 8;
  fd = call(LINUX_SYS_openat2, CWD, (word)path, (word)&how, 24, 0, 0);
  CHECK(fd >= 0 && ctl(fd, 1, 0) == 1);
  close_fd(fd);
  CHECK(call(LINUX_SYS_openat2, CWD, (word)"..", (word)&how, 24, 0, 0) == -18);
  long base = call(LINUX_SYS_mmap, 0, 2 * PAGE, 3, 0x22, -1, 0);
  CHECK(base > 0 && call(LINUX_SYS_mprotect, base + PAGE, PAGE, 0, 0, 0, 0) == 0);
  word edge = base + PAGE - 24;
  CHECK(call(LINUX_SYS_openat2, CWD, (word)path, edge, 25, 0, 0) == -14);
  CHECK(call(LINUX_SYS_munmap, base, 2 * PAGE, 0, 0, 0, 0) == 0);
  print("linux_filetest: PASS openat2 CLOEXEC, version padding and argument validation\n");
  quit(0);
}

static int
fifo_events(int fd)
{
  struct pollfd64 poll = {fd, 1, 0};
  struct timespec64 timeout = {0, 0};
  long rc = call(LINUX_SYS_ppoll, (word)&poll, 1, (word)&timeout, 0, 0, 0);
  CHECK(rc == !!poll.revents);
  return poll.revents;
}

static void
fifo_directory(const char *path, int p3)
{
  int dir = open_file(path, DIRECTORY, 0);
  CHECK(call(LINUX_SYS_mknodat, dir, (word)"queue", 0010600, 0, 0, 0) == 0);
  CHECK(call(LINUX_SYS_mknodat, dir, (word)"queue", 0010600, 0, 0, 0) == -17);
  CHECK(open_at(dir, "queue", WRONLY | NONBLOCK, 0) == -6);
  CHECK(call(LINUX_SYS_linkat, dir, (word)"queue", dir, (word)"alias", 0, 0) == 0);
  int reader = open_at(dir, "queue", RDONLY | NONBLOCK, 0);
  CHECK(reader >= 0 && fifo_events(reader) == 0);
  char data[3];
  CHECK(call(LINUX_SYS_read, reader, (word)data, 1, 0, 0, 0) == 0);
  int writer = open_at(dir, "alias", WRONLY | NONBLOCK, 0);
  CHECK(writer >= 0);
  struct stat64 a, b;
  stat_fd(reader, &a);stat_at(dir, "alias", 0, &b);
  CHECK(a.ino == b.ino && a.dev == b.dev && (a.mode & 0170000) == 0010000);
  const char attribute[] = "security.whu_probe";
  if (p3) {
    char names[sizeof(attribute)] = {0};
    CHECK(call(LINUX_SYS_fsetxattr, reader, (word)attribute, (word)"tag", 3, 0, 0) == 0);
    CHECK(call(LINUX_SYS_flistxattr, reader, (word)names, sizeof(names), 0, 0, 0) == sizeof(names));
    CHECK(equal(names, attribute, sizeof(names)));
  }
  CHECK(seek(reader, 0, 0) == -29 && call(82, reader, 0, 0, 0, 0, 0) == -22);
  CHECK(call(LINUX_SYS_unlinkat, dir, (word)"queue", 0, 0, 0, 0) == 0);
  CHECK(call(LINUX_SYS_mknodat, dir, (word)"queue", 0010600, 0, 0, 0) == 0);
  CHECK(open_at(dir, "queue", WRONLY | NONBLOCK, 0) == -6);
  struct stat64 replacement;
  stat_at(dir, "queue", 0, &replacement);CHECK(replacement.ino != a.ino);
  if (p3) {
    char value[3] = {0};
    CHECK(call(LINUX_SYS_fgetxattr, reader, (word)attribute, (word)value, sizeof(value), 0, 0) == sizeof(value));
    CHECK(equal(value, "tag", sizeof(value)));
  }
  write_bytes(writer, "abc", sizeof(data));
  close_fd(writer);
  CHECK(fifo_events(reader) == (1 | 16));
  read_bytes(reader, data, sizeof(data));CHECK(equal(data, "abc", sizeof(data)));
  CHECK(fifo_events(reader) == 16);
  int later = open_at(dir, "alias", RDONLY | NONBLOCK, 0);
  CHECK(later >= 0 && fifo_events(later) == 0);
  close_fd(later);
  close_fd(reader);
  CHECK(call(LINUX_SYS_unlinkat, dir, (word)"alias", 0, 0, 0, 0) == 0);

  int ready[2];pipe_new(ready);
  long child = fork_child();
  if (!child) {
    close_fd(ready[0]);byte_send(ready[1]);close_fd(ready[1]);
    int fd = open_at(dir, "queue", WRONLY, 0);CHECK(fd >= 0);
    write_bytes(fd, "x", 1);close_fd(fd);close_fd(dir);quit(0);
  }
  close_fd(ready[1]);byte_get(ready[0]);close_fd(ready[0]);
  reader = open_at(dir, "queue", RDONLY, 0);CHECK(reader >= 0);
  read_bytes(reader, data, 1);CHECK(data[0] == 'x');
  wait_ok(child);
  CHECK(call(LINUX_SYS_read, reader, (word)data, 1, 0, 0, 0) == 0);
  close_fd(reader);
  int both = open_at(dir, "queue", RDWR | NONBLOCK, 0);CHECK(both >= 0);
  write_bytes(both, "d", 1);close_fd(both);
  both = open_at(dir, "queue", RDWR | NONBLOCK, 0);CHECK(both >= 0);
  CHECK(call(LINUX_SYS_read, both, (word)data, 1, 0, 0, 0) == -11);
  close_fd(both);
  CHECK(call(LINUX_SYS_unlinkat, dir, (word)"queue", 0, 0, 0, 0) == 0);
  close_fd(dir);
}

static void
fifo_probe(void)
{
  group = "fifo-native";
  mkdir_name("/fifo-probe");
  fifo_directory("/fifo-probe", 0);
  group = "fifo-p3";
  CHECK(call(LINUX_SYS_mount, (word)"/dev/vda3", (word)"/fifo-probe", (word)"ext4", 0, 0, 0) == 0);
  fifo_directory("/fifo-probe", 1);
  CHECK(call(LINUX_SYS_umount2, (word)"/fifo-probe", 0, 0, 0, 0, 0) == 0);
  CHECK(call(LINUX_SYS_unlinkat, CWD, (word)"/fifo-probe", REMOVEDIR, 0, 0, 0) == 0);
  print("linux_filetest: PASS native and p3 FIFO lifetime and rendezvous\n");
  quit(0);
}

void __attribute__((noreturn)) file_entry(word *stack)
{
  long argc=stack[0];char **argv=(void *)(stack+1);CHECK(argc>0 && argv[0]);
  if(argc==2 && same(argv[1],"--persist-prepare"))persistence(1);
  if (argc == 2 && same(argv[1], "--sem-undo")) semundo_tests();
  if (argc == 2 && same(argv[1], "--pidfd")) pidfd_tests();
  if (argc == 2 && same(argv[1], "--pidfd-signal")) pidfd_signal_tests();
  if (argc == 2 && same(argv[1], "--fifo-probe")) fifo_probe();
  if (argc == 2 && same(argv[1], "--pipe-only")) {
    pipe_tests();atomic_pipe_tests();
    print("linux_filetest: PASS page-slot capacity, resize and atomic pipe writes\n");quit(0);
  }
  if (argc == 2 && same(argv[1], "--noreplace")) noreplace_tests();
  if (argc == 2 && same(argv[1], "--openat2")) openat2_tests();
  if(argc==2 && same(argv[1],"--persist-check"))persistence(0);
  CHECK(argc==1);owner=pid();copy(directory,"/linux-filetest-");decimal(directory+16,owner);
  mkdir_at(CWD,directory,0700);fixture=1;chdir_name(directory);
  ofd_tests();vector_tests();pipe_tests();atomic_pipe_tests();metadata_tests();namespace_tests();
  group="cleanup";CHECK(cleanup()==0);
  print("linux_filetest: PASS ofd vector pipe atomic metadata namespace\n");quit(0);
}
