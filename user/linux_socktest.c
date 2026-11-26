// Exercise the Linux ABI directly on both architectures with no libc aliases.
#include "syscall_arch.h"
#include "kernel/syscall.h"
#include "kernel/param.h"

typedef unsigned long word;
#if defined(__loongarch__)
__asm__(".text\n.global _start\n_start:\n move $a0,$sp\n b socktest_main\n");
#else
__asm__(".text\n.global _start\n_start:\n .option push\n .option norelax\n"
        " lla gp, __global_pointer$\n .option pop\n mv a0,sp\n tail socktest_main\n");
#endif

struct sockaddr_in { unsigned short family; unsigned char port[2], ip[4], pad[8]; };
struct time64 { long sec, subsecond; };
struct pollfd { int fd; short events, revents; };

static char data[8200], receive[8200];

static long
call(word nr, word x0, word x1, word x2, word x3, word x4, word x5)
{
  register word a0 asm(UREG("a0")) = x0, a1 asm(UREG("a1")) = x1;
  register word a2 asm(UREG("a2")) = x2, a3 asm(UREG("a3")) = x3;
  register word a4 asm(UREG("a4")) = x4, a5 asm(UREG("a5")) = x5;
  register word a7 asm(UREG("a7")) = nr;
  asm volatile(USER_SYSCALL : "+r"(a0) : "r"(a1), "r"(a2), "r"(a3),
               "r"(a4), "r"(a5), "r"(a7) : "memory");
  return a0;
}

#define SYS(name, a,b,c,d,e,f) call(LINUX_SYS_##name,(word)(a),(word)(b),(word)(c),(word)(d),(word)(e),(word)(f))
#define CHECK(expr) do { if (!(expr)) fail(__LINE__); } while (0)

static void
print(const char *s)
{
  word len = 0;
  while (s[len]) len++;
  SYS(write,1,s,len,0,0,0);
}

static void __attribute__((noreturn))
exit_test(int status)
{
  SYS(exit,status,0,0,0,0,0);
  for (;;) {}
}

static void __attribute__((noreturn))
fail(int line)
{
  char text[8];
  int end = sizeof(text) - 1;
  text[end] = 0;
  do { text[--end] = '0' + line % 10; line /= 10; } while (line);
  print("linux_socktest: FAIL line "); print(text+end); print("\n");
  exit_test(1);
}

static void
close_fd(int fd)
{
  CHECK(SYS(close,fd,0,0,0,0,0) == 0);
}

static struct sockaddr_in
bound_address(int fd)
{
  struct sockaddr_in addr = { .family = 2 };
  CHECK(SYS(bind,fd,&addr,sizeof(addr),0,0,0) == 0);
  int len = sizeof(addr);
  CHECK(SYS(getsockname,fd,&addr,&len,0,0,0) == 0 && len == sizeof(addr));
  CHECK(addr.family == 2 && (addr.port[0] || addr.port[1]) && !addr.ip[0]);
  addr.ip[0] = 127;
  addr.ip[3] = 1;
  return addr;
}

static int
poll_mask(int fd, short mask)
{
  struct pollfd p = {fd, mask, 0};
  struct time64 zero = {0, 0};
  long ready = SYS(ppoll,&p,1,&zero,0,0,0);
  CHECK(ready == !!p.revents);
  return p.revents;
}

