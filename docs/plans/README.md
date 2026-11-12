# Linux 兼容性阶段计划

总目标及历史基线见[总体计划](next-stage-linux-compatibility.md)。用户于 2026-11-13
批准逐阶段实施，并要求每阶段分别维护 plan、ADR 和 spec。

`cbfd840`。

| 阶段计划 | 状态 | ADR / spec |
| --- | --- | --- |
| [0：验证与 ABI](stage-0-validation.md) | 完成，Docker 验证器与双架构连续模式已验证 | [ADR 0006](../adr/0006-linux-compatibility-validation.md) / [ABI](../spec/syscall-abi.md)、[basic](../spec/basic-compatibility.md) |
| [1：长文件名](stage-1-long-filenames.md) | 完成，独立快照 basic 各 56/64 | [ADR 0007](../adr/0007-native-long-filenames.md) / [名称契约](../spec/native-filenames.md) |
| [2A：区间与 munmap](stage-2a-mapping-regions.md) | 完成，双架构四核专项与原生测试通过 | [ADR 0008](../adr/0008-linux-mapping-regions.md) / [映射契约](../spec/linux-memory-mapping.md) |
| [2B：文件映射](stage-2b-file-mapping.md) | 完成，basic 各 60/64，完整矩阵 18/18 | [ADR 0009](../adr/0009-file-mapping-shared-pages.md) / [映射契约](../spec/linux-memory-mapping.md) |
| [3：挂载前提](stage-3-mount-prerequisites.md) | 调查完成；按阶段选择暂缓挂载实现 | [ADR 0010](../adr/0010-mount-resource-boundary.md) / [资源边界](../spec/mount-resources.md) |
| [4：实际负载探针](stage-4-workload-probes.md) | 调查完成；RV 4/8、LA 0/8，失败依赖已定位 | [ADR 0011](../adr/0011-workload-driven-abi.md) / [探针结果](../spec/workload-probes.md) |

阶段状态在实现和验收后更新；“实现完成”不等于“Docker 验收完成”。正式测试证据记录
实际源码快照和环境，不沿用其他 worktree 的通过结论。

旧  已正常移除；625 个日志文件归档于

## 最终验收与后续

固定 Docker 镜像下：验证器 12 组通过；两架构长名 / VM / ABI / ELF / FP 与
usertests 通过；官方 basic 独立启动及连续启动均各 60/64；完整入口矩阵 18/18。
新增通过项已纳入逐项基线，旧通过身份无回退。日志归档在本版本 的
`<测试记录目录>`、`<测试记录目录>`、`<测试记录目录>` 和 `<测试记录目录>`；
修复前的失败尝试保留于 `<测试记录目录>`，不计为最终通过证据。

剩余 basic 四项是 mount / umount。阶段选择保持现有环境，暂不增加 FAT 分区及后端。
新增 BusyBox 探针揭示后续应做 ELF 稀疏装载和真实 mprotect，详细依据见阶段 4。

| 提交 | 内容 |
| --- | --- |
| `3f164bc` | 建立总体计划和阶段索引 |
| `c9c0ad5` | 阶段 0 验证器与 ABI / ELF 契约 |
| `8efe91d` | 阶段 1 长名与原生盘格式 |
| `7b7e34b` | 阶段 2A VMA 与 munmap |
| `186aec6` | 阶段 2B 文件共享映射及回收 |
| `01cb4c5` | 双架构连续 basic 与源码取证 |
| `f1ed694` | 阶段 3 挂载资源边界 |
| `e0f97fe` | 阶段 4 BusyBox 探针与后续依赖 |
