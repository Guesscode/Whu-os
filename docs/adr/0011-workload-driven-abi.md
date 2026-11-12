# ADR 0011：通过具体负载选择后续 Linux ABI 工作

状态：接受。日期：2026-11-13。

## 背景与决策

basic 通过数量只能说明基本调用子集，不能据此推断整个 libc 或 BusyBox 可用。
下一批 syscall 优先级应来自固定、实际运行的负载及失败依赖，而不是按调用号补表。

先用两架构官方盘的 musl / glibc BusyBox 四个简单 applet 建立独立结果；记录 ELF
装载、退出、输出及未实现调用。探针失败属于能力调查结果，不能修改测试来假装通过。
不因日志出现可选 ENOSYS 就扩展整个子系统，也不把成功的简单 applet 外推为 shell
或完整 BusyBox 套件通过。

## 后果

每个下一步建议都有具体输入和错误依据；线程、信号、网络与 LTP 仍需独立明确范围。
测试计划见[阶段 4](../plans/stage-4-workload-probes.md)，实现契约见
[负载探针](../spec/workload-probes.md)。

## 本轮依据

实际探针确立了 RISC-V glibc 的 ELF / RELRO mprotect 需求，以及 LoongArch 高地址
ET_EXEC 的稀疏装载需求。其他 ENOSYS 也出现在成功项中，因此仍按具体失败依赖排期。
本轮不扩展这些新机制，不将四个简单 musl applet 的通过外推为完整 BusyBox 支持。