static void
datagrams(void)
{
  int server = SYS(socket,2,2,17,0,0,0);
  int client = SYS(socket,2,2 | 0x800,0,0,0,0);
  CHECK(server >= 0 && client >= 0);
  struct sockaddr_in destination = bound_address(server);
  CHECK(SYS(bind,client,&destination,sizeof(destination),0,0,0) == -98);
  CHECK(SYS(sendto,client,data,sizeof(data),0,&destination,sizeof(destination)) == sizeof(data));
  CHECK(poll_mask(server,1) == 1);
  struct sockaddr_in source;
  int len = sizeof(source);
  CHECK(SYS(recvfrom,server,receive,23,2 | 0x20,&source,&len) == sizeof(data));
  CHECK(len == sizeof(source) && source.family == 2 && source.ip[0] == 127 &&
        source.ip[3] == 1 && (source.port[0] || source.port[1]));
  CHECK(SYS(recvfrom,server,receive,sizeof(receive),0,0,0) == sizeof(receive));
  for (word i = 0; i < sizeof(data); i++) CHECK(data[i] == receive[i]);
  CHECK(SYS(connect,client,&destination,sizeof(destination),0,0,0) == 0);
  CHECK(SYS(write,client,data,0,0,0,0) == 0 && poll_mask(server,1) == 1);
  CHECK(SYS(recvfrom,server,receive,1,0,0,0) == 0 && poll_mask(server,1) == 0);
  CHECK(SYS(recvfrom,client,receive,1,0,0,0) == -11);

  struct time64 timeout = {0, 1000}, before, after, opt;
  len = sizeof(opt);
  CHECK(SYS(setsockopt,server,1,20,&timeout,sizeof(timeout),0) == 0);
  CHECK(SYS(getsockopt,server,1,20,&opt,&len,0) == 0 && len == sizeof(opt) && opt.subsecond == 1000);
  CHECK(SYS(clock_gettime,1,&before,0,0,0,0) == 0);
  CHECK(SYS(recvfrom,server,receive,1,0,0,0) == -11);
  CHECK(SYS(clock_gettime,1,&after,0,0,0,0) == 0);
  CHECK((after.sec - before.sec) * 1000000000L + after.subsecond - before.subsecond >= 1000000);
  close_fd(client); close_fd(server);
}

static void
set_int(int fd, int option, int value)
{
  CHECK(SYS(setsockopt,fd,1,option,&value,sizeof(value),0) == 0);
}

static void
udp_reuse(void)
{
  int ingress = SYS(socket,2,2,0,0,0,0);
  int stream = SYS(socket,2,2 | 0x800,0,0,0,0);
  int first = SYS(socket,2,2,0,0,0,0);
  int second = SYS(socket,2,2,0,0,0,0);
  CHECK(ingress >= 0 && stream >= 0 && first >= 0 && second >= 0);
  struct sockaddr_in dest = bound_address(ingress);
  struct sockaddr_in source = bound_address(first);
  CHECK(SYS(bind,stream,&dest,sizeof(dest),0,0,0) == -98);
  set_int(ingress, 2, 1);
  set_int(stream, 2, 1);
  CHECK(SYS(bind,stream,&dest,sizeof(dest),0,0,0) == 0);
  CHECK(SYS(connect,stream,&source,sizeof(source),0,0,0) == 0);
  CHECK(SYS(sendto,first,"a",1,0,&dest,sizeof(dest)) == 1);
  CHECK(SYS(sendto,second,"b",1,0,&dest,sizeof(dest)) == 1);
  CHECK(SYS(read,stream,receive,1,0,0,0) == 1 && receive[0] == 'a');
  CHECK(SYS(read,stream,receive,1,0,0,0) == -11);
  CHECK(SYS(read,ingress,receive,1,0,0,0) == 1 && receive[0] == 'b');
  close_fd(first); close_fd(second); close_fd(stream); close_fd(ingress);
}

static void
select_socket(int fd)
{
  CHECK(fd >= 0 && fd < 63);
  word mask = 1UL << fd, reads = mask, writes = mask, except = mask;
  struct time64 zero = {0, 0};
  CHECK(SYS(pselect6,fd+1,&reads,&writes,&except,&zero,0) == 2);
  CHECK(reads == mask && writes == mask && except == 0);
  word bad = 1UL << 63;
  CHECK(SYS(pselect6,64,&bad,0,0,&zero,0) == -9 && bad == (1UL << 63));
}

