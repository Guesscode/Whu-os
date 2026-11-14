# 双架构 syscall ABI 与 ELF 契约

本页描述 `kernel/syscall.c`、`kernel/sysfile.c`、`kernel/sysproc.c` 和
`kernel/exec.c` 的实际支持范围。表中“已分派”表示有处理函数，不代表完整 Linux
语义。测试盘结果另见 [basic 兼容性](basic-compatibility.md)。

## 分派与架构边界

进程根据自身 `syscall_abi` 查询 xv6 或 Linux 表，不跨表回退。两架构使用共同的
Linux asm-generic 调用编号；完整 64 位 `a7` 先做表边界检查，参数取 `a0`–`a5`，
返回值写入 `a0`。RISC-V 通过 `ecall`，LoongArch 通过 `syscall 0` 进入各自异常
入口，trapframe 布局由架构头文件及汇编偏移校验约束。

Linux 未分派调用返回 `-38`（`ENOSYS`）；xv6 未分派调用返回 `-1`。错误码是 ABI
返回值，不能因 libc 探测某个可选调用而改为恒定成功。

## Linux 已分派接口

阶段 5B 分派表共 **32 个入口**（阶段 2A 为 31 个）。相同函数可承接多个入口，例如 `exit` 与
`exit_group`，两者不意味着已经实现线程组。

| 编号 | 调用 | 当前能力与限制 |
| --- | --- | --- |
| 17 | `getcwd` | 返回维护的 Linux 绝对工作目录，检查缓冲区长度 |
| 23、24 | `dup`、`dup3` | 复制文件引用；`dup3` 只接受 flags=0，拒绝同一 fd |
| 34、35 | `mkdirat`、`unlinkat` | 在可写 xv6 层操作，支持已声明的 dirfd / 路径解析；只读 ext4 不可删除，无完整权限及 whiteout 语义 |
| 49 | `chdir` | 验证目录并维护 Linux 路径及可写目录视图 |
| 56 | `openat` | 支持读 / 写模式、`O_CREAT`、`O_EXCL`、`O_TRUNC`、`O_DIRECTORY`；可写路径受 `DIRSIZ` / `MAXPATH` 约束，无通用 copy-up、符号链接及完整 flags |
| 57 | `close` | 释放 fd 持有的文件引用 |
| 59 | `pipe2` | 建立管道，只支持 flags=0 |
| 61 | `getdents64` | 将已有目录视图转成 Linux 目录记录，受当前文件后端与路径模型限制 |
| 63、64 | `read`、`write` | 使用真实文件 / 管道 / 设备后端；ext4 只读；部分后端错误统一折算，尚非完整 Linux 错误细分 |
| 66 | `writev` | 仅支持控制台；检查 iovec、长度与部分写入，文件和管道返回 `ENOSYS` |
| 80、291 | `fstat`、`statx` | 转换原生 / ext4 元数据；`statx` 支持限定 path / fd / flags，不能外推完整身份、时间戳或文件系统能力 |
| 93、94 | `exit`、`exit_group` | 结束当前唯一线程并截取低 8 位退出状态，无 Linux 线程组 |
| 101 | `nanosleep` | 基于既有 tick 的等待，检查时间范围；不是高精度定时接口 |
| 113、169 | `clock_gettime`、`gettimeofday` | 使用启动时钟服务；`clock_gettime` 仅支持 realtime / monotonic 两类 |
| 124 | `sched_yield` | 交出当前 CPU |
| 153 | `times` | 基于进程 tick 统计转换为 Linux 时钟单位，精度受内核调度 tick 限制 |
| 160 | `uname` | 返回当前架构及兼容 ABI 标识，不表示内核源自所报 Linux 版本 |
| 172、173 | `getpid`、`getppid` | 读取进程及父进程身份 |
| 214 | `brk` | 堆位于镜像 / 解释器 / 栈之后，增长上限 32 MiB；失败返回原 break |
| 215 | `munmap` | 解除 mmap 区域，支持部分解除及区间拆分；不解除 ELF / 堆 / 栈 |
| 220 | `clone` | 只接受 flags=`SIGCHLD`（17），复制独立地址空间；可传 16 字节对齐的新栈，不支持 `CLONE_VM` / 线程 |
| 221 | `execve` | 已支持 path / argv / envp 并进入共享 ELF 装载器；失败当前统一返回 `ENOENT`，错误码尚未完整细分 |
| 222 | `mmap` | 受限匿名私有映射及原生普通文件的 PRIVATE / SHARED，详见下节 |
| 226 | `mprotect` | 真实修改已有用户页的 R/RW/RX/RWX，预检、共享写回、VMA 拆分及架构同步；验收状态见[阶段 5](elf-and-page-protection.md) |
| 260 | `wait4` | 支持指定正 pid 或 -1、可选 `WNOHANG`；不支持进程组等待或非空 rusage |

