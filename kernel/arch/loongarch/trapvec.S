#include "context.h"
.section trampsec,"ax"
.balign 4096
.globl trampoline, uservec, userret
trampoline:
uservec:
        csrwr $t0, 0x30
        st.d $t1, $t0, TF_T1
        st.d $t2, $t0, TF_T2
        ld.d $t2, $t0, TF_USER_START
        beqz $t2, 1f
        rdtime.d $t1, $zero
        sub.d $t1, $t1, $t2
        ld.d $t2, $t0, TF_USER_RUNTIME
        add.d $t1, $t1, $t2
        st.d $t1, $t0, TF_USER_RUNTIME
1:
        st.d $ra, $t0, TF_RA
        st.d $tp, $t0, TF_TP
        st.d $sp, $t0, TF_SP
        st.d $a0, $t0, TF_A0
        st.d $a1, $t0, TF_A1
        st.d $a2, $t0, TF_A2
        st.d $a3, $t0, TF_A3
        st.d $a4, $t0, TF_A4
        st.d $a5, $t0, TF_A5
        st.d $a6, $t0, TF_A6
        st.d $a7, $t0, TF_A7
        st.d $t3, $t0, TF_T3
        st.d $t4, $t0, TF_T4
        st.d $t5, $t0, TF_T5
        st.d $t6, $t0, TF_T6
        st.d $t7, $t0, TF_T7
        st.d $t8, $t0, TF_T8
        st.d $r21, $t0, TF_R21
        st.d $fp, $t0, TF_FP
        st.d $s0, $t0, TF_S0
        st.d $s1, $t0, TF_S1
        st.d $s2, $t0, TF_S2
        st.d $s3, $t0, TF_S3
        st.d $s4, $t0, TF_S4
        st.d $s5, $t0, TF_S5
        st.d $s6, $t0, TF_S6
        st.d $s7, $t0, TF_S7
        st.d $s8, $t0, TF_S8
        csrrd $t1, 0x30
        st.d $t1, $t0, TF_T0
        csrwr $t0, 0x30
        csrrd $t0, 0x30
        fst.d $f0, $t0, 288
        fst.d $f1, $t0, 296
        fst.d $f2, $t0, 304
        fst.d $f3, $t0, 312
        fst.d $f4, $t0, 320
        fst.d $f5, $t0, 328
        fst.d $f6, $t0, 336
        fst.d $f7, $t0, 344
        fst.d $f8, $t0, 352
        fst.d $f9, $t0, 360
        fst.d $f10, $t0, 368
        fst.d $f11, $t0, 376
        fst.d $f12, $t0, 384
        fst.d $f13, $t0, 392
        fst.d $f14, $t0, 400
        fst.d $f15, $t0, 408
        fst.d $f16, $t0, 416
        fst.d $f17, $t0, 424
        fst.d $f18, $t0, 432
        fst.d $f19, $t0, 440
        fst.d $f20, $t0, 448
        fst.d $f21, $t0, 456
        fst.d $f22, $t0, 464
        fst.d $f23, $t0, 472
        fst.d $f24, $t0, 480
        fst.d $f25, $t0, 488
        fst.d $f26, $t0, 496
        fst.d $f27, $t0, 504
        fst.d $f28, $t0, 512
        fst.d $f29, $t0, 520
        fst.d $f30, $t0, 528
        fst.d $f31, $t0, 536
        movfcsr2gr $t1, $fcsr0
        st.d $t1, $t0, TF_FCSR
        movcf2gr $t1, $fcc0
        st.b $t1, $t0, 552
        movcf2gr $t1, $fcc1
        st.b $t1, $t0, 553
        movcf2gr $t1, $fcc2
        st.b $t1, $t0, 554
        movcf2gr $t1, $fcc3
        st.b $t1, $t0, 555
        movcf2gr $t1, $fcc4
        st.b $t1, $t0, 556
        movcf2gr $t1, $fcc5
        st.b $t1, $t0, 557
        movcf2gr $t1, $fcc6
        st.b $t1, $t0, 558
        movcf2gr $t1, $fcc7
        st.b $t1, $t0, 559
        // Kernel C uses no FP. Scheduler and frame replacement clear this.
        li.w $t1, 1
        st.d $t1, $t0, TF_FP_LIVE
        csrrd $t1, 0x6
        st.d $t1, $t0, TF_EPC
        // The task's supervisor stack is permanently mapped through PGDH.
        ld.d $sp, $t0, TF_KERNEL_SP
        ld.d $tp, $t0, TF_KERNEL_HARTID
        bl usertrap
