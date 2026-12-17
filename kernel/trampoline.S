        #
        # low-level code to handle traps from user space into
        # the kernel, and returns from kernel to user.
        #
        # Each task root maps this aligned page at TRAMPOLINE with
        # supervisor execute permission.
        #

#include "arch.h"
#include "arch/riscv/context.h"
#include "memlayout.h"
#include "syscall.h"

.section trampsec
.globl trampoline
.globl usertrap
trampoline:
.align 4
.globl uservec
uservec:    
	#
        # trap.c sets stvec to point here, so
        # traps from user space start here,
        # in supervisor mode, but with a
        # user page table.
        #

        # sscratch contains this task's supervisor-only trapframe slot.
        # Swap user a0 into sscratch while obtaining the slot address.
        csrrw a0, sscratch, a0

        # Charge the completed user interval before any shortcut can return.
        sd t0, TF_T0(a0)
        sd t1, TF_T1(a0)
        ld t1, TF_USER_START(a0)
        beqz t1, 1f
        rdtime t0
        sub t0, t0, t1
        ld t1, TF_USER_RUNTIME(a0)
        add t0, t0, t1
        sd t0, TF_USER_RUNTIME(a0)
1:

        # Fast CLOCK_MONOTONIC when the current result fits a writable user
        # page certified at the last full return. Other calls, interrupts and
        # faults take the normal entry with all registers intact.
        li t0, LINUX_SYS_clock_gettime
        bne a7, t0, .Lclock_miss
        ld t0, TF_CLOCK_HZ(a0)
        beqz t0, .Lclock_miss
        csrr t0, scause
        addi t0, t0, -8
        bnez t0, .Lclock_miss
        csrr t0, sscratch
        addi t0, t0, -1
        bnez t0, .Lclock_miss
        andi t0, a1, 7
        bnez t0, .Lclock_miss
        ld t0, TF_CLOCK_PAGE(a0)
        sub t0, a1, t0
        li t1, 4096 - 16
        bgtu t0, t1, .Lclock_miss

        sd t2, TF_T2(a0)
        # Read a fresh tick on every call. Reuse the exact quotient only
        # while the counter remains within the last computed second.
        rdtime t0
        ld t1, TF_CLOCK_BASE(a0)
        sub t0, t0, t1
        ld t1, TF_CLOCK_HZ(a0)
        bgeu t0, t1, .Lclock_new_second
        ld t2, TF_CLOCK_SECONDS(a0)
.Lclock_nanoseconds:
        ld t1, TF_CLOCK_NS_SCALE(a0)
        beqz t1, .Lclock_fraction
        mul t0, t0, t1
        j .Lclock_store
.Lclock_new_second:
        ld t2, TF_CLOCK_BASE(a0)
        add t0, t0, t2
        divu t2, t0, t1
        sd t2, TF_CLOCK_SECONDS(a0)
        mul t1, t2, t1
        sd t1, TF_CLOCK_BASE(a0)
        sub t0, t0, t1
        j .Lclock_nanoseconds
.Lclock_fraction:
        li t1, 1000000000
        mul t0, t0, t1
        ld t1, TF_CLOCK_HZ(a0)
        divu t0, t0, t1
.Lclock_store:
        # The entire timespec is in the certified writable page. Use its
        # supervisor alias with the original user offset.
        ld t1, TF_CLOCK_ALIAS_DELTA(a0)
        add t1, a1, t1
        sd t2, 0(t1)
        sd t0, 8(t1)
        ld t0, TF_CLOCK_WRITES(a0)
        addi t0, t0, 1
        sd t0, TF_CLOCK_WRITES(a0)
        csrr t0, sepc
        addi t0, t0, 4
        csrw sepc, t0
        csrw sscratch, a0
        ld t0, TF_USER_START(a0)
        beqz t0, 1f
        rdtime t0
        sd t0, TF_USER_START(a0)
1:
        ld t0, TF_T0(a0)
        ld t1, TF_T1(a0)
        ld t2, TF_T2(a0)
        li a0, 0
        sret

