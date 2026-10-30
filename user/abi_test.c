#include "kernel/types.h"
#include "kernel/syscall.h"
#include "user/user.h"

#ifdef ABI_TEST
static long
call(long number, long arg)
{
  register long a0 asm("a0") = arg;
  register long a7 asm("a7") = number;
  asm volatile("ecall" : "+r"(a0) : "r"(a7) : "memory");
  return a0;
}

static void
linux_exit(int status)
{
  call(LINUX_SYS_exit, status);
  for (;;)
    ;
}
#endif

int
main(void)
{
#ifndef ABI_TEST
  printf("abi_test: 需要 ABI_TEST=1 构建\n");
  exit(1);
#else
  int pid = getpid(), status;
  if (call(SYS_getpid, 0) != pid) {
    printf("abi_test: xv6 getpid 失败\n");
    exit(1);
  }
  int child = fork();
  if (child < 0)
    exit(1);
  if (child == 0) {
    int childpid = getpid();
    if (call(SYS_test_linux_abi, 0) != 0)
      exit(1);
    // 11 是 Linux getxattr / xv6 getpid，17 是 getcwd / mknod。
    if (call(11, 0) != -38 || call(17, 0) != -38 ||
        call(0, 0) != -38 || call(0x1000000acL, 0) != -38 ||
        call(LINUX_SYS_getpid, 0) != childpid ||
        call(LINUX_SYS_getppid, 0) != pid ||
        call(LINUX_SYS_sched_yield, 0) != 0)
      linux_exit(1);
    linux_exit(0);
  }
  if (wait(&status) != child || status != 0 || getpid() != pid) {
    printf("abi_test: Linux 隔离失败\n");
    exit(1);
  }
  printf("abi_test: PASS\n");
  exit(0);
#endif
}