userret:
        csrrd $t0, 0x30
        li.w $t1, 1
        csrwr $t1, 0x2
        ld.d $t1, $t0, TF_FP_LIVE
        bnez $t1, .Lfp_restored
        ld.d $t1, $t0, TF_FCSR
        movgr2fcsr $fcsr0, $t1
        fld.d $f0, $t0, 288
        fld.d $f1, $t0, 296
        fld.d $f2, $t0, 304
        fld.d $f3, $t0, 312
        fld.d $f4, $t0, 320
        fld.d $f5, $t0, 328
        fld.d $f6, $t0, 336
        fld.d $f7, $t0, 344
        fld.d $f8, $t0, 352
        fld.d $f9, $t0, 360
        fld.d $f10, $t0, 368
        fld.d $f11, $t0, 376
        fld.d $f12, $t0, 384
        fld.d $f13, $t0, 392
        fld.d $f14, $t0, 400
        fld.d $f15, $t0, 408
        fld.d $f16, $t0, 416
        fld.d $f17, $t0, 424
        fld.d $f18, $t0, 432
        fld.d $f19, $t0, 440
        fld.d $f20, $t0, 448
        fld.d $f21, $t0, 456
        fld.d $f22, $t0, 464
        fld.d $f23, $t0, 472
        fld.d $f24, $t0, 480
        fld.d $f25, $t0, 488
        fld.d $f26, $t0, 496
        fld.d $f27, $t0, 504
        fld.d $f28, $t0, 512
        fld.d $f29, $t0, 520
        fld.d $f30, $t0, 528
        fld.d $f31, $t0, 536
        ld.bu $t1, $t0, 552
        movgr2cf $fcc0, $t1
        ld.bu $t1, $t0, 553
        movgr2cf $fcc1, $t1
        ld.bu $t1, $t0, 554
        movgr2cf $fcc2, $t1
        ld.bu $t1, $t0, 555
        movgr2cf $fcc3, $t1
        ld.bu $t1, $t0, 556
        movgr2cf $fcc4, $t1
        ld.bu $t1, $t0, 557
        movgr2cf $fcc5, $t1
        ld.bu $t1, $t0, 558
        movgr2cf $fcc6, $t1
        ld.bu $t1, $t0, 559
        movgr2cf $fcc7, $t1
.Lfp_restored:
        ld.d $ra, $t0, TF_RA
        ld.d $tp, $t0, TF_TP
        ld.d $sp, $t0, TF_SP
        ld.d $a0, $t0, TF_A0
        ld.d $a1, $t0, TF_A1
        ld.d $a2, $t0, TF_A2
        ld.d $a3, $t0, TF_A3
        ld.d $a4, $t0, TF_A4
        ld.d $a5, $t0, TF_A5
        ld.d $a6, $t0, TF_A6
        ld.d $a7, $t0, TF_A7
        ld.d $t2, $t0, TF_T2
        ld.d $t3, $t0, TF_T3
        ld.d $t4, $t0, TF_T4
        ld.d $t5, $t0, TF_T5
        ld.d $t6, $t0, TF_T6
        ld.d $t7, $t0, TF_T7
        ld.d $t8, $t0, TF_T8
        ld.d $r21, $t0, TF_R21
        ld.d $fp, $t0, TF_FP
        ld.d $s0, $t0, TF_S0
        ld.d $s1, $t0, TF_S1
        ld.d $s2, $t0, TF_S2
        ld.d $s3, $t0, TF_S3
        ld.d $s4, $t0, TF_S4
        ld.d $s5, $t0, TF_S5
        ld.d $s6, $t0, TF_S6
        ld.d $s7, $t0, TF_S7
        ld.d $s8, $t0, TF_S8
        ld.d $t1, $t0, TF_USER_START
        beqz $t1, 1f
        rdtime.d $t1, $zero
        st.d $t1, $t0, TF_USER_START
1:
        ld.d $t1, $t0, TF_T1
        ld.d $t0, $t0, TF_T0
        ertn
.section .text.kernelvec,"ax"
.balign 4096
.globl kernelvec
kernelvec:
        addi.d $sp, $sp, -256
        st.d $ra, $sp, 0
        st.d $tp, $sp, 8
        st.d $sp, $sp, 16
        st.d $a0, $sp, 24
        st.d $a1, $sp, 32
        st.d $a2, $sp, 40
        st.d $a3, $sp, 48
        st.d $a4, $sp, 56
        st.d $a5, $sp, 64
        st.d $a6, $sp, 72
        st.d $a7, $sp, 80
        st.d $t0, $sp, 88
        st.d $t1, $sp, 96
        st.d $t2, $sp, 104
        st.d $t3, $sp, 112
        st.d $t4, $sp, 120
        st.d $t5, $sp, 128
        st.d $t6, $sp, 136
        st.d $t7, $sp, 144
        st.d $t8, $sp, 152
        st.d $r21, $sp, 160
        st.d $fp, $sp, 168
        st.d $s0, $sp, 176
        st.d $s1, $sp, 184
        st.d $s2, $sp, 192
        st.d $s3, $sp, 200
        st.d $s4, $sp, 208
        st.d $s5, $sp, 216
        st.d $s6, $sp, 224
        st.d $s7, $sp, 232
        st.d $s8, $sp, 240
        bl kerneltrap
        ld.d $ra, $sp, 0
        ld.d $tp, $sp, 8
        ld.d $a0, $sp, 24
        ld.d $a1, $sp, 32
        ld.d $a2, $sp, 40
        ld.d $a3, $sp, 48
        ld.d $a4, $sp, 56
        ld.d $a5, $sp, 64
        ld.d $a6, $sp, 72
        ld.d $a7, $sp, 80
        ld.d $t0, $sp, 88
        ld.d $t1, $sp, 96
        ld.d $t2, $sp, 104
        ld.d $t3, $sp, 112
        ld.d $t4, $sp, 120
        ld.d $t5, $sp, 128
        ld.d $t6, $sp, 136
        ld.d $t7, $sp, 144
        ld.d $t8, $sp, 152
        ld.d $r21, $sp, 160
        ld.d $fp, $sp, 168
        ld.d $s0, $sp, 176
        ld.d $s1, $sp, 184
        ld.d $s2, $sp, 192
        ld.d $s3, $sp, 200
        ld.d $s4, $sp, 208
        ld.d $s5, $sp, 216
        ld.d $s6, $sp, 224
        ld.d $s7, $sp, 232
        ld.d $s8, $sp, 240
        addi.d $sp, $sp, 256
        ertn
