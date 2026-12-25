#include "syscall_arch.h"
#include "kernel/types.h"
#include "kernel/syscall.h"
#include "user/user.h"

// 该 ELF 使用 Linux 测试契约；不使用 xv6 用户态 syscall 封装。
static long
call(long number, long arg)
{
  register long a0 asm(UREG("a0")) = arg;
  register long a7 asm(UREG("a7")) = number;
  asm volatile(USER_SYSCALL : "+r"(a0) : "r"(a7) : "memory");
  return a0;
}

int
main(int argc, char **argv)
{
  int ok = argc == 3 && call(LINUX_SYS_getpid, 0) == atoi(argv[2]) &&
           call(LINUX_SYS_getppid, 0) == atoi(argv[1]) &&
           call(LINUX_SYS_sched_yield, 0) == 0 &&
           // Linux 17 is now getcwd; use still-unimplemented Linux 18
           // to check that an xv6-number collision never falls back.
           call(11, 0) == -38 && call(18, 0) == -38 &&
           call(0, 0) == -38 && call(0x1000000acL, 0) == -38;
  call(LINUX_SYS_exit, ok ? 0 : 1);
  for (;;)
    ;
}
