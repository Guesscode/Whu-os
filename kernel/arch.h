#ifndef WHU_ARCH_H
#define WHU_ARCH_H
// Interface/instruction map: docs/spec/architecture-instruction-map.md.
#ifndef __ASSEMBLER__
#include "types.h"
#endif
#if defined(__riscv)
#include "arch/riscv/cpu.h"
#elif defined(__loongarch__)
#include "arch/loongarch/cpu.h"
#else
#error Unsupported kernel architecture
#endif
#define PGSIZE 4096
#define PGSHIFT 12
#define PGROUNDUP(n) (((n) + PGSIZE - 1) & ~(PGSIZE - 1))
#define PGROUNDDOWN(n) ((n) & ~(PGSIZE - 1))
#define PXMASK 0x1ffUL
#define PX(level, va) (((uint64)(va) >> (PGSHIFT + 9 * (level))) & PXMASK)
#ifndef __ASSEMBLER__
typedef uint64 pte_t;
typedef uint64 *pagetable_t;
void arch_user_return(void) __attribute__((noreturn));
void arch_vm_activate(pagetable_t);
void arch_idle(void);
void arch_tlb_poll(void);
#if defined(__loongarch__)
void arch_sync_poll(void);
#endif
void arch_tlb_flush(pagetable_t, uint64, uint64);
void arch_tlb_flush_mask(uint64, uint64, uint64);
void arch_icache_sync(void);
#endif
#endif