static void
streams(void)
{
  int listener = SYS(socket,2,1 | 0x800,6,0,0,0);
  int first = SYS(socket,2,1 | 0x800,0,0,0,0);
  int second = SYS(socket,2,1 | 0x800,0,0,0,0);
  CHECK(listener >= 0 && first >= 0 && second >= 0);
  struct sockaddr_in addr = bound_address(listener);
  CHECK(SYS(listen,listener,0,0,0,0,0) == 0);
  CHECK(SYS(accept,listener,0,0,0,0,0) == -11);
  CHECK(SYS(connect,first,&addr,sizeof(addr),0,0,0) == 0);
  CHECK(SYS(connect,second,&addr,sizeof(addr),0,0,0) == -115);
  CHECK(SYS(connect,second,&addr,sizeof(addr),0,0,0) == -114);
  CHECK(poll_mask(second,4) == 0);
  CHECK(poll_mask(listener,1) == 1);
  int a = SYS(accept4,listener,0,0,0x80000 | 0x800,0,0);
  CHECK(a >= 0 && (SYS(fcntl,a,1,0,0,0,0) & 1));
  CHECK(SYS(fcntl,a,3,0,0,0,0) & 0x800);
  CHECK(poll_mask(second,4) == 4);
  int b = SYS(accept,listener,0,0,0,0,0);
  CHECK(b >= 0 && !(SYS(fcntl,b,3,0,0,0,0) & 0x800));
  long queued = SYS(write,first,data,sizeof(data),0,0,0);
  CHECK(queued > 0 && queued < sizeof(data));
  CHECK(SYS(write,first,data,1,0,0,0) == -11 && poll_mask(first,4) == 0);
  CHECK(SYS(shutdown,first,1,0,0,0,0) == 0);
  CHECK(SYS(read,a,receive,sizeof(receive),0,0,0) == queued);
  for (long i = 0; i < queued; i++) CHECK(data[i] == receive[i]);
  CHECK(SYS(read,a,receive,1,0,0,0) == 0);
  CHECK(SYS(write,a,data,1,0,0,0) == 1);
  CHECK(SYS(read,first,receive,1,0,0,0) == 1 && receive[0] == data[0]);
  CHECK(SYS(sendto,first,data,1,0x4000,0,0) == -32);
  close_fd(first); close_fd(a); close_fd(second); close_fd(b); close_fd(listener);
}

static void
blocking_stream(void)
{
  int listener = SYS(socket,2,1,0,0,0,0);
  int client = SYS(socket,2,1,0,0,0,0);
  CHECK(listener >= 0 && client >= 0);
  struct sockaddr_in addr = bound_address(listener);
  CHECK(SYS(listen,listener,1,0,0,0,0) == 0);
  long pid = SYS(clone,17,0,0,0,0,0);
  CHECK(pid >= 0);
  if (!pid) {
    close_fd(listener);
    CHECK(SYS(connect,client,&addr,sizeof(addr),0,0,0) == 0);
    CHECK(SYS(write,client,data,sizeof(data),0,0,0) == sizeof(data));
    close_fd(client);
    exit_test(0);
  }
  close_fd(client);
  int accepted = SYS(accept,listener,0,0,0,0,0);
  CHECK(accepted >= 0);
  long n, total = 0;
  while (total < sizeof(receive) &&
         (n = SYS(read,accepted,receive+total,sizeof(receive)-total,0,0,0)) > 0) {
    total += n;
  }
  CHECK(total == sizeof(receive));
  for (long i = 0; i < total; i++) CHECK(data[i] == receive[i]);
  CHECK(SYS(read,accepted,receive,1,0,0,0) == 0);
  int status = -1;
  CHECK(SYS(wait4,pid,&status,0,0,0,0) == pid && status == 0);
  close_fd(accepted); close_fd(listener);
}

static void
reconnect_streams(void)
{
  int listener = SYS(socket,2,1,0,0,0,0);
  CHECK(listener >= 0);
  set_int(listener, 8, 16 * 1024);
  struct sockaddr_in addr = bound_address(listener);
  CHECK(SYS(listen,listener,1,0,0,0,0) == 0);
  for (int iteration = 0; iteration < NFILE * 2; iteration++) {
    int client = SYS(socket,2,1 | 0x800,0,0,0,0);
    CHECK(client >= 0);
    set_int(client, 7, 16 * 1024);
    CHECK(SYS(connect,client,&addr,sizeof(addr),0,0,0) == 0);
    int accepted = SYS(accept,listener,0,0,0,0,0);
    CHECK(accepted >= 0);
    CHECK(SYS(write,client,data,sizeof(data),0,0,0) == sizeof(data));
    if (!iteration) select_socket(accepted);
    CHECK(SYS(read,accepted,receive,sizeof(receive),0,0,0) == sizeof(receive));
    for (unsigned i = 0; i < sizeof(data); i++) CHECK(receive[i] == data[i]);
    CHECK(SYS(write,accepted,receive,1,0,0,0) == 1);
    CHECK(SYS(read,client,receive,1,0,0,0) == 1 && receive[0] == data[0]);
    close_fd(client); close_fd(accepted);
  }
  close_fd(listener);
  listener = SYS(socket,2,1,0,0,0,0);
  CHECK(listener >= 0 && SYS(bind,listener,&addr,sizeof(addr),0,0,0) == 0);
  close_fd(listener);
}


