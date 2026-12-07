.section .rodata.vdso,"a"
.balign 8
.global vdso_start, vdso_end
vdso_start:
.incbin VDSO_IMAGE
vdso_end:
