#include "kernel/arch.h"
#include "kernel/memlayout.h"
#include "kernel/spinlock.h"
#include "kernel/defs.h"
#include "boot.h"
static uint64 epoch_ns,epoch_ticks;
static int available;
static uint64 tai_offset_ns;
static struct spinlock rtc_lock;

// UTC epochs and TAI-UTC offsets from IERS Bulletin C, distributed in
// tzdb leap-seconds.list. Anchor TAI once alongside the UTC RTC at boot,
// then advance both clocks from the same hardware counter.
static uint64
tai_offset_at_boot(uint64 utc)
{
  static const struct { uint utc; int offset; } changes[] = {
    {63072000, 10}, {78796800, 11}, {94694400, 12}, {126230400, 13},
    {157766400, 14}, {189302400, 15}, {220924800, 16}, {252460800, 17},
    {283996800, 18}, {315532800, 19}, {362793600, 20}, {394329600, 21},
    {425865600, 22}, {489024000, 23}, {567993600, 24}, {631152000, 25},
    {662688000, 26}, {709948800, 27}, {741484800, 28}, {773020800, 29},
    {820454400, 30}, {867715200, 31}, {915148800, 32}, {1136073600, 33},
    {1230768000, 34}, {1341100800, 35}, {1435708800, 36}, {1483228800, 37},
  };
  for (uint i = sizeof(changes) / sizeof(changes[0]); i > 0; i--)
    if (utc >= changes[i - 1].utc)
      return (uint64)changes[i - 1].offset * 1000000000UL;
  return 0;  // The table starts with the 1972 introduction of leap seconds.
}

// Match the two virtual RTCs while keeping the kernel's realtime anchor
// independent of later writes to the hardware clock.
static int
calendar_ns(const struct boot_rtc_time *date, uint64 *result)
{
  const uint64 ns_per_second = 1000000000;
  static const uchar days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
  uint year = date->year, month = date->month;
#if defined(__loongarch__)
  const uint max_year = 2399;
#else
  const uint max_year = 2554;
#endif
  int leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
  if (year < 1970 || year > max_year || month < 1 || month > 12 ||
      date->day < 1 || date->day > (uint)days[month - 1] + (month == 2 && leap) ||
      date->hour > 23 || date->minute > 59 || date->second > 59)
    return -22;
  uint64 total = date->day - 1;
  for (uint y = 1970; y < year; y++)
    total += 365 + (y % 4 == 0 && (y % 100 != 0 || y % 400 == 0));
  for (uint m = 1; m < month; m++) total += days[m - 1] + (m == 2 && leap);
  uint64 seconds = total * 86400 + date->hour * 3600 + date->minute * 60 + date->second;
  if (seconds > ~0UL / ns_per_second) return -75;
  *result = seconds * ns_per_second;
  return 0;
}

static int
read_rtc(uint64 *out)
{
  volatile uint *rtc = (void *)RTC0;
#if defined(__loongarch__)
  uint year = 0, raw = 0;
  for (int retry = 0; retry < 8; retry++) {
    year = rtc[0x30 / 4];
    raw = rtc[0x2c / 4];
    if (year == rtc[0x30 / 4]) break;
    if (retry == 7) return -5;
  }
  struct boot_rtc_time date = {
    year + 1900, (raw >> 26) & 63, (raw >> 21) & 31, (raw >> 16) & 31,
    (raw >> 10) & 63, (raw >> 4) & 63,
  };
  return calendar_ns(&date, out);
#else
  // Reading the low word latches the matching high word on Goldfish RTC.
  uint low = rtc[0];
  uint high = rtc[1];
  *out = ((uint64)high << 32) | low;
  return 0;
#endif
}

int
boot_rtc_read(uint64 *out)
{
  acquire(&rtc_lock);
  int result = read_rtc(out);
  release(&rtc_lock);
  return result;
}

int
boot_rtc_set(const struct boot_rtc_time *date)
{
  uint64 ns;
  int result = calendar_ns(date, &ns);
  if (result) return result;
  acquire(&rtc_lock);
  volatile uint *rtc = (void *)RTC0;
#if defined(__loongarch__)
  // The year write precedes the calendar fields so leap days use the new year.
  rtc[0x28 / 4] = date->year - 1900;
  rtc[0x24 / 4] = date->month << 26 | date->day << 21 | date->hour << 16 |
                  date->minute << 10 | date->second << 4;
#else
  rtc[1] = ns >> 32;
  rtc[0] = ns;
#endif
  release(&rtc_lock);
  return 0;
}

void boot_realtime_init(void)
{
  initlock(&rtc_lock, "hardware RTC");
#if defined(__loongarch__)
  volatile uint *rtc = (void *)RTC0;
  rtc[0x40 / 4] |= (1U << 11) | (1U << 8);
#endif
  if (read_rtc(&epoch_ns)) return;
  epoch_ticks=r_time();
  tai_offset_ns=tai_offset_at_boot(epoch_ns/1000000000UL);
  available=1;
}
void boot_clock_base(struct boot_clock_base *base)
{
  base->hz = clock_frequency();
  base->ns_per_tick = base->hz && 1000000000UL % base->hz == 0 ?
                      1000000000UL / base->hz : 0;
  base->epoch_ticks = epoch_ticks;
  base->epoch_ns = available ? epoch_ns : 0;
}

int boot_realtime_ns(uint64 *out)
{
  if(!available)return -38;
  uint64 elapsed=clock_ticks_to_ns(r_time()-epoch_ticks);
  if(epoch_ns>~0UL-elapsed)return -75;
  *out=epoch_ns+elapsed;return 0;
}

int boot_tai_ns(uint64 *out)
{
  if (!tai_offset_ns) return -95;
  uint64 now;
  int error = boot_realtime_ns(&now);
  if (error) return error;
  if (now > ~0UL - tai_offset_ns) return -75;
  *out = now + tai_offset_ns;
  return 0;
}
