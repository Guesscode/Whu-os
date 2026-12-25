# xv6 改造协调记录（2026-10-30）

## 目标

以现有 RISC-V 初赛镜像为目标，实际启动至少 80% 的目标测试；不要求通过率，但最终须在官方容器中干净构建。测试清单与覆盖率统计以实际发现的入口为准；不修改原始评测镜像。使用现有 os-contest 或 f7ly-dev 镜像，无需核实赛季匹配。

## 初始分工

- 接收人：内核组，`../Whu-os-xiongda`，分支 `work/xiongda-xv6`。
- 指令：适配 `./scripts/docker-run.sh riscv-qemu` 执行 xv6 `make qemu`，建立有超时和日志的启动及原生回归基线；不修改 ABI 代码。
- 验收成果：提交 `ec9d964`、`1031aa1`、`5712a15`；内核组报告容器启动及原生 `opentest` 通过，日志位于其 worktree 的 `logs/run/output_xv6_baseline_20261030-162854_1ugyML.txt`。这不是完整原生回归。
- 兼容组静态 review 指出 tar 管道错误可能被掩盖、超时清理及截止时间处理有缺陷；已要求内核组修复，尚未整合。
- 接收人：兼容组，`../Whu-os-xionger`，分支 `work/xionger-xv6`。
- 指令：实现 xv6/Linux syscall ABI 隔离、未实现调用返回 `-ENOSYS`，并测试编号冲突及原生兼容；不修改内核组负责的启动脚本。
- 验收成果：提交 `d1eeeb1`；兼容组报告 ABI 冲突测试通过。正式 Linux ELF 加载入口尚不存在。
- 内核组静态 review 指出测试构建切换可能泄漏入口、未知 ELF 可能误入 xv6 分发表、`linux_p0` 回归以及 fork/exec 测试不足；已要求兼容组修复，尚未整合。

## 第二轮审查与分工

- 内核组修复启动脚本审查问题，提交至 `ceedb8e`；包括容器创建分离、有界清理及不确定时明确告警。已整合至 `xv6-test`，协调者独立运行 `scripts/xv6-baseline.sh`，QEMU、shell、单条 `opentest` 和正常退出通过，日志 `logs/run/output_xv6_baseline_20261030-164212_pTrzqj.txt`。已指派其推进只读 ext4 磁盘接入，保持原始镜像不变。
- 兼容组修复 ABI 测试入口残留、测试文件覆盖、ELF 程序头偏移截断及旧 `fs.img` 覆盖风险，提交至 `b2c8f0e`；内核组静态复核未发现新的整合阻塞。已整合，协调者独立运行基线和 `abi_test`、`linux_p0`、`forktest` 均通过，日志分别为 `logs/run/output_xv6_baseline_20261030-164620_ouvJw1.txt` 和 `logs/run/output_xv6_abi_integrated_20261030-164710.txt`。首次固定等待过短未观察到测试完成，不计为通过。
- 只读检查发现镜像 `/musl`、`/glibc` 均含 basic、LTP 和多个测试脚本；参考分支的初赛调度还涉及 libc、lua、网络、busybox 等，不能只用 basic 作为总体覆盖分母。抽样 `/musl/basic/getpid` 为带解释器的 RISC-V ET_DYN；私有标记测试不能代表该程序已支持。

## 下一步

内核组只读 ext4 切片经 review 修复尾随斜杠、VirtIO 特性协商、短 DMA 和故障注入配置残留后已整合；协调者在真实盘验证目录及 `/musl/date.lua` 与 debugfs 一致，原镜像哈希不变，日志 `logs/run/output_xv6_baseline_20261030-171100_MqmI1J.txt`。短完成、错误 ID、错误状态与构建开关切换测试通过；切换日志 `logs/run/output_integrated_ro_switch.txt`。尚未接入用户态路径，metadata checksum 未实现，不能用于可信执行。兼容组完成受限静态 Linux ELF 切片和 mkfs 原子发布，内核组静态 review 后已整合；协调者独立验证 mkfs、原生基线及 `linux_static`、`linux_p0`、`abi_test`，日志为 `logs/run/output_mkfs_integrated.txt`、`logs/run/output_xv6_baseline_20261030-165738_MUi6Jm.txt` 和 `logs/run/output_linux_static_integrated_20261030-165743.txt`。受限动态 ELF 尚未整合，真实 glibc loader 启动仍失败，不能视为兼容完成。