struct stat64 {
  word dev,ino;unsigned mode,nlink,uid,gid;word rdev,pad1;
  long size;int blksize,pad2;
  long blocks,atime,atime_ns,mtime,mtime_ns,ctime,ctime_ns;
  unsigned unused[2];
};
_Static_assert(sizeof(struct stat64)==128,"Linux stat wire size");
static int same(const char *a,const char *b)
{while(*a && *a==*b){a++;b++;}return *a==*b;}
static word parse(const char *p)
{word n=0;CHECK(*p);for(;*p;p++){CHECK(*p>='0' && *p<='9');n=n*10+*p-'0';}return n;}
static void decimal(char *p,word n)
{char r[24];int i=0;do{r[i++]='0'+n%10;n/=10;}while(n);while(i)*p++=r[--i];*p=0;}
static void session_ids(word *pgid,word *sid)
{
  char text[512];long fd=SYS(openat,-100,"/proc/self/stat",0,0,0,0);CHECK(fd>=0);
  long n=SYS(read,fd,text,sizeof(text)-1,0,0,0);close_fd(fd);CHECK(n>0);text[n]=0;
  char *last=0;for(char *p=text;*p;p++)if(*p==')')last=p;
  CHECK(last);char *p=last+2;CHECK(p[1]==' ');p+=2;
  for(int field=4;field<=6;field++){
    word value=0;CHECK(*p>='0' && *p<='9');while(*p>='0' && *p<='9')value=value*10+*p++-'0';
    CHECK(*p++==' ');if(field==5)*pgid=value;if(field==6)*sid=value;
  }
}
static void child_ok(long child)
{int status=-1;CHECK(SYS(wait4,child,&status,0,0,0,0)==child && status==0);}
static void ownership_and_session(void)
{
  int fd=SYS(socket,2,2|0x80000,0,0,0,0);CHECK(fd>=0);
  int alias=SYS(dup,fd,0,0,0,0,0);CHECK(alias>=0);
  CHECK(SYS(fcntl,alias,1,0,0,0,0)==0);
  CHECK(SYS(fcntl,alias,4,0x800,0,0,0)==0 && (SYS(fcntl,fd,3,0,0,0,0)&0x800));
  struct stat64 a,b;CHECK(SYS(fstat,fd,&a,0,0,0,0)==0 && (a.mode&0170000)==0140000 && a.ino);
  CHECK(SYS(newfstatat,alias,"",&b,0x1000,0,0)==0 && a.ino==b.ino && a.mode==b.mode);
  CHECK(SYS(lseek,fd,0,0,0,0,0)==-29 && SYS(fsync,fd,0,0,0,0,0)==-22);
  word parent=SYS(getpid,0,0,0,0,0,0);CHECK(SYS(setsid,0,0,0,0,0,0)==parent);
  CHECK(SYS(setsid,0,0,0,0,0,0)==-1);
  long child=SYS(clone,17,0,0,0,0,0);CHECK(child>=0);
  if(!child){
    word pgid=0,sid=0;session_ids(&pgid,&sid);CHECK(pgid==parent && sid==parent);
    word own=SYS(getpid,0,0,0,0,0,0);CHECK(SYS(setsid,0,0,0,0,0,0)==own);
    session_ids(&pgid,&sid);CHECK(pgid==own && sid==own);
    char old[24],copy[24],inode[24];decimal(old,fd);decimal(copy,alias);decimal(inode,a.ino);
    char *argv[]={"/linux_socktest","after-exec",old,copy,inode,0};
    SYS(execve,argv[0],argv,0,0,0,0);exit_test(2);
  }
  child_ok(child);word pgid=0,sid=0;session_ids(&pgid,&sid);CHECK(pgid==parent && sid==parent);
  close_fd(fd);CHECK(SYS(fstat,alias,&b,0,0,0,0)==0 && a.ino==b.ino);close_fd(alias);
  print("linux_socktest: OFD/stat/fork/CLOEXEC/session PASS\n");
}
static void descriptor_limits(void)
{
  struct{word cur,max;}old,limited={8,NOFILE};
  CHECK(SYS(prlimit64,0,7,&limited,&old,0,0)==0);
  int fds[NOFILE],n=0;long error;
  while((error=SYS(socket,2,2,0,0,0,0))>=0){CHECK(n<NOFILE);fds[n++]=error;}
  CHECK(error==-24 && n>0);while(n)close_fd(fds[--n]);
  CHECK(SYS(prlimit64,0,7,&old,0,0,0)==0);
  while((error=SYS(socket,2,2,0,0,0,0))>=0){CHECK(n<NOFILE);fds[n++]=error;}
  CHECK(error==-23 && n>0);while(n)close_fd(fds[--n]);
  int fd=SYS(socket,2,2,0,0,0,0);CHECK(fd>=0);close_fd(fd);
  print("linux_socktest: fd/file exhaustion and recovery PASS\n");
}
static void accept_errors(void)
{
  int listener=SYS(socket,2,1|0x800,0,0,0,0),client=SYS(socket,2,1,0,0,0,0);
  CHECK(listener>=0 && client>=0);struct sockaddr_in addr=bound_address(listener);
  CHECK(SYS(listen,listener,1,0,0,0,0)==0 && SYS(connect,client,&addr,sizeof(addr),0,0,0)==0);
  int len=sizeof(addr);CHECK(SYS(accept,listener,1,&len,0,0,0)==-14 && poll_mask(listener,1)==1);
  struct{word cur,max;}old,zero={0,NOFILE};CHECK(SYS(prlimit64,0,7,&zero,&old,0,0)==0);
  CHECK(SYS(accept,listener,0,0,0,0,0)==-24);
  CHECK(SYS(prlimit64,0,7,&old,0,0,0)==0);
  int accepted=SYS(accept,listener,0,0,0,0,0);CHECK(accepted>=0);
  CHECK(SYS(sendto,client,"z",1,0x4000,0,0)==1 && SYS(read,accepted,receive,1,0,0,0)==1 && receive[0]=='z');
  close_fd(accepted);close_fd(client);close_fd(listener);
  print("linux_socktest: accept copy/fd failure rollback PASS\n");
}

