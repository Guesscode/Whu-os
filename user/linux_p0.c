#include "kernel/types.h"
#include "user/user.h"

static void
decimal(char *digits, int n)
{
  int i = 0;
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
}

int
main(void)
{
  int parent = getpid(), status;
  char parentstr[16], childstr[16];
  char *args[] = { "linux_probe", parentstr, childstr, 0 };
  decimal(parentstr, parent);

  // 第二次故意传入错误 PID，确保探针不会接受任意正数。
  for (int negative = 0; negative < 2; negative++) {
    int child = fork();
    if (child < 0)
      exit(1);
    if (child == 0) {
      decimal(childstr, getpid() + negative);
      exec("linux_probe", args);
      exit(2);
    }
    if (wait(&status) != child || status != negative) {
      printf("linux_p0: Linux 调用失败\n");
      exit(1);
    }
  }
  printf("linux_p0: PASS getpid getppid sched_yield\n");
  exit(0);
}