`mount`（40）、`umount2`（39）尚未分派。
`faccessat`（48）、`set_tid_address`（96）、`set_robust_list`（99）也未实现；
当前 basic 验证器允许真实 loader 的这些探测日志，不代表相应 syscall 完成。

## 内存边界

`brk` 在 fork 中继承，成功 exec 后重置；分配失败返回原 break。匿名 `mmap`
支持 flags=`MAP_PRIVATE | MAP_ANONYMOUS`（0x22）、fd=-1、offset=0，允许忽略
非固定地址提示。单次长度不超过 32 MiB，保护位仅可包含 R/W/X 且必须可读。
每进程最多 32 个映射区间，立即分配，在堆预留区之后寻找可用空洞；`munmap` 支持
部分解除、拆分和空洞复用，fork / exec / exit 维护其生命周期。阶段 2B 支持原生
普通文件的私有 / 共享映射，全局最多 128 个共享页；只读 ext4 文件映射、msync、
映射中截断及完整 EOF / SIGBUS 语义仍未支持。边界与错误码见
[映射契约](linux-memory-mapping.md)。

Linux 文件短写返回实际已写字节数；原生 xv6 inode 写在 syscall 边界保持短写返回
`-1` 的既有规则。错误用户源地址不能覆盖已有共享映射修改。

Linux 的 `vmfault` 不为地址空洞补页。标准 Linux ELF 按非空 LOAD 的实际页范围
分配，完整空洞不映射；旧私有 ABI / 原生 xv6 装载路径仍保留连续布局。
本轮稀疏候选暴露的 AT_RANDOM 缺口已补齐；阶段验证状态另见计划，不沿用旧通过数。

## ELF 与初始栈

两架构均校验 ELF64 小端、版本、机器类型及头 / 文件范围：RISC-V 的 machine
为 243，LoongArch 为 258。私有 OSABI=0xff、ABI version=1 使用 xv6 ABI；
version=2 的旧探针使用 Linux syscall 表但仍沿用 xv6 的 `a0/a1` 入口。
标准 SYSV / Linux、ABI version=0 使用 Linux syscall 表及 Linux 初始栈。
这些标记不是认证或安全边界。

标准 ELF 接受受限 ET_EXEC，或带单一 PT_INTERP 的 ET_DYN。主程序 ET_DYN 固定
bias=0x200000；解释器置于主程序之后的独立 2 MiB 对齐区域，进入解释器入口。
无解释器 ET_DYN、需要解释器但缺失 PT_INTERP、无序 / 共享页 LOAD 等情况拒绝。
装载细节与路径别名见[动态 ELF 契约](linux-dynamic-elf.md)。

标准 Linux 使用 64 KiB 用户栈和 guard，初始 sp 16 字节对齐，依次为 argc、argv、
NULL、envp、NULL、auxv。当前提供 `AT_PHDR/PHENT/PHNUM/PAGESZ/BASE/ENTRY/RANDOM/EXECFN`
及 `AT_NULL`。AT_RANDOM 指向新栈中 16 字节数据，源自实际 DTB seed 和每 exec 唯一的
ChaCha20 block；缺失随机源时标准 Linux exec 失败。尚无完整身份和硬件能力项，
详见[初始栈与随机源契约](linux-dynamic-elf.md)。

fork 继承 ABI；exec 在新镜像成功提交时切换 ABI、页表、入口和 sp，失败保留旧镜像。
标量浮点状态在 exec 时初始化，具体保存 / 恢复由各架构处理。原生 xv6 用户栈不因
Linux 栈大小调整而改变。

## 验证与维护

`abi_test`、`linux_p0` 验证 ABI 分派与畸形输入；`linux_static` 验证真实 Linux
初始栈、auxv、brk 及控制台 writev；`linux_dyn` 使用受控解释器验证入口与回滚。
官方 basic 则分别报告两架构、两套 libc 的实际结果，不能用上述原生探针替代。

新增 syscall 时必须同时维护分派、参数 / 错误码、底层生命周期、对应测试及本表。
阶段 0 的能力核对和验证器变更见 [ADR 0006](../adr/0006-linux-compatibility-validation.md)
与[阶段计划](../plans/stage-0-validation.md)。
