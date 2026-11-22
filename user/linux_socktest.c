// Exercise the Linux ABI directly on both architectures with no libc aliases.
#include "syscall_arch.h"
#include "kernel/syscall.h"
#include "kernel/param.h"

typedef unsigned long word;
#if defined(__loongarch__)
__asm__(".text\n.global _start\n_start:\n b socktest_main\n");
#else
__asm__(".text\n.global _start\n_start:\n .option push\n .option norelax\n"
        " lla gp, __global_pointer$\n .option pop\n tail socktest_main\n");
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

void __attribute__((noreturn))
socktest_main(void)
{
  for (word i = 0; i < sizeof(data); i++) data[i] = (char)(i * 13 + i / 63);
  datagrams();
  udp_reuse();
  streams();
  blocking_stream();
  reconnect_streams();
  print("linux_socktest: PASS datagrams, reuse, timeout, backlog, fd readiness, IO, half-close, rebind\n");
  exit_test(0);
}
