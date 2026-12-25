#include "types.h"
#include "arch.h"
#include "param.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "fs.h"
#include "file.h"
#include "proc.h"
#include "defs.h"
#include "fcntl.h"
#include "linux_poll.h"
#include "linux_device.h"
#include "linux_system.h"
#include "linux_signal.h"
#include "boot/boot.h"

struct linux_rtc_time {
  int sec, min, hour, mday, mon, year, wday, yday, isdst;
};
_Static_assert(sizeof(struct linux_rtc_time) == 36, "Linux RTC_RD_TIME payload");
_Static_assert(LINUX_DEVICE_NULL < NDEV && LINUX_DEVICE_RTC < NDEV &&
               LINUX_DEVICE_ZERO < NDEV && LINUX_DEVICE_URANDOM < NDEV,
               "native device table slots");

static int
null_read(int user, uint64 address, int count)
{
  (void)user;
  (void)address;
  return count < 0 ? -22 : 0;
}

static int
null_write(int user, uint64 address, int count)
{
  // Discarding data does not require dereferencing a user buffer. The common
  // syscall/file layer still validates fd access mode and count arithmetic.
  (void)user;
  (void)address;
  return count < 0 ? -22 : count;
}

static int
rtc_read(int user, uint64 address, int count)
{
  (void)user;
  (void)address;
  // Clock access uses ioctls. The device has no interrupt/event stream.
  return count < 0 ? -22 : count == 0 ? 0 : -95;
}

static int
zero_read(int user, uint64 address, int count)
{
  static const char zeros[PGSIZE];
  if (count < 0) return -22;
  int done = 0;
  while (done < count) {
    if (user && (killed(myproc()) || linux_signal_pending(myproc())))
      return done ? done : -LINUX_ERESTARTSYS;
    if (address > ~0UL - (uint)done) return done ? done : -14;
    uint n = PGSIZE - ((address + done) % PGSIZE);
    if (n > (uint)(count - done)) n = count - done;
    // One page per copy: a later bad page preserves the completed prefix,
    // without exposing an unreported prefix from a failed cross-page copy.
    if (either_copyout(user, address + done, (void *)zeros, n) < 0)
      return done ? done : -14;
    done += n;
  }
  return done;
}

// Only the single-hart trap entry calls this with IRQs masked and no
// pending return work. A miss leaves all state for the full syscall.
int
linux_device_user_ready(struct proc *p, int writing)
{
  struct trapframe *tf = p->trapframe;
  int fd = (int)tf->a0;
  uint64 addr = tf->a1, n = tf->a2;
  if ((uint)fd >= NOFILE || n > PGSIZE || addr > ~0UL - n ||
      p->wait_restart.active || p->wait_restart.buffer)
    return -1;
  struct file *f = p->files->ofile[fd];
  if (f && f->type == FD_PIPE && !f->path_only &&
      (writing ? f->writable : f->readable) &&
      !p->mm->used_p3_shared && boot_info.cpu_count == 1 && !intr_get() &&
      __atomic_load_n(&p->files->ref, __ATOMIC_ACQUIRE) == 1)
    return writing ? pipe_write_ready(p, f->pipe, addr, n) :
                     pipe_read_ready(p, f->pipe, addr, n);
  if (!f || f->type != FD_DEVICE || f->path_only || f->off ||
      (writing ? !f->writable : !f->readable) ||
      (f->major != LINUX_DEVICE_NULL && f->major != LINUX_DEVICE_ZERO) ||
      p->mm->used_p3_shared)
    return -1;
  if (writing) return null_write(1, addr, n);
  if (!n || f->major == LINUX_DEVICE_NULL) return 0;
  char *dst = vm_resident_span_irqoff(p->mm->root, addr, n, 1);
  if (!dst) return -1;
  memset(dst, 0, n);
  p->mm->copy_seq++;
  return n;
}

static int
rtc_write(int user, uint64 address, int count)
{
  (void)user;
  (void)address;
  return count < 0 ? -22 : count == 0 ? 0 : -13;
}

void
linux_device_init(void)
{
  devsw[LINUX_DEVICE_NULL].read = null_read;
  devsw[LINUX_DEVICE_NULL].write = null_write;
  devsw[LINUX_DEVICE_ZERO].read = zero_read;
  devsw[LINUX_DEVICE_ZERO].write = null_write;
  devsw[LINUX_DEVICE_URANDOM].read = linux_random_read;
  devsw[LINUX_DEVICE_URANDOM].write = rtc_write;
  devsw[LINUX_DEVICE_RTC].read = rtc_read;
  devsw[LINUX_DEVICE_RTC].write = rtc_write;
}

int
linux_device_from_rdev(uint rdev)
{
  // Exact Linux device numbers, independent of native devsw slots.
  switch (rdev) {
  case 0x103: return LINUX_DEVICE_NULL;
  case 0x105: return LINUX_DEVICE_ZERO;
  default: return -6; // ENXIO for an unregistered device.
  }
}

