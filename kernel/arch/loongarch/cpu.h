#ifndef WHU_LOONGARCH_CPU_H
#define WHU_LOONGARCH_CPU_H
#define PTLEVELS 4
#define LA_USER_ASID 1
#define LA_ASID_BITS 10
#define LA_ASID_MASK ((1UL << LA_ASID_BITS) - 1)
#define MAXVA (1UL << 46)
// R/X 使用架构允许的软件位；pte_leaf 显式生成硬件 NR/NX 权限。
#define PTE_V (1UL << 0)
#define PTE_D (1UL << 1)
#define PTE_U (3UL << 2)
#define PTE_MAT (1UL << 4)
#define PTE_P (1UL << 7)
#define PTE_W (1UL << 8)
#define PTE_NONE (1UL << 9) // software: resident PROT_NONE, distinct from a guard
#define PTE_R (1UL << 10)
#define PTE_X (1UL << 11)
// Linux LoongArch VM_EXEC permissions also allow loads.
#define PTE_LINUX_EXEC (PTE_R | PTE_X)
#define PTE_FLAGS(p) ((p) & 0xfffUL)
#define PAMASK 0x0000fffffffff000UL
#define PA2PTE(p) ((uint64)(p) & PAMASK)
#define PTE2PA(p) ((p) & PAMASK)
#ifndef __ASSEMBLER__
#define LA_READ(name, csr) static inline uint64 name(void) { uint64 v; asm volatile("csrrd %0, " #csr : "=r"(v)); return v; }
#define LA_WRITE(name, csr) static inline void name(uint64 v) { asm volatile("csrwr %0, " #csr : "+r"(v) :: "memory"); }
LA_READ(la_crmd, 0x0) LA_WRITE(la_set_crmd, 0x0)
LA_READ(la_prmd, 0x1) LA_WRITE(la_set_prmd, 0x1)
LA_READ(la_estat, 0x5) LA_READ(la_badv, 0x7)
LA_READ(la_era, 0x6) LA_WRITE(la_set_era, 0x6)
LA_READ(la_cpuid, 0x20)
LA_READ(la_pgdl, 0x19) LA_WRITE(la_set_pgdl, 0x19)
LA_WRITE(la_set_pgdh, 0x1a)
LA_WRITE(la_set_ecfg, 0x4) LA_READ(la_ecfg, 0x4)
LA_WRITE(la_set_eentry, 0xc) LA_WRITE(la_set_tlbrentry, 0x88)
LA_WRITE(la_set_merrentry, 0x93)
LA_WRITE(la_set_pwcl, 0x1c) LA_WRITE(la_set_pwch, 0x1d)
LA_WRITE(la_set_stlbps, 0x1e) LA_WRITE(la_set_tlbrehi, 0x8e)
LA_READ(la_asid, 0x18) LA_WRITE(la_set_asid, 0x18) LA_WRITE(la_set_tcfg, 0x41)
LA_WRITE(la_set_ticlr, 0x44) LA_WRITE(la_set_euen, 0x2)
#undef LA_READ
#undef LA_WRITE
static inline void la_set_user_root(uint64 root, uint64 asid)
{
  asm volatile("csrwr %0, 0x19\n\tcsrwr %1, 0x18"
               : "+&r"(root), "+r"(asid) :: "memory");
}
// The sole CPU owns this user root with IRQs masked and the PT lock
// held. Only a previously empty leaf may use this operation. Replacing
// valid mappings and changing permissions still require invalidation.
// Carry the full sibling entry, including NX/NR and COW restrictions.
static inline void
la_publish_new_leaf(uint64 va, const uint64 *entry)
{
  const uint64 *pair = entry - ((va >> 12) & 1);
  uint64 hi = va & ~8191UL;
  uint64 even = pair[0], odd = pair[1], index = 12UL << 24, found;
  // No memory reference (or nested refill) between probe and write.
  // The search preserves PS and selects an existing matching slot.
  asm volatile("dbar 0\n\t"
               "csrwr %0, 0x11\n\tcsrwr %1, 0x12\n\tcsrwr %2, 0x13\n\t"
               "csrwr %3, 0x10\n\ttlbsrch\n\tcsrrd %4, 0x10\n\t"
               "srli.d %4, %4, 31\n\tbnez %4, 1f\n\t"
               "tlbwr\n\tb 2f\n"
               "1:\ttlbfill\n"
               "2:\tcsrwr %3, 0x10\n\tcsrwr %0, 0x11\n\t"
               "csrwr %1, 0x12\n\tcsrwr %2, 0x13"
               : "+&r"(hi), "+&r"(even), "+&r"(odd), "+&r"(index),
                 "=&r"(found) :: "memory");
}
static inline uint64 la_cpucfg(uint64 n) { uint64 v; asm volatile("cpucfg %0, %1" : "=r"(v) : "r"(n)); return v; }
static inline uint64 r_time(void) { uint64 v; asm volatile("rdtime.d %0, $zero" : "=r"(v)); return v; }
// Exchange only CRMD.IE, preserving all other mode bits in hardware.
static inline uint64 la_irq_exchange(uint64 value)
{
  // CSRXCHG encodes r0/r1 as different CSR operations. Pin its mask
  // to a caller-saved temporary even when LTO allocates the return register.
  register uint64 mask asm("$t0") = 4;
  asm volatile("csrxchg %0, %1, 0x0" : "+r"(value) : "r"(mask) : "memory");
  return value;
}
static inline int arch_irq_save(void) { return !!(la_irq_exchange(0) & 4); }
static inline int intr_get(void) { return !!(la_crmd() & 4); }
static inline void intr_on(void) { la_irq_exchange(4); }
static inline void intr_off(void) { la_irq_exchange(0); }
static inline uint64 r_tp(void) { uint64 v; asm volatile("move %0, $tp" : "=r"(v)); return v; }
static inline void w_tp(uint64 v) { asm volatile("move $tp, %0" :: "r"(v)); }
static inline uint64 r_sp(void) { uint64 v; asm volatile("move %0, $sp" : "=r"(v)); return v; }
static inline uint64 r_ra(void) { uint64 v; asm volatile("move %0, $ra" : "=r"(v)); return v; }
static inline void io_fence(void) { asm volatile("dbar 0" ::: "memory"); }
// Local CPU only; cross-CPU synchronization belongs to arch_tlb_flush().
static inline void arch_tlb_flush_local_all(void) { asm volatile("invtlb 0x0, $zero, $zero" ::: "memory"); }
static inline void icache_fence(void) { asm volatile("ibar 0" ::: "memory"); }
static inline uint64 kva_to_pa(uint64 v) { return v & 0x0000ffffffffffffUL; }
static inline uint64 pa_to_kva(uint64 v) { return (v & 0x0000ffffffffffffUL) | 0x9000000000000000UL; }
static inline uint64 pte_leaf(uint64 pa, uint64 perm) {
  return PA2PTE(pa) | (perm & 0xfffUL) | PTE_V | PTE_P | PTE_MAT |
    ((perm & PTE_W) ? PTE_D : 0) |
    ((perm & PTE_R) ? 0 : (1UL << 61)) | ((perm & PTE_X) ? 0 : (1UL << 62));
}
// All ordinary writable leaves start dirty. A clear D with logical W
// deliberately requests the page-modification exception for COW.
static inline int pte_is_cow(uint64 pte) { return (pte & (PTE_W | PTE_D)) == PTE_W; }
static inline int pte_can_write(uint64 pte) { return !!(pte & PTE_W); }
static inline uint64 pte_as_cow(uint64 pte) { return pte & ~PTE_D; }
// Preserve PA, PLV and MAT; D/NR/NX must follow the new software R/W/X bits.
static inline uint64 pte_reprotect(uint64 pte, uint64 rwx) {
  rwx &= PTE_R | PTE_W | PTE_X;
  if (!rwx)
    return (pte & ~(PTE_R | PTE_W | PTE_X | PTE_D | PTE_U | (1UL << 61))) |
      PTE_R | PTE_NONE | (1UL << 62);
  return (pte & ~(PTE_R | PTE_W | PTE_X | PTE_D | PTE_NONE | (1UL << 61) | (1UL << 62))) |
    rwx | ((rwx & PTE_W) ? PTE_D : 0) |
    ((rwx & PTE_R) ? 0 : (1UL << 61)) | ((rwx & PTE_X) ? 0 : (1UL << 62)) |
    ((pte & PTE_NONE) ? PTE_U : 0);
}
static inline int pte_is_leaf(uint64 p) { return !!(p & PTE_P); }
static inline int pte_is_user(uint64 p) { return (p & PTE_U) == PTE_U; }
#define ELF_MACHINE 258
#define LINUX_CLONE_CHILD_TID_ARG 3
#define LINUX_CLONE_TLS_ARG 4
#define ARCH_NAME "loongarch64"
#define LINUX_INTERP "/lib64/ld-linux-loongarch-lp64d.so.1"
#define LINUX_INTERP_IMAGE "/glibc/lib/ld-linux-loongarch-lp64d.so.1"
#endif
#endif