static volatile int signal_count;
static void signal_handler(int sig){if(sig==10)signal_count++;}
static word clock_ns(void)
{struct time64 t;CHECK(SYS(clock_gettime,1,&t,0,0,0,0)==0);return t.sec*1000000000UL+t.subsecond;}
static void wait_sleeping(long parent)
{
  char path[64],digits[24],text[512];decimal(digits,parent);
  int n=0;const char *p="/proc/";while(*p)path[n++]=*p++;p=digits;while(*p)path[n++]=*p++;
  p="/stat";while(*p)path[n++]=*p++;path[n]=0;word deadline=clock_ns()+2000000000UL;
  for(;;){
    SYS(sched_yield,0,0,0,0,0,0);
    int fd=SYS(openat,-100,path,0,0,0,0);CHECK(fd>=0);
    long bytes=SYS(read,fd,text,sizeof(text)-1,0,0,0);close_fd(fd);CHECK(bytes>0);text[bytes]=0;
    char *last=0;for(char *c=text;*c;c++)if(*c==')')last=c;CHECK(last);
    if(last[2]=='S')return;
    CHECK(clock_ns()<deadline);
  }
}
static void signal_interrupts(void)
{
  struct{word handler,flags,mask;}action={(word)signal_handler,0,0},old;
  CHECK(SYS(rt_sigaction,10,&action,&old,8,0,0)==0);
  int fd=SYS(openat,-100,"/sock-interrupt",0xc2,0600,0,0);CHECK(fd>=0);
  CHECK(SYS(write,fd,data,4096,0,0,0)==4096);
  word address=SYS(mmap,0,4096,3,1,fd,0);CHECK(address<(word)-4095);
  volatile int *go=(void *)address;
  for(int op=0;op<4;op++){
    int first=SYS(socket,2,op?1:2,0,0,0,0),second=SYS(socket,2,op?1:2,0,0,0,0);
    CHECK(first>=0 && second>=0);struct sockaddr_in addr=bound_address(first);
    if(op)CHECK(SYS(listen,first,1,0,0,0,0)==0);
    if(op>=2){
      CHECK(SYS(connect,second,&addr,sizeof(addr),0,0,0)==0);
      int peer=SYS(accept,first,0,0,0,0,0);CHECK(peer>=0);close_fd(first);first=second;second=peer;
      if(op==2){
        CHECK(SYS(fcntl,first,4,0x800,0,0,0)==0);
        CHECK(SYS(write,first,data,4096,0,0,0)==4096);
        CHECK(SYS(fcntl,first,4,0,0,0,0)==0);
      }else CHECK(SYS(write,second,"p",1,0,0,0)==1);
    }
    struct time64 timeout={3,0};CHECK(SYS(setsockopt,first,1,op==2?21:20,&timeout,sizeof(timeout),0)==0);
    *go=0;signal_count=0;long parent=SYS(getpid,0,0,0,0,0,0);
    long child=SYS(clone,17,0,0,0,0,0);CHECK(child>=0);
    if(!child){
      while(!__atomic_load_n(go,__ATOMIC_ACQUIRE))SYS(sched_yield,0,0,0,0,0,0);
      wait_sleeping(parent);CHECK(SYS(tkill,parent,10,0,0,0,0)==0);exit_test(0);
    }
    __atomic_store_n(go,1,__ATOMIC_RELEASE);
    long result=op==0?SYS(recvfrom,first,receive,1,0,0,0):
      op==1?SYS(accept,first,0,0,0,0,0):
      op==2?SYS(write,first,data,1,0,0,0):SYS(recvfrom,first,receive,2,0x100,0,0);
    CHECK(result==(op==3?1:-4) && signal_count==1);
    child_ok(child);close_fd(first);close_fd(second);
  }
  CHECK(SYS(munmap,address,4096,0,0,0,0)==0);close_fd(fd);
  CHECK(SYS(unlinkat,-100,"/sock-interrupt",0,0,0,0)==0);
  CHECK(SYS(rt_sigaction,10,&old,0,8,0,0)==0);
  print("linux_socktest: signal EINTR and committed prefix PASS\n");
}

