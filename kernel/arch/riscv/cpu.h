#ifndef WHU_RISCV_CPU_H
#define WHU_RISCV_CPU_H
#define PTLEVELS 3
#define RV_KERNEL_HALF 0xffffffc000000000UL
#define MAXVA (1UL << 38)
#define PTE_V (1UL << 0)
#define PTE_R (1UL << 1)
#define PTE_W (1UL << 2)
#define PTE_X (1UL << 3)
#define PTE_LINUX_EXEC PTE_X
#define PTE_U (1UL << 4)
#define PTE_A (1UL << 6)
#define PTE_D (1UL << 7)
#define PTE_NONE (1UL << 8) // software: resident PROT_NONE, distinct from a guard
#define PTE_COW (1UL << 9)  // software: logically writable but shared
#define PTE_FLAGS(p) ((p) & 0x3ffUL)
#define PA2PTE(p) (((uint64)(p) >> 12) << 10)
#define PTE2PA(p) (((p) >> 10) << 12)
#define MAKE_SATP(p) ((8UL << 60) | (kva_to_pa((uint64)(p)) >> 12))
#define SSTATUS_SPP (1UL << 8)
#define SSTATUS_SPIE (1UL << 5)
#define SSTATUS_SIE (1UL << 1)
#define SSTATUS_FS (3UL << 13)
#define SIE_SEIE (1UL << 9)
#define SIE_STIE (1UL << 5)
#define SIE_SSIE (1UL << 1)
#ifndef __ASSEMBLER__
#define CSR_READ(name) static inline uint64 r_##name(void) { uint64 v; asm volatile("csrr %0, " #name : "=r"(v)); return v; }
#define CSR_WRITE(name) static inline void w_##name(uint64 v) { asm volatile("csrw " #name ", %0" :: "r"(v) : "memory"); }
CSR_READ(sstatus) CSR_WRITE(sstatus)
CSR_READ(sie) CSR_WRITE(sie)
CSR_READ(sip) CSR_WRITE(sip)
CSR_READ(satp) CSR_WRITE(satp)
CSR_READ(stvec) CSR_WRITE(stvec)
CSR_READ(sepc) CSR_WRITE(sepc)
CSR_READ(scause) CSR_READ(stval)
CSR_READ(time)
#undef CSR_READ
#undef CSR_WRITE
static inline void s_sstatus(uint64 v) { asm volatile("csrs sstatus, %0" :: "rK"(v) : "memory"); }
static inline void c_sstatus(uint64 v) { asm volatile("csrc sstatus, %0" :: "rK"(v) : "memory"); }
static inline uint64 rc_sstatus(uint64 v) { uint64 old; asm volatile("csrrc %0, sstatus, %1" : "=r"(old) : "rK"(v) : "memory"); return old; }
static inline void intr_on(void) { s_sstatus(SSTATUS_SIE); }
static inline void intr_off(void) { c_sstatus(SSTATUS_SIE); }
static inline int arch_irq_save(void) { return !!(rc_sstatus(SSTATUS_SIE) & SSTATUS_SIE); }
static inline int intr_get(void) { return !!(r_sstatus() & SSTATUS_SIE); }
static inline uint64 r_tp(void) { uint64 v; asm volatile("mv %0, tp" : "=r"(v)); return v; }
static inline void w_tp(uint64 v) { asm volatile("mv tp, %0" :: "r"(v)); }
static inline uint64 r_sp(void) { uint64 v; asm volatile("mv %0, sp" : "=r"(v)); return v; }
static inline uint64 r_ra(void) { uint64 v; asm volatile("mv %0, ra" : "=r"(v)); return v; }
// Local CPU only; cross-CPU synchronization belongs to arch_tlb_flush().
static inline void arch_tlb_flush_local_all(void) { asm volatile("sfence.vma zero, zero" ::: "memory"); }
static inline void io_fence(void) { asm volatile("fence iorw, iorw" ::: "memory"); }
static inline void icache_fence(void) { asm volatile("fence.i" ::: "memory"); }
static inline uint64 kva_to_pa(uint64 v) { return v & ~RV_KERNEL_HALF; }
static inline uint64 pa_to_kva(uint64 v) { return RV_KERNEL_HALF | v; }
static inline uint64 pte_leaf(uint64 pa, uint64 perm) { return PA2PTE(pa) | perm | PTE_V | PTE_A | ((perm & PTE_W) ? PTE_D : 0); }
static inline int pte_is_cow(uint64 pte) { return !!(pte & PTE_COW); }
static inline int pte_can_write(uint64 pte) { return !!(pte & (PTE_W | PTE_COW)); }
static inline uint64 pte_as_cow(uint64 pte) { return (pte & ~(PTE_W | PTE_D)) | PTE_COW; }
// Change a leaf's access permissions without changing its address or other flags.
static inline uint64 pte_reprotect(uint64 pte, uint64 rwx) {
  pte &= ~PTE_COW;
  rwx &= PTE_R | PTE_W | PTE_X;
  // R keeps a valid Sv39 leaf. Clearing U denies every user access, while
  // NONE lets mprotect restore this mapping without unlocking stack guards.
  if (!rwx)
    return (pte & ~(PTE_R | PTE_W | PTE_X | PTE_D | PTE_U)) | PTE_R | PTE_NONE;
  return (pte & ~(PTE_R | PTE_W | PTE_X | PTE_D | PTE_NONE)) | rwx |
    ((rwx & PTE_W) ? PTE_D : 0) | ((pte & PTE_NONE) ? PTE_U : 0);
}
static inline int pte_is_leaf(uint64 p) { return !!(p & (PTE_R | PTE_W | PTE_X)); }
static inline int pte_is_user(uint64 p) { return !!(p & PTE_U); }
#define ELF_MACHINE 243
#define LINUX_CLONE_CHILD_TID_ARG 4
#define LINUX_CLONE_TLS_ARG 3
#define ARCH_NAME "riscv64"
#define LINUX_INTERP "/lib/ld-linux-riscv64-lp64d.so.1"
#define LINUX_INTERP_IMAGE "/glibc/lib/ld-linux-riscv64-lp64d.so.1"
#endif
#endif
