#include "kernel/types.h"
#include "kernel/fcntl.h"
#include "kernel/syscall.h"
#include "user/user.h"

static long
call(long number)
{
  register long a0 asm("a0") = 0;
  register long a7 asm("a7") = number;
  asm volatile("ecall" : "+r"(a0) : "r"(a7) : "memory");
  return a0;
}

int
main(int argc, char **argv)
{
  if (argc == 2) {
    // exec 成功后仍是原生 ABI。
    exit(call(SYS_getpid) == getpid() ? 0 : 1);
  }

  int pid = getpid(), status;
  if (call(SYS_getpid) != pid || call(23) != -1)
    exit(1);

  // mkdir 原子占用目录，碰到已有名称则跳过，绝不截断已有文件。
  char dir[] = "abi_tmp0";
  int slot;
  for (slot = 0; slot < 10; slot++) {
    dir[7] = '0' + slot;
    if (mkdir(dir) == 0)
      break;
  }
  if (slot == 10) {
    printf("abi_test: 无可用临时目录\n");
    exit(1);
  }
  char path[] = "abi_tmp0/elf";
  path[7] = dir[7];

  // 制作普通 SYSV ELF：不能被误认为 xv6 镜像执行。
  char buf[512];
  int in = open("abi_test", O_RDONLY);
  int out = open(path, O_CREATE | O_WRONLY);
  if (in < 0 || out < 0)
    exit(1);
  int n, first = 1;
  while ((n = read(in, buf, sizeof(buf))) > 0) {
    if (first) {
      if (n < 9)
        exit(1);
      buf[7] = buf[8] = 0;
      first = 0;
    }
    if (write(out, buf, n) != n)
      exit(1);
  }
  close(in);
  close(out);
  if (n < 0 || first)
    exit(1);
  char *badargs[] = { path, 0 };
  if (exec(path, badargs) != -1 || getpid() != pid)
    exit(1);
  if (unlink(path) < 0 || unlink(dir) < 0)
    exit(1);

  int child = fork();
  if (child < 0)
    exit(1);
  if (child == 0) {
    if (call(SYS_getpid) != getpid())
      exit(1);
    char *args[] = { "abi_test", "exec", 0 };
    exec("abi_test", args);
    exit(1);
  }
  if (wait(&status) != child || status != 0 || getpid() != pid)
    exit(1);
  printf("abi_test: PASS\n");
  exit(0);
}
