// 无 libc 的标准 Linux RISC-V 静态 ELF；入口只依赖 Linux 初始栈与 ecall。
typedef unsigned long word;
__asm__(".global _start\n_start:\n mv a0, sp\n tail linux_entry\n");

extern char _start[];

static int
equal(const char *a, const char *b)
{
  while (*a && *a == *b) { a++; b++; }
  return *a == *b;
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
  ok = ok && found;
  register long a0 __asm__("a0") = ok ? 42 : 1;
  register long a7 __asm__("a7") = 93;
  __asm__ volatile("ecall" : "+r"(a0) : "r"(a7) : "memory");
  for (;;) {}
}
