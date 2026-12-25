#if defined(__loongarch__)
.globl _start
_start:
  la.pcrel $t0, canary
  ld.d $t0, $t0, 0
  li.d $t1, 987
  bne $t0, $t1, fail
  la.pcrel $t0, tail_canary
  ld.d $t0, $t0, 0
  li.d $t1, 654
  bne $t0, $t1, fail
  la.pcrel $t0, zero_area
  ld.d $t0, $t0, 0
  bnez $t0, fail
  ld.d $t0, $sp, 0
  addi.d $t0, $t0, 2
  slli.d $t0, $t0, 3
  add.d $t0, $sp, $t0
1:
  ld.d $t1, $t0, 0
  addi.d $t0, $t0, 8
  bnez $t1, 1b
  li.d $t2, 0
  li.d $t3, 0
2:
  ld.d $t1, $t0, 0
  ld.d $t4, $t0, 8
  addi.d $t0, $t0, 16
  beqz $t1, 3f
  li.d $t5, 7
  bne $t1, $t5, 4f
  move $t2, $t4
4:
  li.d $t5, 9
  bne $t1, $t5, 2b
  move $t3, $t4
  b 2b
3:
  beqz $t2, fail
  beqz $t3, fail
  li.d $s0, 123
  jr $t3
fail:
  li.d $a0, 1
  li.d $a7, 93
  syscall 0
5: b 5b
.data
.align 3
canary: .dword 987
.fill 3072, 1, 0x5a
tail_canary: .dword 654
.bss
.align 3
zero_area: .space 64
#else
.globl _start
_start:
  lla t0, canary
  ld t0, 0(t0)
  li t1, 987
  bne t0, t1, fail
  lla t0, tail_canary
  ld t0, 0(t0)
  li t1, 654
  bne t0, t1, fail
  lla t0, zero_area
  ld t0, 0(t0)
  bnez t0, fail
  ld t0, 0(sp)
  addi t0, t0, 2
  slli t0, t0, 3
  add t0, sp, t0
1:
  ld t1, 0(t0)
  addi t0, t0, 8
  bnez t1, 1b
  li t2, 0
  li t3, 0
2:
  ld t1, 0(t0)
  ld t4, 8(t0)
  addi t0, t0, 16
  beqz t1, 3f
  li t5, 7
  bne t1, t5, 4f
  mv t2, t4
4:
  li t5, 9
  bne t1, t5, 2b
  mv t3, t4
  j 2b
3:
  beqz t2, fail
  beqz t3, fail
  li s0, 123
  jr t3
fail:
  li a0, 1
  li a7, 93
  ecall
5: j 5b

.data
.align 3
canary:
  .dword 987
  .fill 3072, 1, 0x5a
tail_canary:
  .dword 654
.bss
.align 3
zero_area:
  .space 64

#endif
