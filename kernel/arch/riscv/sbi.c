#include "kernel/arch.h"
#include "sbi.h"
#include "kernel/boot/boot.h"

struct firmware_caps firmware_caps;
void sbi_initialize(void)
{
  struct sbiret r=sbi_ecall(SBI_BASE,0,0,0,0,0,0,0);
  if (r.error || !r.value) boot_panic("SBI v0.2 BASE required");
  firmware_caps.version=r.value;
  r=sbi_ecall(SBI_BASE,1,0,0,0,0,0,0);
  if (r.error) boot_panic("SBI implementation query failed");
  firmware_caps.implementation=r.value;
  const uint64 ids[]={SBI_TIME,SBI_IPI,SBI_RFENCE,SBI_HSM,SBI_SRST};
  for(uint i=0;i<sizeof(ids)/sizeof(ids[0]);i++) {
    r=sbi_ecall(SBI_BASE,3,ids[i],0,0,0,0,0);
    if(r.error) boot_panic("SBI extension query failed");
    if(r.value) firmware_caps.flags|=1UL<<i;
  }
}
long sbi_set_timer(uint64 t)
{ return firmware_caps.flags&FW_TIME?sbi_ecall(SBI_TIME,0,t,0,0,0,0,0).error:-2; }
long sbi_send_ipi(uint64 mask,uint64 base)
{ return firmware_caps.flags&FW_IPI?sbi_ecall(SBI_IPI,0,mask,base,0,0,0,0).error:-2; }
long sbi_fence(uint64 fid,uint64 mask,uint64 base,uint64 start,uint64 size,uint64 asid)
{
  if(fid>2) return -3;
  return firmware_caps.flags&FW_RFENCE?sbi_ecall(SBI_RFENCE,fid,mask,base,start,size,asid,0).error:-2;
}
long sbi_hart_start(uint64 h,uint64 entry,uint64 opaque)
{ return firmware_caps.flags&FW_HSM?sbi_ecall(SBI_HSM,0,h,entry,opaque,0,0,0).error:-2; }
struct sbiret sbi_hart_status(uint64 h)
{ return firmware_caps.flags&FW_HSM?sbi_ecall(SBI_HSM,2,h,0,0,0,0,0):(struct sbiret){-2,0}; }
long sbi_system_reset(uint64 type,uint64 reason)
{ return firmware_caps.flags&FW_SRST?sbi_ecall(SBI_SRST,0,type,reason,0,0,0,0).error:-2; }

void arch_start_cpu(uint id)
{
  extern char _secondary_entry[];
  struct sbiret state=sbi_hart_status(id);
  if(state.error || state.value!=1)boot_panic("secondary hart not stopped");
  if(sbi_hart_start(id,kva_to_pa((uint64)_secondary_entry),0))boot_panic("SBI hart_start failed");
}
void arch_park(void)
{ intr_off();w_sie(0);for(;;)asm volatile("wfi"); }
void arch_idle(void) { asm volatile("wfi"); }
void arch_cpu_kick(int target)
{
  if(target==boot_cpu_id())return;
  if(sbi_send_ipi(1,target))boot_panic("SBI IPI failed");
#ifdef PERF_DIAG
  boot_cpus[boot_cpu_id()].ipi_sent++;
#endif
}
void arch_ipi_ack(void)
{
  asm volatile("csrc sip, %0" :: "rK"(SIE_SSIE) : "memory");
  __atomic_fetch_add(&boot_cpus[boot_cpu_id()].ipi_received,1,__ATOMIC_RELEASE);
}
void platform_shutdown(int reboot)
{
  long result=sbi_system_reset(reboot?1:0,0);
  (void)result;
  boot_panic("SBI reset unavailable/failed");
}
