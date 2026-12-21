// Exercise the Linux ABI directly on both architectures with no libc aliases.
#include "syscall_arch.h"
#include "kernel/syscall.h"
#include "kernel/param.h"

typedef unsigned long word;

// The compiler may lower aggregate initialization to memset in this freestanding ELF.
void *
memset(void *pointer, int value, word length)
{
  volatile unsigned char *out = pointer;
  while (length--)
    *out++ = (unsigned char)value;
  return pointer;
}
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

static void
clock_remap(void)
{
  struct time64 *t = (void *)SYS(mmap,0,4096,3,0x21,-1,0);
  CHECK((word)t < (word)-4095);
  long child = SYS(clone,17,0,0,0,0,0);
  CHECK(child >= 0);
  if (!child) {
    for (int i = 0; i < 3; i++) CHECK(SYS(clock_gettime,1,t,0,0,0,0) == 0);
    *t = (struct time64){-31,-47};
    CHECK(SYS(munmap,t,4096,0,0,0,0) == 0);
    // The parent keeps the old physical page. Remap the same user address
    // to a different page, including the fast call after the first fault.
    CHECK(SYS(mmap,t,4096,3,0x100022,-1,0) == (long)t);
    for (int i = 0; i < 3; i++) {
      *t = (struct time64){-1,-1};
      CHECK(SYS(clock_gettime,1,t,0,0,0,0) == 0);
      CHECK(t->sec >= 0 && t->subsecond >= 0 && t->subsecond < 1000000000);
    }
    exit_test(0);
  }
  int status = -1;
  CHECK(SYS(wait4,child,&status,0,0,0,0) == child && status == 0);
  CHECK(t->sec == -31 && t->subsecond == -47);
  CHECK(SYS(munmap,t,4096,0,0,0,0) == 0);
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

// A queued datagram must retain each byte across permission changes, kernel
// writes, fork, and unmap of the socket buffers.
static void
datagram_snapshots(int tx, int rx)
{
  enum { page = 4096, length = 4 * page };
  unsigned char *src = (void *)SYS(mmap, 0,length,3,0x22,-1,0);
  unsigned char *dst = (void *)SYS(mmap, 0,length,3,0x22,-1,0);
  CHECK((word)src < (word)-4095 && (word)dst < (word)-4095);
  for (int i = 0; i < length; i++) src[i] = i % 239;
  CHECK(SYS(write,tx,src,length,0,0,0) == length);
  CHECK(SYS(write,tx,src,length,0,0,0) == length);
  CHECK(SYS(mprotect,src+page,page,0,0,0,0) == 0);
  CHECK(SYS(mprotect,src+page,page,3,0,0,0) == 0);
  src[page+7] ^= 1;
  int optlen = sizeof(int);
  CHECK(SYS(getsockopt,tx,1,8,src+2*page,&optlen,0) == 0 && optlen == sizeof(int));
  src[length - 1] ^= 2;
  CHECK(SYS(read,rx,dst,length,0,0,0) == length);
  for (int i = 0; i < length; i++) CHECK(dst[i] == i % 239);

  long child = SYS(clone,17,0,0,0,0,0);
  CHECK(child >= 0);
  if (!child) {
    dst[page] ^= 4;
    src[3*page] ^= 8;
    exit_test(0);
  }
  int status = -1;
  CHECK(SYS(wait4,child,&status,0,0,0,0) == child && status == 0);
  CHECK(dst[page] == page % 239 && src[3*page] == (3*page) % 239);
  CHECK(SYS(mprotect,dst + page,3*page,1,0,0,0) == 0);
  CHECK(SYS(mprotect,dst + page,3*page,3,0,0,0) == 0);
  dst[3*page] ^= 16;
  CHECK(src[3*page] == (3*page) % 239);

  CHECK(SYS(munmap,src,length,0,0,0,0) == 0);
  CHECK(SYS(recvfrom,rx,dst,length,2,0,0) == length);
  dst[2*page] ^= 32;
  CHECK(SYS(read,rx,dst,length,0,0,0) == length);
  for (int i = 0; i < length; i++) CHECK(dst[i] == i % 239);
  CHECK(SYS(munmap,dst,length,0,0,0,0) == 0);
}

static void
queued_tails(int tx, int rx)
{
  enum { page = 4096, bytes = 3*page };
  unsigned char *src = (void *)SYS(mmap,0,bytes,3,0x22,-1,0);
  unsigned char *dst = (void *)SYS(mmap,0,bytes,3,0x22,-1,0);
  CHECK((word)src < (word)-4095 && (word)dst < (word)-4095);
  for (int i = 0; i < bytes; i++) src[i] = i % 211;
  for (int tag = 0; tag < 3; tag++) {
    src[0] = tag;
    CHECK(SYS(write,tx,src,bytes,0,0,0) == bytes);
  }
  // Consume the first header while later messages still need its tail.
  CHECK(SYS(read,rx,dst,bytes,0,0,0) == bytes && dst[0] == 0);
  dst[page+13] ^= 0x80;
  for (int tag = 3; tag < 6; tag++) {
    src[0] = tag;
    if (tag == 4) src[page+7] ^= 0x40;
    CHECK(SYS(write,tx,src,bytes,0,0,0) == bytes);
  }
  CHECK(SYS(munmap,src,bytes,0,0,0,0) == 0);
  for (int tag = 1; tag < 6; tag++) {
    CHECK(SYS(recvfrom,rx,dst,bytes,2,0,0) == bytes && dst[0] == tag);
    dst[2*page+3] ^= 1;
    CHECK(SYS(read,rx,dst,bytes,0,0,0) == bytes && dst[0] == tag);
    for (int i = 1; i < bytes; i++) {
      unsigned char want = i % 211;
      if (tag >= 4 && i == page+7) want ^= 0x40;
      CHECK(dst[i] == want);
    }
  }
  CHECK(SYS(munmap,dst,bytes,0,0,0,0) == 0);
}

// A fault after the prefix must leave the queue intact, including when the
// preceding packet made the aligned tail eligible for sharing.
static void
datagram_tail_faults(int tx, int rx)
{
  enum { page = 4096, bytes = 2 * page };
  unsigned char *src = (void *)SYS(mmap,0,bytes,3,0x22,-1,0);
  unsigned char *dst = (void *)SYS(mmap,0,bytes,3,0x22,-1,0);
  CHECK((word)src < (word)-4095 && (word)dst < (word)-4095);
  for (int i = 0; i < bytes; i++) src[i] = i % 251;
  for (int tag = 1; tag <= 3; tag++) {
    src[0] = tag;
    CHECK(SYS(write,tx,src,bytes,0,0,0) == bytes);
  }
  CHECK(SYS(mprotect,src+page,page,0,0,0,0) == 0);
  CHECK(SYS(write,tx,src,bytes,0,0,0) == -14);
  CHECK(SYS(read,rx,dst,bytes,0,0,0) == bytes && dst[0] == 1);
  CHECK(SYS(mprotect,dst+page,page,0,0,0,0) == 0);
  CHECK(SYS(read,rx,dst,bytes,0,0,0) == -14);
  CHECK(SYS(mprotect,dst+page,page,3,0,0,0) == 0);
  for (int tag = 2; tag <= 3; tag++) {
    CHECK(SYS(read,rx,dst,bytes,0,0,0) == bytes && dst[0] == tag);
    for (int i = 1; i < bytes; i++) CHECK(dst[i] == i % 251);
  }
  CHECK(poll_mask(rx,1) == 0);
  CHECK(SYS(munmap,src,bytes,0,0,0,0) == 0);
  CHECK(SYS(munmap,dst,bytes,0,0,0,0) == 0);
}

static void
datagram_table_boundary(int tx, int rx)
{
  enum { page = 4096, table = 512 * page, length = 4 * page };
  // Reserve two leaf-table boundaries and replace only the test buffers.
  word arena = SYS(mmap,0,3*table,0,0x22,-1,0);
  CHECK(arena < (word)-4095);
  word boundary = (arena + table + 2*page - 1) & ~(word)(table - 1);
  unsigned char *src = (void *)(boundary - page);
  unsigned char *dst = (void *)(boundary + table - 2*page);
  CHECK(SYS(mmap,src,length,3,0x32,-1,0) == (long)src);
  CHECK(SYS(mmap,dst,length,3,0x32,-1,0) == (long)dst);
  for (int i = 0; i < length; i++) src[i] = i % 251;
  CHECK(SYS(write,tx,src,length,0,0,0) == length);
  for (int i = 0; i < length; i += page) src[i] ^= 1;
  CHECK(SYS(mprotect,dst+2*page,page,0,0,0,0) == 0);
  CHECK(SYS(read,rx,dst,length,0,0,0) == -14);
  CHECK(SYS(mprotect,dst+2*page,page,3,0,0,0) == 0);
  CHECK(SYS(read,rx,dst,length,0,0,0) == length);
  for (int i = 0; i < length; i++) CHECK(dst[i] == i % 251);
  CHECK(SYS(munmap,arena,3*table,0,0,0,0) == 0);
}

static void
socket_option_pages(int fd)
{
  enum { page = 4096 };
  unsigned char *buf = (void *)SYS(mmap,0,2*page,3,0x22,-1,0);
  CHECK((word)buf < (word)-4095);
  int len = sizeof(int);
  for (int i = 0; i < 2; i++) {
    unsigned char *p = buf + (i ? page - 2 : 3);
    p[0] = 1;
    CHECK(SYS(setsockopt,fd,1,2,p,4,0) == 0);
    p[0] = 0;
    CHECK(SYS(getsockopt,fd,1,2,p,&len,0) == 0);
    CHECK(len == 4 && p[0] == 1 && !p[1] && !p[2] && !p[3]);
  }
  CHECK(SYS(mprotect,buf+page,page,1,0,0,0) == 0);
  CHECK(SYS(setsockopt,fd,1,2,buf+page,4,0) == 0);
  CHECK(SYS(getsockopt,fd,1,2,buf+page,&len,0) == -14);
  CHECK(SYS(mprotect,buf+page,page,0,0,0,0) == 0);
  CHECK(SYS(setsockopt,fd,1,2,buf+page-2,4,0) == -14);
  CHECK(SYS(getsockopt,fd,1,2,buf+page-2,&len,0) == -14);
  CHECK(SYS(munmap,buf,2*page,0,0,0,0) == 0);
  CHECK(SYS(setsockopt,fd,1,2,buf,4,0) == -14);
  CHECK(SYS(getsockopt,fd,1,2,buf,&len,0) == -14);
}

static void
datagrams(void)
{
  int server = SYS(socket,2,2,17,0,0,0);
  int client = SYS(socket,2,2 | 0x800,0,0,0,0);
  CHECK(server >= 0 && client >= 0);
  CHECK(SYS(accept,server,0,0,0,0,0) == -95);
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
  // Alternate addressed and connected sends. The second datagram must
  // queue behind the first, including when a peek leaves the head intact.
  for (int pass = 0; pass < 2; pass++) {
    CHECK(SYS(sendto,client,data,64,0,&destination,sizeof(destination)) == 64);
    CHECK(SYS(sendto,client,data+64,64,0,0,0) == 64);
    CHECK(SYS(recvfrom,server,receive,64,2,0,0) == 64);
    CHECK(SYS(recvfrom,server,receive,64,0,0,0) == 64);
    CHECK(SYS(recvfrom,server,receive+64,64,0,0,0) == 64);
    for (int j = 0; j < 128; j++) CHECK(receive[j] == data[j]);
    CHECK(poll_mask(server,1) == 0);
  }
  datagram_snapshots(client, server);
  datagram_table_boundary(client, server);
  queued_tails(client, server);
  datagram_tail_faults(client, server);
  socket_option_pages(client);
  CHECK(SYS(write,client,data,0,0,0,0) == 0 && poll_mask(server,1) == 1);
  CHECK(SYS(recvfrom,server,receive,1,0,0,0) == 0 && poll_mask(server,1) == 0);
  CHECK(SYS(recvfrom,client,receive,1,0,0,0) == -11);

  char *mapped = (void *)SYS(mmap,0,12288,3,0x22,-1,0);
  CHECK((word)mapped < (word)-4095);
  mapped[8192] = 77;
  for (int pass = 0; pass < 2; pass++) {
    for (int i = 0; i < 8192; i++) data[i] = (i / 4096 + i + pass) % 103;
    CHECK(SYS(write,client,data,8192,0,0,0) == 8192);
    CHECK(SYS(recvfrom,server,mapped,8192,2,0,0) == 8192);
    mapped[4096] ^= 1;
    CHECK(SYS(read,server,mapped,8192,0,0,0) == 8192);
    for (int i = 0; i < 8192; i++) CHECK(mapped[i] == data[i]);
    CHECK(mapped[8192] == 77);
  }
  // A bad second source page must discard the copied prefix as well.
  CHECK(SYS(mprotect,mapped + 4096,4096,0,0,0,0) == 0);
  CHECK(SYS(write,client,mapped,8192,0,0,0) == -14);
  CHECK(SYS(recvfrom,server,receive,1,0x40,0,0) == -11);
  CHECK(SYS(mprotect,mapped + 4096,4096,3,0,0,0) == 0);
  CHECK(SYS(write,client,mapped,4097,0,0,0) == 4097);
  CHECK(SYS(read,server,receive,4097,0,0,0) == 4097);
  for (int i = 0; i < 4097; i++) CHECK(receive[i] == mapped[i]);
  CHECK(SYS(munmap,mapped,12288,0,0,0,0) == 0);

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
datagrams_split_ownership(void)
{
  int first = SYS(socket,2,2 | 0x800,0,0,0,0);
  int second = SYS(socket,2,2 | 0x800,0,0,0,0);
  int sender = SYS(socket,2,2,0,0,0,0);
  CHECK(first >= 0 && second >= 0 && sender >= 0);
  struct sockaddr_in first_address = bound_address(first);
  struct sockaddr_in second_address = bound_address(second);
  CHECK(SYS(sendto,sender,data,1500,0,&first_address,sizeof(first_address)) == 1500);
  CHECK(SYS(sendto,sender,data + 2676,1500,0,&second_address,sizeof(second_address)) == 1500);
  close_fd(first);
  CHECK(poll_mask(second,1) == 1);
  CHECK(SYS(recvfrom,second,1UL << 63,1500,2,0,0) == -14);
  CHECK(SYS(recvfrom,second,receive,1500,2,0,0) == 1500);
  for (int i = 0; i < 1500; i++) CHECK(receive[i] == data[i + 2676]);
  CHECK(SYS(recvfrom,second,receive,1500,0,0,0) == 1500);
  CHECK(SYS(recvfrom,second,receive,1500,0,0,0) == -11);
  close_fd(second);
  close_fd(sender);
}

static void
unix_datagram_pair(void)
{
  int fds[2];
  CHECK(SYS(socketpair,1,2 | 0x800 | 0x80000,0,fds,0,0) == 0);
  CHECK(SYS(fcntl,fds[0],1,0,0,0,0) == 1);
  CHECK(SYS(fcntl,fds[1],3,0,0,0,0) & 0x800);
  CHECK(SYS(accept,fds[0],0,0,0,0,0) == -95);
  CHECK(SYS(recvfrom,fds[1],receive,1,0,0,0) == -11);
  CHECK(SYS(write,fds[0],data,sizeof(data),0,0,0) == sizeof(data));
  CHECK(SYS(write,fds[0],data,0,0,0,0) == 0);
  struct sockaddr_in address;
  int address_len = sizeof(address);
  CHECK(SYS(recvfrom,fds[1],receive,23,2 | 0x20,&address,&address_len) == sizeof(data));
  CHECK(address_len == 0);
  for (word i = 0; i < 23; i++) CHECK(data[i] == receive[i]);
  CHECK(SYS(recvfrom,fds[1],1UL << 63,23,0,0,0) == -14);
  CHECK(SYS(recvfrom,fds[1],receive,sizeof(receive),0,0,0) == sizeof(data));
  for (word i = 0; i < sizeof(data); i++) CHECK(data[i] == receive[i]);
  CHECK(SYS(recvfrom,fds[1],receive,23,0,0,0) == 0);
  CHECK(poll_mask(fds[1],1) == 0);

  for (int i = 0; i < 32; i++) CHECK(SYS(write,fds[0],data + i,1,0,0,0) == 1);
  CHECK(SYS(write,fds[0],data,1,0,0,0) == -11);
  CHECK(poll_mask(fds[0],4) == 0);
  CHECK(SYS(read,fds[1],receive,1,0,0,0) == 1 && receive[0] == data[0]);
  CHECK(poll_mask(fds[0],4) == 4);
  CHECK(SYS(write,fds[0],data + 32,1,0,0,0) == 1);
  CHECK(SYS(shutdown,fds[1],0,0,0,0,0) == 0);
  CHECK(SYS(sendto,fds[0],data,1,0x4000,0,0) == -32);
  for (int i = 1; i <= 32; i++) {
    CHECK(SYS(read,fds[1],receive,1,0,0,0) == 1 && receive[0] == data[i]);
  }
  CHECK(SYS(recvfrom,fds[1],receive,1,0,0,0) == -11);
  close_fd(fds[1]);
  CHECK(SYS(sendto,fds[0],data,1,0x4000,0,0) == -111);
  CHECK(SYS(recvfrom,fds[0],receive,1,0,0,0) == -11);
  close_fd(fds[0]);
}

static void
blocking_unix_datagram(void)
{
  int fds[2], report[2];
  CHECK(SYS(socketpair,1,2,0,fds,0,0) == 0);
  CHECK(SYS(pipe2,report,0,0,0,0,0) == 0);
  for (int i = 0; i < 32; i++) CHECK(SYS(write,fds[0],data + i,1,0,0,0) == 1);
  long child = SYS(clone,17,0,0,0,0,0);
  CHECK(child >= 0);
  if (!child) {
    close_fd(fds[1]);
    close_fd(report[0]);
    CHECK(SYS(write,report[1],"s",1,0,0,0) == 1);
    CHECK(SYS(write,fds[0],data + 32,1,0,0,0) == 1);
    CHECK(SYS(write,report[1],"d",1,0,0,0) == 1);
    close_fd(report[1]);
    close_fd(fds[0]);
    exit_test(0);
  }
  close_fd(report[1]);
  CHECK(SYS(read,report[0],receive,1,0,0,0) == 1 && receive[0] == 's');
  CHECK(poll_mask(report[0],1) == 0);
  CHECK(SYS(read,fds[1],receive,1,0,0,0) == 1 && receive[0] == data[0]);
  CHECK(SYS(read,report[0],receive,1,0,0,0) == 1 && receive[0] == 'd');
  for (int i = 1; i <= 32; i++) {
    CHECK(SYS(read,fds[1],receive,1,0,0,0) == 1 && receive[0] == data[i]);
  }
  int status = -1;
  CHECK(SYS(wait4,child,&status,0,0,0,0) == child && status == 0);
  close_fd(report[0]);
  close_fd(fds[0]);
  close_fd(fds[1]);
}

static void
set_int(int fd, int option, int value)
{
  CHECK(SYS(setsockopt,fd,1,option,&value,sizeof(value),0) == 0);
}

static int
get_int(int fd, int option)
{
  int value = -1, length = sizeof(value);
  CHECK(SYS(getsockopt,fd,1,option,&value,&length,0) == 0);
  CHECK(length == sizeof(value));
  return value;
}

static void
socket_options(void)
{
  int listener = SYS(socket,2,1,0,0,0,0);
  int client = SYS(socket,2,1,0,0,0,0);
  CHECK(listener >= 0 && client >= 0);
  CHECK(get_int(listener,10) == 0 && get_int(client,10) == 0);
  set_int(listener,10,7);
  CHECK(get_int(listener,10) == 1 && get_int(client,10) == 0);
  struct sockaddr_in addr = bound_address(listener);
  CHECK(SYS(listen,listener,1,0,0,0,0) == 0);
  CHECK(SYS(connect,client,&addr,sizeof(addr),0,0,0) == 0);
  int accepted = SYS(accept,listener,0,0,0,0,0);
  CHECK(accepted >= 0 && get_int(accepted,10) == 1);
  set_int(accepted,10,0);
  CHECK(get_int(accepted,10) == 0 && get_int(listener,10) == 1);
  close_fd(accepted);
  close_fd(client);
  close_fd(listener);
  print("linux_socktest: socket options PASS\n");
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
  // Linux snapshots every input set before writing read/write/except in
  // that order. The same ready socket contributes to two sets.
  word alias[2] = {mask, 0};
  CHECK(SYS(pselect6,65,alias,alias,alias,&zero,0) == 2);
  CHECK(alias[0] == 0 && alias[1] == 0);
  int high = SYS(fcntl,fd,0,64,0,0,0);
  CHECK(high == 64);
  word two_words[2] = {mask, 3};
  CHECK(SYS(pselect6,65,two_words,0,0,&zero,0) == 2);
  CHECK(two_words[0] == mask && two_words[1] == 1);
  close_fd(high);
  alias[0] = mask;
  CHECK(SYS(pselect6,fd+1,alias,alias,alias,&zero,0) == 2 && alias[0] == 0);
  word bad = 1UL << 63;
  CHECK(SYS(pselect6,64,&bad,0,0,&zero,0) == -9 && bad == (1UL << 63));
  reads = mask;
  except = mask;
  CHECK(SYS(pselect6,64,&reads,&bad,&except,&zero,0) == -9);
  CHECK(reads == mask && bad == (1UL << 63) && except == mask);

  enum { page = 4096 };
  char *mem = (void *)SYS(mmap,0,2*page,3,0x22,-1,0);
  CHECK((word)mem < (word)-4095);
  // Raw pselect writes back a nonzero timeout. A read-only timeout leaves
  // the socket result intact, while a read-only output set reports EFAULT.
  struct time64 *timeout = (void *)mem;
  *timeout = (struct time64){10,0};
  writes = mask;
  CHECK(SYS(pselect6,fd+1,0,&writes,0,timeout,0) == 1 && writes == mask);
  CHECK(timeout->sec >= 0 && timeout->sec <= 10 &&
        timeout->subsecond >= 0 && timeout->subsecond < 1000000000);
  *timeout = (struct time64){10,0};
  word *ro = (void *)(mem + 32);
  // All bytes are in the timeout's writable page, but the mask is unaligned.
  char *odd = mem + 25;
  for (word j = 0; j < sizeof(mask); j++) odd[j] = ((char *)&mask)[j];
  reads = mask;
  CHECK(SYS(pselect6,fd+1,&reads,0,odd,timeout,0) == 1 && reads == mask);
  for (word j = 0; j < sizeof(mask); j++) CHECK(odd[j] == 0);
  *timeout = (struct time64){10,0};
  *ro = mask;
  CHECK(SYS(mprotect,mem,page,1,0,0,0) == 0);
  CHECK(SYS(pselect6,fd+1,0,&writes,0,timeout,0) == 1);
  CHECK(timeout->sec == 10 && timeout->subsecond == 0);
  reads = mask | (1UL << 63);
  CHECK(SYS(pselect6,fd+1,&reads,ro,0,&zero,0) == -14 && reads == mask && *ro == mask);
  CHECK(SYS(mprotect,mem,page,3,0,0,0) == 0);
  for (word j = 0; j < sizeof(mask); j++) mem[page-3+j] = ((char *)&mask)[j];
  CHECK(SYS(pselect6,fd+1,0,0,mem+page-3,&zero,0) == 0);
  for (word j = 0; j < sizeof(mask); j++) CHECK(mem[page-3+j] == 0);
  long child = SYS(clone,17,0,0,0,0,0);
  CHECK(child >= 0);
  if (!child) {
    CHECK(SYS(pselect6,fd+1,0,0,ro,&zero,0) == 0 && *ro == 0);
    exit_test(0);
  }
  int status = -1;
  CHECK(SYS(wait4,child,&status,0,0,0,0) == child && status == 0 && *ro == mask);
  CHECK(SYS(munmap,mem,2*page,0,0,0,0) == 0);
}

static void
large_stream_window(int sender, int receiver)
{
  enum { WINDOW = 1024 * 1024, CHUNK = 4096 };
  int size, len = sizeof(size);
  CHECK(SYS(getsockopt,sender,1,7,&size,&len,0) == 0 && len == sizeof(size) && size == WINDOW);
  for (int offset = 0; offset < WINDOW; offset += CHUNK)
    CHECK(SYS(write,sender,data,CHUNK,0,0,0) == CHUNK);
  CHECK(SYS(write,sender,data,1,0,0,0) == -11 && poll_mask(sender,4) == 0);
  CHECK(SYS(read,receiver,receive,CHUNK,0,0,0) == CHUNK && poll_mask(sender,4) == 4);
  for (int i = 0; i < CHUNK; i++) CHECK(receive[i] == data[i]);

  CHECK(SYS(write,sender,data + CHUNK,CHUNK,0,0,0) == CHUNK);
  for (int offset = 0; offset < WINDOW; offset += CHUNK) {
    const char *expected = offset == WINDOW - CHUNK ? data + CHUNK : data;
    CHECK(SYS(read,receiver,receive,CHUNK,0,0,0) == CHUNK);
    for (int i = 0; i < CHUNK; i++) CHECK(receive[i] == expected[i]);
  }
  CHECK(poll_mask(receiver,1) == 0);
  print("linux_socktest: TCP default window, full-queue readiness and ring wrap PASS\n");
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
  // A fresh stream queues this multi-page write without waiting for a reader.
  CHECK(SYS(write,second,data,sizeof(data),0,0,0) == sizeof(data));
  CHECK(SYS(read,b,receive,sizeof(receive),0,0,0) == sizeof(receive));
  for (word i = 0; i < sizeof(data); i++) CHECK(data[i] == receive[i]);

  large_stream_window(second, b);

  // Keep exercising short nonblocking writes with an explicit 4 KiB window.
  set_int(first, 7, 2048);
  long queued = SYS(write,first,data,sizeof(data),0,0,0);
  CHECK(queued == 4096);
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
  set_int(client, 7, 2048);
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

static void
blocked_fd_reuse(void)
{
  int old[2], replacement[2], started[2];
  CHECK(SYS(socketpair,1,2,0,old,0,0) == 0);
  CHECK(SYS(socketpair,1,2,0,replacement,0,0) == 0);
  CHECK(SYS(pipe2,started,0,0,0,0,0) == 0);
  long child = SYS(clone,0x400|17,0,0,0,0,0); // CLONE_FILES
  CHECK(child >= 0);
  char byte;
  if (!child) {
    CHECK(SYS(write,started[1],"s",1,0,0,0) == 1);
    CHECK(SYS(read,old[0],&byte,1,0,0,0) == 1 && byte == 'a');
    exit_test(0);
  }
  CHECK(SYS(read,started[0],&byte,1,0,0,0) == 1);
  char path[48] = "/proc/", text[512];
  decimal(path + 6,child);
  int end = 6;
  while (path[end]) end++;
  const char suffix[] = "/stat";
  for (word i = 0; i < sizeof(suffix); i++) path[end+i] = suffix[i];
  int sleeping = 0;
  for (int i = 0; i < 200 && !sleeping; i++) {
    int fd = SYS(openat,-100,path,0,0,0,0);
    CHECK(fd >= 0);
    long n = SYS(read,fd,text,sizeof(text),0,0,0);
    close_fd(fd);
    CHECK(n > 0);
    for (long j = 0; j + 3 < n; j++)
      if (text[j] == ')' && text[j+1] == ' ') sleeping = text[j+2] == 'S';
    if (!sleeping) SYS(sched_yield,0,0,0,0,0,0);
  }
  CHECK(sleeping);
  CHECK(SYS(dup3,replacement[0],old[0],0,0,0,0) == old[0]);
  CHECK(SYS(write,old[1],"a",1,0,0,0) == 1);
  child_ok(child);
  CHECK(SYS(write,replacement[1],"b",1,0,0,0) == 1);
  CHECK(SYS(read,old[0],&byte,1,0,0,0) == 1 && byte == 'b');
  for (int i = 0; i < 2; i++) {
    close_fd(replacement[i]);
    close_fd(old[i]);
    close_fd(started[i]);
  }
}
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

  // The global table can hold more files than one process has descriptors.
  // Children fill their own tables and keep those files until release closes.
  int report[2], release[2];
  CHECK(SYS(pipe2,report,0,0,0,0,0) == 0 && SYS(pipe2,release,0,0,0,0,0) == 0);
  long children[NFILE / (NOFILE / 2) + 1];
  unsigned count = 0;
  do {
    CHECK(count < sizeof(children) / sizeof(children[0]));
    long child = SYS(clone,17,0,0,0,0,0);
    CHECK(child >= 0);
    if (!child) {
      close_fd(report[0]);
      close_fd(release[1]);
      do { error = SYS(socket,2,2,0,0,0,0); } while (error >= 0);
      CHECK(SYS(write,report[1],&error,sizeof(error),0,0,0) == sizeof(error));
      char unused;
      CHECK(SYS(read,release[0],&unused,1,0,0,0) == 0);
      exit_test(0);
    }
    children[count++] = child;
    CHECK(SYS(read,report[0],&error,sizeof(error),0,0,0) == sizeof(error));
  } while (error == -24);
  CHECK(error == -23 && SYS(socket,2,2,0,0,0,0) == -23);
  close_fd(release[1]);
  close_fd(release[0]);
  close_fd(report[1]);
  close_fd(report[0]);
  while (count) child_ok(children[--count]);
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

static void
wait_for_readiness(void)
{
  int listener = SYS(socket,2,1,0,0,0,0);
  int sender = SYS(socket,2,1,0,0,0,0);
  CHECK(listener >= 0 && sender >= 0);
  struct sockaddr_in addr = bound_address(listener);
  CHECK(SYS(listen,listener,1,0,0,0,0) == 0);
  CHECK(SYS(connect,sender,&addr,sizeof(addr),0,0,0) == 0);
  int peer = SYS(accept,listener,0,0,0,0,0);
  CHECK(peer >= 0);
  close_fd(listener);
  set_int(sender, 7, 2048);
  CHECK(SYS(write,sender,data,4096,0,0,0) == 4096);

  long parent = SYS(getpid,0,0,0,0,0,0);
  long child = SYS(clone,17,0,0,0,0,0);
  CHECK(child >= 0);
  if (!child) {
    close_fd(sender);
    wait_sleeping(parent);
    CHECK(SYS(read,peer,receive,4096,0,0,0) == 4096);
    wait_sleeping(parent);
    CHECK(SYS(write,peer,"w",1,0,0,0) == 1);
    close_fd(peer);
    exit_test(0);
  }

  close_fd(peer);
  struct pollfd write_fd = {sender, 4, 0};
  struct time64 timeout = {3, 0};
  CHECK(SYS(ppoll,&write_fd,1,&timeout,0,0,0) == 1 && (write_fd.revents & 4));
  CHECK(sender < 64);
  word read_set = 1UL << sender;
  timeout = (struct time64){3, 0};
  CHECK(SYS(pselect6,sender+1,&read_set,0,0,&timeout,0) == 1 && read_set == (1UL << sender));
  CHECK(SYS(read,sender,receive,1,0,0,0) == 1 && receive[0] == 'w');
  close_fd(sender);
  child_ok(child);
  print("linux_socktest: socket poll and select wakeups PASS\n");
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
        set_int(first, 7, 2048);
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

// Exercise inline storage, contiguous blocks and single-page fallback.
enum { T_PAGE = 4096, T_BLOCK = 4*T_PAGE, T_RING = 1024*1024 };
struct tcp_vec { unsigned char *base; word len; };

static word
tcp_free_pages(void)
{
  struct {
    long uptime;
    word load[3], totalram, freeram, sharedram, bufferram, totalswap, freeswap;
    unsigned short procs, pad;
    unsigned int pad2;
    word totalhigh, freehigh;
    unsigned int mem_unit, tail_pad;
  } info;
  _Static_assert(sizeof(info)==112, "Linux sysinfo");
  CHECK(SYS(sysinfo,&info,0,0,0,0,0)==0 && info.mem_unit==T_PAGE);
  return info.freeram;
}

static void
tcp_pair(int *tx, int *rx)
{
  int listener=SYS(socket,2,1|0x800,6,0,0,0);
  *tx=SYS(socket,2,1|0x800,6,0,0,0);
  CHECK(listener>=0 && *tx>=0);
  struct sockaddr_in addr=bound_address(listener);
  CHECK(SYS(listen,listener,1,0,0,0,0)==0);
  CHECK(SYS(connect,*tx,&addr,sizeof(addr),0,0,0)==0);
  *rx=SYS(accept4,listener,0,0,0x800,0,0);
  CHECK(*rx>=0);
  close_fd(listener);
}

static void
tcp_check(const unsigned char *dst, const unsigned char *src, word bytes)
{
  for(word i=0;i<bytes;i++) CHECK(dst[i]==src[i]);
}

static void
tcp_ring(unsigned char *src, unsigned char *dst)
{
  word available=tcp_free_pages();
  int tx,rx;
  tcp_pair(&tx,&rx);
  int used=T_BLOCK+117;
  int prefix=T_RING-137;
  CHECK(SYS(write,tx,src,prefix,0,0,0)==prefix);
  CHECK(SYS(read,rx,dst,used,0,0,0)==used);
  tcp_check(dst,src,used);
  // 137 bytes at the end of the ring are followed by the released prefix.
  struct tcp_vec vec[]={{src+prefix,131},{0,0},{src+prefix+131,used+37}};
  CHECK(SYS(writev,tx,vec,3,0,0,0)==used+137);
  CHECK(SYS(write,tx,src,1,0,0,0)==-11 && poll_mask(tx,4)==0);
  CHECK(SYS(recvfrom,rx,dst,T_RING,2,0,0)==T_RING);
  tcp_check(dst,src+used,T_RING);
  CHECK(poll_mask(tx,4)==0);
  CHECK(SYS(shutdown,tx,1,0,0,0,0)==0);
  struct tcp_vec out[]={{dst+1,19},{dst+20,T_RING-19}};
  CHECK(SYS(readv,rx,out,2,0,0,0)==T_RING);
  tcp_check(dst+1,src+used,T_RING);
  CHECK(SYS(read,rx,dst,1,0,0,0)==0);
  CHECK(SYS(sendto,tx,src,1,0x4000,0,0)==-32);
  close_fd(tx);close_fd(rx);
  CHECK(tcp_free_pages()==available);
  print("linux_socktest: tcp ring wrap peek and half-close PASS\n");
}

static void
tcp_faults(unsigned char *src, unsigned char *dst)
{
  int tx,rx;
  const int part=T_BLOCK+T_PAGE, span=2*T_BLOCK;
  word available=tcp_free_pages();
  tcp_pair(&tx,&rx);
  // Make the second 16 KiB interval resident first. Test faults with the
  // same storage, without relying on fresh socket allocation failures.
  CHECK(SYS(write,tx,src,span,0,0,0)==span);
  CHECK(SYS(read,rx,dst,span,0,0,0)==span);
  tcp_check(dst,src,span);
  unsigned char *bad=src+3*T_BLOCK;
  CHECK(SYS(mprotect,bad,T_PAGE,0,0,0,0)==0);
  CHECK(SYS(write,tx,bad,17,0,0,0)==-14);
  CHECK(SYS(read,rx,dst,1,0,0,0)==-11);
  // A valid but non-page-sized first vector, then an inaccessible page.
  // The existing ABI commits only complete 4 KiB socket fragments on fault.
  struct tcp_vec vec[]={{src,part+17},{bad,T_BLOCK}};
  CHECK(SYS(writev,tx,vec,2,0,0,0)==part);
  CHECK(SYS(read,rx,dst,span,0,0,0)==part);
  tcp_check(dst,src,part);
  CHECK(SYS(read,rx,dst,1,0,0,0)==-11);
  // First aligned, then unaligned with the fault in the middle of the
  // next fragment. Bytes in that fragment must not advance the ring.
  for(int skew=0;skew<=1;skew++) {
    unsigned char *from=bad-part-(skew?23:0);
    CHECK(SYS(write,tx,from,span,0,0,0)==part);
    CHECK(SYS(read,rx,dst,span,0,0,0)==part);
    tcp_check(dst,from,part);
    CHECK(SYS(read,rx,dst,1,0,0,0)==-11);
  }
  CHECK(SYS(write,tx,src,span,0,0,0)==span);
  CHECK(SYS(read,rx,bad,1,0,0,0)==-14);
  struct tcp_vec out[]={{dst,part+17},{bad,T_BLOCK}};
  CHECK(SYS(readv,rx,out,2,0,0,0)==part);
  tcp_check(dst,src,part);
  CHECK(SYS(read,rx,dst,span,0,0,0)==span-part);
  tcp_check(dst,src+part,span-part);
  CHECK(SYS(mprotect,bad,T_PAGE,3,0,0,0)==0);
  for(int skew=0;skew<=1;skew++) {
    unsigned char *limit=dst+3*T_BLOCK;
    unsigned char *to=limit-part-(skew?23:0);
    CHECK(SYS(write,tx,src,span,0,0,0)==span);
    CHECK(SYS(mprotect,limit,T_PAGE,1,0,0,0)==0);
    CHECK(SYS(read,rx,to,span,0,0,0)==part);
    tcp_check(to,src,part);
    CHECK(SYS(mprotect,limit,T_PAGE,3,0,0,0)==0);
    CHECK(SYS(read,rx,dst,span,0,0,0)==span-part);
    tcp_check(dst,src+part,span-part);
  }
  CHECK(SYS(write,tx,src,span,0,0,0)==span);
  CHECK(SYS(shutdown,rx,0,0,0,0,0)==0);
  CHECK(SYS(sendto,tx,src,1,0x4000,0,0)==-32);
  close_fd(rx);close_fd(tx);
  CHECK(tcp_free_pages()==available);
  print("linux_socktest: tcp vector and scalar EFAULT prefixes PASS\n");
}

static void
tcp_pressure(unsigned char *src,unsigned char *dst)
{
  int tx,rx;
  word before=tcp_free_pages();
  tcp_pair(&tx,&rx);
  CHECK(SYS(write,tx,src,T_BLOCK,0,0,0)==T_BLOCK);
  word held=tcp_free_pages();
  // Ordinary munmap leaves empty intermediate page tables owned by the mm.
  // Use a pressure child and test the global page delta after its final exit.
  long child=SYS(clone,17,0,0,0,0,0);
  CHECK(child>=0);
  if (!child) {
    // A 1 GiB guest can need 32 full 8192-page mappings plus a tail.
    enum { PRESSURE_MAPS = 33 };
    word maps[PRESSURE_MAPS],sizes[PRESSURE_MAPS],nr=0;
    word base=SYS(brk,0,0,0,0,0,0),end=base,left;
    while((left=tcp_free_pages())>512) {
      word pages=left-256;
      if(pages>8192)pages=8192;
      CHECK(nr<PRESSURE_MAPS);
      word address=SYS(mmap,0,pages*T_PAGE,3,0x8022,-1,0);
      CHECK(address<(word)-4095);
      maps[nr]=address;sizes[nr++]=pages*T_PAGE;
    }
    while((left=tcp_free_pages())>2) {
      CHECK(SYS(brk,end+T_PAGE,0,0,0,0,0)==end+T_PAGE);
      end+=T_PAGE;
    }
    CHECK(left==1 || left==2);
    // Fewer than four physical pages exist. The 16 KiB request must still
    // queue the available prefix from independent pages, then fail normally.
    word accepted=left*T_PAGE;
    CHECK(SYS(write,tx,src+T_BLOCK,T_BLOCK,0,0,0)==(long)accepted);
    CHECK(tcp_free_pages()==0);
    CHECK(SYS(write,tx,src,1,0,0,0)==-12);
    CHECK(SYS(brk,base,0,0,0,0,0)==base);
    while(nr){nr--;CHECK(SYS(munmap,maps[nr],sizes[nr],0,0,0,0)==0);}
    exit_test(60+(int)left);
  }
  int status=-1;
  CHECK(SYS(wait4,child,&status,0,0,0,0)==child);
  CHECK(status==(61<<8) || status==(62<<8));
  word left=(status>>8)-60;
  word accepted=left*T_PAGE;
  CHECK(tcp_free_pages()+left==held);
  word suffix=T_BLOCK-accepted;
  CHECK(SYS(write,tx,src+T_BLOCK+accepted,suffix,0,0,0)==(long)suffix);
  CHECK(SYS(read,rx,dst,2*T_BLOCK,0,0,0)==2*T_BLOCK);
  tcp_check(dst,src,2*T_BLOCK);
  close_fd(rx);close_fd(tx);
  CHECK(tcp_free_pages()==before);
  print(left==1 ? "linux_socktest: tcp fallback 1 page PASS\n" :
                  "linux_socktest: tcp fallback 2 pages PASS\n");
}

static void
tcp_promote(unsigned char *src, unsigned char *dst)
{
  enum { FIRST=200, USED=73, LIMIT=256, TOTAL=2*T_BLOCK+23 };
  word before=tcp_free_pages();
  int tx,rx;
  tcp_pair(&tx,&rx);
  word after_connect=tcp_free_pages();

  CHECK(SYS(write,tx,src,FIRST,0,0,0)==FIRST);
  CHECK(SYS(read,rx,dst,USED,0,0,0)==USED);
  tcp_check(dst,src,USED);
  CHECK(SYS(recvfrom,rx,dst,TOTAL,2,0,0)==FIRST-USED);
  tcp_check(dst,src+USED,FIRST-USED);
  // Fill to the exact boundary and check that the two sockets have not
  // allocated any separate receive pages in either direction.
  CHECK(SYS(write,tx,src+FIRST,LIMIT-FIRST,0,0,0)==LIMIT-FIRST);
  CHECK(SYS(write,rx,src+LIMIT,LIMIT,0,0,0)==LIMIT);
  CHECK(SYS(read,tx,dst,TOTAL,0,0,0)==LIMIT);
  tcp_check(dst,src+LIMIT,LIMIT);
  CHECK(tcp_free_pages()==after_connect);
  // Promoting a partially read inline queue must preserve the start offset,
  // every unread byte of the prefix and all subsequent appended data.
  CHECK(SYS(write,tx,src+LIMIT,USED+1,0,0,0)==USED+1);
  CHECK(tcp_free_pages()+1==after_connect);
  CHECK(SYS(recvfrom,rx,dst,TOTAL,2,0,0)==LIMIT+1);
  tcp_check(dst,src+USED,LIMIT+1);
  CHECK(SYS(write,tx,src+LIMIT+USED+1,TOTAL-LIMIT-USED-1,0,0,0)==TOTAL-LIMIT-USED-1);
  CHECK(SYS(recvfrom,rx,dst,TOTAL,2,0,0)==TOTAL-USED);
  tcp_check(dst,src+USED,TOTAL-USED);
  CHECK(SYS(read,rx,dst+3,TOTAL,0,0,0)==TOTAL-USED);
  tcp_check(dst+3,src+USED,TOTAL-USED);
  CHECK(SYS(read,rx,dst,1,0,0,0)==-11);
  close_fd(tx);close_fd(rx);
  CHECK(tcp_free_pages()==before);
  print("linux_socktest: tcp 200 partial read inline promotion peek PASS\n");
}

static void
tcp_inline_fault(unsigned char *src,unsigned char *dst)
{
  int tx,rx;
  unsigned char *bad=src+3*T_BLOCK;
  CHECK(SYS(mprotect,bad,T_PAGE,0,0,0,0)==0);
  word before=tcp_free_pages();
  tcp_pair(&tx,&rx);
  CHECK(SYS(write,tx,src,200,0,0,0)==200);
  CHECK(SYS(read,rx,dst,180,0,0,0)==180);
  tcp_check(dst,src,180);
  CHECK(SYS(write,tx,bad,300,0,0,0)==-14);
  CHECK(SYS(recvfrom,rx,dst,320,2,0,0)==20);
  tcp_check(dst,src+180,20);
  CHECK(SYS(write,tx,src+200,300,0,0,0)==300);
  CHECK(SYS(read,rx,dst,321,0,0,0)==320);
  tcp_check(dst,src+180,320);
  CHECK(SYS(read,rx,dst,1,0,0,0)==-11);
  close_fd(tx);close_fd(rx);
  CHECK(tcp_free_pages()==before);
  CHECK(SYS(mprotect,bad,T_PAGE,3,0,0,0)==0);
  print("linux_socktest: tcp inline failed append keeps 20 retry PASS\n");
}

static void
tcp_inline_short_append(unsigned char *src,unsigned char *dst)
{
  int tx,rx;
  word before=tcp_free_pages();
  tcp_pair(&tx,&rx);
  word connected=tcp_free_pages();
  CHECK(SYS(write,tx,src,200,0,0,0)==200);
  CHECK(SYS(read,rx,dst,180,0,0,0)==180);
  tcp_check(dst,src,180);
  CHECK(SYS(write,tx,src+200,80,0,0,0)==80);
  CHECK(SYS(recvfrom,rx,dst,101,2,0,0)==100);
  tcp_check(dst,src+180,100);
  CHECK(tcp_free_pages()==connected);
  CHECK(SYS(write,tx,src+280,156,0,0,0)==156);
  CHECK(tcp_free_pages()==connected);
  CHECK(SYS(recvfrom,rx,dst,257,2,0,0)==256);
  tcp_check(dst,src+180,256);
  CHECK(SYS(read,rx,dst,257,0,0,0)==256);
  tcp_check(dst,src+180,256);
  CHECK(SYS(read,rx,dst,1,0,0,0)==-11);
  close_fd(tx);close_fd(rx);
  CHECK(tcp_free_pages()==before);
  print("linux_socktest: tcp inline partial then 256 PASS\n");
}

static void
tcp_blocks(void)
{
  const word size=T_RING+2*T_BLOCK;
  unsigned char *src=(void *)SYS(mmap,0,size,3,0x8022,-1,0);
  unsigned char *dst=(void *)SYS(mmap,0,size,3,0x8022,-1,0);
  CHECK((word)src<(word)-4095 && (word)dst<(word)-4095);
  for(word i=0;i<size;i++)src[i]=(unsigned char)(i*13+i/73+i/T_PAGE);
  // Exercise an allocated stream slot, including a failed user copy.
  // A retry must still see the complete original payload exactly once.
  int tx, rx;
  tcp_pair(&tx, &rx);
  for (int pass = 0; pass < 2; pass++) {
    CHECK(SYS(sendto,tx,src+pass,1024,0,0,0) == 1024);
    CHECK(SYS(recvfrom,rx,-1,1024,0,0,0) == -14);
    CHECK(SYS(recvfrom,rx,dst,1024,0,0,0) == 1024);
    tcp_check(dst,src+pass,1024);
    CHECK(SYS(recvfrom,rx,dst,1024,0,0,0) == -11);
  }
  close_fd(tx);
  close_fd(rx);
  // Sender writes and modifications to a peek must leave queued bytes intact.
  tcp_pair(&tx,&rx);
  const int span=2*T_BLOCK;
  unsigned char saved=src[span-1];
  CHECK(SYS(write,tx,src,span,0,0,0)==span);
  src[span-1]^=1;
  CHECK(SYS(recvfrom,rx,-1,span,2,0,0)==-14);
  for(int i=0;i<2;i++){
    CHECK(SYS(recvfrom,rx,dst,span,2,0,0)==span);
    CHECK(dst[span-1]==saved);
    dst[span-1]^=2;
  }
  CHECK(SYS(read,rx,dst,137,0,0,0)==137);
  CHECK(SYS(read,rx,dst+137,span-137,0,0,0)==span-137);
  CHECK(src[span-1]==(saved^1));
  src[span-1]=saved;
  tcp_check(dst,src,span);
  CHECK(SYS(write,tx,src+1,T_PAGE+7,0,0,0)==T_PAGE+7);
  CHECK(SYS(read,rx,dst,T_PAGE+7,0,0,0)==T_PAGE+7);
  tcp_check(dst,src+1,T_PAGE+7);
  close_fd(tx);
  close_fd(rx);
  tcp_promote(src,dst);
  tcp_inline_fault(src,dst);
  tcp_inline_short_append(src,dst);
  tcp_ring(src,dst);
  tcp_faults(src,dst);
  tcp_pressure(src,dst);
  CHECK(SYS(munmap,src,size,0,0,0,0)==0);
  CHECK(SYS(munmap,dst,size,0,0,0,0)==0);
  print("linux_socktest: TCP blocks and page recovery PASS\n");
}

void __attribute__((noreturn))
socktest_main(word *stack)
{
  char **argv=(void *)(stack+1);
  if (stack[0]==2 && same(argv[1],"tcp-blocks")) { tcp_blocks(); exit_test(0); }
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
  clock_remap();
  descriptor_limits();
  accept_errors();
  signal_interrupts();
  wait_for_readiness();
  datagrams();
  datagrams_split_ownership();
  unix_datagram_pair();
  blocking_unix_datagram();
  blocked_fd_reuse();
  udp_reuse();
  socket_options();
  streams();
  blocking_stream();
  reconnect_streams();
  print("linux_socktest: PASS datagrams, reuse, timeout, backlog, fd readiness, IO, half-close, rebind\n");
  exit_test(0);
}
