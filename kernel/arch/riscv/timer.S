.section .text
.balign 4
.globl arch_probe_sstc
arch_probe_sstc:
        csrr t1, stvec
        la t0, probe_fault
        csrw stvec, t0
        li a0, 1
        li t0, -1
probe_csr:
        csrw 0x14d, t0
        csrw stvec, t1
        ret
.balign 4
probe_fault:
        csrr t0, scause
        li t2, 2
        bne t0, t2, probe_fatal
        csrr t0, sepc
        la t2, probe_csr
        bne t0, t2, probe_fatal
        addi t0, t0, 4
        csrw sepc, t0
        li a0, 0
        sret
probe_fatal:
        csrw stvec, t1
        j boot_early_vector
