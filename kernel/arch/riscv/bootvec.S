.section .text.bootvec,"ax"
.globl boot_early_park
.globl boot_bad_cpu
.balign 4
boot_early_park:
        wfi
        j boot_early_park

# No usable per-CPU stack exists for an out-of-range hart.
boot_bad_cpu:
        la t0, cpu_error
        li t1, 0x10000000
2:      lbu t2, 0(t0)
        beqz t2, boot_early_park
        li t4, 1000000
3:      lbu t3, 5(t1)
        andi t3, t3, 0x20
        bnez t3, 4f
        addi t4, t4, -1
        bnez t4, 3b
        j boot_early_park
4:      sb t2, 0(t1)
        addi t0, t0, 1
        j 2b

.balign 4
.globl boot_early_vector
boot_early_vector:
        la t0, boot_early_park
        csrw stvec, t0
        la sp, boot_exception_stack
        addi t0, tp, 1
        slli t0, t0, 11
        add sp, sp, t0
        csrr a0, scause
        csrr a1, sepc
        csrr a2, stval
        call boot_fault
        j boot_early_park
.section .rodata
cpu_error: .asciz "\nBOOT-FAIL: CPU ID exceeds profile capacity\n"
