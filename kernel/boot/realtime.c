#include "kernel/arch.h"
#include "kernel/memlayout.h"
#include "boot.h"
static uint64 epoch_ns,epoch_ticks;
static int available;
static uint64 tai_offset_ns;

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

void boot_realtime_init(void)
{
#if defined(__loongarch__)
  volatile uint *rtc=(void *)RTC0;
  rtc[0x40/4]|=(1U<<11)|(1U<<8);
  uint year=0,raw=0;
  for(int retry=0;retry<8;retry++) {
    year=rtc[0x30/4];raw=rtc[0x2c/4];
    if(year==rtc[0x30/4])break;
    if(retry==7)return;
  }
  year+=1900;
  uint month=(raw>>26)&63,day=(raw>>21)&31,hour=(raw>>16)&31;
  uint minute=(raw>>10)&63,second=(raw>>4)&63;
  static const uchar days[]={31,28,31,30,31,30,31,31,30,31,30,31};
  int leap=year%4==0 && (year%100!=0 || year%400==0);
  if(year<1970 || year>2399 || month<1 || month>12 || !day ||
     day>days[month-1]+(month==2&&leap) || hour>23 || minute>59 || second>59)return;
  uint64 total=0;
  for(uint y=1970;y<year;y++)total+=365+(y%4==0 && (y%100!=0 || y%400==0));
  for(uint m=1;m<month;m++)total+=days[m-1]+(m==2&&leap);
  total+=day-1;
  epoch_ns=(((total*24+hour)*60+minute)*60+second)*1000000000UL;
#else
  volatile uint *rtc=(void *)RTC0;
  uint low=rtc[0],high=rtc[1];
  epoch_ns=((uint64)high<<32)|low;
#endif
  epoch_ticks=r_time();
  tai_offset_ns=tai_offset_at_boot(epoch_ns/1000000000UL);
  available=1;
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
