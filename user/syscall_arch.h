#ifndef WHU_USER_SYSCALL_ARCH_H
#define WHU_USER_SYSCALL_ARCH_H
#if defined(__loongarch__)
#define UREG(n) "$" n
#define USER_SYSCALL "syscall 0"
#else
#define UREG(n) n
#define USER_SYSCALL "ecall"
#endif
#endif
