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
        la sp, stack0
        addi t0, tp, 1
        slli t0, t0, 13
        add sp, sp, t0
        call start
        j boot_early_park
