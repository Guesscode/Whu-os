#include "types.h"
#include "param.h"
#include "arch.h"
#include "memlayout.h"
#include "defs.h"
#include "boot/boot.h"
#include "irq.h"

static uint64 context_base(void)
{ return PLIC+0x200000UL+boot_cpus[cpuid()].plic_context*0x1000UL; }
void platform_irq_init(void) { }
void platform_irq_enable(uint source)
{
  *(volatile uint32 *)(PLIC+source*4)=1;
  uint64 enable=PLIC+0x2000UL+boot_cpus[boot_hartid].plic_context*0x80UL;
  *(volatile uint32 *)(enable+(source/32)*4)|=1U<<(source%32);
}
void platform_irq_init_cpu(void)
{
  uint64 enable=PLIC+0x2000UL+boot_cpus[cpuid()].plic_context*0x80UL;
  uint64 mask=(uint)cpuid()==boot_hartid?irq_registered_mask():0;
  *(volatile uint32 *)enable=mask;
  *(volatile uint32 *)(enable+4)=mask>>32;
  *(volatile uint32 *)context_base()=0;
}
int platform_irq_claim(void) { return *(volatile uint32 *)(context_base()+4); }
void platform_irq_complete(int irq) { *(volatile uint32 *)(context_base()+4)=irq; }