协调者提交部分清单工具 `scripts/inventory-image-cases.sh`；只读提取 basic、LTP、libctest 和 BusyBox，当前候选共 6268 项，见 `logs/run/inventory_partial_20261030.tsv`。它不含其他测试组，不是总体分母，也不证明执行。盘内 LTP 脚本遍历测试目录，候选常规文件分别为 musl 2820、glibc 2840；需要补齐完整清单和实际启动证据。已整合 `make qemu` 默认快照并通过原生基线，日志 `logs/run/output_xv6_baseline_20261030-170136_uKpd2X.txt`。兼容组在独立盘观察到真实 glibc loader 启动后以 127 退出，未进入主程序；正在补齐真实 syscall 依赖。内核组已提交 ext4 目录及文件读取，尚待内核侧验证；兼容组指出 VirtIO 故障注入构建开关可能残留，已要求修复。

## 第三轮分派（用量限制恢复后）

协调者已整合两人全部已提交切片并独立复验：原生基线、`linux_static`、
`linux_dyn`、`linux_p0`、`abi_test`、ext4 目录与文件读取（含 superblock
CRC32C 与组描述符校验）均通过，日志
`logs/run/output_xv6_baseline_20261030-171847_oJlt2v.txt`、
`logs/run/output_linux_suite2_20261030-171855.txt`。

- 内核组：只读 ext4 接入用户态。先做 Linux 只读 `openat/read/pread64/close/fstat`
  纵向切片并在真实镜像上验证，再做 Linux `exec` 从 ext4 装载程序与解释器。
- 兼容组：真实动态装载所需 syscall（mmap/mprotect、TLS、set_tid_address、
  set_robust_list、prlimit64、getrandom、faccessat、readlinkat、futex、
  clock_gettime 等），目标是真实 `/musl/basic/getpid` 真正进入用户态执行。
- 两人各自完成新提交后只读互审对方的提交；协调者负责整合与独立验证。

实测的镜像事实已直接告知两人，暂不单独落文档：初赛盘根目录只有 `musl`、
`glibc`，无 `/lib`；动态测例请求 `/lib/ld-linux-riscv64-lp64d.so.1`，该文件
只在 `/glibc/lib/`；`/musl` 与 `/glibc` 同名测例字节相同；`/musl/busybox`
静态链接。

## 当前状态

官方测例实际启动数仍为 0，覆盖率 0。Docker 基线、ABI 分流、静态 ELF、ext4
只读读取已可用；动态装载、用户态文件访问和 exec-from-ext4 仍在进行。

## 第四轮：口径收敛与编译脚手架

口径经过三次收敛，最终本阶段只考核**编译通过率**，运行结论一律记为未验证，
理由与边界见 ADR 0004。此前两轮被误当成“跑通”目标推进的实现仍保留但不当
作验收依据。

- 指令（内核组）：停止为运行结果调试 ext4_linux/exec 装载，先保证干净编译；
  只读 ext4 代码保持可编译。
- 指令（兼容组）：停止按 trace 追运行行为，先保证干净编译。
- 协调者撤销了自己两笔未验证提交（解释器路径回退 `d1c5b7b`、镜像布局文档
  `a991e46`），主分支回到 `5f74b17`，避免把未验证实现留在历史里。

新增 `scripts/build-matrix.sh`：在官方容器临时副本中逐目标编译并统计通过率，
目标集合从 Makefile 的 `UPROGS` 与该分支 `FS_IMAGE` 派生，宿主机测试仅在源码
存在时计入。

实测编译通过率（`logs/run/build-matrix-*.txt`）：

- 主分支 `xv6-test`：33/33，100%
- 内核组 `work/xiongda-xv6`：27/27，100%
- 兼容组 `work/xionger-xv6`：32/32，100%
