# 双架构 Linux 动态 ELF 装载契约

本文描述当前 `kernel/exec.c` 的最终行为及限制。syscall 能力见
[ABI 契约](syscall-abi.md)，镜像实际通过范围见 [basic 兼容性](basic-compatibility.md)。
两架构共享装载算法，ELF machine、解释器名称及用户返回路径由架构定义提供。

## 文件与格式校验

装载器从可写 xv6 或受限只读 ext4 打开真实文件，读取 ELF64 小端头。校验机器
类型、ELF 版本、文件 / 程序头大小、程序头表及 LOAD 的文件范围；文件超过当前
32 位读取偏移可表达范围时拒绝。长度及范围先检查，再转换读取参数。

主程序 ET_EXEC 使用指定地址；标准 Linux ET_DYN 固定 bias=0x200000，且必须有
PT_INTERP。解释器只能有一个，路径必须为绝对路径、以 NUL 结尾且无内嵌 NUL；
解释器须为匹配机器的 ET_DYN，不允许嵌套 PT_INTERP。含 PT_DYNAMIC 却无
PT_INTERP 的主程序也会被拒绝，尚未支持静态 PIE 等通用装载方式。

## LOAD、入口与权限

LOAD 要求 `filesz <= memsz`，虚拟地址与文件偏移的页内偏移相同，`p_align`
有效且同余。当前只接收按地址升序、互不共享页的 LOAD；入口须位于可执行 LOAD，
主程序的程序头表必须落在已装载的文件内容中。

解释器基址为主程序映射末端向上 2 MiB 对齐后再加 2 MiB，避免相互覆盖。
解释器装载后，初始 PC 指向解释器入口；auxv 中的 `AT_ENTRY` 仍指向主程序入口。
内核负责装载和交接，动态重定位由用户态解释器执行。

当前通过 `uvmalloc` 连续分配到段末，段间空白和 R/W/X 权限尚未形成完整稀疏
映射契约，不能视为通用安全隔离。没有 ASLR、共享页 LOAD 或完整动态链接器所需
接口。阶段 2B 的文件映射仅支持原生普通文件，不能替代动态加载器所需的 ext4
文件映射与 mprotect。部分真实 basic 程序通过不能外推到任意共享库 / 程序。

## 初始栈与事务

标准 Linux 使用 64 KiB 栈和 guard；sp 保持 16 字节对齐。栈布局为 argc、argv、
NULL、envp、NULL、auxv，相关字符串和指针位于新地址空间。提供的 auxv 项及
未提供项以[ABI 契约](syscall-abi.md)为准，不伪造随机数或硬件能力。

装载期间准备独立新页表、参数和文件引用；失败释放临时资源，保留旧镜像。
成功时切换页表、ABI、PC 和 sp，初始化标量浮点状态，并回收旧页表。`execve`
已支持参数和环境，但当前 syscall 层尚未细分全部装载失败 errno。

## 官方盘解释器路径适配

普通路径按 ELF 内字符串精确打开。只有主程序位于 `/musl/` 或 `/glibc/`，且
PT_INTERP 精确匹配当前架构的已知名称时，才使用下表中的镜像位置：

| 架构 | PT_INTERP | 官方盘位置 |
| --- | --- | --- |
| RISC-V | `/lib/ld-linux-riscv64-lp64d.so.1` | `/glibc/lib/ld-linux-riscv64-lp64d.so.1` |
| LoongArch | `/lib64/ld-linux-loongarch-lp64d.so.1` | `/glibc/lib/ld-linux-loongarch-lp64d.so.1` |

该规则仅描述已核验官方盘布局，不是任意缺失解释器的回退策略，也不等于通用挂载
或 VFS 已完成。切换镜像时须重新核对 ELF、实际文件及散列。

## 验证

`linux_dyn` 覆盖受控主程序 / 解释器的装载、入口交接及失败回滚；`abi_test` 和
`linux_static` 覆盖相关 ABI、畸形 ELF 与初始栈；`fp_test` 检查标量浮点状态。
真实动态 basic 运行与这些自有测试分别报告，具体环境及历史结果见
[双架构验收](firmware-dual-entry-validation.md)。

后续文件映射和页保护扩展须保持旧镜像失败回滚、栈 / guard 保护、机器类型检查
及解释器路径边界，并同步本页。文档校正依据见
[ADR 0006](../adr/0006-linux-compatibility-validation.md)。
