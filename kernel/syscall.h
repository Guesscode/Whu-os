// System call numbers
#define SYS_fork   1
#define SYS_exit   2
#define SYS_wait   3
#define SYS_pipe   4
#define SYS_read   5
#define SYS_kill   6
#define SYS_exec   7
#define SYS_fstat  8
#define SYS_chdir  9
#define SYS_dup    10
#define SYS_getpid 11
#define SYS_sbrk   12
#define SYS_pause  13
#define SYS_uptime 14
#define SYS_open   15
#define SYS_write  16
#define SYS_mknod  17
#define SYS_unlink 18
#define SYS_link   19
#define SYS_mkdir  20
#define SYS_close  21
#define SYS_sync   22

// 仅 ABI_TEST 构建提供的单向测试入口，不属于正式 ABI。
#define SYS_test_linux_abi 23

// Linux RISC-V asm-generic 编号。
#define LINUX_SYS_exit        93
#define LINUX_SYS_sched_yield 124
#define LINUX_SYS_getpid      172
#define LINUX_SYS_getppid     173
