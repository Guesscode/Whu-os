# A/B 后续功能验收计划

更新于 2026-11-25。协作基线为 `xv6-test`。当前默认入口依次执行 basic、BusyBox、Lua、libctest、libcbench 和 iozone。
iperf 七套件候选已完成双架构本地验收，待线上核对。lmbench 已验证单 p3 可写工作区，原文件负载接续见下表。
各阶段成绩与快照以[测试状态表](../spec/official-test-status.md)为准。

## 交付顺序

| 优先级 | A 负责 | B 负责 | 交付与转段条件 |
| --- | --- | --- | --- |
| 先收口 iperf 线上验收 | 用 `fix/iperf-platform-acceptance` 的固定提交做线上试测。保存版本、RV/LA 串口与评分明细，检查两套 libc 的六项吞吐指标及旧六套件回归。线上确认后再审阅默认入口调整 | 独立准备 lmbench p3 验证资源。复用现有镜像工具，核对目录归属、剩余块和 inode、文件同步以及卸载后的内容 | 四个架构/libc 组合各有六项真实输出，并能对应线上记录。若有零分或缺项，逐场区分超时、运行失败和解析失败 |
| 再闭合 lmbench 文件负载 | 按第 15 条原 `lmdd` 的 argv 验证实际 1 MiB 写入、原 fsync 返回、长度和读回。用真实生成的文件推进第 16/17 条映射，第 18 条单独核对文件创建和删除工作量 | 检查 p3 的短写、空间耗尽、同步及重挂载。提供原第 16/17 条需要的页源、写回、EOF 与截断契约，以及跨 fd、硬链接和重命名的稳定对象标识 | 先有四组合原负载的首个阻塞和错误分支证据。如果需要扩展可写 SHARED 或文件缺页，分别评审接口和验收 |
| lmbench 剩余资源与整套入口 | 单列第 13/14 条 `hello` 执行与打包问题。按第 24 条原 2–96 配置核算 task、fd、OFD 和内存峰值。候选闭合后运行四组合各 24 条 | 提供原文件资源的大小、内容、许可和可重建方案，检查可写文件映射涉及的卸载与孤儿回收 | 保留原 ELF、argv 和失败记录。每场要有工作量和退出证据，整套预算、清理及旧入口零回退后再审默认接线 |

iperf 有线上结论后，再决定是否用同样的流程验收 netperf 默认入口。B 可以在 iperf 试测期间独立完成 p3 专项。
LTP、UnixBench 和性能优化保留独立排期。新的优化先在同一画像上量化热点和收益。

## 文件边界与交接

- A 维护公共调用链、任务与 VM、`kernel/ext4_rw.*` 接线、`user/contest.c`、`Makefile` 和提交验证工具。
  文件 SHARED 的页表、同页可见性、脏页与 TLB 回收，以及按需缺页的可睡眠路径由 A 负责。
- B 维护 `kernel/lwext4/`、后端专用测试及镜像元数据验证。交付包含 `whu_lwext4_object_key` 的身份保证、
  mapping pin 的持有与释放规则、读写页与同步返回值、EOF/截断约定及失败回滚。现有后端页源和写回接口已可核对，
  公共可写 p3 映射目前为 eager PRIVATE。
- 需要同时修改共享头文件、公共接口或 `scripts/mkaux.py` 时，先写明接口、锁顺序、对象归属、依赖提交和验证输入，
  由 A 统筹公共接线。B 可先在私有盘完成后端验证。两人各自提交独立分支，交接以具体提交和测试证据为准。

## 验证和续接

优先用 QEMU 9.2.1 跑受影响专项，独立源码快照、构建和写盘。资源充裕时允许同批双架构并行，
每台客体仍按原顺序串行。验收记录绑定源码、镜像、盘散列、配置、实际命令、退出码及逐项结果。
若变更默认提交入口，必须以同一快照完整验证双架构和旧套件零回退。

- [网络入口与证据](loopback-network-public-integration.md#net4-iperf-platform)
- [lmbench 原文件负载取证](lmbench-original-workload.md#lm2-original-file-workloads)
- [iozone 与可写 ext4 接线证据](iozone-public-integration.md)
- [平台提交契约](../spec/platform-submission.md)与[性能候选](discussion-issues.md)
