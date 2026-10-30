# xv6 改造协调记录（2026-10-30）

## 目标

以现有 RISC-V 初赛镜像为目标，实际启动至少 80% 的目标测试；不要求通过率，但最终须在官方容器中干净构建。测试清单与覆盖率统计以实际发现的入口为准；不修改原始评测镜像。使用现有 os-contest 或 f7ly-dev 镜像，无需核实赛季匹配。

## 初始分工

- 接收人：熊大，`../Whu-os-xiongda`，分支 `work/xiongda-xv6`。
- 指令：适配 `./scripts/docker-run.sh riscv-qemu` 执行 xv6 `make qemu`，建立有超时和日志的启动及原生回归基线；不修改 ABI 代码。
- 验收成果：提交 `ec9d964`、`1031aa1`、`5712a15`；熊大报告容器启动及原生 `opentest` 通过，日志位于其 worktree 的 `logs/run/output_xv6_baseline_20261030-162854_1ugyML.txt`。这不是完整原生回归。
- 熊二静态 review 指出 tar 管道错误可能被掩盖、超时清理及截止时间处理有缺陷；已要求熊大修复，尚未整合。
- 接收人：熊二，`../Whu-os-xionger`，分支 `work/xionger-xv6`。
- 指令：实现 xv6/Linux syscall ABI 隔离、未实现调用返回 `-ENOSYS`，并测试编号冲突及原生兼容；不修改熊大负责的启动脚本。
- 验收成果：提交 `d1eeeb1`；熊二报告 ABI 冲突测试通过。正式 Linux ELF 加载入口尚不存在。
- 熊大静态 review 指出测试构建切换可能泄漏入口、未知 ELF 可能误入 xv6 分发表、`linux_p0` 回归以及 fork/exec 测试不足；已要求熊二修复，尚未整合。

## 下一步

等待两人修复 review 问题并复核后整合至 `xv6-test`；核验干净构建、启动和原生回归。只读查看镜像确认根目录含 `/musl` 和 `/glibc`；仍需建立可复现的测试清单及覆盖率统计，并推进 Linux 用户态和文件系统支持。
