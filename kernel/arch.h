#ifndef WHU_ARCH_H
#define WHU_ARCH_H

#if defined(__riscv)
#include "arch/riscv/cpu.h"
#else
#error Unsupported kernel architecture
#endif

#endif
