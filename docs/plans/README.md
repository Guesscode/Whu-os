# 开发计划与阶段状态

## 已有阶段成果

下表描述来源分支已完成的工作，合并后的重新验收见下一节。

| 阶段计划 | 状态与边界 | ADR / spec |
| --- | --- | --- |
| [0：验证与 ABI](stage-0-validation.md) | 完成；验证器、ABI 契约和双架构连续模式 | [ADR 0006](../adr/0006-linux-compatibility-validation.md) / [ABI](../spec/syscall-abi.md)、[basic](../spec/basic-compatibility.md) |
| [1：长文件名](stage-1-long-filenames.md) | 完成；原生文件名上限 62 字节，更新磁盘格式 | [ADR 0007](../adr/0007-native-long-filenames.md) / [名称契约](../spec/native-filenames.md) |
| [2A：区间与 munmap](stage-2a-mapping-regions.md) | 完成；VMA 登记与解除映射 | [ADR 0008](../adr/0008-linux-mapping-regions.md) / [映射契约](../spec/linux-memory-mapping.md) |
| [2B：文件映射](stage-2b-file-mapping.md) | 完成；PRIVATE / SHARED、写回和引用回收 | [ADR 0009](../adr/0009-file-mapping-shared-pages.md) / [映射契约](../spec/linux-memory-mapping.md) |
| [3：挂载前提](stage-3-mount-prerequisites.md) | 调查完成；按阶段决定暂缓 mount / umount 实现 | [ADR 0010](../adr/0010-mount-resource-boundary.md) / [资源边界](../spec/mount-resources.md) |
| [4：实际负载探针](stage-4-workload-probes.md) | 调查完成；历史 RV 4/8、LA 0/8，并非 BusyBox 全通过 | [ADR 0011](../adr/0011-workload-driven-abi.md) / [探针结果](../spec/workload-probes.md) |
| [5：稀疏 ELF 与页保护](stage-5-elf-and-page-protection.md) | 来源版本 的草案一并保留；待审阅、未实施 | [拟议 ADR 0012](../adr/0012-sparse-elf-and-page-protection.md) / [拟议契约](../spec/elf-and-page-protection.md) |

阶段 0—2B 原验收：验证器 12 组；两架构 basic 独立 / 连续各 60/64；入口矩阵 18/18。
阶段 3、4 的“完成”指调查与边界说明，不能表述为挂载和全部实际负载已实现。

## 本次整合验收

状态：整合验收完成。QEMU 9.2.1 / 10.0.2 平台测试均为两架构各 60/64、
完整入口矩阵 18/18、四核专项、12 项验证器和新旧磁盘格式检查通过。
实际命令与日志见[平台提交契约](../spec/platform-submission.md#兼容性阶段整合验收2026-11-14)。
验收覆盖平台无交互提交、双架构 basic、多核长名 / 内存映射专项及完整入口矩阵。
原生磁盘必须按新 `DIRSIZ` / FS magic 重建，不能把旧镜像当作新格式继续使用。
本地 basic 验证与平台断言计分是不同口径，不据此承诺 GitLab 得分。

## 后续起点

先确认上述整合验收，再按阶段 5 草案审阅范围推进 5A 稀疏 ELF、5B 页保护。
本次合并不自动批准或实施阶段 5，不恢复已暂缓的挂载，不顺带实现其他 Linux syscall。
已知 `execve` 诊断输出影响官方行位置计分的问题仍在，见上述提交契约；本地通过数
不能直接当成官方得分，这一输出适配问题应在后续平台提交前另行处理。
`docs/templates/` 作为本地未跟踪模板保留，不纳入本次提交。

## 阶段来源提交

| 提交 | 内容 |
| --- | --- |
| `3f164bc` | 总体计划和阶段索引 |
| `c9c0ad5` | 阶段 0 验证器与 ABI / ELF 契约 |
| `8efe91d` | 阶段 1 长名与原生盘格式 |
| `7b7e34b` | 阶段 2A VMA 与 munmap |
| `186aec6` | 阶段 2B 文件共享映射及回收 |
| `01cb4c5` | 双架构连续 basic 与源码取证 |
| `f1ed694` | 阶段 3 挂载资源边界 |
| `e0f97fe` | 阶段 4 BusyBox 探针与后续依赖 |

历史版本与输入校验标识：

- `7da9ccc`
