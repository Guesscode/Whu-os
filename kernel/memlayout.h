// 平台资源在引导时一次归一化；架构机制见 kernel/arch/*/cpu.h。
#if defined(__loongarch__)
#define KERNBASE 0x9000000000200000UL
#define RTC0 0x80000000100d0100UL
#else
#define KERNBASE (RV_KERNEL_HALF + 0x80200000UL)
#define RTC0 (RV_KERNEL_HALF + 0x00101000UL)
#endif
#define UART0 platform_uart_base
#define UART0_IRQ platform_uart_irq
#define VIRTIO0 platform_virtio_base[0]
#define VIRTIO1 platform_virtio_base[1]
#define VIRTIO0_IRQ 1
#define PLIC platform_plic_base
#define TRAMPOLINE (MAXVA - PGSIZE)
// Leave room for a nested interrupt frame on deep exec/filesystem paths
// with link-time inlining. Each task still has an unmapped guard below.
#define KSTACK_PAGES 3
#define KSTACK_TOP (0UL - PGSIZE)
#define KSTACK(p) (KSTACK_TOP - ((p) + 1) * (KSTACK_PAGES + 1) * PGSIZE)
#define TRAPFRAME (TRAMPOLINE - PGSIZE) // Slot zero; each task has its own slot.
#define TF_BANK_BASE (TRAMPOLINE - NPROC * PGSIZE)
#define SIGTRAMP (TF_BANK_BASE - PGSIZE) // Shared user RX vDSO and rt_sigreturn stub
#ifndef __ASSEMBLER__
extern unsigned long platform_uart_base, platform_plic_base;
extern unsigned long platform_virtio_base[2];
extern unsigned int platform_uart_irq;
#endif
