#include "kernel/types.h"
#include "kernel/syscall.h"
#include "user/user.h"

// 直接按 Linux RISC-V ABI 发起调用，不经过 xv6 的系统调用封装。
static long
linux_call0(long number)
{
  register long a0 asm("a0") = 0;
  register long a7 asm("a7") = number;
  asm volatile("ecall" : "+r"(a0) : "r"(a7) : "memory");
  return a0;
}

int
main(void)
{
  int parent = getpid();
  int status;

  if (linux_call0(LINUX_SYS_getpid) != parent ||
      linux_call0(LINUX_SYS_getppid) <= 0 ||
      linux_call0(LINUX_SYS_sched_yield) != 0) {
    printf("linux_p0: 父进程调用失败\n");
    exit(1);
  }
  int child = fork();
  if (child < 0) {
    printf("linux_p0: fork 失败\n");
    exit(1);
  }
  if (child == 0) {
    if (linux_call0(LINUX_SYS_getpid) != getpid() ||
        linux_call0(LINUX_SYS_getppid) != parent ||
        linux_call0(LINUX_SYS_sched_yield) != 0)
      exit(1);
    exit(0);
  }
  if (wait(&status) != child || status != 0) {
    printf("linux_p0: 子进程调用失败\n");
    exit(1);
  }
  printf("linux_p0: PASS getpid getppid sched_yield\n");
  exit(0);
}
