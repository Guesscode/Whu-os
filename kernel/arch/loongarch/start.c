#include "kernel/arch.h"
#include "kernel/boot/boot.h"

void loongarch_qemu_boot(uint64,uint64,uint64);

// entry.S needs one stack per CPU, outside the BSS clearing range.
__attribute__((aligned(4096),section(".bss.stack")))
char boot_stack[NCPU][BOOT_STACK_SIZE];

void start(uint64 cpuid,uint64 argc,uint64 commandline,uint64 secondary)
{
  extern char boot_early_vector[];
  la_set_eentry((uint64)boot_early_vector);
  if(secondary)
    boot_secondary(cpuid);
  else {
    boot_clear_bss();
    loongarch_qemu_boot(cpuid,argc,commandline);
  }
  arch_park();
}
