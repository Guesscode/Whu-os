// Standalone Linux ABI counterpart to the test suite's hello_main.
// lat_proc closes stdout before exec. As upstream, exit successfully even
// when writing to that closed descriptor fails.
#include "syscall_arch.h"

static const char message[] = "Hello world\n";

void __attribute__((noreturn))
_start(void)
{
  register long result asm(UREG("a0")) = 1;
  register const char *buffer asm(UREG("a1")) = message;
  register unsigned long size asm(UREG("a2")) = sizeof(message) - 1;
  register long nr asm(UREG("a7")) = 64;
  asm volatile(USER_SYSCALL : "+r"(result) : "r"(buffer), "r"(size), "r"(nr) : "memory");

  result = 0;
  nr = 94;
  asm volatile(USER_SYSCALL : "+r"(result) : "r"(nr) : "memory");
  for (;;) {}
}
