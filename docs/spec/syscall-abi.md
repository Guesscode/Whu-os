# syscall ABI 与 ELF 契约

进程的调用只查询自身 ABI 的表；Linux RISC-V 未实现调用返回 -ENOSYS，
不回退到 xv6 表，完整 64 位 a7 用于边界检查。Linux 当前仅实现 exit、
getpid、getppid、sched_yield。

## 受控 ELF

加载器仅接受 ELF64 小端 RISC-V ET_EXEC，且 e_ident 的 OSABI 字节 7
为 0xff、ABI version 字节 8 为 1（xv6）或 2（Linux syscall 测试）。
这是本项目的私有、显式标记，不是 Linux ELF 标准，也不是认证或安全边界：
任何能够构造 ELF 的进程均可伪造标记，不能据此授予权限或信任内容。
标记仅用于避免无意的 ABI 误识别。未标记的 SYSV、
Linux、未知标记均拒绝，不能根据调用编号、路径或 OSABI=SYSV 猜测 ABI。
动态段和解释器段被拒绝；当前使用 xv6 的 argc/a1 栈约定，不实现 Linux
启动栈、auxv、动态链接或一般 Linux 程序运行。

ELF 头和程序头的大小、表范围及每个 LOAD 文件范围均在 64 位下检查；
只有确认落在 inode 文件长度内后才转换为 readi 使用的 32 位偏移。

Makefile 在链接后给本项目用户程序标记 xv6；仅 linux_probe 标记 Linux，
其入口遵循当前受控栈契约并用 Linux ecall。不要对一般 Linux 二进制
简单打标冒充支持。将来实现 Linux ELF 加载时应另行定义装载和启动契约。

fork 继承 ABI，exec 仅在新镜像提交时按标记切换，失败保持原 ABI。
当前 Linux 表尚无 fork/exec，不能从 Linux 用户态直接覆盖 Linux 模式的
fork/exec 状态转换；后续支持这些调用时必须补充对应回归。

## 测试

没有 ABI_TEST 编译选项或测试切换 syscall；普通构建不可通过旧 23 号
切换 ABI，也不存在切换编译配置后残留入口的问题。运行 `abi_test`
验证原生 fork/exec、失败 exec 保留原生 ABI、拒绝未标记 ELF、23 号无效；
运行 `linux_p0` 通过 fork/exec 执行受控 Linux 镜像，验证 getpid、
getppid、sched_yield、编号冲突和 ENOSYS。两者不代表正式 Linux ELF
兼容性。测试构建应使用隔离副本和独立磁盘，避免覆盖已有 fs.img。
