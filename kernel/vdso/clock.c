#include "user/syscall_arch.h"
#include "kernel/syscall.h"
#include "kernel/boot/boot.h"

struct vdso_timespec {
  long sec, nsec;
};

// The kernel supplies the exact same epoch as boot_realtime_ns().
extern const struct boot_clock_base vdso_frequency __attribute__((visibility("hidden")));

long
__vdso_clock_gettime(int clock, struct vdso_timespec *ts)
{
  enum { REALTIME = 0, MONOTONIC = 1, RAW = 4, REALTIME_COARSE = 5,
         MONOTONIC_COARSE = 6, BOOTTIME = 7 };
  const struct boot_clock_base *base = &vdso_frequency;
  unsigned long hz = base->hz;
  int wall = clock == REALTIME || clock == REALTIME_COARSE;
  // There is no clock disciplining or suspend on these platforms.
  if (hz && ((wall && base->epoch_ns) || clock == MONOTONIC ||
             clock == RAW || clock == MONOTONIC_COARSE || clock == BOOTTIME)) {
    unsigned long ticks;
#if defined(__riscv)
    asm volatile("rdtime %0" : "=r"(ticks));
#else
    asm volatile("rdtime.d %0, $zero" : "=r"(ticks));
#endif
    if (wall) ticks -= base->epoch_ticks;
    unsigned long sec, ns, elapsed;
    if (base->ns_per_tick &&
        !__builtin_mul_overflow(ticks, base->ns_per_tick, &elapsed)) {
      // Only integral tick periods take this route. Retain the split
      // calculation below for long uptimes and fractional periods.
      if (wall && __builtin_add_overflow(elapsed, base->epoch_ns, &elapsed))
        return -75;
      sec = elapsed / 1000000000UL;
      ns = elapsed % 1000000000UL;
    } else {
      sec = ticks / hz;
      ns = (ticks % hz) * 1000000000UL / hz;
      if (wall) {
        unsigned long room = ~0UL - base->epoch_ns;
        if (ns > room || sec > (room - ns) / 1000000000UL) return -75;
        unsigned long time = base->epoch_ns + sec * 1000000000UL + ns;
        sec = time / 1000000000UL;
        ns = time % 1000000000UL;
      }
    }
    if (clock == REALTIME_COARSE || clock == MONOTONIC_COARSE)
      ns -= ns % 10000000UL;
    ts->sec = sec;
    ts->nsec = ns;
    return 0;
  }
  register long a0 asm(UREG("a0")) = clock;
  register struct vdso_timespec *a1 asm(UREG("a1")) = ts;
  register long a7 asm(UREG("a7")) = LINUX_SYS_clock_gettime;
  asm volatile(USER_SYSCALL : "+r"(a0) : "r"(a1), "r"(a7) : "memory");
  return a0;
}
