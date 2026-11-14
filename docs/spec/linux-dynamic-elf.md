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

标准 Linux 主程序及解释器仅为非空 LOAD 的实际页范围分配清零页面，段前和段间
完整空洞保持未映射。空段仍检查文件、地址、同余和顺序，但不分配页或抬高栈/堆起点；
旧私有 ABI / 原生 xv6 路径保持连续布局。`sz` 是地址上界，fork/释放跳过不存在的页，
Linux 用户访问和用户拷贝不会用原生 lazy-sbrk 规则补洞。

LOAD 继续使用已有可读权限集合，尚未支持共享页 LOAD、ASLR 或完整动态链接器接口。
阶段 2B 文件映射仅支持原生普通文件，不能替代 ext4 文件映射；mprotect 已接入真实
用户页，当前架构验收状态见[阶段 5 契约](elf-and-page-protection.md)。
初始 auxv 已加入 AT_RANDOM。此前未补该项的稀疏候选使解释器读取空随机源指针，
导致 basic 回退；失败记录保留，补充后的实测结果另见阶段计划。

## 初始栈与事务

标准 Linux 使用 64 KiB 栈和 guard；sp 保持 16 字节对齐。栈布局为 argc、argv、
NULL、envp、NULL、auxv，相关字符串和指针位于新地址空间。提供的 auxv 项及
未提供项以[ABI 契约](syscall-abi.md)为准，不伪造随机数或硬件能力。

AT_RANDOM 指向新栈中 16 字节随机数据。启动时仅消费当前 QEMU 提供的 32 字节
`/chosen/rng-seed`；有界解析和 RAM / 保留区检查完成后初始化 ChaCha20，擦除 DTB
内的种子并清除记录的偏移。每次标准 Linux exec 尝试分配一个新的 RFC 8439 block，
取前 16 字节并擦除临时缓冲，不把种子暴露给用户。nonce 固定为零，计数器唯一；
达到 2^32 个 block 后拒绝继续生成，避免回绕复用。

缺失 seed 时保留原生启动，但标准 Linux exec 返回失败；错误长度 / 重复种子使 FDT
解析明确失败。没有固定值、时间戳或其他弱源回退，也未添加 getrandom、通用熵池或
ASLR。失败 exec 可以消耗一个 block，但不能更换旧栈、映射或 ABI；fork 复制既有
用户栈内容，下一次成功 exec 才取得新值。该机制依赖可信固件实际提供随机种子，
不把手工固定 DTB 或虚拟机整机状态克隆后的随机性算入当前支持范围。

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

`linux_sparse` 覆盖高地址/空段/BSS/页内偏移、洞与 guard、fork、失败/OOM exec
回滚及可分配页数前后对照，详见[阶段 5 契约](elf-and-page-protection.md)。
`linux_dyn` 覆盖受控主程序 / 解释器的装载、入口交接及失败回滚；`abi_test` 和
`linux_static` 覆盖相关 ABI、畸形 ELF 与初始栈；`fp_test` 检查标量浮点状态。
真实动态 basic 运行与这些自有测试分别报告，具体环境及历史结果见
[双架构验收](firmware-dual-entry-validation.md)。

后续文件映射和页保护扩展须保持旧镜像失败回滚、栈 / guard 保护、机器类型检查
及解释器路径边界，并同步本页。文档校正依据见
[ADR 0006](../adr/0006-linux-compatibility-validation.md)。
