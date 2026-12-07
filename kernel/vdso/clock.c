#include "user/syscall_arch.h"
#include "kernel/syscall.h"

struct vdso_timespec {
  long sec, nsec;
};

// The kernel fills this word in the shared RX page before mapping it.
extern const unsigned long vdso_frequency __attribute__((visibility("hidden")));

long
__vdso_clock_gettime(int clock, struct vdso_timespec *ts)
{
  if (clock == 1) {  // CLOCK_MONOTONIC
    unsigned long ticks;
#if defined(__riscv)
    asm volatile("rdtime %0" : "=r"(ticks));
#else
    asm volatile("rdtime.d %0, $zero" : "=r"(ticks));
#endif
    unsigned long hz = vdso_frequency;
    ts->sec = ticks / hz;
    ts->nsec = (ticks % hz) * 1000000000UL / hz;
    return 0;
  }
  register long a0 asm(UREG("a0")) = clock;
  register struct vdso_timespec *a1 asm(UREG("a1")) = ts;
  register long a7 asm(UREG("a7")) = LINUX_SYS_clock_gettime;
  asm volatile(USER_SYSCALL : "+r"(a0) : "r"(a1), "r"(a7) : "memory");
  return a0;
}