int
linux_device_check(int major, int minor, int access, uint flags)
{
  if (minor != 0 || (major != CONSOLE && major != LINUX_DEVICE_NULL &&
                     major != LINUX_DEVICE_RTC && major != LINUX_DEVICE_ZERO &&
                     major != LINUX_DEVICE_URANDOM))
    return -6; // ENXIO: no such device instance.
  if (access < 0 || access > 2)
    return -22;
  if ((major == LINUX_DEVICE_RTC || major == LINUX_DEVICE_URANDOM) && access != 0)
    return -13; // RTC and urandom are read-only.
  if (major != LINUX_DEVICE_NULL && major != LINUX_DEVICE_ZERO &&
      major != LINUX_DEVICE_URANDOM &&
      (flags & LINUX_O_NONBLOCK))
    return -95; // No nonblocking console or RTC event-stream contract.
  if (major == LINUX_DEVICE_RTC) {
    uint64 now;
    return boot_realtime_ns(&now); // Preserve unavailable/overflow errors.
  }
  return 0;
}

int
linux_device_poll(int major, int minor)
{
  if (minor != 0)
    return LINUX_POLLERR;
  if (major == CONSOLE)
    return consolepoll();
  if (major == LINUX_DEVICE_NULL || major == LINUX_DEVICE_ZERO)
    return LINUX_POLLIN | LINUX_POLLOUT | LINUX_POLLRDNORM | LINUX_POLLWRNORM;
  if (major == LINUX_DEVICE_URANDOM) return LINUX_POLLIN | LINUX_POLLRDNORM;
  if (major == LINUX_DEVICE_RTC) {
    uint64 now;
    // Reading the clock is an ioctl; no alarm/event source has been enabled.
    return boot_realtime_ns(&now) ? LINUX_POLLERR : 0;
  }
  return LINUX_POLLERR;
}

static int
leap_year(uint year)
{
  return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
}

static void
rtc_from_seconds(uint64 seconds, struct linux_rtc_time *time)
{
  static const uint days_in_month[] = {31,28,31,30,31,30,31,31,30,31,30,31};
  uint64 days = seconds / 86400;
  uint within_day = seconds % 86400;
  time->sec = within_day % 60;
  time->min = within_day / 60 % 60;
  time->hour = within_day / 3600;
  time->wday = (days + 4) % 7; // 1970-01-01 was Thursday; Sunday is zero.
  uint year = 1970;
  // The RTC value is a uint64 nanosecond clock, so this loops at most 584
  // years. Keep the Gregorian rules explicit, including century exceptions.
  while (days >= (uint)(365 + leap_year(year))) {
    days -= 365 + leap_year(year);
    year++;
  }
  time->year = year - 1900;
  time->yday = days;
  uint month = 0;
  while (days >= days_in_month[month] + (month == 1 && leap_year(year))) {
    days -= days_in_month[month] + (month == 1 && leap_year(year));
    month++;
  }
  time->mon = month;
  time->mday = days + 1;
  time->isdst = 0; // Hardware-calibrated UTC, independent of user timezone.
}

int
linux_device_ioctl(int major, int minor, uint request, uint64 user_address)
{
  // RNDGETENTCNT has an int payload on both LP64 architectures.
  const uint rndgetentcnt = 0x80045200U;
  if (major == LINUX_DEVICE_URANDOM && minor == 0 && request == rndgetentcnt) {
    int bits = user_random_entropy_bits();
    return either_copyout(1, user_address, &bits, sizeof(bits)) < 0 ? -14 : 0;
  }
  // /dev/tty is the existing console stream, without a termios/winsize model.
  // Never turn failed isatty probing into fabricated terminal capabilities.
  if (major != LINUX_DEVICE_RTC || minor != 0 ||
      (request != LINUX_RTC_RD_TIME && request != LINUX_RTC_SET_TIME))
    return -25;
  struct linux_rtc_time time;
  if (request == LINUX_RTC_SET_TIME) {
    if (!(myproc()->caps.effective & LINUX_CAP_SYS_TIME)) return -1;
    if (either_copyin(&time, 1, user_address, sizeof(time)) < 0) return -14;
    if (time.year < 70 || time.year > 654 || time.mon < 0 || time.mon > 11) return -22;
    struct boot_rtc_time date = {
      time.year + 1900, time.mon + 1, time.mday, time.hour, time.min, time.sec,
    };
    return boot_rtc_set(&date);
  }
  uint64 ns;
  int error = boot_rtc_read(&ns);
  if (error)
    return error;
  rtc_from_seconds(ns / 1000000000UL, &time);
  return either_copyout(1, user_address, &time, sizeof(time)) < 0 ? -14 : 0;
}
