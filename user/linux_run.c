#include "kernel/types.h"
#include "user/user.h"

// A native parent reports the real Linux child's status without changing its ABI.
int
main(int argc, char **argv)
{
  int status = -1;
  if (argc < 2 || argv[1][0] != '/') {
    fprintf(2, "usage: linux_run /absolute/path [args ...]\n");
    exit(2);
  }
  int child = fork();
  if (child < 0) {
    fprintf(2, "linux-run: fork failed\n");
    exit(2);
  }
  if (child == 0) {
    char *env[] = { "PATH=/musl:/glibc", 0 };
    execve(argv[1], argv + 1, env);
    fprintf(2, "linux-run: exec failed %s\n", argv[1]);
    exit(127);
  }
  if (wait(&status) != child) {
    fprintf(2, "linux-run: wait failed\n");
    exit(2);
  }
  printf("linux-run: %s exit=%d\n", argv[1], status);
  exit(status == 0 ? 0 : 1);
}
