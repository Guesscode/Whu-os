#include "kernel/types.h"
#include "kernel/elf.h"
#include "kernel/fcntl.h"
#include "user/user.h"

// 只在独占新建目录中复制并变异测试 ELF，不触碰原文件。
static int
bad_interp(char *path, int variant)
{
  int in = open("dynmain", O_RDONLY), out = open(path, O_CREATE | O_WRONLY);
  char buf[512];
  int n, first = 1;
  if (in < 0 || out < 0)
    return -1;
  while ((n = read(in, buf, sizeof(buf))) > 0) {
    if (first) {
      struct elfhdr eh;
      struct proghdr ph, interp;
      uint64 io = 0, dynamic = 0, load = 0;
      if (n < (int)sizeof(eh))
        return -1;
      memmove(&eh, buf, sizeof(eh));
      for (int i = 0; i < eh.phnum; i++) {
        uint64 off = eh.phoff + (uint64)i * sizeof(ph);
        if (off > (uint64)n || sizeof(ph) > (uint64)n - off)
          return -1;
        memmove(&ph, buf + off, sizeof(ph));
        if (ph.type == ELF_PROG_INTERP) {
          io = off;
          interp = ph;
        }
        if (ph.type == ELF_PROG_DYNAMIC)
          dynamic = off;
        if (ph.type == ELF_PROG_LOAD)
          load = off;
      }
      if (!io || !dynamic || !load || interp.off > (uint64)n ||
          interp.filesz > (uint64)n - interp.off)
        return -1;
      if (variant == 0)
        memmove(buf + interp.off, "/nointerpx", 11);
      else if (variant == 1) {
        memmove(buf + interp.off, "/dynmain", 9);
        interp.filesz = 9;
        memmove(buf + io, &interp, sizeof(interp));
      } else if (variant == 2)
        memmove(buf + dynamic, &interp, sizeof(interp));
      else {
        memmove(&ph, buf + load, sizeof(ph));
        if (variant == 3)
          ph.vaddr++;
        else
          ph.off++;
        memmove(buf + load, &ph, sizeof(ph));
      }
      first = 0;
    }
    if (write(out, buf, n) != n)
      return -1;
  }
  close(in);
  close(out);
  return n < 0 || first ? -1 : 0;
}

int
main(void)
{
  int status, pid = getpid(), slot;
  char dir[] = "dyn_tmp0", path[] = "dyn_tmp0/elf";
  for (slot = 0; slot < 10; slot++) {
    dir[7] = '0' + slot;
    if (mkdir(dir) == 0)
      break;
  }
  if (slot == 10)
    exit(1);
  path[7] = dir[7];
  char *badargs[] = { path, 0 };
  for (int i = 0; i < 5; i++) {
    if (bad_interp(path, i) < 0 || exec(path, badargs) != -1 ||
        getpid() != pid || unlink(path) < 0) {
      printf("linux_dyn: 错误解释器 %d 未拒绝\n", i);
      exit(1);
    }
  }
  if (unlink(dir) < 0)
    exit(1);
  char *args[] = { "dynmain", 0 };
  int child = fork();
  if (child < 0)
    exit(1);
  if (child == 0) {
    exec("dynmain", args);
    exit(2);
  }
  if (wait(&status) != child || status != 43) {
    printf("linux_dyn: 解释器或主程序失败 status=%d\n", status);
    exit(1);
  }
  printf("linux_dyn: PASS interpreter -> main exit=43\n");
  exit(0);
}
