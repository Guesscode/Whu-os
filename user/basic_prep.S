#if defined(__loongarch__)
.section .text
.globl _start
_start:
  move $s0, $sp
  ld.d $s1, $s0, 16
  beqz $s1, fail
  addi.d $sp, $sp, -144
  move $t0, $s1
  move $t1, $sp
  li.d $t2, 0
1:
  ld.bu $t3, $t0, 0
  beqz $t3, 2f
  li.d $t4, 47
  bne $t3, $t4, 3f
  sub.d $t2, $t1, $sp
3:
  st.b $t3, $t1, 0
  addi.d $t0, $t0, 1
  addi.d $t1, $t1, 1
  addi.d $t4, $sp, 127
  bltu $t1, $t4, 1b
  b fail
2:
  beqz $t2, fail
  add.d $t1, $sp, $t2
  st.b $zero, $t1, 0
  move $a0, $sp
  li.d $a7, 49
  syscall 0
  blt $a0, $zero, fail
  move $a0, $s1
  addi.d $a1, $s0, 16
  li.d $a2, 0
  li.d $a7, 221
  syscall 0
fail:
  li.d $a0, 127
  li.d $a7, 94
  syscall 0
4: b 4b
#else
# Linux-ABI launcher: chdir to the case's directory, then exec the case.
# The caller's argv is ["basic_prep", absolute_case_path, NULL].
.section .text
.globl _start
_start:
  mv s0, sp
  ld s1, 16(s0)
  beqz s1, fail
  addi sp, sp, -144
  mv t0, s1
  mv t1, sp
  li t2, 0
1:
  lbu t3, 0(t0)
  beqz t3, 2f
  li t4, 47
  bne t3, t4, 3f
  sub t2, t1, sp
3:
  sb t3, 0(t1)
  addi t0, t0, 1
  addi t1, t1, 1
  addi t4, sp, 127
  bltu t1, t4, 1b
  j fail
2:
  beqz t2, fail
  add t1, sp, t2
  sb zero, 0(t1)
  mv a0, sp
  li a7, 49               # chdir
  ecall
  bltz a0, fail
  mv a0, s1
  addi a1, s0, 16         # argv starting at the case path
  li a2, 0
  li a7, 221              # execve
  ecall
fail:
  li a0, 127
  li a7, 94
  ecall
4: j 4b

#endif
