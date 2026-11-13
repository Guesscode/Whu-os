#include "kernel/arch.h"
#include "kernel/memlayout.h"
#include "boot.h"
static uint64 epoch_ns,epoch_ticks;
static int available;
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
  epoch_ticks=r_time();available=1;
}
int boot_realtime_ns(uint64 *out)
{
  if(!available)return -38;
  uint64 elapsed=clock_ticks_to_ns(r_time()-epoch_ticks);
  if(epoch_ns>~0UL-elapsed)return -75;
  *out=epoch_ns+elapsed;return 0;
}
