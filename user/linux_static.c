#include "kernel/types.h"
#include "user/user.h"

int
main(void)
{
  int status;
  char *args[] = { "linux_elf", "hello", 0 };
  char *env[] = { "KEY=value", 0 };
  if (execve("linux_elf", args, (char **)~0UL) != -1 || getpid() <= 0) {
    printf("linux_static: 非法环境未拒绝\n");
    exit(1);
  }
  for (int negative = 0; negative < 2; negative++) {
    int child = fork();
    if (child < 0)
      exit(1);
    if (child == 0) {
      if (negative)
        exec("linux_elf", args); // 空环境不能满足程序检查
      else
        execve("linux_elf", args, env);
      printf("linux_static: exec 失败\n");
      exit(2);
    }
    if (wait(&status) != child || status != (negative ? 1 : 42)) {
      printf("linux_static: 入口/栈校验失败 status=%d\n", status);
      exit(1);
    }
  }
  printf("linux_static: PASS Linux _start argc argv envp auxv exit=42\n");
  exit(0);
}
