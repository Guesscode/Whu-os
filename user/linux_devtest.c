// Real null/zero/console/RTC device ABI, without libc or interactive input.
#include "syscall_arch.h"
#include "kernel/linux_device.h"

typedef unsigned long word;
#define CWD (-100)
#define NONBLOCK 0x800
#define CANARY 0x12345678abcdef09UL

#if defined(__loongarch__)
__asm__(".text\n.global _start\n_start:\n move $a0,$sp\n b device_entry\n");
#else
__asm__(".text\n.global _start\n_start:\n .option push\n .option norelax\n"
        " lla gp,__global_pointer$\n .option pop\n mv a0,sp\n tail device_entry\n");
#endif

struct timespec64 { long sec,nsec; };
struct rtc_time { int sec,min,hour,mday,mon,year,wday,yday,isdst; };
struct stat64 {
  word dev,ino;uint mode,nlink,uid,gid;word rdev,pad1;
  long size;int blksize,pad2;
  long blocks,atime,atime_ns,mtime,mtime_ns,ctime,ctime_ns;
  uint unused[2];
};
struct pollfd64 { int fd;short events,revents; };
_Static_assert(sizeof(struct rtc_time)==36 && sizeof(struct stat64)==128,
               "Linux RTC and stat wire layouts");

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
static void print(const char *s)
{ word n=0;while(s[n])n++;call(64,1,(word)s,n,0,0,0); }
static void __attribute__((noreturn)) quit(int status)
{ call(94,status,0,0,0,0,0);for(;;){} }
static void check(int ok,int line)
{
  if(ok)return;
  char reverse[24],number[24];int n=0,i=0;
  do {reverse[n++]='0'+line%10;line/=10;}while(line);
  while(n)number[i++]=reverse[--n];
  number[i]=0;print("linux_devtest: FAIL line=");print(number);print("\n");quit(1);
}
#define CHECK(x) check(!!(x),__LINE__)
static long open_raw(const char *path,int flags)
{ return call(56,CWD,(word)path,flags,0,0,0); }
static long open_device(const char *path,int flags)
{ long fd=open_raw(path,flags);CHECK(fd>=0);return fd; }
static void close_device(long fd) { CHECK(call(57,fd,0,0,0,0,0)==0); }
static void device_number(long fd,word rdev)
{
  struct stat64 st;CHECK(call(80,fd,(word)&st,0,0,0,0)==0);
  CHECK((st.mode&0170000)==0020000 && st.rdev==rdev);
}
static long ioctl(long fd,word request,word address)
{ return call(29,fd,request,address,0,0,0); }
static void clock_now(struct timespec64 *t)
{ CHECK(call(113,0,(word)t,0,0,0,0)==0); }
static int leap(int year) { return year%4==0 && (year%100!=0 || year%400==0); }

static long rtc_seconds(const struct rtc_time *t)
{
  static const int month_start[]={0,31,59,90,120,151,181,212,243,273,304,334};
  static const int month_days[]={31,28,31,30,31,30,31,31,30,31,30,31};
  int year=t->year+1900;
  CHECK(year>=1970 && year<=2554 && t->mon>=0 && t->mon<12 &&
        t->mday>=1 && t->mday<=month_days[t->mon]+(t->mon==1 && leap(year)) &&
        t->hour>=0 && t->hour<24 && t->min>=0 && t->min<60 &&
        t->sec>=0 && t->sec<60 && t->isdst==0);
  // Count leap years algebraically, independently of the kernel's year loop.
  long last=year-1;
  long days=(year-1970L)*365+(last/4-last/100+last/400)-(1969/4-1969/100+1969/400);
  int yday=month_start[t->mon]+(t->mon>1 && leap(year))+t->mday-1;
  days+=yday;CHECK(t->yday==yday && t->wday==(days+4)%7);
  return ((days*24+t->hour)*60+t->min)*60+t->sec;
}

