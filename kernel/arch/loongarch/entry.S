#include "param.h"
.section .text.entry,"ax"
.globl _entry
_entry:
        move $s0, $a0
        move $s1, $a1
        li.w $s4, 0
        b setup
.globl _secondary_entry
_secondary_entry:
        li.w $s4, 1
setup:
        li.d $t0, 0x8000000000000001
        csrwr $t0, 0x180
        li.d $t0, 0x9000000000000011
        csrwr $t0, 0x181
        li.w $t0, 0xb0
        csrwr $t0, 0x0
        csrwr $zero, 0x1
        csrwr $zero, 0x2
        la.global $t0, boot_early_park
        csrwr $t0, 0xc
        csrrd $tp, 0x20
        andi $tp, $tp, 0x1ff
        li.w $t0, NCPU
        bltu $tp, $t0, 1f
        b boot_bad_cpu
1:
        dbar 0
        la.global $sp, boot_stack
        addi.d $t0, $tp, 1
        slli.d $t0, $t0, 13
        add.d $sp, $sp, $t0
        move $a0, $tp
        move $a1, $s0
        move $a2, $s1
        move $a3, $s4
        bl start
        b boot_early_park
