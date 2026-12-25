#include "syscall_arch.h"
// 无 libc 的标准 Linux RISC-V 静态 ELF；入口只依赖 Linux 初始栈与 ecall。
typedef unsigned long word;
#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0, $sp\n b linux_entry\n");
#else
__asm__(".global _start\n_start:\n mv a0, sp\n tail linux_entry\n");
#endif

extern char _start[];

static int
equal(const char *a, const char *b)
{
  while (*a && *a == *b) { a++; b++; }
  return *a == *b;
}

static word
brk_call(word value)
{
  register word a0 __asm__("a0") = value;
  register word a7 __asm__("a7") = 214;
  __asm__ volatile(USER_SYSCALL : "+r"(a0) : "r"(a7) : "memory");
  return a0;
}

struct iovec { const char *base; word len; };

static long
writev_call(long fd, const struct iovec *v, long count)
{
  register long a0 __asm__("a0") = fd;
  register const struct iovec *a1 __asm__("a1") = v;
  register long a2 __asm__("a2") = count;
  register long a7 __asm__("a7") = 66;
  __asm__ volatile(USER_SYSCALL : "+r"(a0) : "r"(a1), "r"(a2), "r"(a7) : "memory");
  return a0;
}

static long call5(word number,word x0,word x1,word x2,word x3,word x4)
{
  register word a0 asm(UREG("a0"))=x0,a1 asm(UREG("a1"))=x1,a2 asm(UREG("a2"))=x2;
  register word a3 asm(UREG("a3"))=x3,a4 asm(UREG("a4"))=x4,a7 asm(UREG("a7"))=number;
  asm volatile(USER_SYSCALL:"+r"(a0):"r"(a1),"r"(a2),"r"(a3),"r"(a4),"r"(a7):"memory");
  return a0;
}
static int statx_check(void)
{
  word sx[32],byfd[32];
  long fd=call5(56,-100,(word)"README",0,0,0);
  if(fd<0)return 0;
  int ok=call5(291,-100,(word)"README",0,0x7ff,(word)sx)==0 &&
         call5(291,fd,(word)"",0x1000,0x7ff,(word)byfd)==0 &&
         sx[4]==byfd[4] && sx[5]>0 && (sx[0]&0x71f)==0x71f &&
         call5(291,fd,(word)"",0x1000,0x7ff,~0UL)==-14 &&
         call5(291,-1,(word)"",0x1000,0x7ff,(word)sx)==-9 &&
         call5(291,fd,(word)"",0x80000000,0x7ff,(word)sx)==-22 &&
         call5(291,-100,(word)"absent-statx-file",0,0x7ff,(word)sx)==-2;
  call5(57,fd,0,0,0,0);return ok;
}

void __attribute__((noreturn))
linux_entry(word *s)
{
  word *initial = s;
  int ok = ((word)s & 15) == 0 && *s++ == 2;
  char *arg0 = (char *)*s++, *arg1 = (char *)*s++;
  ok = ok && equal(arg0, "linux_elf") && equal(arg1, "hello") && *s++ == 0;
  char *env0 = (char *)*s++;
  word env_end = env0 ? *s++ : 0;
  ok = ok && env0 && equal(env0, "KEY=value") && env_end == 0;
  int mask = 0;
  word phdr = 0, phnum = 0;
  for (; s[0]; s += 2) {
    switch (s[0]) {
    case 3: phdr = s[1]; ok = ok && phdr != 0; mask |= 1; break;
    case 4: ok = ok && s[1] == 56; mask |= 2; break;
    case 5: phnum = s[1]; ok = ok && phnum > 0 && phnum < 16; mask |= 4; break;
    case 6: ok = ok && s[1] == 4096; mask |= 8; break;
    case 7: ok = ok && s[1] == 0; mask |= 16; break;
    case 9: ok = ok && s[1] == (word)_start; mask |= 32; break;
    case 31: ok = ok && equal((char *)s[1], "linux_elf"); mask |= 64; break;
    }
  }
  ok = ok && s[1] == 0 && mask == 127 && initial[0] == 2;
  int found = 0;
  if (ok) {
    for (word i = 0; i < phnum; i++) {
      word *ph = (word *)(phdr + i * 56);
      if ((unsigned int)ph[0] == 1 && (word)_start >= ph[2] &&
          (word)_start - ph[2] < ph[5])
        found = 1;
    }
  }
  ok = ok && found && statx_check();
  word start = brk_call(0);
  if (!start || brk_call(start + 8192) != start + 8192)
    ok = 0;
  else {
    volatile char *page = (char *)(start + 4096);
    if (*page != 0)
      ok = 0;
    *page = 73;
    if (brk_call(~0UL) != start + 8192 ||
        brk_call(start - 1) != start + 8192 ||
        brk_call(start) != start || brk_call(start + 8192) != start + 8192 ||
        *page != 0 || brk_call(start) != start)
      ok = 0;
  }
  if (ok) {
    struct iovec v[2] = {{"writev-", 7}, {"real\n", 5}};
    if (writev_call(1, v, 2) != 12 || writev_call(100, v, 2) != -9 ||
        writev_call(1, v, -1) != -22 || writev_call(1, v, 1025) != -22 ||
        writev_call(1, (void *)~0UL, 1) != -14 || writev_call(1, 0, 0) != 0)
      ok = 0;
    v[0].len = ~0UL;
    if (writev_call(1, v, 1) != -22)
      ok = 0;
    v[0].base = (void *)~0UL;
    v[0].len = 1;
    if (writev_call(1, v, 1) != -14)
      ok = 0;
    v[0].base = "P";
    v[1].base = (void *)~0UL;
    v[1].len = 1;
    if (writev_call(1, v, 2) != 1)
      ok = 0;
  }
  register long a0 __asm__("a0") = ok ? 42 : 1;
  register long a7 __asm__("a7") = 94;
  __asm__ volatile(USER_SYSCALL : "+r"(a0) : "r"(a7) : "memory");
  for (;;) {}
}
