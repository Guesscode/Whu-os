// Capture and check the kernel entry before changing a0/a1/sp. No libc or data.
#if defined(__loongarch__)
.globl _start
_start:
  move $a2, $sp
  bnez $a0, fail
  bnez $a1, fail
  andi $t0, $a2, 15
  bnez $t0, fail
  ld.d $t0, $a2, 0
  li.d $t1, 8
  bgeu $t0, $t1, fail
  addi.d $t0, $t0, 2
  slli.d $t0, $t0, 3
  add.d $t0, $a2, $t0
  li.d $t2, 16
1:
  beqz $t2, fail
  addi.d $t2, $t2, -1
  ld.d $t1, $t0, 0
  addi.d $t0, $t0, 8
  bnez $t1, 1b
  li.d $t2, 16
  li.d $t3, 0
  li.d $t4, 0
2:
  beqz $t2, fail
  addi.d $t2, $t2, -1
  ld.d $t1, $t0, 0
  ld.d $t5, $t0, 8
  addi.d $t0, $t0, 16
  beqz $t1, 3f
  li.d $t6, 7
  bne $t1, $t6, 4f
  move $t3, $t5
4:
  li.d $t6, 9
  bne $t1, $t6, 2b
  move $t4, $t5
  b 2b
3:
  beqz $t3, fail
  beqz $t4, fail
  la.pcrel $a0, finalizer
  jr $t4
finalizer:
  li.d $a0, 42
  jr $ra
fail:
  li.d $a0, 41
  li.d $a7, 93
  syscall 0
5: b 5b
#else
.globl _start
_start:
  mv a2, sp
  bnez a0, fail
  bnez a1, fail
  andi t0, a2, 15
  bnez t0, fail
  ld t0, 0(a2)
  li t1, 8
  bgeu t0, t1, fail
  addi t0, t0, 2
  slli t0, t0, 3
  add t0, a2, t0
  li t2, 16
1:
  beqz t2, fail
  addi t2, t2, -1
  ld t1, 0(t0)
  addi t0, t0, 8
  bnez t1, 1b
  li t2, 16
  li t3, 0
  li t4, 0
2:
  beqz t2, fail
  addi t2, t2, -1
  ld t1, 0(t0)
  ld t5, 8(t0)
  addi t0, t0, 16
  beqz t1, 3f
  li t6, 7
  bne t1, t6, 4f
  mv t3, t5
4:
  li t6, 9
  bne t1, t6, 2b
  mv t4, t5
  j 2b
3:
  beqz t3, fail
  beqz t4, fail
  lla a0, finalizer
  jr t4
finalizer:
  li a0, 42
  ret
fail:
  li a0, 41
  li a7, 93
  ecall
5: j 5b
#endif
