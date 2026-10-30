# syscall ABI 与 ELF 契约

进程的调用只查询自身 ABI 的表；Linux RISC-V 未实现调用返回 -ENOSYS，
不回退 xv6 表。完整 64 位 a7 用于边界检查。当前 Linux 仅实现 exit、
exit_group、getpid、getppid、sched_yield、受限 brk 和控制台 writev；
尚不能运行一般 libc 程序。
当前无 Linux 线程组，exit/exit_group 均结束当前唯一线程并截取低 8 位。
brk 堆起点暂放在镜像、解释器和栈之后，最多增长 32 MiB；失败返回原
break，fork 继承、成功 exec 重置。待稀疏 VM 支持后应改为独立堆 VMA。
writev 仅支持控制台设备，预先校验 iovec、累计长度和错误参数，并返回
实际写入量；文件和管道返回 -ENOSYS，尚不具备完整 Linux writev 语义。

## ELF 与 ABI

私有 OSABI=0xff、ABI version=1 的镜像使用 xv6 ABI 和 a0/a1 入口；
version=2 的旧测试镜像使用 Linux syscall 表，但仍使用 xv6 入口。
标准 SYSV（OSABI=0）或 Linux（OSABI=3）、ABI version=0 的 RISC-V
ELF64 小端 ET_EXEC 或带 PT_INTERP 的 ET_DYN 使用 Linux syscall 表和
Linux 初始栈。其它标记拒绝。
这些标记不是认证或安全边界：任何能构造 ELF 的进程都可伪造。

ELF 头和程序头尺寸、程序头表及 LOAD 文件范围先做 64 位溢出和文件
边界检查，确认能由 readi 的 32 位偏移表达后才转换。Linux 静态路径
目前只接受按地址升序、虚拟地址和文件偏移页内同余且不共享页的 LOAD，
程序头表必须落在文件支持的 LOAD 内，入口必须位于可执行 LOAD。
带 PT_INTERP 时可加载同样受限、无嵌套解释器的 ET_DYN 解释器，并从其
入口启动；主程序 ET_DYN 固定 bias 0x200000，解释器固定于主程序之后
2 MiB 对齐区域。无解释器的 ET_DYN 或含 PT_DYNAMIC 主程序暂时拒绝。
没有 ASLR、完整动态重定位和通用 Linux 装载支持。当前 VM 仍从 0 到
最高段连续分配，间隙权限不精确，不可视为安全隔离。

标准 Linux 的初始 sp 为 16 字节对齐，依次放 argc、argv、NULL、envp、
NULL、auxv。提供 AT_PHDR、AT_PHENT、AT_PHNUM、AT_PAGESZ、AT_BASE、
AT_ENTRY、AT_EXECFN 和 AT_NULL；未实现 AT_RANDOM、身份和硬件能力等，
因此不声称兼容 musl/glibc 启动。xv6 exec 传空环境；xv6 execve（24）
允许传入环境，Linux execve 尚未实现。fork 继承 ABI，exec 只在新镜像
提交时切换；失败保持原 ABI。没有 ABI_TEST 切换 syscall。

## 验证

`linux_static` 以 xv6 execve 启动工具链生成、未经私有标记的标准静态
Linux ELF `linux_elf`；该无 libc 程序从真实 _start 检查 argc、argv、
envp、auxv、程序头及 brk 的扩张、收缩、失败与重新分配清零，再通过
Linux exit_group 返回 42，父进程核对后打印 PASS；其中也验证控制台
writev 的输出、参数错误和部分写返回值。
`linux_dyn` 使用受控 ET_DYN 主程序和解释器验证跳转及解释器错误回滚；
`linux_p0`、`abi_test` 检验隔离与畸形 ELF；测试不能代表 libc、动态链接
或官方测例通过。构建和测试应使用隔离副本和独立磁盘。
