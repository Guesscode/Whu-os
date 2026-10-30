#include "kernel/types.h"
#include "user/user.h"

int
main(void)
{
  int parent = getpid(), status;
  char digits[16], *args[] = { "linux_probe", digits, 0 };
  int n = parent, i = 0;
  do {
    digits[i++] = '0' + n % 10;
    n /= 10;
  } while (n);
  digits[i] = 0;
  for (int j = 0; j < i / 2; j++) {
    char c = digits[j];
    digits[j] = digits[i - j - 1];
    digits[i - j - 1] = c;
  }

  int child = fork();
  if (child < 0)
    exit(1);
  if (child == 0) {
    exec("linux_probe", args);
    exit(1);
  }
  if (wait(&status) != child || status != 0) {
    printf("linux_p0: Linux 调用失败\n");
    exit(1);
  }
  printf("linux_p0: PASS getpid getppid sched_yield\n");
  exit(0);
}
