#include "kernel/arch.h"
#include "kernel/param.h"
#include "kernel/spinlock.h"
#include "kernel/proc.h"
#include "kernel/defs.h"
#include "kernel/futex.h"
#include "kernel/linux_itimer.h"
#include "boot.h"
#include "kernel/linux_system.h"
struct spinlock tickslock;
uint ticks;
static uint64 deadlines[NCPU];
void trapinit(void) { initlock(&tickslock,"time"); }
void boot_clock_init(void)
{
  deadlines[cpuid()]=r_time()+clock_tick_interval();
  arch_timer_set_deadline(deadlines[cpuid()]);
}
uint64 timer_next_deadline(void) { return deadlines[cpuid()]; }
void boot_clock_rearm(void)
{
  push_off(); // Keep the CPU-local timer/periodic slot stable against migration.
  uint slot=cpuid();
  uint64 next=deadlines[slot],futex=futex_next_deadline(),now=r_time();
  if(futex && futex<next)next=futex;
  uint64 alarm=linux_itimer_next_deadline();
  if(alarm && alarm<next)next=alarm;
  if(next<=now)next=now+4;
  arch_timer_set_deadline(next);
  pop_off();
}
void boot_clock_tick(int user)
{
  uint slot=cpuid();uint64 now=r_time(),interval=clock_tick_interval();
  uint64 elapsed=now>=deadlines[slot]?(now-deadlines[slot])/interval+1:0;
  if(elapsed) {
    deadlines[slot]+=elapsed*interval;
    struct proc *p=myproc();
    if(p){if(user)p->user_ticks+=elapsed;else p->system_ticks+=elapsed;}
    if(slot==boot_hartid){acquire(&tickslock);ticks+=elapsed;linux_load_tick(ticks);wakeup(&ticks);release(&tickslock);}
  }
  futex_clock_tick(now);
  linux_itimer_clock_tick(now);
  boot_clock_rearm();
}
