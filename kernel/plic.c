#include "types.h"
#include "param.h"
#include "arch.h"
#include "memlayout.h"
#include "defs.h"
#include "boot/boot.h"
#include "irq.h"

static uint64 context_base(void)
{ return PLIC+0x200000UL+boot_cpus[cpuid()].plic_context*0x1000UL; }
void plic_platform_init(void) { }
void plic_enable(uint source)
{
  *(volatile uint32 *)(PLIC+source*4)=1;
  uint64 enable=PLIC+0x2000UL+boot_cpus[boot_hartid].plic_context*0x80UL;
  *(volatile uint32 *)(enable+(source/32)*4)|=1U<<(source%32);
}
void plicinithart(void)
{
  uint64 enable=PLIC+0x2000UL+boot_cpus[cpuid()].plic_context*0x80UL;
  uint64 mask=(uint)cpuid()==boot_hartid?irq_registered_mask():0;
  *(volatile uint32 *)enable=mask;
  *(volatile uint32 *)(enable+4)=mask>>32;
  *(volatile uint32 *)context_base()=0;
}
int plic_claim(void) { return *(volatile uint32 *)(context_base()+4); }
void plic_complete(int irq) { *(volatile uint32 *)(context_base()+4)=irq; }
