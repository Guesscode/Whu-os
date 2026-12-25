#if defined(__loongarch__)
.globl _start
_start:
  li.d $t0, 123
  bne $s0, $t0, fail
  li.d $a0, 299
  b done
fail:
  li.d $a0, 44
done:
  li.d $a7, 93
  syscall 0
1: b 1b
#else
.globl _start
_start:
  li t0, 123
  bne s0, t0, fail
  li a0, 299  # Linux exit 截取低 8 位，父进程应观察到 43
  j done
fail:
  li a0, 44
done:
  li a7, 93
  ecall
1: j 1b

#endif
