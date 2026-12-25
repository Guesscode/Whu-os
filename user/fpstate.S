#if defined(__loongarch__)
.text
.balign 4
.globl fp_seed,fp_check
fp_seed:
  movgr2fr.d $f0, $a0
  movgr2fr.d $f1, $a0
  movgr2fr.d $f2, $a0
  movgr2fr.d $f3, $a0
  movgr2fr.d $f4, $a0
  movgr2fr.d $f5, $a0
  movgr2fr.d $f6, $a0
  movgr2fr.d $f7, $a0
  movgr2fr.d $f8, $a0
  movgr2fr.d $f9, $a0
  movgr2fr.d $f10, $a0
  movgr2fr.d $f11, $a0
  movgr2fr.d $f12, $a0
  movgr2fr.d $f13, $a0
  movgr2fr.d $f14, $a0
  movgr2fr.d $f15, $a0
  movgr2fr.d $f16, $a0
  movgr2fr.d $f17, $a0
  movgr2fr.d $f18, $a0
  movgr2fr.d $f19, $a0
  movgr2fr.d $f20, $a0
  movgr2fr.d $f21, $a0
  movgr2fr.d $f22, $a0
  movgr2fr.d $f23, $a0
  movgr2fr.d $f24, $a0
  movgr2fr.d $f25, $a0
  movgr2fr.d $f26, $a0
  movgr2fr.d $f27, $a0
  movgr2fr.d $f28, $a0
  movgr2fr.d $f29, $a0
  movgr2fr.d $f30, $a0
  movgr2fr.d $f31, $a0
  andi $t0, $a0, 3
  slli.d $t0, $t0, 8
  movgr2fcsr $fcsr0, $t0
  andi $t0, $a0, 1
  movgr2cf $fcc0, $t0
  movgr2cf $fcc1, $t0
  movgr2cf $fcc2, $t0
  movgr2cf $fcc3, $t0
  movgr2cf $fcc4, $t0
  movgr2cf $fcc5, $t0
  movgr2cf $fcc6, $t0
  movgr2cf $fcc7, $t0
  jr $ra
fp_check:
  movfr2gr.d $t0, $f0
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f1
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f2
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f3
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f4
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f5
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f6
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f7
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f8
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f9
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f10
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f11
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f12
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f13
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f14
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f15
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f16
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f17
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f18
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f19
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f20
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f21
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f22
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f23
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f24
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f25
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f26
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f27
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f28
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f29
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f30
  bne $t0, $a0, 1f
  movfr2gr.d $t0, $f31
  bne $t0, $a0, 1f
  movfcsr2gr $t0, $fcsr0
  andi $t1, $a0, 3
  slli.d $t1, $t1, 8
  bne $t0, $t1, 1f
  andi $t1, $a0, 1
  movcf2gr $t0, $fcc0
  bne $t0, $t1, 1f
  movcf2gr $t0, $fcc1
  bne $t0, $t1, 1f
  movcf2gr $t0, $fcc2
  bne $t0, $t1, 1f
  movcf2gr $t0, $fcc3
  bne $t0, $t1, 1f
  movcf2gr $t0, $fcc4
  bne $t0, $t1, 1f
  movcf2gr $t0, $fcc5
  bne $t0, $t1, 1f
  movcf2gr $t0, $fcc6
  bne $t0, $t1, 1f
  movcf2gr $t0, $fcc7
  bne $t0, $t1, 1f
  li.w $a0, 0
  jr $ra
1: li.w $a0, 1
  jr $ra
#else
.text
.balign 4
.globl fp_seed,fp_check
fp_seed:
  fmv.d.x f0, a0
  fmv.d.x f1, a0
  fmv.d.x f2, a0
  fmv.d.x f3, a0
  fmv.d.x f4, a0
  fmv.d.x f5, a0
  fmv.d.x f6, a0
  fmv.d.x f7, a0
  fmv.d.x f8, a0
  fmv.d.x f9, a0
  fmv.d.x f10, a0
  fmv.d.x f11, a0
  fmv.d.x f12, a0
  fmv.d.x f13, a0
  fmv.d.x f14, a0
  fmv.d.x f15, a0
  fmv.d.x f16, a0
  fmv.d.x f17, a0
  fmv.d.x f18, a0
  fmv.d.x f19, a0
  fmv.d.x f20, a0
  fmv.d.x f21, a0
  fmv.d.x f22, a0
  fmv.d.x f23, a0
  fmv.d.x f24, a0
  fmv.d.x f25, a0
  fmv.d.x f26, a0
  fmv.d.x f27, a0
  fmv.d.x f28, a0
  fmv.d.x f29, a0
  fmv.d.x f30, a0
  fmv.d.x f31, a0
  andi t0, a0, 3
  slli t0, t0, 5
  fscsr t0
  ret
fp_check:
  fmv.x.d t0, f0
  bne t0, a0, 1f
  fmv.x.d t0, f1
  bne t0, a0, 1f
  fmv.x.d t0, f2
  bne t0, a0, 1f
  fmv.x.d t0, f3
  bne t0, a0, 1f
  fmv.x.d t0, f4
  bne t0, a0, 1f
  fmv.x.d t0, f5
  bne t0, a0, 1f
  fmv.x.d t0, f6
  bne t0, a0, 1f
  fmv.x.d t0, f7
  bne t0, a0, 1f
  fmv.x.d t0, f8
  bne t0, a0, 1f
  fmv.x.d t0, f9
  bne t0, a0, 1f
  fmv.x.d t0, f10
  bne t0, a0, 1f
  fmv.x.d t0, f11
  bne t0, a0, 1f
  fmv.x.d t0, f12
  bne t0, a0, 1f
  fmv.x.d t0, f13
  bne t0, a0, 1f
  fmv.x.d t0, f14
  bne t0, a0, 1f
  fmv.x.d t0, f15
  bne t0, a0, 1f
  fmv.x.d t0, f16
  bne t0, a0, 1f
  fmv.x.d t0, f17
  bne t0, a0, 1f
  fmv.x.d t0, f18
  bne t0, a0, 1f
  fmv.x.d t0, f19
  bne t0, a0, 1f
  fmv.x.d t0, f20
  bne t0, a0, 1f
  fmv.x.d t0, f21
  bne t0, a0, 1f
  fmv.x.d t0, f22
  bne t0, a0, 1f
  fmv.x.d t0, f23
  bne t0, a0, 1f
  fmv.x.d t0, f24
  bne t0, a0, 1f
  fmv.x.d t0, f25
  bne t0, a0, 1f
  fmv.x.d t0, f26
  bne t0, a0, 1f
  fmv.x.d t0, f27
  bne t0, a0, 1f
  fmv.x.d t0, f28
  bne t0, a0, 1f
  fmv.x.d t0, f29
  bne t0, a0, 1f
  fmv.x.d t0, f30
  bne t0, a0, 1f
  fmv.x.d t0, f31
  bne t0, a0, 1f
  frcsr t0
  andi t1, a0, 3
  slli t1, t1, 5
  bne t0, t1, 1f
  li a0, 0
  ret
1: li a0, 1
  ret
#endif
