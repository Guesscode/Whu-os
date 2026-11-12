#include "kernel/arch.h"
#include "kernel/boot/boot.h"

// QEMU direct-ELF handoff; physical address zero is a valid command line.
void loongarch_qemu_boot(uint64 hwid,uint64 a0,uint64 a1)
{
  if(a0!=1)boot_panic("unsupported LoongArch entry ABI");
  // QEMU puts the command line at physical address 0; zero is not NULL here.
  if(a1>0x100000-BOOT_ARGS_LIMIT)boot_panic("invalid QEMU command line address");
  const volatile char *source=(void *)pa_to_kva(a1);
  uint i;
  for(i=0;i<BOOT_ARGS_LIMIT;i++) {
    boot_info.firmware_args[i]=source[i];
    if(!source[i])break;
  }
  if(i==BOOT_ARGS_LIMIT)boot_panic("unterminated QEMU command line");
  boot_primary(hwid,0x100000);
}

static void mailbox(uint64 target,uint n,uint64 value)
{
  uint64 selector=(1UL<<31)|(target<<16);
  uint64 high=selector|((uint64)(n*2+1)<<2)|(value&0xffffffff00000000UL);
  uint64 low=selector|((uint64)(n*2)<<2)|(value<<32);
  uint64 port=0x1048;
  asm volatile("iocsrwr.d %0, %1"::"r"(high),"r"(port):"memory");
  asm volatile("iocsrwr.d %0, %1"::"r"(low),"r"(port):"memory");
}
void arch_start_cpu(uint id)
{
  extern char _secondary_entry[];
  io_fence();mailbox(id,1,0);
  mailbox(id,0,(uint64)_secondary_entry);
  io_fence();
  uint32 value=(1U<<31)|(id<<16),port=0x1040;
  asm volatile("iocsrwr.w %0, %1"::"r"(value),"r"(port):"memory");
}
void arch_park(void)
{ intr_off();la_set_ecfg(0);for(;;)asm volatile("idle 0"); }
void arch_idle(void) { asm volatile("idle 0"); }
void arch_cpu_kick(int target)
{
  if(target==boot_cpu_id())return;
  io_fence();uint32 value=(1U<<31)|((uint32)target<<16)|1,port=0x1040;
  asm volatile("iocsrwr.w %0, %1"::"r"(value),"r"(port):"memory");
}
void arch_ipi_ack(void)
{
  uint32 status,port=0x1000;
  asm volatile("iocsrrd.w %0, %1":"=r"(status):"r"(port));
  port=0x100c;
  asm volatile("iocsrwr.w %0, %1"::"r"(status),"r"(port):"memory");
  if(status&2)__atomic_fetch_add(&boot_cpus[boot_cpu_id()].ipi_received,1,__ATOMIC_RELEASE);
  arch_sync_poll();
}
void arch_timer_set_deadline(uint64 deadline)
{
  uint64 now=r_time(),delta=deadline>now?deadline-now:4;
  delta=(delta+3)&~3UL;
  if(delta<4)delta=4;
  la_set_ticlr(1);la_set_tcfg(delta|1);
}
void arch_timer_cancel(void) { la_set_tcfg(0);la_set_ticlr(1); }
void arch_timer_init(void)
{
  uint32 port=0x100c,value=~0U;
  asm volatile("iocsrwr.w %0, %1"::"r"(value),"r"(port):"memory");
  port=0x1004;value=2;
  asm volatile("iocsrwr.w %0, %1"::"r"(value),"r"(port):"memory");
  boot_cpus[boot_cpu_id()].timer_backend=3;
  la_set_ecfg(0x3fc|(1U<<11)|(1U<<12));
  boot_clock_init();
}
void platform_shutdown(int reboot)
{
  // QEMU ACPI GED: sleep control offset0, reset offset2/value0x42。
  *(volatile uchar *)(reboot?0x80000000100e001eUL:0x80000000100e001cUL)=reboot?0x42:0x34;
  arch_park();
}
