#include "kernel/arch.h"
#include "kernel/boot/boot.h"

// entry.S needs one stack per CPU, outside the BSS clearing range.
__attribute__((aligned(4096),section(".bss.stack")))
char stack0[NCPU][BOOT_STACK_SIZE];

void start(uint64 hartid,uint64 dtb,uint64 secondary)
{
  extern char boot_early_vector[];
  w_sie(0);
  w_satp(0);
  arch_tlb_flush_local_all();
  w_stvec((uint64)boot_early_vector);
  w_sstatus(r_sstatus()|SSTATUS_FS);
  if(secondary)
    boot_secondary(hartid);
  else {
    boot_clear_bss();
    boot_primary(hartid,dtb);
  }
  arch_park();
}
