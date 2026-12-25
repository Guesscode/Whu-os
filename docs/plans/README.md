# 团队计划与验收入口

发布基线、功能扩展、实时与压力验证、性能优化的阶段顺序及 A/B 分工见[后续开发路线图](team-validation-roadmap.md)。
默认入口已接入 iperf 和 netperf，lmbench 继续显式启用。联合入口的运行状态和分版本成绩见[状态表](../spec/official-test-status.md)。

| 主题 | 当前入口 |
| --- | --- |
| iperf、netperf 与默认入口 | [回环网络验收](loopback-network-public-integration.md) |
| lmbench 原负载与剩余接口 | [lmbench 计划](lmbench-original-workload.md) |
| LTP 扩容与四组合验收 | [首批 36 个候选、组预算与批量开发步骤](ltp-batch-expansion.md) |
| libcbench、iozone 与可写 ext4 的已交付接口 | [iozone 和文件接线证据](iozone-public-integration.md) |
| 公共 ABI、映射与构建验收 | [系统调用契约](../spec/syscall-abi.md)、[映射契约](../spec/linux-memory-mapping.md)、[提交契约](../spec/platform-submission.md) |
| Linux ABI 候选性能 | [Linux 参照、F7LY 底线与阶段验收](linux-candidate-performance-roadmap.md) |
| 功能之外的性能研究 | [讨论和待办](discussion-issues.md) |

阶段 0–10、P1–P4 和旧的 B 线细化方案可在[历史目录](https://github.com/sevailen/Whu-os/blob/5bd0604392247698a649c4f132ba6460e9f3b70d/docs/plans/README.md)中追溯。
技术决策保存在[兼容性 ADR](../adr/0006-linux-compatibility.md)和[后续接线 ADR](../adr/0007-follow-f7ly-sequence.md)。

2026-11-19 的 LLVM MO 独立实验比较了 GCC 与 Clang，以及相同 Clang 版本下 MO 开关的影响。
实验记录加载体积、RISC-V 功能回归与重复测量，默认构建继续使用 GCC。[实验计划与结果](llvm-mo-feasibility.md)
