# 测试资源与执行清单

本文区分“磁盘中有什么”和“内核实际运行通过什么”。资源清单工具只读镜像，
不启动测例。服务器与本地测试集相同，当前各套件的最新通过情况统一维护在
[官方测试集最新状态表](official-test-status.md)；本页保留资源、来源及执行入口。
细节见[双架构验收](firmware-dual-entry-validation.md)和[basic兼容性](basic-compatibility.md)。

12 组官方测试的内容、原理、内核能力要求及开发优先级见
[官方测试要求分析](official-test-requirements.md)，其中包含 basic 32 项逐项说明。

## 安装当前测试环境

日常初赛回归使用 [oscomp/testsuits-for-oskernel 的固定提交](https://github.com/oscomp/testsuits-for-oskernel/tree/8b58dd16d26d30f7c74d48d5832d870d3051b703)（`pre-2025`）。lmbench 和 LTP 的原入口分别在源码的 `scripts/lmbench/` 和 `scripts/ltp/`。双架构测试盘来自同仓库的 [pre-20250615 发布页](https://github.com/oscomp/testsuits-for-oskernel/releases/tag/pre-20250615)。上游默认分支 [final-2026](https://github.com/oscomp/testsuits-for-oskernel/tree/b5ec6ef8497e1818cbdec3b54bb722f036e57972) 对应 CAgent 和 BuildStorm 决赛题。

在 Linux 项目根目录执行以下命令。首次需要 git、curl、xz、flock、GNU coreutils 和至少两张 4 GiB 原盘的空间。

```sh
bash scripts/boot/setup-test-environment.sh
bash scripts/boot/docker-submission.sh
```

安装器固定源码提交，下载时核对压缩包和原盘的 SHA-256，两张盘均通过校验后才更新 `testsuits/current`。重复运行会就地核验已有输入。源码在 `testsuits/current/source/`，原盘在 `testsuits/current/images/`。多个工作树可以将 `WHU_TESTSUITS_DIR` 设为同一个绝对路径，安装和运行共用该目录。传入两个镜像路径仍可复现指定的历史输入。

2026-11-23 迁移前的本机环境收在 `testsuits/archive/2026-11-23-before-upstream/`。其中 `resources/` 保留旧盘、原压缩包和 QEMU 构建记录，两个 `reference-judge*` 目录保留旧评分器及其版本，归档内的 README 指向原始运行日志。新旧原盘摘要相同，活动目录使用独立文件。源码、镜像与运行日志保存在本机，Git 维护安装脚本和版本记录。

## 一次运行线上回执中的 11 组

在项目根目录运行 `scripts/docker-run-plus.sh`，默认依次启动 RISC-V 和 LoongArch，各测 glibc 与 musl。原有提交入口负责 basic、BusyBox、Lua、libctest、libcbench 和 iozone。扩展入口另外运行 iPerf、Netperf 的独立提交候选，以及原盘的 cyclictest 和 lmbench 脚本。LTP 按 `scripts/boot/ltp-cases.json` 明确选取 28 项：`exit01`、`sched_yield01`、`sysinfo01/02`、`sysconf01`、`string01`、`pipe04/05/09`、`mprotect01`、`munmap03`、`kill09/12`、`connect01`、`listen01`、`send01`、`sendto01`、`recv01`、`recvfrom01`、`fork05`、`pause02/03`、`sigaction01/02`、`sigprocmask01`、`fdatasync02`、`set_robust_list01` 和 `getuid01`。其中 `sigaction01` 四组合各有 4 个 TPASS、退出码为 0；`fdatasync02` 四组合有两条 TPASS，但因旧框架 TWARN 退出非零；`set_robust_list01` 四组合各有 2 个 TPASS 且退出码为 0；`getuid01` 用于定位新框架 IPC 初始化阻塞，`wait01` 因同样会在断言前调用 `setup_ipc()` 且公共文件 chmod 当前返回 ENOSYS，暂列 deferred；`get_robust_list01` 也暂缓，因为它在主体末尾前调用未实现的 `setuid(1)`。LTP smoke 输出 `ltp-pass-counts.json`，同时保留 TPASS token 和二进制退出码为 0 的数量；二者都是本地诊断指标，不等同于官方分数。

`ltp-full` 模式依据 `testsuits/current/source/scripts/ltp/ltp_testcode.sh` 从盘内清单取得普通文件名，并按 shell glob 顺序直接执行，四组合各使用一个客体；只有用例超时或客体异常时才重启客体。本地扩展 runner 会把辅助盘 p3 ext4 挂载到 `/tmp`，并在每项开始前清理 LTP 专属的 `/tmp/LTP_*` 与 `/dev/shm/ltp_*` 残留；原仓库 `ltp_testcode.sh` 本身不做这两项准备。`LTP_CASE_FILTER` 可用逗号分隔的文件名限定短范围，例如 `LTP_CASE_FILTER=linkat02,fallocate02`。每项默认等待 120 秒，可用 `LTP_CASE_TIMEOUT` 调整；到时由宿主结束 QEMU 并保存超时日志，不依赖客体信号机制。整组最长运行时间由 `PLUS_TIMEOUT` 控制，例如 `LTP_CASE_TIMEOUT=180 PLUS_TIMEOUT=7200 scripts/docker-run-plus.sh both ltp-full`。2026-11-27 合并前源码快照的全盘扫描已覆盖 11,320 个普通文件，207 次二进制退出码为 0、45 项严格通过、407 个 TPASS token；官方回执仍为 LTP 0。合并后 28 项 smoke 四组合各 202 个 TPASS token、21 次退出码为 0、18 项严格通过；增加 p3 `/tmp` 后 28 项统计仍相同。各次结果及源码绑定见[最新测试状态](official-test-status.md)。`ltp` 与 `ltp-batch` 仍用于快速回归候选清单。

提供 `PLUS_JUDGES` 时，`ltp`、`ltp-batch` 和 `ltp-full` 将 `RUN LTP CASE`、原始串口和真实退出码交给公开评分器。终端逐组合显示参考分和计分覆盖情况。`ltp-reference-scores.json` 记录分数、用例范围、评分器散列和没有退出记录的用例。`Summary:` 和 `passed` 行来自测试框架。运行环境设置 `LTPROOT` 以便用例找到测试盘资源，`TMPDIR` 指向可写 `/tmp`。

```sh
scripts/docker-run-plus.sh --help
SUBMISSION_QEMU_VOLUME=whu-qemu-9-2-1 PLUS_JUDGES="$PWD/testsuits/current/judges" scripts/docker-run-plus.sh
scripts/docker-run-plus.sh riscv-qemu netperf
SUBMISSION_QEMU_VOLUME=whu-qemu-9-2-1 scripts/docker-run-plus.sh both ltp-batch
```

`SUBMISSION_QEMU_VOLUME` 可指向已安装的 QEMU 卷，省略时使用 Docker 镜像内的 QEMU。`PLUS_JUDGES` 可指向可信的本地 `judge_*.py` 目录。本机核分使用 oscomp/autotest-for-oskernel 的 `a8583923` 版本；另一台机器可省略该变量，保留串口与场景判定。每次输出独立放在 `logs/run/docker-plus-*/`，内有源码快照摘要、各架构的 `summary.json` 和原始日志。指定评分器时同时生成 `scores.json`。缺组、缺评分器、非有限测量和 LTP 抽样分别标记。独立脚本的每次运行默认限时 600 秒，可用 `PLUS_TIMEOUT` 调整。出现失败、超时或未核分的 lmbench 会返回非零；查看报告可区分原因。`ltp` 为每个用例冷启动客体，便于隔离；`ltp-batch` 则每个架构/libc 仅启动一个客体，按 manifest 顺序运行并分别保存逐项日志，`PLUS_TIMEOUT` 按每个测试程序计时。批处理重用了客体状态，更适合快速筛查；官方成绩仍以正式入口实测为准。

保留串口后，切换评分器版本无需再启动 QEMU。例如在项目根目录执行
`python3 scripts/boot/plus_scores.py logs/run/<本轮目录>/riscv-qemu testsuits/current/judges`。
输出包含每组的分数、各测试点的名称和得分，以及所用评分脚本的 SHA-256。
同一入口也能读取 `docker-submission.sh` 生成的架构目录。

`all` 和 `ltp` 会把完整的盘内 LTP 文件名清单写入各架构的 `image-cases.tsv`，该表也收录 basic、libctest 和 BusyBox。当前两张盘各有 2,840 个 glibc LTP 文件和 2,820 个 musl LTP 文件。最新 28 项批处理 smoke 见 `logs/run/docker-plus-wincghEk/`：每架构/libc 一个客体顺序运行清单；每架构 19 次退出码为 0（musl 10、glibc 9），共 38 次零退出。这是按原测试脚本返回值计算的本地代理，不是官方分数回执；另记录每架构 202 个、合计 404 个 `TPASS` result token（断言计数，不是 PASS 个数）。新增 `fdatasync02` 每组合两条 TPASS，但 signal 48 的 TWARN 令该二进制退出 4；`set_robust_list01` 每组合两条 TPASS 且退出 0，增加了四次本地零退出代理。`pause02/03`、`sigaction02`、`sigprocmask01` 四组合都产生 TPASS；`sigaction02` 每组合 3 个 TPASS，其余每项 1 个 TPASS。`sysconf01` 每组合得到 musl 37 TPASS/19 TCONF，glibc 45 TPASS/10 TCONF/1 TFAIL；失败是 `_SC_CHILD_MAX` 返回 `EOPNOTSUPP(95)`。`getuid01` 四组合仍因公共 `fchmodat(53)` 返回 `ENOSYS` 而 TBROK；旧框架对信号 48、`sched_getaffinity(123)`、`umask(166)` 的不支持警告保留。`wait01` 因新框架在断言前必调 `setup_ipc()`，会遇到相同 chmod 缺口，暂列 deferred。逐项状态和 TPASS 统计在各架构目录的 `summary.json` 和 `ltp-pass-counts.json`。

## 清单工具

`scripts/inventory-image-cases.sh <镜像>` 使用 `debugfs` 只读提取 `/musl`、
`/glibc` 的 basic、LTP、libctest 和 BusyBox 候选，输出 libc、组别、序号与测例。
它不包含 lua、网络、lmbench、iozone、cyclictest 等全部组，不能作为总体覆盖率
分母。遇到 LTP 目录符号链接会拒绝继续，避免把不等价的枚举当成完整脚本行为。

`scripts/basic-image-inventory.sh <镜像>` 提取两套 basic 清单，检查 ELF 可读取、
记录 SHA-256 与解释器；需要 `debugfs`、`readelf`、`sha256sum`。它不执行程序，
也不验证解释器是否在盘内。

```sh
mkdir -p logs/run
./scripts/basic-image-inventory.sh testsuits/current/images/sdcard-rv.img \
  > logs/run/output_rv_basic_inventory.tsv
./scripts/inventory-image-cases.sh testsuits/current/images/sdcard-rv.img \
  > logs/run/output_rv_partial_inventory.tsv
```

## RISC-V 测试资源

- 工作镜像：`testsuits/current/images/sdcard-rv.img`。
- 已核验 SHA-256：
  `95973543db6b84a9a5e70f30da466ce292867aff5b689fb14c88dc9406e378b8`。
- `/musl`、`/glibc` 各含 32 项 basic；程序请求
  `/lib/ld-linux-riscv64-lp64d.so.1`。

## LoongArch 测试资源

项目沿用 `pre-2025` 测试源码和 `pre-20250615` 官方初赛磁盘：

- 源码：<https://github.com/oscomp/testsuits-for-oskernel/tree/pre-2025>，
  已核验提交 `8b58dd16d26d30f7c74d48d5832d870d3051b703`。
- 官方压缩包：
  <https://github.com/oscomp/testsuits-for-oskernel/releases/download/pre-20250615/sdcard-la.img.xz>。
- 工作副本：`testsuits/current/images/sdcard-la.img`。
- 迁移前的基线副本路径：`images/bak/oscomp-preliminary-loongarch64.img`。
- 解压后大小：`4294967296` 字节（4 GiB）。

```text
sdcard-la.img.xz: 3cbeae1095d788cd8255e4929bcc6dace96dbe4999b6eaec003ae6fe2cdba42b
oscomp-preliminary-loongarch64.img: 1aa79d03cf41e2a80ae4ed43771101c1e67ec8db41c3c20b77792fe6b1b85b50
```

2026-11-08 的资源核验确认两份本地镜像散列一致，`e2fsck -fn` 通过；
`/musl`、`/glibc` 各有 12 个 `*_testcode.sh` 入口和 32 项 basic。抽查 ELF
为 LoongArch ELF64，解释器为 `/lib64/ld-linux-loongarch-lp64d.so.1`。
这些是资源完整性结果，不计入内核通过率。

只读核验命令：

```sh
sha256sum testsuits/current/images/sdcard-la.img
e2fsck -fn testsuits/current/images/sdcard-la.img
./scripts/basic-image-inventory.sh testsuits/current/images/sdcard-la.img \
  > logs/run/output_la_basic_inventory.tsv
./scripts/inventory-image-cases.sh testsuits/current/images/sdcard-la.img \
  > logs/run/output_la_partial_inventory.tsv
```

需要 `e2fsprogs`、`binutils`，并让 `debugfs`、`e2fsck` 位于 `PATH`。
镜像被 Git 忽略，切换分支会保留本机文件，新克隆不会自带；缺失时应从官方 URL
下载并先后核对压缩包与解压镜像，不能覆盖已有磁盘或用其他年份镜像替代。

## 实际执行入口

以下命令是可用入口，不是已通过声明。每次先核对脚本参数、源码快照、镜像 ID、
实际 QEMU/CPU/RAM、官方盘 SHA 与私有日志/可写盘隔离。

```sh
# 双架构入口、多核、ABI/ELF/FP、原生压力、故障与既有性能回归
bash scripts/firmware-entry-test.sh

# 指定画像冒烟；linux_sparse/linux_protect 等由 --commands 显式选择
bash scripts/boot/docker-smoke.sh riscv-qemu --cpus 4 --bootargs boot.selftest=services
bash scripts/boot/docker-smoke.sh loongarch-qemu --cpus 4 --bootargs boot.selftest=services

# 官方 basic；追加 --shared 可检查同一单核客体中的连续执行
bash scripts/boot/docker-basic.sh riscv-qemu testsuits/current/images/sdcard-rv.img
bash scripts/boot/docker-basic.sh loongarch-qemu testsuits/current/images/sdcard-la.img

# basic 的 mount/umount 四例专项；只看评分面证据，不要求挂载后访问挂点内文件
bash scripts/xv6-mount-umount-test.sh testsuits/current/images/sdcard-rv.img

# 原 BusyBox/Lua 脚本；另一架构使用对应 profile 和官方盘
bash scripts/boot/docker-busybox.sh riscv-qemu testsuits/current/images/sdcard-rv.img
bash scripts/boot/docker-lua.sh riscv-qemu testsuits/current/images/sdcard-rv.img

# 完整原 libctest：static107 + dynamic110，保留每项原 5 秒限制
bash scripts/boot/docker-libctest.sh riscv-qemu testsuits/current/images/sdcard-rv.img --full
bash scripts/boot/docker-libctest.sh loongarch-qemu testsuits/current/images/sdcard-la.img --full

# 从源码构建导出，按提交磁盘顺序无输入串行执行并关机
bash scripts/boot/docker-submission.sh
```

`docker-libctest.sh` 不加 `--full` 仍只运行原清单中的 argv/clock_gettime/env/fdopen/string
五项；`--baseline` 保留 basic_prep 的空环境调用，不准备 /tmp。
当前默认 launcher `linux_libctest` 准备真实 /tmp、同 libc 的解释器链接与 glibc 查库环境；
`--full` 通过同 libc 的真实 BusyBox ash 运行原脚本，要求同时执行 static/dynamic。
脚本、runner、原 case 超时和断言不改，真实 FAIL 会使严格 host 验收非零。
启动器/原 shell 退出与测试自身 Pass!/FAIL 分别判断，细节见[负载契约](workload-probes.md)。

`docker-workloads.sh <profile> <官方盘>` 仅运行 true/false/echo/basename 小探针，
不能代替完整 BusyBox。Lua 与 libctest 有各自清单，不由 basic inventory 推导。
完整平台的 basic→BusyBox→Lua→libctest 顺序、组标记和总预算见[提交契约](platform-submission.md)；
接入完整清单不等于全部通过。

## 项目专项与覆盖边界

- `linux_names`、`linux_vm` 检查长名及映射/共享页/生命周期/容量和 OOM 回滚。
- `linux_sparse` 检查高地址 ELF、空洞、OOM/exec 和 AT_RANDOM；`linux_protect` 检查
  权限故障、拆分、共享写回和回收，`linux_protect mapping` 另覆盖 NONE/FIXED/ext4/EOF。
  `linux_protect io-fail` 仅适用归档了注入补丁的私有快照，不是产品接口。
- 普通信号 133 的 `linux_sigwaittest` 与 137 的 `linux_timedwaittest` 分别选装；
  不因前者名字含 sigwait 就推定已覆盖 137。`linux_rlimittest`、`linux_randomtest`、
  `linux_exe/linux_exetest`、`linux_pread/linux_preadtest` 等也须按 Makefile 选装。
- 日常构建中的 `linux_lua`、`linux_libctest` 需要 TEST_PROGRAMS；SUBMISSION 自动安装
  两者及 contest。`linux_rlimittest`、`linux_randomtest` 等专项不因此进入提交 NAMES。
- 默认原生分区保持 FSSIZE=2000；选装/提交盘与默认盘的实际占块分别核对。
  默认盘保留原 writebig 回归，不能在增加诊断文件后借旧余量声明容量足够。
- 完整入口包含 RFC 8439 向量及 37 个 FDT 夹具。固定 QEMU 9.2.1/10.0.2 的 LA NX
  故障投递限制仍存在，辅助 QEMU 的通过单列；迁移须有实际 CPU/generation/故障链证据，
  不能仅凭多 CPU 或 yield 宣称已测跨核迁移。

官方源盘只读挂入 Docker，QEMU 使用各脚本的 readonly/snapshot 保护，运行前后核对 SHA；
原生可写盘使用独立 snapshot/副本。所有专项、故障注入、性能采样与官方原测例分开记录，
不相加为总体通过率；最新成绩、源码身份和未覆盖项只维护在[状态表](official-test-status.md)。

合并 GitLab 远端提交后的本地全盘扫描已完整覆盖四组合 11,320 个普通文件，记录在 `logs/run/docker-plus-0JHYtdaV/`：273 个退出码为 0、65 项本地严格通过、545 个 TPASS token。三项是不同本地诊断指标，不能直接换算为官方分数；线上 LTP 仍为 0。
