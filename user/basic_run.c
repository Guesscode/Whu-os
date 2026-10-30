#include "kernel/types.h"
#include "user/user.h"

// Execute one absolute path and report the child's exit status to the harness.
int
main(int argc, char **argv)
{
  int status = -1;
  if (argc != 2) {
    fprintf(2, "usage: basic_run /absolute/path\n");
    exit(2);
  }
  int child = fork();
  if (child < 0) {
    printf("basic-run: fork failed\n");
    exit(2);
  }
  if (child == 0) {
    char *args[] = { "basic_prep", argv[1], 0 };
    exec("basic_prep", args);
    printf("basic-run: exec failed %s\n", argv[1]);
    exit(127);
  }
  if (wait(&status) != child) {
    printf("basic-run: wait failed\n");
    exit(2);
  }
  printf("basic-run: %s exit=%d\n", argv[1], status);
  exit(status == 0 ? 0 : 1);
}
