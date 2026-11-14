# 阶段 4：以小型 BusyBox 负载确定后续依赖

状态：运行器及双架构 Docker 调查完成，发现下一阶段明确依赖；不代表全部探针通过。

## 范围

读取两架构官方盘的实际 BusyBox ELF，分别执行 musl / glibc 的 `true`、`false`、
`echo whu-workload`、`basename /aaa/bbb`，每架构 8 项。前三类检查基本启动、正确退出
及写输出，basename 增加真实字符串处理负载；这些是选定探针，不是完整 BusyBox 套件。

## 实施

1. 增加原生 `linux_run` 包装程序，将参数传给真实 ELF，并报告子进程退出状态。
2. 增加双画像运行器，使用只读官方盘及原生 snapshot，每项独立客体、超时限制和日志。
3. 根据预期退出状态和完整输出行判定；`false` 预期退出 1，不能一律把非零退出算失败。
4. 记录实际未实现 syscall、exec 失败或用户异常。发现缺口后形成下一批依赖建议，
   不在探针阶段一并引入线程、信号、网络或完整 LTP。

验收是探针结果真实、可复现且未改变官方盘；不以“8 项全过”为预设结论。对应
[ADR 0011](../adr/0011-workload-driven-abi.md)和[探针契约](../spec/workload-probes.md)。

## 实测与下一步

RISC-V musl 的四项通过，glibc 四项在初始化时因 syscall 226 / mprotect 未实现
退出 127。LoongArch 两套 libc 的八项均 exec 失败；实际 BusyBox ELF 的 LOAD
从 4.5 GiB 虚拟地址开始，当前连续分配装载算法无法在 256 MiB RAM 下容纳前方空洞。
日志、实际 ELF 数据及推断边界记录在 spec。

下一阶段建议分别解决：

1. **ELF 稀疏 LOAD 映射**：保留真实高虚拟地址，仅为实际段与栈分配页；校验
   段范围、权限、BSS、guard，并回归 fork、失败 exec、回收和既有低地址程序。
2. **mprotect**：支持真实 ELF / RELRO 以及已声明 mmap 区域的权限变化，修改实际
   PTE 并完成 TLB 同步；检查页对齐、溢出、未映射区间、部分范围及错误回滚。
   不能只给 syscall 226 返回 0，也不能只处理当前 mmap arena 而漏掉 ELF 段。

这两项是探针得出的后续建议，**本次没有实施**。不通过降低 ELF 地址、扩大 RAM、
伪造权限或对 BusyBox 文件名分支绕过问题；其余非致命 ENOSYS 保留独立记录。
