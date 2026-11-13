.section .text.bootvec,"ax"
.globl boot_early_park
.globl boot_bad_cpu
.balign 64
boot_early_park:
        idle 0
        b boot_early_park
boot_bad_cpu:
        la.global $t0, cpu_error
        li.d $t1, 0x800000001fe001e0
2:      ld.bu $t2, $t0, 0
        beqz $t2, boot_early_park
        li.w $t4, 1000000
3:      ld.bu $t3, $t1, 5
        andi $t3, $t3, 0x20
        bnez $t3, 4f
        addi.w $t4, $t4, -1
        bnez $t4, 3b
        b boot_early_park
4:      st.b $t2, $t1, 0
        addi.d $t0, $t0, 1
        b 2b
.balign 64
.globl boot_early_vector
boot_early_vector:
        la.global $t0, boot_early_park
        csrwr $t0, 0xc
        la.global $sp, boot_exception_stack
        addi.d $t0, $tp, 1
        slli.d $t0, $t0, 11
        add.d $sp, $sp, $t0
        csrrd $a0, 0x5
        csrrd $a1, 0x6
        csrrd $a2, 0x7
        bl boot_fault
        b boot_early_park
.section .rodata
cpu_error: .asciz "\nBOOT-FAIL: CPU ID exceeds profile capacity\n"