static void memory_pressure(void)
{
  int server=SYS(socket,2,2|0x800,0,0,0,0),client=SYS(socket,2,2,0,0,0,0);
  CHECK(server>=0 && client>=0);struct sockaddr_in dest=bound_address(server);
  // Keep a brk reserve for cleanup: transactional munmap may need scratch
  // pages. Shrinking brk itself has no allocation requirement.
  word reserve=SYS(brk,0,0,0,0,0,0);
  CHECK(SYS(brk,reserve+64*4096,0,0,0,0,0)==reserve+64*4096);
  word maps[256],sizes[256];int count=0;
  for(word pages=8192;pages;pages=pages>8?pages/8:pages>1?1:0){
    for(;;){word a=SYS(mmap,0,pages*4096,3,0x22,-1,0);
      if(a>=(word)-4095){CHECK((long)a==-12);break;}
      CHECK(count<256);maps[count]=a;sizes[count++]=pages*4096;
    }
  }
  int held[NOFILE],n=0;long error;
  while((error=SYS(socket,2,2,0,0,0,0))>=0){CHECK(n<NOFILE);held[n++]=error;}
  CHECK(error==-12);
  CHECK(SYS(sendto,client,data,sizeof(data),0,&dest,sizeof(dest))==-12);
  CHECK(SYS(recvfrom,server,receive,1,0,0,0)==-11);
  CHECK(SYS(brk,reserve,0,0,0,0,0)==reserve);
  while(count){count--;CHECK(SYS(munmap,maps[count],sizes[count],0,0,0,0)==0);}
  while(n)close_fd(held[--n]);
  CHECK(SYS(sendto,client,data,sizeof(data),0,&dest,sizeof(dest))==sizeof(data));
  CHECK(SYS(recvfrom,server,receive,sizeof(receive),0,0,0)==sizeof(receive));
  close_fd(client);close_fd(server);
  print("linux_socktest: real memory exhaustion and recovery PASS\n");
}

void __attribute__((noreturn))
socktest_main(word *stack)
{
  char **argv=(void *)(stack+1);
  if(stack[0]==5 && same(argv[1],"after-exec")){
    struct stat64 st;CHECK(SYS(fstat,parse(argv[2]),&st,0,0,0,0)==-9);
    CHECK(SYS(fstat,parse(argv[3]),&st,0,0,0,0)==0 && st.ino==parse(argv[4]));
    word pgid=0,sid=0,own=SYS(getpid,0,0,0,0,0,0);session_ids(&pgid,&sid);CHECK(pgid==own && sid==own);
    CHECK(SYS(setsid,0,0,0,0,0,0)==-1);exit_test(0);
  }
  if(stack[0]==2 && same(argv[1],"oom")){memory_pressure();exit_test(0);}
  CHECK(stack[0]==1);
  for (word i = 0; i < sizeof(data); i++) data[i] = (char)(i * 13 + i / 63);
  ownership_and_session();
  descriptor_limits();
  accept_errors();
  signal_interrupts();
  datagrams();
  udp_reuse();
  streams();
  blocking_stream();
  reconnect_streams();
  print("linux_socktest: PASS datagrams, reuse, timeout, backlog, fd readiness, IO, half-close, rebind\n");
  exit_test(0);
}
