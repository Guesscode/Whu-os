# 双架构入口 Docker 验收记录

本文保留入口最初整合的复现方法与历史记录，不外推到实机。
最新阶段10 B240在固定Docker的入口19/19、FDT37/37、负向/电源27/27及默认RV8/LA12
usertests/writebig通过，具体源码/命令/日志与原收尾缺一条收据的同源补跑见
[最新测试表](official-test-status.md)。LA完整NX固定QEMU限制未记通过，见
[页保护契约](elf-and-page-protection.md)。

下文2026-11-12的18组及54/64为历史基线，日志已在主目录
logs/archive/merge-prep-20261113/logs/run/保留。它们不替代阶段0—10的新源码实测；
各阶段演进已归并[总结](../plans/README.md)，当前平台流程另见[提交契约](platform-submission.md)。

## 环境

- 日期：2026-11-12（Asia/Shanghai）。
- 镜像：`zhouzhouyi/os-contest:20260510`。
- 镜像 ID：`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`。
- 镜像内 QEMU：RISC-V/LoongArch 10.0.2；OpenSBI 1.5.1。
- 测试脚本复制当前源码到容器私有目录构建；QEMU 使用 snapshot。
- 官方盘通过只读卷提供，测试前后 SHA-256 必须一致。

## 后续执行的容器复用约定

后续验收优先复用符合当轮镜像、工具/QEMU版本和挂载要求的空闲测试容器，避免每个测例都新建容器。
同一容器默认串行运行；每轮仍使用独立源码快照、构建目录、日志和可写磁盘snapshot，
不沿用残留产物，不共用可写fs.img，官方源盘只读及前后散列检查保持。
原测试的QEMU启动/关机、冷启动或共享guest语义也须保持，不能因复用容器而合并测试现场。

部分现有包装脚本仍通过`docker run`创建容器，并在退出时清理；这不表示已经实现自动复用。
适配复用入口时须保留原执行步骤、输入/源码绑定、产物校验和真实退出状态，不能编造复用参数，
也不能直接重启会重复旧任务的一次性入口。仅在必要挂载、工具或隔离条件不兼容时新增容器。

