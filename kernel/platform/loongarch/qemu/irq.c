#include "kernel/arch.h"
#include "kernel/defs.h"
#include "kernel/memlayout.h"
#include "kernel/boot/boot.h"
#include "kernel/irq.h"
static void iocsr32(uint32 reg,uint32 value)
{ asm volatile("iocsrwr.w %0, %1"::"r"(value),"r"(reg):"memory"); }
static void iocsr64(uint32 reg,uint64 value)
{ asm volatile("iocsrwr.d %0, %1"::"r"(value),"r"(reg):"memory"); }
static uint64 iocsr_read(uint32 reg)
{ uint64 v;asm volatile("iocsrrd.d %0, %1":"=r"(v):"r"(reg));return v; }
static volatile uchar *const pic=(void *)0x8000000010000000UL;
static uint64 sources;
void platform_irq_init(void)
{
  sources=0;
  *(volatile uint64 *)(pic+0x20)=~0UL;
  *(volatile uint64 *)(pic+0x60)=0; // UART/PCI INTx 为电平触发。
  *(volatile uint64 *)(pic+0x3e0)=0;
  iocsr64(0x420,iocsr_read(0x420)|(1UL<<48));
  iocsr32(0x14c0,0x01010101);
  iocsr32(0x14a0,1);
  uint64 hwid=boot_hartid;
  uint32 route=(uint32)((hwid/4)<<4)|(1U<<(hwid%4));
  for(uint irq=0;irq<64;irq++) {
    pic[0x200+irq]=irq;
    uint32 reg=0x1c00+irq;
    asm volatile("iocsrwr.b %0, %1"::"r"(route),"r"(reg):"memory");
  }
  iocsr32(0x1600,(uint32)sources);iocsr32(0x1604,sources>>32);
  *(volatile uint64 *)(pic+0x20)=~sources;
}
void platform_irq_enable(uint irq)
{
  sources|=1UL<<irq;
  iocsr32(0x1600,(uint32)sources);iocsr32(0x1604,sources>>32);
  *(volatile uint64 *)(pic+0x20)=~sources;
}
void platform_irq_init_cpu(void) { }
int platform_irq_claim(void)
{
  uint64 pending=iocsr_read(0x1800);
  if(!pending)return 0;
  int irq=__builtin_ctzll(pending);
  // ExtIOI 在分发前 W1C：驱动唤醒另一 CPU 后，它可能立刻产生下一次边沿。
  // 若在 handler 后清父控制器，可能误清该新请求，导致串口/队列永久等待。
  iocsr64(0x1800,1UL<<irq);
  return irq;
}
void platform_irq_complete(int irq)
{ (void)irq;io_fence(); }
