#ifndef WHU_IRQ_H
#define WHU_IRQ_H
// 启动阶段注册；冻结后不改 handler 表。共享线最多四个已注册 owner。
typedef void (*irq_handler)(void *);
int irq_register(uint,irq_handler,void *);
int irq_dispatch(uint);
uint64 irq_registered_mask(void);
// Public initialization and platform controller operations; see the instruction map.
void irq_init(void);
void platform_irq_init(void);
void platform_irq_enable(uint);
void platform_irq_init_cpu(void);
int platform_irq_claim(void);
void platform_irq_complete(int);
#endif