static void random_tests(void)
{
  long fd=open_device("/dev/urandom",NONBLOCK);device_number(fd,(1U<<8)|9);
  CHECK(open_raw("/dev/urandom",1)==-13 && open_raw("/dev/urandom",2)==-13);
  unsigned char bytes[520];for(int i=0;i<520;i++)bytes[i]=0xa5;
  CHECK(call(63,fd,(word)bytes,512,0,0,0)==256 && bytes[256]==0xa5);
  unsigned char second[32];CHECK(call(63,fd,(word)second,sizeof(second),0,0,0)==32);
  int different=0;for(int i=0;i<32;i++)different|=bytes[i]!=second[i];CHECK(different);
  struct{word base,len;}v[2]={{(word)bytes,16},{(word)(bytes+16),16}};
  CHECK(call(65,fd,(word)v,2,0,0,0)==32);
  CHECK(call(64,fd,(word)bytes,1,0,0,0)==-9);
  CHECK(call(63,fd,1,1,0,0,0)==-14 && call(63,fd,~0UL,0,0,0,0)==0);
  word a=call(222,0,8192,3,0x22,-1,0);CHECK(a<(word)-4095);
  CHECK(call(215,a+4096,4096,0,0,0,0)==0);
  CHECK(call(63,fd,a+4096-17,34,0,0,0)==17);
  CHECK(call(215,a,4096,0,0,0,0)==0);
  struct pollfd64 poll={(int)fd,5,0};struct timespec64 zero={0,0};
  CHECK(call(73,(word)&poll,1,(word)&zero,0,0,0)==1 && poll.revents==1);
  close_device(fd);
  print("linux_devtest: random device bounds/vector/fault PASS\n");
}

static void null_tests(void)
{
  long fd=open_device("/dev/null",2|NONBLOCK);device_number(fd,(1U<<8)|3);
  char data[16];for(int i=0;i<16;i++)data[i]='!';
  CHECK(call(63,fd,(word)data,sizeof(data),0,0,0)==0);
  for(int i=0;i<16;i++)CHECK(data[i]=='!');
  CHECK(call(63,fd,0x1234,16,0,0,0)==0);
  CHECK(call(64,fd,(word)"discard",7,0,0,0)==7);
  CHECK(call(64,fd,0x1234,16,0,0,0)==16); // Discard does not read an unmapped buffer.
  CHECK(call(63,fd,~0UL,0,0,0,0)==0 && call(64,fd,~0UL,0,0,0,0)==0);
  CHECK(call(25,fd,4,NONBLOCK,0,0,0)==0 && (call(25,fd,3,0,0,0,0)&NONBLOCK));
  struct pollfd64 p={(int)fd,5,0};struct timespec64 zero={0,0};
  CHECK(call(73,(word)&p,1,(word)&zero,0,0,0)==1 && p.revents==5);
  CHECK(ioctl(fd,LINUX_RTC_RD_TIME,~0UL)==-25 && ioctl(fd,0,~0UL)==-25);
  close_device(fd);
  fd=open_device("/dev/null",0);CHECK(call(64,fd,(word)data,1,0,0,0)==-9);close_device(fd);
  fd=open_device("/dev/null",1);CHECK(call(63,fd,(word)data,1,0,0,0)==-9);close_device(fd);
}

