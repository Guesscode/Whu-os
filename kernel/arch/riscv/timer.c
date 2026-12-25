#include "kernel/arch.h"
#include "kernel/boot/boot.h"
#include "sbi.h"

void arch_timer_init(void)
{
  extern int arch_probe_sstc(void);
  int sstc=arch_probe_sstc();
  int mode=boot_info.timer_mode;
  if(mode==2 && !sstc)boot_panic("Sstc requested but not accessible");
  struct boot_cpu *cpu=&boot_cpus[boot_cpu_id()];
  cpu->timer_backend=(mode!=1 && sstc)?2:1;
  if(cpu->timer_backend==1 && !(firmware_caps.flags&FW_TIME))
    boot_panic("no usable timer backend");
  boot_clock_init();
  w_sie(SIE_SEIE|SIE_STIE|SIE_SSIE);
}
void arch_timer_set_deadline(uint64 deadline)
{
  struct boot_cpu *cpu=&boot_cpus[boot_cpu_id()];
  if(cpu->timer_backend==2)asm volatile("csrw 0x14d, %0" :: "r"(deadline) : "memory");
  else if(sbi_set_timer(deadline))boot_panic("SBI set_timer failed");
#ifdef PERF_DIAG
  cpu->timer_programs++;
  if(cpu->timer_backend==1)cpu->timer_ecalls++;
#endif
}
void arch_timer_cancel(void) { arch_timer_set_deadline(~0UL); }
