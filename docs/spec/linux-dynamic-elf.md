# RISC-V Linux 动态 ELF 装载设计（部分原型）

## 范围和现状

目标是运行标准 ELF64 小端 RISC-V ET_DYN/ET_EXEC 主程序与其 PT_INTERP
解释器，不按路径或 syscall 编号推断 ABI。当前 LOAD 段仍要求页内偏移
同余且不共享页，auxv 和 syscall 实现有限；已能运行部分真实 basic 程序，
但不支持一般动态程序。最新结果及镜像路径约定见 `basic-compatibility.md`。
例如 `/musl/basic/getpid` 是 SYSV ET_DYN，解释器为
`/lib/ld-linux-riscv64-lp64d.so.1`。目前只实现受限 LOAD 段的固定
bias、解释器映射及入口交接；自建无重定位解释器测试通过，不代表通用
动态链接兼容。早期独立磁盘试验中，GNU RISC-V glibc 解释器实际进入
`_start`，请求了 brk(214)、faccessat(48)、mmap(222)、writev(66) 和
exit_group(94)。实现单线程 exit_group 与受限 brk 后解释器仍以 127
退出，未进入主程序；当时控制台 writev 显示 TLS 内存分配失败。该试验
将真实解释器放在独立 xv6 镜像的 `/dyninterp`。之后已接入受限匿名 mmap、
只读 ext4 exec 和镜像解释器路径映射；文件/管道 writev、通用文件 mmap
等仍未完成。下文是尚未全部实现的设计。

## 事务与校验

1. 在旧进程页表仍有效时复制并限制 path、argv、envp，准备独立新页表。
   拒绝指针溢出、过多参数和总栈空间超限；失败不得更改旧 ABI、页表、
   寄存器或打开文件。路径和打开文件经未来 VFS 接口，不直接依赖设备。
2. 校验 ELF 类别、机器、类型、程序头大小与数量、文件范围及所有算术
   溢出；PT_INTERP 只能有一个，长度有上限，必须以 NUL 结尾且没有
   内嵌 NUL，解释器必须是可装载的 ELF，拒绝嵌套 PT_INTERP。
3. 主程序 ET_EXEC 使用固定虚拟地址；ET_DYN 为主程序分配满足最大
   p_align 和 Sv39 地址限制的 load bias。解释器 ET_DYN 使用独立的非
   重叠 bias。每个 LOAD 要求 p_filesz <= p_memsz，p_offset 与 p_vaddr
   在 p_align 上同余，并检验文件与用户空间上下界及段间冲突。
4. 改造 VM 以支持稀疏映射、非页对齐和相邻段共享页。按页计算文件
   拷贝范围、BSS 清零和最终 R/W/X 权限；共同页权限合并规则必须明确，
   防止后映射覆盖前段内容。不得沿用从 0 连续分配或将孔洞默认为可写。
   映射范围与用户栈、guard、trampoline、trapframe 均不得重叠。
5. 提交时一次性切换页表、ABI、入口和 sp，释放旧镜像；任何失败回滚
   临时页表、文件引用和参数。无需内核自行处理动态重定位：由解释器执行。

## 入口和栈

入口为 `interp_bias + interp.e_entry`；无解释器时为主程序入口。栈顶
16 字节对齐，布局为 argc、argv[]、NULL、envp[]、NULL、auxv[]、
AT_NULL，以及其指向的字符串和数据。指针均指向新用户地址空间。
AT_PHDR/PHENT/PHNUM 描述主程序映射后的程序头，AT_ENTRY 是主程序
入口，AT_BASE 为解释器 bias，AT_PAGESZ 为实际页大小，AT_EXECFN 为
原始路径。AT_RANDOM 必须指向内核安全熵源提供的 16 字节，不得伪造；
身份、AT_SECURE、硬件能力和时钟值必须有真实语义后才提供。为不依赖
程序头是否在 LOAD 内，须明确映射程序头或验证其已映射并可读。

一般解释器路径按 ELF 字符串精确打开；初赛镜像中的 `/musl/` 和 `/glibc/`
程序对指定解释器使用显式映射，规则见 `basic-compatibility.md`。动态加载器自身
需要 openat、read、mmap、mprotect、brk、close 等 Linux ABI 和对应错误
码；这些实现、ext4 挂载及真实随机源均是执行真实 musl 的前置条件。

## 验证与分阶段

- 单测 ELF 范围、溢出、路径、对齐、重叠、BSS、权限、空洞、偏置和
  多种错误回滚；覆盖解释器缺失、重复、嵌套、超长及损坏。
- 自建主程序与解释器：验证两者映射、初始 PC、主程序 AT_ENTRY/PHDR、
  解释器 AT_BASE、argv/envp、栈对齐，以及解释器跳转主程序后的退出码。
- 完成需要的 VM/syscall/文件系统和熵源后，再运行镜像中的真实动态
  程序；串口日志须证明代码执行及返回值，分别报告未实现项。
- 回归 xv6 程序、私有旧探针、静态 Linux 切片与 ABI 冲突；测试一律用
  独立工作副本和独立磁盘，不删除或覆盖现有镜像。
