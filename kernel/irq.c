#include "arch.h"
#include "memlayout.h"
#include "defs.h"
#include "irq.h"
#include "boot/boot.h"
static struct owner {irq_handler handler;void *context;} owners[64][4];
static uint64 enabled;
static int controller_ready;
static void console_irq(void *context) {(void)context;uartintr();}
int irq_register(uint source,irq_handler handler,void *context)
{
  if(!source || source>=64 || !handler)return -22;
  if(__atomic_load_n(&boot_online_mask,__ATOMIC_ACQUIRE))return -16;
  for(uint i=0;i<4;i++) {
    if(owners[source][i].handler==handler && owners[source][i].context==context)return -17;
    if(!owners[source][i].handler) {
      owners[source][i]=(struct owner){handler,context};enabled|=1UL<<source;
      io_fence();if(controller_ready)platform_irq_enable(source);return 0;
    }
  }
  return -28;
}
uint64 irq_registered_mask(void) {return enabled;}
int irq_dispatch(uint source)
{
  if(source>=64 || !(enabled&(1UL<<source)))return 0;
  for(uint i=0;i<4 && owners[source][i].handler;i++)owners[source][i].handler(owners[source][i].context);
  return 1;
}
void irq_init(void)
{
  if(irq_register(platform_uart_irq,console_irq,0))panic("UART IRQ owner");
  platform_irq_init();controller_ready=1;
  for(uint i=1;i<64;i++)if(enabled&(1UL<<i))platform_irq_enable(i);
}
