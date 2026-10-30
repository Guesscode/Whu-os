# syscall ABI 隔离

进程默认为 xv6 ABI，编号仅查询 xv6 表；Linux ABI 仅查询 Linux RISC-V
asm-generic 表，未知或未实现调用返回 -ENOSYS（-38），不回退到 xv6。
完整 64 位 a7 用于边界检查。Linux 当前仅实现 exit、getpid、getppid、
sched_yield，不能据此认为已支持运行 Linux ELF。

fork 继承 ABI；当前 exec 只加载 xv6 镜像，成功时切回 xv6，失败不改变
ABI。以后实现 Linux ELF 加载时应在提交新镜像时明确选择 ABI，不应根据
syscall 编号猜测，也不能仅靠 ELF OSABI 区分（Linux 程序常为 SYSV）。

受控测试：干净构建时指定 `make ABI_TEST=1 qemu`，运行 `abi_test`。
此构建专门增加 xv6 调用 23，将当前进程单向切换到 Linux ABI；正式构建
不提供该入口。切换构建选项前须 `make clean`，因为 make 不跟踪编译参数。
旧的 `linux_p0` 依赖混合表，隔离后不能直接运行，须迁移到明确的 Linux
镜像入口或测试入口；它不代表正式 Linux 程序加载支持。
