#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "arch.h"
#include "defs.h"
#include "boot/boot.h"

static uint64 context_base(void)
{
  return PLIC + 0x200000UL + boot_cpus[cpuid()].plic_context * 0x1000UL;
}

void plicinit(void) { }

void plicinithart(void)
{
  uint64 enable = PLIC + 0x2000UL + boot_cpus[cpuid()].plic_context * 0x80UL;
  uint64 mask = cpuid() == (int)boot_hartid
                    ? (1UL << UART0_IRQ) | (1UL << VIRTIO0_IRQ)
                    : 0;
  for (uint irq = 0; irq < 64; irq++)
    if (mask & (1UL << irq))
      *(volatile uint32 *)(PLIC + irq * 4) = 1;
  *(volatile uint32 *)enable = mask;
  *(volatile uint32 *)(enable + 4) = mask >> 32;
  *(volatile uint32 *)context_base() = 0;
}

int plic_claim(void)
{
  return *(volatile uint32 *)(context_base() + 4);
}

void plic_complete(int irq)
{
  *(volatile uint32 *)(context_base() + 4) = irq;
}