static void zero_tests(void)
{
  long fd=open_device("/dev/zero",2|NONBLOCK);device_number(fd,LINUX_DEVICE_ZERO<<8);
  unsigned char bytes[33];for(unsigned i=0;i<sizeof(bytes);i++)bytes[i]=0xa5;
  CHECK(call(63,fd,(word)bytes,sizeof(bytes),0,0,0)==sizeof(bytes));
  for(unsigned i=0;i<sizeof(bytes);i++)CHECK(bytes[i]==0);
  CHECK(call(63,fd,1,16,0,0,0)==-14);
  CHECK(call(63,fd,~0UL,0,0,0,0)==0);
  CHECK(call(64,fd,1,16,0,0,0)==16); // A discard write never reads its source.
  word map=call(222,0,8192,3,0x22,-1,0);CHECK(map<(word)-4095);
  CHECK(call(215,map+4096,4096,0,0,0,0)==0);
  unsigned char *edge=(void *)(map+4096-17);
  for(int i=0;i<17;i++)edge[i]=0xa5;
  CHECK(call(63,fd,(word)edge,34,0,0,0)==17);
  for(int i=0;i<17;i++)CHECK(edge[i]==0);
  CHECK(call(226,map,4096,1,0,0,0)==0);
  CHECK(call(63,fd,map,1,0,0,0)==-14);
  CHECK(call(226,map,4096,0,0,0,0)==0);
  CHECK(call(63,fd,map,1,0,0,0)==-14);
  CHECK(call(215,map,4096,0,0,0,0)==0);
  struct pollfd64 p={(int)fd,5,0};struct timespec64 zero={0,0};
  CHECK(call(73,(word)&p,1,(word)&zero,0,0,0)==1 && p.revents==5);
  CHECK(ioctl(fd,LINUX_RTC_RD_TIME,~0UL)==-25);
  close_device(fd);
  fd=open_device("/dev/zero",0);CHECK(call(64,fd,0,1,0,0,0)==-9);close_device(fd);
  fd=open_device("/dev/zero",1);CHECK(call(63,fd,0,1,0,0,0)==-9);close_device(fd);
}

static void tty_tests(void)
{
  long fd=open_device("/dev/tty",2);device_number(fd,1<<8);
  CHECK(ioctl(fd,0x5401,~0UL)==-25 && ioctl(fd,0x5413,~0UL)==-25);
  CHECK(ioctl(fd,LINUX_RTC_RD_TIME,~0UL)==-25);
  long old=call(25,fd,3,0,0,0,0);CHECK(old>=0);
  CHECK(call(25,fd,4,NONBLOCK,0,0,0)==-95 && call(25,fd,3,0,0,0,0)==old);
  close_device(fd);CHECK(open_raw("/dev/tty",NONBLOCK)==-95);
}

static void rtc_tests(void)
{
  long fd=open_device("/dev/rtc",0);device_number(fd,LINUX_DEVICE_RTC<<8);
  long other=open_device("/dev/rtc0",0);device_number(other,LINUX_DEVICE_RTC<<8);close_device(other);
  CHECK(open_raw("/dev/rtc",1)==-13 && open_raw("/dev/rtc",2)==-13);
  CHECK(open_raw("/dev/rtc",NONBLOCK)==-95);
  struct {word before;struct rtc_time value;uint after;} guarded;
  guarded.before=CANARY;guarded.after=0x89abcdefU;
  for(int extended=0;extended<2;extended++) {
    struct timespec64 before,after;clock_now(&before);
    word command=extended?(word)(long)(int)LINUX_RTC_RD_TIME:LINUX_RTC_RD_TIME;
    CHECK(ioctl(fd,command,(word)&guarded.value)==0);clock_now(&after);
    CHECK(guarded.before==CANARY && guarded.after==0x89abcdefU);
    long seconds=rtc_seconds(&guarded.value);
    CHECK(seconds>=before.sec && seconds<=after.sec);
  }
  CHECK(ioctl(fd,LINUX_RTC_RD_TIME,~0UL)==-14);
  CHECK(ioctl(fd,0x4024700aUL,~0UL)==-25); // RTC_SET_TIME is not implemented.
  CHECK(ioctl(fd,0x5401,~0UL)==-25);
  word data=CANARY;CHECK(call(63,fd,(word)&data,sizeof(data),0,0,0)==-95 && data==CANARY);
  CHECK(call(64,fd,(word)&data,sizeof(data),0,0,0)==-9);
  struct pollfd64 p={(int)fd,1,0};struct timespec64 zero={0,0};
  CHECK(call(73,(word)&p,1,(word)&zero,0,0,0)==0 && p.revents==0);
  close_device(fd);CHECK(ioctl(fd,LINUX_RTC_RD_TIME,(word)&guarded.value)==-9);
}

void __attribute__((noreturn)) device_entry(word *stack)
{
  CHECK(stack[0]==1);random_tests();null_tests();zero_tests();tty_tests();rtc_tests();
  CHECK(ioctl(-1,LINUX_RTC_RD_TIME,~0UL)==-9);
  print("linux_devtest: PASS null zero tty rtc\n");quit(0);
}
