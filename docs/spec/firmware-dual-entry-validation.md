# 双架构入口 Docker 验收记录

状态：当前合并候选已在固定 Docker 环境中完成入口矩阵、故障回归、原生压力、
官方 basic 和性能复验。本文只陈述实际运行范围，不把 QEMU 结果外推到实机。

2026-11-15 阶段 5 最终源码的完整入口为 **19/19**：新增 ChaCha20 向量，FDT
扩为 37/37，故障/电源仍为 27/27；双架构高核 usertests 及其余既定项目通过。
日志 `logs/run/firmware-validation-vudNEjyW/firmware-full-jhq9p5k5`，环境仍为下述
固定镜像。该矩阵没有执行 NX 故障专项，不能覆盖原版 QEMU 9.2.1/10.0.2 的 LA PNX
递归；专项及独立辅助 QEMU 证据见[阶段 5 计划](../plans/stage-5-elf-and-page-protection.md)。
源码、原失败记录及平台两版本复验均在该计划中分开列出；下文历史结果保持原版本含义。

2026-11-14 平台与兼容性 worktree 的整合验收单独记录在
[平台提交契约](platform-submission.md#兼容性阶段整合验收2026-11-14)，不能沿用旧日志作为新测试。

2026-11-13 的 Linux 兼容性增量在相同镜像上再次完成完整入口矩阵 **18/18**，
FDT 25/25、故障 / 电源 27/27 和两架构高核数 usertests 均通过。新日志：
`/home/sevailen/whu-os-linux-compat/logs/run/final/firmware-validation-i1lqO8Qu/firmware-full-f6bwnn6d`。
新 basic 已为两架构各 60/64，独立 / 连续启动结果一致，详见
[basic 兼容性](basic-compatibility.md)和[阶段索引](../plans/README.md)。
下文 2026-11-12 的命令、样本和 54/64 是原入口阶段基线，不替代这次增量记录。
原入口日志已归档到主工作区 `logs/archive/merge-prep-20261113/logs/run/`，旧
merge-prep worktree 已移除；下文历史日志名在该归档中查找。

## 环境

- 日期：2026-11-12（Asia/Shanghai）。
- 镜像：`zhouzhouyi/os-contest:20260510`。
- 镜像 ID：`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`。
- 镜像内 QEMU：RISC-V/LoongArch 10.0.2；OpenSBI 1.5.1。
- 测试脚本复制当前源码到容器私有目录构建；QEMU 使用 snapshot。
- 官方盘通过只读卷提供，测试前后 SHA-256 必须一致。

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