.Lclock_miss:
        # t0 and t1 are already saved at entry.
        sd ra, 40(a0)
        sd sp, 48(a0)
        sd gp, 56(a0)
        sd tp, 64(a0)
        sd t2, 88(a0)
        sd s0, 96(a0)
        sd a1, 120(a0)
        sd a2, 128(a0)
        sd a3, 136(a0)
        sd a4, 144(a0)
        sd a5, 152(a0)
        sd a6, 160(a0)
        sd a7, 168(a0)
        sd t3, 256(a0)
        sd t4, 264(a0)
        sd t5, 272(a0)
        sd t6, 280(a0)

	# save the user a0 in p->trapframe->a0
        csrr t0, sscratch
        sd t0, 112(a0)

        # The C helper preserves s1-s11 by the calling convention and uses no
        # floating point. s0 is saved above because it holds the trapframe here.
        li t0, LINUX_SYS_clock_gettime
        beq a7, t0, .Ltry_ready
        li t0, LINUX_SYS_gettimeofday
        beq a7, t0, .Ltry_ready
        li t0, LINUX_SYS_getpid
        beq a7, t0, .Ltry_ready
        li t0, LINUX_SYS_getppid
        beq a7, t0, .Ltry_ready
        li t0, LINUX_SYS_gettid
        beq a7, t0, .Ltry_ready
        li t0, LINUX_SYS_rt_sigaction
        beq a7, t0, .Ltry_ready
        li t0, LINUX_SYS_rt_sigprocmask
        beq a7, t0, .Ltry_ready
        li t0, LINUX_SYS_pselect6
        beq a7, t0, .Ltry_ready
        li t0, LINUX_SYS_fstat
        beq a7, t0, .Ltry_ready
        li t0, LINUX_SYS_brk
        beq a7, t0, .Ltry_ready
        li t0, LINUX_SYS_lseek
        beq a7, t0, .Ltry_ready
        li t0, LINUX_SYS_pread64
        beq a7, t0, .Ltry_ready
        li t0, LINUX_SYS_read
        beq a7, t0, .Ltry_ready
        li t0, LINUX_SYS_write
        beq a7, t0, .Ltry_ready
        li t0, LINUX_SYS_newfstatat
        beq a7, t0, .Ltry_ready
        li t0, LINUX_SYS_statx
        bne a7, t0, .Lsave_full
.Ltry_ready:
        ld t0, TF_READY_SYSCALL(a0)
        beqz t0, .Lsave_full
        csrr t1, scause
        addi t1, t1, -8
        bnez t1, .Lsave_full
        mv s0, a0
        ld sp, TF_KERNEL_SP(s0)
        ld tp, TF_KERNEL_HARTID(s0)
        jalr t0
        mv t0, a0
        mv a0, s0
        bltz t0, .Lsave_full
        sd t0, TF_A0(a0)
        csrr t0, sepc
        addi t0, t0, 4
        sd t0, TF_EPC(a0)
        csrw sepc, t0
        csrw sscratch, a0
        fence.i
        j .Lrestore_volatile