完成后先归档证据，再清理明确属于本任务且不再需要的临时容器。开发环境、可复用测试环境、
镜像、数据卷和宿主测试盘分别判断用途，不能随容器批量删除；具体约束见
[AI协作规范第6节](../../agent.md#6-docker-环境与验证)。本节是后续执行规则，不改写下文历史验收结果。

## 完整入口回归

运行命令：

```sh
DOCKER_BIN=/path/to/docker.exe bash scripts/firmware-entry-test.sh
```

`logs/run/firmware-validation-dRm4WnhF/firmware-full-j2md_w_y/results.json`
记录的 18 个汇总组全部通过：

| 组别 | 实际覆盖 |
| --- | --- |
| 构建 | 两画像构建、并发/增量和产物登记 |
| 二进制契约 | RX/R/RW LOAD、栈/BSS 分离、向量对齐、RV 无 M CSR/mret |
| FDT sanitizer | 25/25 fixtures，覆盖边界、重复项、拓扑、保留区和 initrd |
| RV 启动 | 1/3/8 核 × auto/SBI，共 6 组；含非零主核 |
| LA 启动 | 1/4/12 核，共 3 组 |
| 用户与 ABI | services、abi_test、Linux 静态/动态 ELF、statx、FP |
| 原生压力 | 两架构 `usertests -q` 均输出 `ALL TESTS PASSED` |
| 故障与电源 | 27/27：非法入口/参数、Sstc 拒绝、CPU 容量、迟到 CPU、关机/重启 |
| 性能 | RV auto/SBI 与 LA auto 各 7 次，保存原样本和摘要 |

在最终接口命名整理后，另运行两架构四核 smoke；两组均完成 services、
`abi_test`、`linux_p0`、`linux_static`、`linux_dyn`、`fp_test` 和
`usertests -q`。日志根分别为：

```text
logs/run/smoke-docker-riscv-qemu-nQDMz8jP
logs/run/smoke-docker-loongarch-qemu-BRpKmDfu
```

## 官方 basic

运行方式：

```sh
bash scripts/boot/docker-basic.sh riscv-qemu /path/to/oscomp-preliminary-riscv64.img
bash scripts/boot/docker-basic.sh loongarch-qemu /path/to/oscomp-preliminary-loongarch64.img
```

每项使用独立单核 QEMU，检查真实输出和子进程状态；超时、exec 失败或缺少可靠
验证器均不计通过。最终逐项结果：

| 画像 | musl | glibc | 合计 | 其余 |
| --- | --- | --- | --- | --- |
| RISC-V | 27/32 | 27/32 | 54/64 | 8 个非零退出，2 个未验证 |
| LoongArch | 27/32 | 27/32 | 54/64 | 8 个非零退出，2 个未验证 |

两套 libc 的非零项均为 mmap、mount、munmap、openat；umount 虽退出 0，因无
可靠输出验证仍归为未验证。没有用空实现或恒定成功消除差异。日志根：

```text
logs/run/basic-docker-riscv-qemu-cbDQKcG4
logs/run/basic-docker-loongarch-qemu-0DDjB4jY
```

盘文件的已知 SHA-256 为：

```text
RISC-V:   95973543db6b84a9a5e70f30da466ce292867aff5b689fb14c88dc9406e378b8
LoongArch: 1aa79d03cf41e2a80ae4ed43771101c1e67ec8db41c3c20b77792fe6b1b85b50
```

## 性能复验

`scripts/boot/perf.py` 对每种配置独立运行 7 次。timer/page 每轮 4000 次；
下表是 Docker QEMU TCG 中每次操作的中位耗时：

| 指标 | 中位数 | 可支持的结论 |
| --- | ---: | --- |
| RV Sstc timer | 188.200 ns | 在该画像中避免 SBI timer ecall |
| RV SBI timer | 2004.600 ns | 同一 auto 配置中的 SBI 对照；仍是正确回退 |
| RV PAGE_ZERO batch/global | 6354.350 / 7805.850 ns | 该批量微基准中锁合并有效 |
| LA PAGE_ZERO batch/global | 5286.320 / 5995.812 ns | 该批量微基准中位数降低 |

这些数值不能证明所有页分配调用、整个 OS、实机或相对 F7LY 的同等比例收益。
调度量子保持 100 ms，诊断统计默认关闭。

## 已知边界

未验收实机、EFI/U-Boot、稀疏 CPU ID、热插拔、suspend/resume、共享用户 mm、
向量/LSX/LASX、网络、完整 mount/mmap/VFS 或全部官方套件。官方 basic 的
历史 54/64 和阶段增量的 60/64 都不是“全部官方测试通过”；原生 `usertests -q` 也不能替代官方盘。

## 复现与判定

WSL 可通过 `DOCKER_BIN` 指向 Docker Desktop 客户端。无法 bind WSL 路径时，
可同时指定 `DOCKER_TEST_VOLUMES_FROM` 和 `DOCKER_TEST_IMAGE_DIR`，脚本仍会
按 basename 选择只读盘并核对宿主/容器及测试前后的散列。

验收必须同时满足：汇总脚本退出 0、测例断言通过、当前基线的 60 个 basic 项按架构/
libc/名称不回退、磁盘散列不变。54 项为入口阶段的旧基线。只看到 shell、退出 0 或 `PASS` 字符串不足以
替代对应断言。

## LLVM MO可选实验

[实验脚本](../../scripts/boot/llvm-mo-experiment.py)仅用于私有源码快照，不接入默认Makefile。
运行前复用规定镜像的空闲容器，核对镜像ID、工具及QEMU9.2.1；源码、命令和实际产物须独立归档。
脚本拒绝在带`.git`的活动工作区运行构建/客体阶段。实验契约与结果见[计划](../plans/llvm-mo-feasibility.md)。

在快照根目录运行以下命令，`RV_OFFICIAL_DISK` 指向已核验的原 RISC-V 官方盘。

```sh
python3 scripts/boot/llvm-mo-experiment.py --stage build --output results/mo
python3 scripts/boot/llvm-mo-experiment.py --stage functional --output results/mo
python3 scripts/boot/llvm-mo-experiment.py --stage basic --output results/mo --disk "$RV_OFFICIAL_DISK"
python3 scripts/boot/llvm-mo-experiment.py --stage perf --output results/mo --runs 7
python3 scripts/boot/llvm-mo-experiment.py --stage workload --output results/mo --runs 7
python3 scripts/boot/llvm-mo-experiment.py --stage analyze --output results/mo
```

三组均保持`-O2`和原RV ISA/ABI/代码模型，GNU汇编及链接不变；LLVM对照仅切换
`-mllvm -enable-machine-outliner=never/always`，不降低默认收益阈值。用户程序与测试盘完全相同，
各进程使用新的snapshot。单/四核smoke覆盖services、ABI/ELF/FP、futex/robust、同步、九类线程及原生测试；
basic另用原验证器按两libc、每例独立客体串行运行，源盘前后SHA必须一致。

体积区分链接前对象、最终`.text`（含对齐）、LOAD、BSS与非加载调试信息。性能按auto/SBI分别
预热一次、交错顺序测七轮，保留原始硬件时间计数和getpid负载；batch p95是1000次调用批次的
95分位时长，不是单次syscall的p95。另以四核、相同128MiB和相同盘运行原`linux_synctest`，
预热一次后交错七轮；宿主monotonic计时排除boot，保留原断言、退出和输出开销，不称为纯I/O吞吐。
CSV和JSON给出中位数、范围及配对变化；七轮bootstrap仅作探索，
不能证明等价或外推实机。无完整平台重跑就不更新完整平台成绩；本实验也没有测试用户态CFI展开兼容性。
