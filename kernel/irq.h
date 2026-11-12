#ifndef WHU_IRQ_H
#define WHU_IRQ_H
// 启动阶段注册；冻结后不改 handler 表。共享线最多四个已注册 owner。
typedef void (*irq_handler)(void *);
int irq_register(uint,irq_handler,void *);
int irq_dispatch(uint);
uint64 irq_registered_mask(void);
// Public initialization and platform controller operations; see the instruction map.
void irqinit(void);
void plic_platform_init(void);
void plic_enable(uint);
void plicinithart(void);
int plic_claim(void);
void plic_complete(int);
#endif