.section .text.tlbrefill,"ax"
.balign 4096
.globl handle_tlbr
handle_tlbr:
        csrwr $t0, 0x8b
        // Refill runs in direct-address mode. Match arch_vm_activate's
        // three 9-bit directory indexes above the 4 KiB leaf table.
        // SAVE0 belongs to uservec. Keep the other scratch in SAVE1.
        csrwr $t1, 0x31
        csrrd $t0, 0x1b
        // walk() publishes only zero or PA | PTE_V at directory levels.
        // PGD is aligned. Subsequent bases retain the valid bit, so
        // subtract it in the load displacement to keep each read aligned.
        .macro load_directory high, low, offset
        csrrd $t1, 0x89
        bstrpick.d $t1, $t1, \high, \low
        alsl.d $t0, $t1, $t0, 3
        ld.d $t0, $t0, \offset
        beqz $t0, refill_invalid
        .endm
        load_directory 47, 39, 0
        load_directory 38, 30, -1
        load_directory 29, 21, -1
        .purgem load_directory
        // QEMU 9.2/10.0 LDPTE masks leaf entries to 48 bits, losing NR/NX.
        // Load the complete even/odd pair; arch_vm_activate fixes PS at 12.
        csrrd $t1, 0x89
        bstrpick.d $t1, $t1, 20, 13
        alsl.d $t0, $t1, $t0, 4
        ld.d $t1, $t0, -1
        csrwr $t1, 0x8c
        ld.d $t1, $t0, 7
        csrwr $t1, 0x8d
        // SAVE2 is optional. A zero budget permits general replacement.
        // No stack or memory access is allowed during placement.
        csrrd $t0, 0x21
        andi $t0, $t0, 15
        sltui $t0, $t0, 3
        bnez $t0, refill_auto
        csrrd $t0, 0x32
        andi $t1, $t0, 255
        beqz $t1, refill_rotate
        addi.d $t0, $t0, -1
        csrwr $t0, 0x32
        // csrwr returns the old hint. Decode its TLBIDX template.
        bstrpick.d $t1, $t0, 39, 8
        bltz $t0, refill_mtlb
        csrrd $t0, 0x89
        bstrpick.d $t0, $t0, 20, 13
        or $t1, $t1, $t0
refill_indexed:
        csrwr $t1, 0x10
        tlbwr
        csrwr $t1, 0x10
        csrrd $t1, 0x31
        csrrd $t0, 0x8b
        ertn
refill_mtlb:
        // The budget also rotates through this owner's sixteen entries.
        bstrins.d $t1, $t0, 3, 0
        b refill_indexed
refill_rotate:
        // No active way reservation. On a probed CPU use a local
        // 11-bit cursor. Step by one way plus one set, so the chosen
        // way advances both on same-set misses and every 256 misses
        // of a sequential stream. The address always supplies the set.
        csrrd $t0, 0x21
        andi $t0, $t0, 15
        sltui $t0, $t0, 4
        bnez $t0, refill_auto
        csrrd $t1, 0x33
        beqz $t1, refill_auto
        addi.d $t0, $t1, 257
        bstrins.d $t1, $t0, 10, 0
        csrwr $t1, 0x33
        csrrd $t0, 0x89
        bstrpick.d $t0, $t0, 20, 13
        bstrins.d $t1, $t0, 7, 0
        b refill_indexed
refill_auto:
        csrrd $t1, 0x31
        tlbfill
        csrrd $t0, 0x8b
        ertn

refill_invalid:
        // 填入无效 leaf，将缺目录访问转换为普通 PIF/PIL/PIS。
        // Never follow a missing directory.
        csrrd $t1, 0x31
        csrwr $zero, 0x8c
        csrwr $zero, 0x8d
        tlbfill
        csrrd $t0, 0x8b
        ertn
