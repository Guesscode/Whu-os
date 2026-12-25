#include "param.h"
.section .text.entry
.globl _entry
_entry:
        li a2, 0
        j setup
.globl _secondary_entry
_secondary_entry:
        li a2, 1
setup:
        csrci sstatus, 2
        la t0, boot_early_park
        csrw stvec, t0
        mv tp, a0
        li t0, NCPU
        bgeu tp, t0, boot_bad_cpu
        // OpenSBI enters at the physical load address. PC-relative symbols
        // are physical until this jump to the supervisor half of Sv39.
        lla t0, early_root
        srli t0, t0, 12
        li t1, (8 << 60)
        or t0, t0, t1
        sfence.vma
        csrw satp, t0
        sfence.vma
        lla t0, .Lvirtual
        li t1, 0xffffffc000000000
        add t0, t0, t1
        jr t0
.Lvirtual:
        la sp, stack0
        addi t0, tp, 1
        slli t0, t0, 13
        add sp, sp, t0
        call start
        j boot_early_park

// Bootstrap only. The temporary identity leaf covers the physical entry.
// kvminithart installs the final permission-checked mappings before U mode.
.section .rodata.bootstrap,"a",@progbits
.balign 4096
early_root:
        .zero 16
        .quad (2 << 28) | 0xcf
        .zero (253 * 8)
        .set ppn, 0
        .rept 256
        .quad (ppn << 28) | 0xcf
        .set ppn, ppn + 1
        .endr
