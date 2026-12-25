#include "syscall_arch.h"
#include "kernel/types.h"
#include "kernel/fcntl.h"
#include "kernel/syscall.h"
#include "kernel/elf.h"
#include "user/user.h"

static long
call(long number)
{
  register long a0 asm(UREG("a0")) = 0;
  register long a7 asm(UREG("a7")) = number;
  asm volatile(USER_SYSCALL : "+r"(a0) : "r"(a7) : "memory");
  return a0;
}

// 从真实可执行文件生成单项畸形变体，避免其它错误掩盖边界检查。
static int
bad_elf(char *path, int variant)
{
  char buf[512];
  struct elfhdr elf;
  struct proghdr ph;
  int in = open("abi_test", O_RDONLY);
  int out = open(path, O_CREATE | O_WRONLY);
  if (in < 0 || out < 0)
    return -1;
  int n, first = 1;
  while ((n = read(in, buf, sizeof(buf))) > 0) {
    if (first) {
      if (variant == 11) {
        int ok = write(out, buf, 16) == 16;
        close(in);
        close(out);
        return ok ? 0 : -1;
      }
      if (n < (int)sizeof(elf))
        return -1;
      memmove(&elf, buf, sizeof(elf));
      if (elf.phoff > (uint64)n || sizeof(ph) > (uint64)n - elf.phoff)
        return -1;
      uint64 phoff = elf.phoff;
      int index;
      for (index = 0; index < elf.phnum; index++, phoff += sizeof(ph)) {
        if (phoff > (uint64)n || sizeof(ph) > (uint64)n - phoff)
          return -1;
        memmove(&ph, buf + phoff, sizeof(ph));
        if (ph.type == ELF_PROG_LOAD)
          break;
      }
      if (index == elf.phnum)
        return -1;
      switch (variant) {
      case 0: elf.elf[3] = 0x7f; elf.elf[4] = 0; break;
      case 1: elf.phoff += 0x100000000ULL; break;
      case 2: elf.phoff = ~(uint64)0 - 8; break;
      case 3: elf.phentsize--; break;
      case 4: elf.phnum = 65535; break;
      case 5: elf.ehsize--; break;
      case 6: ph.off += 0x100000000ULL; break;
      case 7: ph.filesz = ~(uint64)0; break;
      case 8: ph.off = ~(uint64)0 - 8; break;
      case 9: elf.phnum = 0; break;
      case 10: elf.phoff = 0xffffffe0ULL; break;
      }
      memmove(buf + phoff, &ph, sizeof(ph));
      memmove(buf, &elf, sizeof(elf));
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
main(int argc, char **argv)
{
  if (argc == 2) {
    // exec 成功后仍是原生 ABI。
    exit(call(SYS_getpid) == getpid() ? 0 : 1);
  }

  int pid = getpid(), status;
  // Ordinary user processes must not be able to terminate the machine.
  if (call(SYS_getpid) != pid || call(23) != -1 || poweroff() != -1)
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

  char *badargs[] = { path, 0 };
  for (int variant = 0; variant < 12; variant++) {
    if (bad_elf(path, variant) < 0 || exec(path, badargs) != -1 ||
        getpid() != pid || unlink(path) < 0) {
      printf("abi_test: 畸形 ELF %d 未拒绝或测试失败\n", variant);
      exit(1);
    }
  }
  if (unlink(dir) < 0)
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
