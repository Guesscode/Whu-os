# 团队计划与验收入口

当前协作安排、A/B 文件边界和转段条件见[A/B 后续功能验收计划](team-validation-roadmap.md)。
默认入口仍为六套件，iperf 七套件候选等待同版本线上回执。测试结果统一维护在[状态表](../spec/official-test-status.md)。

| 主题 | 当前入口 |
| --- | --- |
| iperf、netperf 与默认入口 | [回环网络验收](loopback-network-public-integration.md) |
| lmbench 原负载与剩余接口 | [lmbench 计划](lmbench-original-workload.md) |
| libcbench、iozone 与可写 ext4 的已交付接口 | [iozone 和文件接线证据](iozone-public-integration.md) |
| 公共 ABI、映射与构建验收 | [系统调用契约](../spec/syscall-abi.md)、[映射契约](../spec/linux-memory-mapping.md)、[提交契约](../spec/platform-submission.md) |
| 功能之外的性能研究 | [讨论和待办](discussion-issues.md) |

阶段 0–10、P1–P4 和旧的 B 线细化方案可在[历史目录](https://github.com/sevailen/Whu-os/blob/5bd0604392247698a649c4f132ba6460e9f3b70d/docs/plans/README.md)中追溯。
技术决策保存在[兼容性 ADR](../adr/0006-linux-compatibility.md)和[后续接线 ADR](../adr/0007-follow-f7ly-sequence.md)。
