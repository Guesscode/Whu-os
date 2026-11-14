#include "kernel/types.h"
#include "user/user.h"

int
main(void)
{
  int child = fork(), status = -1;
  if (child < 0) exit(1);
  if (!child) {
    char *args[] = {"linux_vmtest", 0};
    exec("linux_vmtest", args);
    exit(127);
  }
  if (wait(&status) != child || status != 0) {
    printf("linux_vm: FAIL status=%d\n", status);
    exit(1);
  }
  printf("linux_vm: PASS\n");
  exit(0);
}
