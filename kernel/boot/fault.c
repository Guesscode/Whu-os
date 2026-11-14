#include "kernel/arch.h"
#include "boot.h"
struct early_fault_record {uint64 cpu,cause,pc,address;};
volatile struct early_fault_record boot_fault_record
  __attribute__((section(".data.boot")))={~0UL,0,0,0};
__attribute__((aligned(16),section(".bss.stack")))
char boot_exception_stack[NCPU][2048];    // 初始异常处理栈
static void hex(uint64 n)
{
  char text[17];
  for(int i=15;i>=0;i--){
    text[i]="0123456789abcdef"[n&15];n>>=4;
  }
  text[16]=0;boot_diag(text);
}
void boot_fault(uint64 cause,uint64 pc,uint64 address)
{
  boot_fault_record.cpu=r_tp();
  boot_fault_record.cause=cause;
  boot_fault_record.pc=pc;
  boot_fault_record.address=address;io_fence();
  boot_diag("\nBOOT-FAULT cpu=");hex(r_tp());
  boot_diag(" cause=");hex(cause);boot_diag(" pc=");hex(pc);
  boot_diag(" address=");hex(address);boot_diag("\n");arch_park();
}
