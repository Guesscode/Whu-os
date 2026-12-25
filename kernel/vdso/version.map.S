#ifdef __riscv
LINUX_4.15
#else
LINUX_5.10
#endif
{ global: __vdso_clock_gettime; local: *; };