.Lsave_full:
        sd s1, 104(a0)
        sd s2, 176(a0)
        sd s3, 184(a0)
        sd s4, 192(a0)
        sd s5, 200(a0)
        sd s6, 208(a0)
        sd s7, 216(a0)
        sd s8, 224(a0)
        sd s9, 232(a0)
        sd s10, 240(a0)
        sd s11, 248(a0)
        fsd f0, 288(a0)
        fsd f1, 296(a0)
        fsd f2, 304(a0)
        fsd f3, 312(a0)
        fsd f4, 320(a0)
        fsd f5, 328(a0)
        fsd f6, 336(a0)
        fsd f7, 344(a0)
        fsd f8, 352(a0)
        fsd f9, 360(a0)
        fsd f10, 368(a0)
        fsd f11, 376(a0)
        fsd f12, 384(a0)
        fsd f13, 392(a0)
        fsd f14, 400(a0)
        fsd f15, 408(a0)
        fsd f16, 416(a0)
        fsd f17, 424(a0)
        fsd f18, 432(a0)
        fsd f19, 440(a0)
        fsd f20, 448(a0)
        fsd f21, 456(a0)
        fsd f22, 464(a0)
        fsd f23, 472(a0)
        fsd f24, 480(a0)
        fsd f25, 488(a0)
        fsd f26, 496(a0)
        fsd f27, 504(a0)
        fsd f28, 512(a0)
        fsd f29, 520(a0)
        fsd f30, 528(a0)
        fsd f31, 536(a0)
        frcsr t0
        sd t0, TF_FCSR(a0)
        # The kernel is soft-float. Switching tasks or replacing
        # the saved FP image invalidates this marker before userret.
        li t0, 1
        sd t0, TF_FP_LIVE(a0)

        # initialize kernel stack pointer, from p->trapframe->kernel_sp
        ld sp, 8(a0)

        # make tp hold the current hartid, from p->trapframe->kernel_hartid
        ld tp, 32(a0)

        # load the address of usertrap(), from p->trapframe->kernel_trap
        ld t0, 16(a0)

        # Supervisor mappings are shared in the high half of every root.
        # call usertrap()
        jalr t0

.globl userret
userret:
        # Restore the task using its current address space.

        # flush icache, in case this is the first time
        # we're running this proc on this hart.
        fence.i

        csrr a0, sscratch

        ld t0, TF_FP_LIVE(a0)
        bnez t0, .Lfp_restored
        ld t0, TF_FCSR(a0)
        fscsr t0
        fld f0, 288(a0)
        fld f1, 296(a0)
        fld f2, 304(a0)
        fld f3, 312(a0)
        fld f4, 320(a0)
        fld f5, 328(a0)
        fld f6, 336(a0)
        fld f7, 344(a0)
        fld f8, 352(a0)
        fld f9, 360(a0)
        fld f10, 368(a0)
        fld f11, 376(a0)
        fld f12, 384(a0)
        fld f13, 392(a0)
        fld f14, 400(a0)
        fld f15, 408(a0)
        fld f16, 416(a0)
        fld f17, 424(a0)
        fld f18, 432(a0)
        fld f19, 440(a0)
        fld f20, 448(a0)
        fld f21, 456(a0)
        fld f22, 464(a0)
        fld f23, 472(a0)
        fld f24, 480(a0)
        fld f25, 488(a0)
        fld f26, 496(a0)
        fld f27, 504(a0)
        fld f28, 512(a0)
        fld f29, 520(a0)
        fld f30, 528(a0)
        fld f31, 536(a0)
.Lfp_restored:

        ld s1, 104(a0)
        ld s2, 176(a0)
        ld s3, 184(a0)
        ld s4, 192(a0)
        ld s5, 200(a0)
        ld s6, 208(a0)
        ld s7, 216(a0)
        ld s8, 224(a0)
        ld s9, 232(a0)
        ld s10, 240(a0)
        ld s11, 248(a0)
.Lrestore_volatile:
        ld ra, 40(a0)
        ld sp, 48(a0)
        ld gp, 56(a0)
        ld tp, 64(a0)
        ld t1, 80(a0)
        ld t2, 88(a0)
        ld s0, 96(a0)
        ld a1, 120(a0)
        ld a2, 128(a0)
        ld a3, 136(a0)
        ld a4, 144(a0)
        ld a5, 152(a0)
        ld a6, 160(a0)
        ld a7, 168(a0)
        ld t3, 256(a0)
        ld t4, 264(a0)
        ld t5, 272(a0)
        ld t6, 280(a0)

        ld t0, TF_USER_START(a0)
        beqz t0, 1f
        rdtime t0
        sd t0, TF_USER_START(a0)
1:
        ld t0, TF_T0(a0)
	# restore user a0
        ld a0, 112(a0)
        
        # return to user mode and user pc.
        # prepare_return() sets up sstatus and sepc.
        sret
