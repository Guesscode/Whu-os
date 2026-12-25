# WHU-OS 后续开发与 A/B 协作路线图

更新于 2026-11-29，协作分支为 `xv6-test`。目标是在 RISC-V 和 LoongArch 上维护一条可复现的评测发布线，
逐步扩大真实 Linux 程序的功能覆盖，再把最影响得分、整机耗时或稳定性的内核开销降下来。
路线图及 A/B 分工已于 2026-11-26 批准。UnixBench 的三条首测是功能扩展的第一批任务。

## 当前起点

- 当前源码的默认入口依次执行 basic、BusyBox、Lua、libctest、libcbench、iozone、iperf 和 netperf。
  组合候选已完成双架构默认入口的本地复验。四组合 iperf 共 24/24、netperf 共 20/20，
  1436 个原身份和 1544 条参考断言无新增回退。[本轮结果](../spec/official-test-status.md#integrated-eight-20261128)
  11 月 28 日 LTP 候选的最新线上截图为 1560.829862900718 分，LTP 原始明细 1546 分，含 netperf 22.1531 分。
  截图未附平台构建 SHA 或原始串口，当前 `xv6-test` 交付版本的联合线上回执仍待绑定。
  七套件候选的 iperf 线上实际运行 24/24、计 16 分。[LTP 候选与线上回执](../spec/official-test-status.md#ltp-online-20261128)
  [网络接线和候选证据](loopback-network-public-integration.md#net4-default-network)
- BusyBox 四组合的盘内第 23 条已在本地和七套件线上回执通过。旧评分器另列 `kill 10`，
  该清单与官方盘的版本差异已用原始串口重放定位。[评分修正与验证](../spec/official-test-status.md#busybox-kill-identity)
- lmbench 已完成 p3 共享映射、资源容量和可执行文件准备。独立候选四种架构/libc 组合各取得 24 项原负载输出和
  36 个计分字段。旧六套件加 lmbench 在两架构均满足项目本地 4200 秒预算。当前通过
  `WHU_SUBMISSION_LMBENCH=1` 启用，排在网络组之后。组合候选双架构均输出完整并在 4200 秒内
  自然关机。线上字段识别待取证。[最终联合轮](#eight-lmbench-integrated-repro)
- [UTF-8 交付候选](#eight-suite-locale-repro)的默认八套件将 libctest 从 800/868 提高到 809/868。
  按团队确认的线上范围，libctest 仅验收 RV musl 和 LA musl，本地均为 217/217。
  [四组合本地结果 809/868](#libctest-docker-contract-work)保留供查阅，
  59 个 glibc 失败退出后续专项排期。
  UnixBench U0 暴露的 `umask` 已通过四组合原负载和双架构单核、四核专项。
  对齐复制候选的四组合各通过原 27 条，共 108/108。第 19 条四组在原 20 秒窗口内均取得
  `COUNT|1|1|lps`，逐文件核对及 36 条 `fstime` 附证均通过。[完整轮](#unixbench-align-full)
  [后续属主及权限候选](#ltp-owner-mode)
  已通过双架构八套件复验。[进程组与 p3 候选](#ltp-pgid-cwd)在四组合越过 `setpgid`，
  其中三个原程序均退出 0，24 次 LTP 运行均恢复 p3。[UnixBench 16 路专项](#unixbench-16-work)已测量
  管道读取、装载与调度等待。单核 FIFO 与 socketpair 候选让三个组合的无压力 P1 取得采样，
  三个组合也在独立轮启动并回收 400 个压力 worker。原一秒启动间隔的最新候选中，RV 两组及 LA glibc
  的 P1/P8 均取得采样，LA musl 仍受官方 libc 的调度查询限制。
  [cyclictest 与 hackbench](../spec/official-test-status.md#cyclictest-pid-cleanup-20261128)
  套件成绩、限制和各自的源码版本统一维护在[测试状态表](../spec/official-test-status.md)。

<a id="next-lm4-unixbench"></a>

## 阶段顺序与交付条件

| 阶段 | 目标 | A 负责 | B 负责 | 转段或交付条件 |
| --- | --- | --- | --- | --- |
| 1．稳定发布基线 | 让已接入的套件在同一份发布源码上可构建、可运行、可解释 | 固定产物和回执，核对默认入口、评分字段、旧项回归和联合预算 | 验证 p3 空间、同步、清理及套件间资源复用，定位后端错误 | 双架构联合入口有完整本地记录，已有通过项逐项零新增回退，线上差异有版本与场景归属 |
| 2．扩大功能覆盖 | 推进 UnixBench 27 条原调用，用小范围 LTP 检查共享内核语义 | 维护原负载启动器，补实际暴露的进程、信号、时间、VM 和公共 ABI 缺口 | 交付文件负载资源，修复 lwext4、同步、容量问题，负责文件类 LTP | 四组合的 UnixBench 原调用逐项有结果；核对有效输出、真实工作量和清理。已选 LTP 用例有可复现的原判定与缺口归属 |
| 3．补实时与压力能力 | 递进验证 cyclictest，并扩大 LTP 能力族 | 核对时钟、亲和性、实时策略及压力进程所需的 IPC 与生命周期 | 维护可写资源、压力下的后端错误与回收证据，继续文件和挂载专项 | 单线程、多线程、无压力和有压力场景各有独立证据，选入交付的能力通过正向、错误和收尾验证 |
| 4．量化优化与发布 | 降低已确认的内核开销与超时风险，交付可复现的参赛版本 | 分析调度、唤醒、装载和提交热路径，维护整机性能基线与产物 | 分析块 I/O、目录操作和文件同步，在同工作量下验证收益 | 优化收益可重复，原语义和已有成绩保持；最终版本具备源码、产物、回归证据、平台回执和交付材料 |

阶段 1 的联合候选取证与阶段 2 的独立 UnixBench、LTP 首测可以并行。公共 ABI 或盘布局发生变化时，
先以同一冻结版本跑受影响专项，再将通过的改动纳入下一次整机验收。阶段 3 可提前核对 cyclictest 原参数和依赖，
正式接入以时钟、线程和压力路径的实测为前提。各阶段可积累性能基线，阶段 4 的优化以稳定工作量及热点测量为准入条件。

<a id="validation-closeout-20261129"></a>

### 2026-11-29 收口判定

本地发布基线固定为 `4d59274` 的构建及验收输入。GitHub `xv6-test` 的 `090ca67` 合入了 PR #19 的
独立 LTP 回执。主工作区 `5ab8217`、远端和两套已验发布归档的 433 项运行输入逐项一致。
[发布输入](../spec/official-test-status.md#github-delivery-20261128) · [独立 LTP 回执](../spec/official-test-status.md#ltp-online-20261128)

| 阶段 | 本轮收口判定 | 待验收条件 |
| --- | --- | --- |
| 1．稳定发布基线 | 本地通过。默认八套件及显式 lmbench 两种入口均完成双架构回归。公开网络评分器复现了七套件回执的 iperf 判定，并读出联合轮的 netperf 和 lmbench 字段。 | 以当前发行输入取得平台回执、构建标识和原始串口，绑定实际评分版本。 |
| 2．扩大功能覆盖 | 本地通过。UnixBench 四组合 108/108，36 条 `fstime` 有读回与清理证据。选定的 56 次 LTP 有原判定和缺口归属。 | LTP 后续能力扩展沿用实际失败和资源条件。 |
| 3．实时与压力 | 专项取证完成，实时接入未通过。LA glibc 满员 P8 已复现通过，RV 满员原期限未稳定通过，LA musl 的原库查询失败已在 Linux 参考复现。实时改动保留在专项快照。 | RV 两组在原参数和时限内获得完整采样、退出与回收。LA musl 需要支持调度参数查询的官方运行时，再复验原场景。 |
| 4．量化优化与发布 | 本地冻结通过。管道批量复制已随发布源码交付，网络唤醒对照保留在专项快照。两套产物与演示视频校验完成。 | 最终参赛交付待同源希冀回执和百度网盘分享链接。 |

在主工作区执行 `python3 -I -B logs/run/roadmap-closeout-20261129/replay-network.py` 和
`python3 -I -B logs/run/roadmap-closeout-20261129/audit-release.py`。复核四份原串口的组序、退出、预算与 p3，
重算两套归档各四个产物的 SHA-256，并对账 UnixBench、LTP 和公开评分结果。宿主脚本的 25 项检查再次通过。
明细见同目录的 `release-audit.json` 与 `network-score-replay.json`。
[公开评分重放](../spec/official-test-status.md#public-score-replay-20261129) · [内存与内核性能实施记录](kernel-memory-performance-roadmap.md#执行记录)

## 1．稳定发布基线

- A 固定源码与产物，用同一候选核对默认八套件四组合逐项回归、组顺序、退出和自然关机。
  线上试测对应同一发布输入，按场景核对 iperf 的两类单路 TCP 零分及 netperf 的五场输出。
  此前 RV glibc 的 `setvbuf_unget` 超时已归档，该组在线上验收范围外。
  [线上回执](../spec/official-test-status.md#最新线上回执) · [本地修正证据](../spec/official-test-status.md#setvbuf-unget-20261125)
- B 核对同一客体内 p3 的剩余块和 inode、后台任务退出后的资源释放、卷同步与下一组复用。把实际读写错误、
  容量不足和资源回收问题分别交给对应接口负责人。
- lmbench 保留显式候选。准备讨论默认启用时，用网络组之后运行 lmbench 的同一组合核对两架构完整输出和本地预算余量，
  并用对应线上回执确认四组合的 36 个字段。贴近预算或出现疑似宿主竞争的超时时，保留原结果并用同快照串行复核。
  4200 秒是项目本地每架构验收窗口，线上实际时限或字段规则以可取得的官方材料和回执为准。
  [提交契约](../spec/platform-submission.md#lmbench-独立提交候选)

线上评分规则或回执缺失时，记录受影响的候选与具体场景，继续推进独立功能批次。默认入口的后续扩大取决于联合验收结果。

### 默认八套件候选的源码与复现

2026-11-26 重新 fetch GitHub 的 `xv6-test`，远端与主工作区均为
`f40c7817b2b36979a874eb2a84af35053a1f3765`。相对交接点 `43548b5` 新增 LLVM 实验脚本和文档。
八套件批次的 408 个构建及验收输入逐文件匹配该提交，归档 SHA-256 为
`5b5f5f9ba0f0749f8b43877c4b69b804685bba3df795bd2f87d2ba0ab7ef8594`。复用空闲服务容器执行：

```sh
DOCKER_REUSE_CONTAINER=whu-qemu-9-2-1-build \
QEMU_RISCV=/qemu-9.2.1/bin/qemu-system-riscv64 \
QEMU_LOONGARCH=/qemu-9.2.1/bin/qemu-system-loongarch64 \
DOCKER_REUSE_RV_DISK=/tmp/p3-threads-7uj311qe/resources/riscv64.img \
DOCKER_REUSE_LA_DISK=/tmp/p3-threads-7uj311qe/resources/loongarch64.img \
WHU_SUBMISSION_JOBS=auto WHU_SUBMISSION_LMBENCH=0 \
bash scripts/boot/docker-submission.sh \
  images/oscomp-preliminary-riscv64.img images/oscomp-preliminary-loongarch64.img
```

镜像 `zhouzhouyi/os-contest:20260510` 的 ID 为
`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`。
两次 `make -j4 all` 的四个导出文件散列一致，已归档产物并重新校验。
QEMU 9.2.1 双架构并行，各用单核、1 GiB 和独立 snapshot。完整命令、分支核对、源码、
四产物及其散列见 `logs/run/submission-docker-ixkvalvk/` 下的 `branch-binding.json`、
`source.tar`、`artifacts.tar.gz` 和 `frozen-artifacts.sha256`。

两台客体无输入完成全部 16 个架构内分组（每套件先 musl 后 glibc），由 init 同步并自然关机，QEMU 均退出 0。
RV 用时 1145.802 秒，LA 用时 1025.384 秒。旧四套件 1252 个原身份和 1544 条参考断言逐项无变化，
libcbench 的 108 行与 iozone 的 32 项状态也与基线相同。网络 44 场均有原参数、真实输出、客户端退出 0、
后代和路径回收及端口重绑证据。严格驱动退出 1，保留了既有的 68 个 glibc 原失败和四次 iozone 向量模式不支持。

两架构分别保留了原始辅助盘、iozone 卸载后进入 iperf 的写盘快照及关机后的写盘快照。三个时点的 p3
均有 30711 个空闲 4 KiB 块、32757 个空闲 inode，根目录仅有原有的 `lost+found`。六次 `e2fsck -fn` 均退出 0。
每架构的交接与最终 p3 散列相同。两个官方盘的覆盖层实际写入范围均为 0 字节，宿主和容器的底盘散列前后一致。
逐项对照见同批 `comparison.json`，写盘证据见 `overlay-evidence/p3-recovery.json`。八套件线上回执待取证。
[本地场景明细](../spec/official-test-status.md#eight-suite-f40c781)

### U1 改动后的默认入口复验（2026-11-27）

按上节同一条 Docker 提交命令，从 U1 的 `source.tar` 解出独立源码目录后重新构建。
`logs/run/submission-docker-uwfnfimf/` 保存整机源码、四个导出产物、完整命令与串口，
归档内四个文件已按 `frozen-artifacts.json` 复核。整机归档 `cad613fc…0d2dbd22` 与
U1 专项归档 `76ab3876…7600a79d` 的 408 个文件内容和模式相同。两次独立构建的内核
ELF 调试段及辅助盘 p3 的两个格式化块有字节差异，两架构的内核入口、所有 LOAD 段、
辅助盘 MBR、原生分区和 FAT 分区一致。详见 `logs/run/unixbench-u1-xa29dr8h/product-bindings.json`。
每个批次的产物按各自的完整散列绑定。

两台客体无输入执行八套件并自然关机，RV 1059.209 秒、LA 943.678 秒。已验原身份与评分断言
零回退，严格驱动仍报告既有 glibc 和 iozone 结果，p3 回收及官方盘保护复核通过。八套件线上回执
以及显式开启 lmbench 后的整机预算仍待验收。[本轮状态和网络逐场输出](../spec/official-test-status.md#eight-suite-u1)

<a id="eight-suite-owner-repro"></a>

### 属主与权限候选的八套件复验（2026-11-27）

沿用阶段 1 的 Docker 命令、原盘与每架构 4200 秒窗口，在[属主与权限候选](#ltp-owner-mode)的源码副本执行。
首轮 `submission-docker-zqwthplo` 在两架构 `iozone-glibc` 期间因 Docker 停止中断。
恢复原服务容器后导出两份不完整串口，核对原专项构建的四个文件散列。记录见
`logs/run/ltp-mode-p7S36Mad/interrupted/`。重跑从归档重建工作目录，通过 Docker Desktop 客户端连接
同一镜像和 QEMU。整机批次 `logs/run/submission-docker-f66qviqy/` 的源码归档 SHA-256 为
`6a9e9c217cb41063d39f23c7a0e4c18d8e8536e5774f7277c71c5ca6798a631e`，
413 个文件的内容和模式与专项逐一相同。首轮两台客体均缺少关机和 QEMU 退出记录。

重跑中双架构均按原顺序完成八套件，RV 1017.406 秒、LA 892.687 秒，自然关机、QEMU 退出 0。
25 项宿主检查通过。专项与整机两次构建的内核入口、全部 LOAD 段、MBR、原生与 FAT 分区一致；
完整文件有 ELF 调试段和各 p3 两个格式化块的差异。两份四产物分别归档并复算散列。
实际命令、产物逐项对照和回归结果在 `logs/run/ltp-mode-p7S36Mad/` 的 `release-auto.json`、
`product-bindings.json`、`verification.json`。线上回执待取证。[逐场数据与盘面检查](../spec/official-test-status.md#eight-suite-owner-mode)

<a id="eight-suite-pgid-cwd-repro"></a>

### 进程组与 p3 候选的八套件复验（2026-11-27）

在[最终冻结源码](#ltp-pgid-cwd)的副本使用 `DOCKER_REUSE_CONTAINER=whu-qemu-9-2-1-build`、
`WHU_SUBMISSION_JOBS=auto`、`WHU_SUBMISSION_LMBENCH=0` 执行
`bash scripts/boot/docker-submission.sh images/oscomp-preliminary-riscv64.img images/oscomp-preliminary-loongarch64.img`
（实际传入原盘绝对路径）。完整环境、路径和 argv 在
`logs/run/ltp-pgid-cwd-t23s7qb8/release-auto.json`。整机源码归档
`logs/run/submission-docker-16r1s9pr/source.tar` 的 SHA-256 为
`685e94cef98bd4239422a25149afde754e772c78136200ea69ac9206517cef81`。
其 413 个文件的内容和模式与专项归档逐一相同。两次构建的内核入口及 LOAD 段、辅助盘 MBR 和
p1、p2 一致；完整 ELF 有调试段差异，各 p3 的 4 KiB 块 0、4 存在格式化差异。
专项、整机各自的四个产物均打包保存，散列及逐段对照在 `verification.json` 和 `product-bindings.json`。

两架构并行，每台保持原组顺序，均在本地 4200 秒内主动关机。严格驱动退出 1，
保留两架构 glibc 共 68 项原失败及四组合各一项 iozone 向量模式限制。导出、评分重放、
盘面审计均退出 0。八套件线上回执和网络组后启用 lmbench 的整机预算待验。
[耗时、网络五场输出与回收](../spec/official-test-status.md#eight-suite-pgid-cwd)

<a id="eight-lmbench-closeout"></a>

### 八套件后显式启用 lmbench（2026-11-28）

GitHub `xv6-test` 与主工作区 HEAD 为 `f40c7817b2b36979a874eb2a84af35053a1f3765`。
本批包含已在默认八套件验过的本地只读缓存候选。构建归档 SHA-256 为
`68311844fc56820a7827b12093a089cb0dd10dfddcb4512d468840209855786f`。它与共同诊断归档
`ccc6115a6cc07e2979b8344a1791c0b10fdf5a1eeb15401dae964878b629476e` 的 433 项文件内容
和模式逐项相同。复用原容器、QEMU 和原盘路径，在主工作区执行同阶段 1 的命令，设置
`DOCKER_BIN=docker.exe WHU_SUBMISSION_JOBS=auto WHU_SUBMISSION_LMBENCH=1`。
实际环境、参数、镜像 ID 和散列见 `logs/run/submission-docker-jkkp4f79/reuse.json`、
`schedule.json`、`artifacts.before.sha256` 及两个架构目录的 `command.json`。

两台客体各按原顺序跑完 18 组，四组 lmbench 均取得 24 项输出及 36 个字段。RV 自然关机用时
4902.713 秒，超出本地窗口 702.713 秒。LA 用时 4161.383 秒，余 38.617 秒。
双架构合计 1436 个原身份逐项无变化，原 1544 条参考断言的重放保持 1469/1544。
`compare-lmbench.py` 保留超预算判定和原断言对照，宿主封装命令中途收到 SIGTERM 后从容器原路径
导出两个完整客体记录。原串口、构建记录和宿主盘重新计算的散列随本批保留。
两次 `make -j4 all` 的四产物散列一致，导出的 `artifacts.tar.gz` 也已逐成员核对。
两架构关机后的快照 p3 均恢复空闲块、inode 及根目录，官方盘覆盖层写入均为 0 字节。
因 LA 并行轮仅余 38.617 秒，用同一冻结内核、辅助盘、QEMU 参数和原窗口串行复跑。
实际命令为验证锁下的 `validation-venv/bin/python -u lmbench-serial.py`。自然关机用时
4240.738 秒，超出 40.738 秒。718 个原身份及 48 项 lmbench 输出、p3 离线检查均完成。
[输出、分组和预算判定](../spec/official-test-status.md#eight-lmbench-combined-20261128)

<a id="eight-lmbench-integrated-repro"></a>

### 组合候选的八套件加 lmbench（2026-11-28）

在主工作目录执行 `bash logs/run/roadmap-closeout-AXaVnyiy/run-release.sh 1`。
脚本进入[组合候选](#integrated-candidate-20261128)的冻结目录并调用正式入口，
沿用阶段 1 的镜像、QEMU、官方盘及四产物构建，设置 `DOCKER_BIN=docker.exe`、
`WHU_SUBMISSION_JOBS=auto` 和 `WHU_SUBMISSION_LMBENCH=1`。正式构建输入与默认轮使用同一份
`ff0272daf09fd8341d1f70f2a1d9b42da5ef9e6c24e9b89108527575b2333cf7` 源码归档，
四个启用产物另行记录。两个单核、1 GiB 客体并行，各按原序执行 18 组并自然关机。
RV 耗时 2159.769 秒、LA 耗时 2624.215 秒，各余 2040.231 和 1575.785 秒。
四组合的 lmbench 均取得 24 项原负载输出和 36 个字段。
用 `bash logs/run/roadmap-closeout-AXaVnyiy/collect-release.sh logs/run/submission-docker-sdwxhnu8 1`
审计 p3 交接与最终覆盖层，重放四组合评分并复算所有构建输入与归档产物。1436 个原身份和 1544 条参考断言
零回退。两架构 p3 均完成回收，官方盘覆盖层写入 0 字节。
[输出与同快照判定](../spec/official-test-status.md#integrated-lmbench-20261128)

## 2．扩大功能覆盖

**UnixBench 是下一条完整功能主线。** A 先从计时和结束语义入手，再推进进程创建与执行、管道和上下文切换、
并发 shell、浮点状态。B 同期验证文件写、读和复制负载。各批先核实原 ELF、参数、实际退出和原指标。
驱动 shell 的管道输出还需核对上游程序是否真实跑完。四组合各 27 条原调用完成独立验收后，再对默认接入做整机预算与回归评估。
[UnixBench 测试契约](../spec/official-test-requirements.md#54-unixbench--p2)

**LTP 用来提前发现通用语义缺口。** 先在当前快照复核 `getpid01` 是否仍在 `chown` 初始化处中止，再选能到达原断言的
文件、进程、VM、时钟短用例。A 负责公共 ABI、错误码和生命周期，B 负责可写目录、权限元数据及文件后端资源。
每个用例记录前置资源、主体是否执行和原始判定；TPASS、TFAIL、TBROK、TCONF 分别保留，
helper 和候选文件数仅用于盘点。优先修复同时阻塞多个用例、会破坏旧套件或影响数据正确性的公共缺口。
[能力族与判定](../spec/official-test-requirements.md#64-ltp按能力族选取p1-开始p3-扩大)

**持续维护 libctest 的两个 musl 组。** A 对改动涉及的原调用做窄回归，B 协查读盘、映射与写回。
两个 glibc 组只保留本地观测记录。[已核对的测试范围](../spec/official-test-status.md#libctest-docker-contract)

### UnixBench 首轮独立取证（U0）

- A 在四组合运行原 `dhry2reg 10`、`whetstone-double 10` 和 `syscall 10`，保留原 ELF、参数、`COUNT` 输出、
  实际退出及首个阻塞。依证据核对定时信号、浮点、系统调用和输出路径，再扩大负载。
- B 核对 `fstime -b 4096 -m 8000` 所需的单文件长度、文件共存时的卷余量及 p3 目录归属，
  验证短写、读回、同步和清理，交付可重复的资源准备方式。
- 首批交付为四组合各三条原调用的结果和文件资源报告；下一批依据首个实际缺口安排。

本轮 U0 沿用阶段 1 的内核 ELF、init 和 mkfs，独立辅助盘只装原 init、U0 监督程序和文件探针。
在同一 Docker/QEMU 9.2.1 环境中，冻结构建目录为 `/tmp/whu-validation-a6BfNoLh`，
从独立诊断目录分别执行以下命令（使用冻结构建的 `validation-venv`，QEMU 路径同阶段 1）。

```sh
python unixbench-u0.py --source /tmp/whu-validation-a6BfNoLh --profile riscv-qemu \
  --disk /tmp/p3-threads-7uj311qe/resources/riscv64.img --fstime-source linux_ext4test.c --out riscv-qemu
python unixbench-u0.py --source /tmp/whu-validation-a6BfNoLh --profile loongarch-qemu \
  --disk /tmp/p3-threads-7uj311qe/resources/loongarch64.img --fstime-source linux_ext4test.c --out loongarch-qemu
```

复跑使用仓库的 `scripts/boot/unixbench-u0.py`、相邻的 `unixbench-u0.c` 和
`user/linux_ext4test.c`，指定已完成默认构建的源码目录和新的输出目录。本轮实际 Docker、
构建、QEMU 命令和产物散列在 `logs/run/unixbench-u0-toUs4GTr/`。
四组合各三项均直接退出 0 并输出有效计数，`syscall 10` 的 mix 忽略了 `umask(022)` 失败。
后续先核对该公共 ABI 的进程掩码、继承及创建语义，再复测原身份。各组合另有 24 条原调用待跑。
[原 COUNT、计时与首个阻塞](../spec/official-test-status.md#unixbench-u0-f40c781)

B 的 `linux_ext4test fstime_resources` 在每架构私有盘独占创建 `/rwtest`，挂载 `/dev/vda3`，
在卷内 `unixbench-u0` 目录创建两个数据文件。双架构均验证两文件共存、同步重挂后全量读回、
满盘短写与重试、清理及块和 inode 回收。四份原脚本和文件布局核对见
`logs/run/unixbench-u0-fstime-5cbs8rx_/inventory.json`。后续运行原文件负载时还需在原 cwd
准备对应的 `./fstime` 和动态库，并核对原 `-w/-r/-c` 的 COUNT 与实际工作量。

<a id="unixbench-u1"></a>

### UnixBench U1 和选定 LTP（2026-11-27）

本地候选基于 `f40c7817b2b36979a874eb2a84af35053a1f3765`。冻结的 408 个产品及验收输入归档
SHA-256 为 `76ab3876a88af7318f237af1544104be41f3a563d3052bad111323fa7600a79d`，
逐文件绑定见 `logs/run/unixbench-u1-xa29dr8h/source.json`。沿用阶段 1 的容器、镜像 ID、QEMU 和官方盘。
在容器私有目录 `/tmp/whu-unixbench-u1-BD8jhPlV` 执行 `make -j4 all`，再用该批内核与原 init 制作专项盘。
原生与 p3 创建文件、目录使用当前文件系统上下文的低九位掩码。fork 复制，`CLONE_FS` 共享，exec 保留。
[ABI 契约](../spec/syscall-abi.md#linux-已分派接口)

原 U0 监督器在新内核上重跑了全部 12 条原调用和双架构 `fstime_resources`。真实退出均为 0，
此前返回 `-ENOSYS` 的 `umask(022)` 见证现返回旧值 18（八进制 0022）。
在两架构各用 1、4 CPU 冷启动 `linux_ext4test umask`，核对旧值、继承、共享、exec、
新建、重开、独占冲突、零权限及符号链接。四次均退出 0 并自然关机。
实际 Docker argv、源盘签名、探针和客体结果分别见同批 `build-command.json`、`u0/launch.json`、
`u0/*-qemu/result.json`、`probe-run.py` 和 `targeted/*-qemu/`。
[本轮原判定](../spec/official-test-status.md#unixbench-u1-20261127)

完整轮使用私有启动器逐项直接等待原程序。在上述冻结产品目录外，按实际脚本执行
`python unixbench-u0.py --full --sort-source sort.src --source /tmp/whu-unixbench-u1-BD8jhPlV --profile <profile> --disk <官方盘> --out <profile>`。
容器 `/tmp/whu-unixbench-27-WVUbrJtu` 下的两台客体并行；每台以原顺序执行两套 libc。
宿主控制进程在导出前中断，其退出码未取得。两架构的驱动退出码（均为 1）、客体关机状态及串口已从原批次恢复，
恢复导出退出 0，宿主原盘前后散列相同。宿主 `logs/run/unixbench-27-LKFQTpnM/` 中的 `probe-files.json`、`commands.json` 与每架构的
`inputs.json`、`build-commands.json`、`command.json` 绑定诊断源码、参考数据、实际构建及 QEMU 参数。
四组合九条文件原负载全部通过。108 条中 101 条在完整轮取得有效输出和工作量证据，七条涉及并发 shell。
两架构的私有文件准备与原盘直接执行分别记录。随后使用同一内核，传 `--shell-recheck --sort-source sort.src`，
按 RV、LA 顺序独占容器复核第 17–19 条。四组合的 16 路原计数均仍为 0，12 项后代及临时文件均完成清理。
命令、源码与无文件内容采样的计数分别见 `logs/run/unixbench-shell-serial-cxqqg6ep/launch.json`、
`commands.json` 和 `summary.json`。UnixBench 继续作为独立负载。

选定的 LTP 首测在容器冻结目录运行 `validation-venv/bin/python probe-run.py`，RV musl 修正解释器后执行
`validation-venv/bin/python ltp-retest.py`。每个原程序独占新的辅助盘 snapshot。四组合各收集六个原结果。
`getpid01` 等四个程序在 U1 的共用首阻是临时目录 `chown`。由此优先核对 `fchownat`、UID/GID 持久化、
只读卷和错误路径；`munmap03` 的 DATA 资源限制及信号 48 的范围单独跟踪。
原日志的 TPASS、TWARN、TBROK 和实际退出见[测试状态表](../spec/official-test-status.md#unixbench-u1-20261127)。

<a id="ltp-owner-mode"></a>

### LTP 临时目录属主和权限（2026-11-27）

沿用上节的六个原程序、四种架构/libc 组合和独立 p3。第一次冻结只接入 `fchownat`，
源码归档为 `logs/run/ltp-owner-ved8uh_i/source.tar`（SHA-256
`9ae3cbcc50c25930df41f5d1ab09fc75be35839ca115790a25dccf55942766e3`）。修正私有探针的裸链接后，
双架构均在旧 v3 mkfs 制作的原生盘与标准 p3 上写入 32 位 UID/GID，关机后可由宿主和第二次冷启动读回。
四组合的 `getpid01`、`umask01`、`close01`、`time01` 共 16 次越过第 287 行的 `chown`，
在 `tst_tmpdir.c:289` 的 `chmod(...,0777)` 返回 ENOSYS。四份原 libc 的反汇编均确认系统调用号 53。
初次探针构建及修正轮分别归档于 `logs/run/ownership-ltp-4RczibUF/{chown54,chown54-r2}/`。

第二个候选接入三参数 `fchmodat`，冻结于 `logs/run/ltp-mode-p7S36Mad/source.tar`（413 个文件，
SHA-256 `dddcbf4a7403cef9015577fc8a74f7c0377ceb5e2eff9bbd23e4c14eb1075506`）。基点仍为 `f40c781`。
沿用阶段 1 的镜像及 QEMU 9.2.1，在容器私有目录 `/tmp/whu-ltp-owner-KnWpvY8Z` 执行
`make -j4 all`。两个架构各用 1 CPU、1 GiB、只读官方盘和独立辅助盘。专项在产品目录以外运行，
使用该架构原 init、该批内核及上轮 v3 mkfs。具体 Docker 与 QEMU 参数、原 ELF 散列和原始 wait 值
见诊断目录的 `launch.json`、`inventory.json` 及每次启动的 `command.json`。

```sh
python3 logs/run/ownership-ltp-4RczibUF/launch.py start chmod53 \
  --source logs/run/ltp-mode-p7S36Mad --only all
```

宿主另在 160 MiB 私有 ext4 镜像执行 `bash scripts/test-lwext4-host-image.sh`，核对高位 UID/GID、
权限、重命名和删除后仍打开的文件、ctime、只读与非法输入，以及 `debugfs` 双向读写时间扩展字段。
重挂检查及 `e2fsck -fn` 均通过。宿主专项归档的 91 个文件中，90 个与最终冻结输入逐字节和模式相同，
唯一差异为后端 README。命令与盘面证据见 `logs/run/lwext4-mode-PGrH769r/`，
逐项绑定见 `logs/run/ltp-mode-p7S36Mad/special-bindings.json`。

双架构共四次写入与冷启动专项均通过，24 次原程序均取得实际退出、原判定和监督器的卸载记录。
四个使用临时目录的程序在四组合均推进至 `setpgid(0,0)` 返回 ENOSYS。A 的下一处公共 ABI
是进程组设置，B 的下一处文件问题是 LTP 清理时的 16 次 EBUSY。每个失败路径已保留，退出后的
残留数量待测。[原始判定与退出码](../spec/official-test-status.md#ltp-owner-mode-20261127)

八套件复验后，使用同一专项内核和冻结源码内的 `scripts/boot/unixbench-u0.py` 再验原 U0。
两架构各运行 `validation-venv/bin/python scripts/boot/unixbench-u0.py --source <冻结构建目录> --disk <本架构官方盘> --profile <profile> --out <独立输出目录>`。
实际参数和两个退出码见 `logs/run/ltp-mode-p7S36Mad/u0/commands.json`。12 个进程均直接退出 0，
两架构均完成 p3 的满盘短写、重挂读回和资源回收。[四组合原 COUNT 与时间](../spec/official-test-status.md#unixbench-u0-owner-mode)

<a id="ltp-pgid-cwd"></a>

### LTP 进程组与 p3 临时目录（2026-11-27）

本轮从 GitHub `xv6-test` 的 `f40c7817b2b36979a874eb2a84af35053a1f3765` 继续，
对照上节的未提交属主与权限候选。先在旧内核运行 RV musl 原 `getpid01`。QEMU 9.2.1
的硬件断点观察到，删除临时目录时只有 PID 3 的 cwd 指向该目录，未持有 p3 文件描述符。
内核在 cwd 检查处返回 EBUSY。关机后从私有覆盖层提取 p3，`debugfs` 查到空目录
`/LTP_getACDEne`（inode 12），`e2fsck -fn` 退出 0。启动命令、断点和盘面记录在
`logs/run/p3-rmdir-c5dritNU/{commands.json,observe.log,p3-root.log,result.json}`。

A 的中间候选只变更进程组接线与专项。其 413 个构建输入在
`logs/run/ltp-pgid-4iqk4fw9/source.tar`，SHA-256 为
`2568ab0f244d428cc90f3c83fa26baf0d9f513edb32ab83d5125e4c417eebdb8`。
复用 `whu-qemu-9-2-1-build`，在私有目录 `/tmp/whu-ltp-pgid-qNLCjeBl` 中
执行 `make -j4 all`。直接从该目录的源码编译 `linux_threadtest pgid`，各架构用 1、4 CPU
核对建组、加入现存组、会话隔离、线程、fork 与 exec 边界。原 LTP 使用每次独立的 p3，
直接等待原 PID，在同步、卸载前分别枚举 `/tmp` 并采集块和 inode 计数。

A+B 候选在同一基点冻结 413 个文件，其中 15 个与上轮属主和权限候选有差异。
归档 `logs/run/ltp-pgid-cwd-t23s7qb8/source.tar` 的 SHA-256 为
`6b32d55daeae93c3fed07b85f20f847d74a36b552ed0f5248645b759c71444cf`，内容与模式核对在
`source-bindings.json`。规定镜像 ID 为 `sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`，
两个 QEMU 版本均为 9.2.1。双架构从私有目录 `/tmp/whu-ltp-pgid-cwd-W1lmaUWd` 构建成功。
两份源码使用相同的原 ELF 清单、监督器及启动参数生成器。完整 Docker 命令与散列在各次启动的
`launch.json` 和每架构 `binding.json`，每个客体的 QEMU、盘和核数在 `commands.json`。
以下为实际启动命令。复跑时为源码输出目录和专项批次名各取新值，以保留已有证据。

```sh
python3 logs/run/ltp-pgid-cwd-t23s7qb8/freeze-build.py logs/run/ltp-pgid-cwd-t23s7qb8
python3 logs/run/ltp-setpgid-eCalhFeY/launch.py start final --source logs/run/ltp-pgid-cwd-t23s7qb8
```

随后在最终冻结目录用同一工具链运行 `python3 scripts/lwext4-build.py`、`bash scripts/test-lwext4-host-image.sh`。
宿主私有盘检查通过。双架构各用 1、4 CPU 冷启动 `linux_ext4test cwd-rmdir`，
验证 fork 和共享 cwd、删除后同名重建、rename 覆盖时旧目录句柄的遍历与相对查找、
非空目录拒绝、挂载占用和绝对 chdir 恢复。四个客体均退出 0、自然关机，
四个独立覆盖层提取的 p3 均只含原目录项，空闲块和 inode 恢复，`e2fsck -fn` 均退出 0。
命令与各架构产物散列在 `logs/run/p3-rmdir-c5dritNU/candidate/` 的 `launch.json` 与架构子目录。
同源原 LTP 程序的首次失败和退出见[逐项测试表](../spec/official-test-status.md#ltp-pgid-cwd)。

同一候选的 `validation-venv/bin/python scripts/test-submission.py`（16 项）和
`scripts/test-lmbench.py`（9 项）均通过。U0 在私有目录 `/tmp/whu-unixbench-u0-sbkSCHUO`
调用冻结版 `scripts/boot/unixbench-u0.py --source <冻结构建目录> --disk <官方盘> --profile <profile> --out <profile>`。
两架构退出码均为 0，原 ELF、两组 libc 的参数、COUNT、实际退出、读回及满盘清理见
`logs/run/ltp-pgid-cwd-t23s7qb8/u0/` 中的 `commands.json`、各架构 `inputs.json` 和 `result.json`。

### libctest 归因与 UnixBench 并行（已批准，2026-11-27）

阶段 2 继续推进四组合 UnixBench 各 27 条原调用，同时优先排查有机会通过共享修复改善的
libctest 项。每次发布逐一保护已有的 800 个 PASS。868/868 保留为完整原套件的通过目标。
[阶段顺序与交付条件](#阶段顺序与交付条件)

1. **固定 17 个用例的失败证据。** `6b32d55d…` 候选在两架构的 musl 均为 217/217，
   glibc 均为 183/217。两架构、静态和动态失败的名称完全相同，即 17 个名称、68 个原身份。
   A 用当前串口首条失败断言对照既有参考，记录原 ELF、加载器、资源和参考版本。
   早期 RV 同 ELF 审计把其中 11 个名称归于运行库或断言行为；LA 和不同库版本按各自证据归因。
   `pthread_cancel_points` 另有双架构同 ELF 参考和 BZ33717 的证据。只补缺少或已失效的对照。
   [原判定与参考范围](../spec/official-test-status.md#剩余失败与评分差异)
2. **首批核对 UTF-8 locale 和一个混合错误路径。** B 核对双架构盘中数据与两个 glibc 版本，
   在私有盘验证来源明确、可由源码离线生成的兼容 locale 数据。先看 `setlocale` 和
   `nl_langinfo(CODESET)`，再运行原 `mbc`、`fgetwc_buffering`、`regex_escaped_high_byte` 的
   12 个身份；`swprintf` 的其余断言单列。A 对 `daemon_failure` 只查当前耗尽 fd 后
   EMFILE/EBADF 的首次差异，并与同 ELF Linux 行为核对。查到 WHU 公共接口的差异再修对应路径。
3. **继续 UnixBench 并发 shell。** A 利用已有串行记录查第 17–19 条。在四组合的同一原 20 秒
   窗口内核对 16 路为何没有完成一轮子任务，并补两组 musl 单路的输出覆盖。B 核对脚本输入、
   临时文件和回收；保留原盘执行和私有资源准备轮的各自结果。LTP 的 `pid_max`、
   `RLIMIT_DATA` 和信号 48 按已取证的首阻独立排期。
   [完整轮与串行复核](../spec/official-test-status.md#unixbench-u1-20261127)
4. **按原身份验收。** 保留官方盘、原 ELF、原 wrapper、单项 5 秒预算及全部失败记录。
   公共实现或随产品交付的资源发生变化后，先验受影响原项，再用同一冻结源码跑双架构默认八套件。
   验收比较已有 800 个 PASS 是否逐项保持、目标项有无新增 PASS、其余套件是否回退，并检查
   每架构 4200 秒窗口、自然关机及 p3 回收。八套件的线上表现等待绑定到该候选的回执。
   [本轮整机基线](../spec/official-test-status.md#eight-suite-pgid-cwd)

本轮在 `xv6-test` 核对了远端 `f40c7817b2b36979a874eb2a84af35053a1f3765`，
复核了进程组与 p3 候选 `6b32d55d…` 的 413 个源码文件。68 个原失败身份均已绑定到串口字节、
原 ELF 与 Linux 参考。四份 `daemon_failure` 的关键错误路径均与参考一致。
UTF-8 的私有目录资源对照中，16 个原身份有 9 个由 FAIL 转为 PASS。
未加文件采样的独占 UnixBench 复测保留四组合原 20 秒，16 路均为零完整迭代。
[失败身份与 locale 对照](../spec/official-test-status.md#libctest-identity-locale) · [UnixBench 串行复核](../spec/official-test-status.md#unixbench-shell-progress)

UnixBench 带只读 QEMU 插件的独立复核补齐了两个 musl 单路的所有文件。16 路四组的第一轮
均在原 20 秒闹钟之后完成，64 个 worker 最终全部退出并删除了 256 份内容正确的文件。
继续推进四组合各 27 条时，优先测量 16 路读取、执行与调度等待在 `od | sort -n` 一段的占比，
在同一画像保留原时限复测。最近一次 108 条完整轮仍按该次快照登记。
取证命令为 `python3 logs/run/unixbench-shell-progress-YM7D1uXt/trace/analyze.py run1`
和 `python3 logs/run/unixbench-shell-progress-YM7D1uXt/summarize.py`。

<a id="eight-suite-locale-repro"></a>

**UTF-8 交付候选。** `logs/run/libctest-locale-release-4fsod55i/source.tar` 冻结了 433 个文件，
SHA-256 为 `8210521c7f2a9734eb3e0184e446fa6a035af1c715b7e5968064dd5ea17958b6`。
相对进程组与 p3 快照，新增 locale 文本、许可、构建及清理代码，更新 `Makefile`
和 `user/linux_libctest.c`。内核源码相同。复用规定镜像和 QEMU 9.2.1，
默认和启用 lmbench 的构建均成功。直接读回四个导出盘的原生分区，
每个 `/locale.gz` 为 57589 字节。默认 RV/LA 的 2000 个 1 KiB 块分别余 384/117，
启用 lmbench 时分别余 373/95。16 项提交检查和 9 项 lmbench 宿主检查通过。
冻结、构建、选配容量核验及正式入口的实际命令记录在该目录的 `build-command.json`、
`optional-commands.json`、`host-checks.json` 和 `release-auto.json`。

```sh
make -j4 all
make -j4 all WHU_SUBMISSION_LMBENCH=1
validation-venv/bin/python scripts/test-submission.py
validation-venv/bin/python scripts/test-lmbench.py
bash scripts/boot/docker-submission.sh images/oscomp-preliminary-riscv64.img images/oscomp-preliminary-loongarch64.img
```

最后一条命令使用同源独立默认构建目录，传入两个官方盘的绝对路径，环境中
`WHU_SUBMISSION_JOBS=auto`、`WHU_SUBMISSION_LMBENCH=0`。各台客体依原顺序自行运行。

整机批次 `logs/run/submission-docker-wxslxvgf` 的源码归档 SHA-256 为
`04627ca3eee6eb68510165b2fde12ca695a8b02bc779a7c25b7cde7b697f7c19`。
433 个输入与专项归档内容及权限逐一相同。下表是本次实际启动的四个产物，用于绑定后续线上回执。

| 产物 | SHA-256 |
| --- | --- |
| `kernel-rv` | `2dc9738f62025b0e771986cc2ca62c00580b5a583cc5b65841748063174c8bed` |
| `kernel-la` | `ec025c2ec2b73f302b6f2009e39231dffa8307a9cbdb172101993a28a07ce043` |
| `disk.img` | `1458c2dcf438837c053e2350d3082df0231938d4a5499e6a8763da2ea853a0b5` |
| `disk-la.img` | `19d860adac58e30830018024a9b8b4228e2cef43bb090dfd62c4b2ea5b0ba794` |

专项构建和整机构建的内核入口、各 LOAD 段、辅助盘 MBR、p1、p2 一致。ELF 的 4 个调试段以及
p3 的第 0、4 个 4 KiB 块存在构建差异。整机目录内的无改动增量构建四个产物均逐字节一致。
两次构建的产物包、散列和逐段结果分别保留，汇总见 `libctest-locale-release-4fsod55i/verification.json`。
该候选在 1436 个原身份上只有预期的 9 项增益，通过了逐项回归核对。后续发布从 **809 个
libctest PASS** 逐项保护，UnixBench 与剩余 59 个原失败继续各自取证。默认八套件加 lmbench 的
联合客体预算和八套件线上计分仍待验。[本轮整机记录](../spec/official-test-status.md#eight-suite-locale)

<a id="libctest-59-work"></a>

### libctest 优先收口（2026-11-27）

本轮暂停 UnixBench 新开发，优先复验 libctest。远端 `xv6-test` 和本地 HEAD 均为
`f40c7817b2b36979a874eb2a84af35053a1f3765`，实际执行的 UTF-8 候选还包含工作区改动。
433 个构建输入的内容与权限逐项匹配上表整机快照 `04627ca3…`。复用上表发布内核与
辅助盘底图，各架构使用独立写盘快照，官方盘只读。为单跑 libctest，仅在各自私有辅助盘
p1 中替换最外层 `contest`。两台客体均按 musl、glibc 顺序执行原脚本、ELF 和 wrapper，
保留每项 5 秒期限。命令、顺序、退出及判定与八套件基线的 868 条记录逐项吻合。

RV 的 musl、glibc 分别通过 217/217、187/217，LA 分别通过 217/217、188/217。
两台客体分别在 122.390 秒、132.268 秒自然关机，底图散列前后一致。原有 809 项全部保持，
本轮新增通过 0 项。剩余 59 项涉及 16 个用例，各自都在同架构、同 ELF 的 Linux 参考中
重现了相同退出类型。59 项均已记录失败位置与对照证据，完整通过目标仍为 868/868。
[16 个用例的逐项归因和静态链接对照](../spec/official-test-status.md#libctest-59-closure)

批次目录为 `logs/run/libctest-59-FV0r4vgr/`。复用容器 `whu-qemu-9-2-1-build`，
系统及用户态 QEMU 均为 9.2.1。容器工作目录 `/tmp/whu-libctest-59-FycQ8UyL` 内的客体命令为
`flock -w 600 /tmp/whu-validation.lock /tmp/whu-locale-build-xhicoCYy/validation-venv/bin/python guest3.py`。
两架构的完整 QEMU 参数在 `guest3/<profile>/inputs.json`。容器镜像、各产物与官方盘散列见
`config.json`，同 ELF 参考及取消点复跑的实际参数和退出见 `reference/runs.json`、
`cancel-reference/runs.json`。在仓库根目录可用以下命令从保留的原始记录复核结论。

```sh
PYTHONDONTWRITEBYTECODE=1 python3 logs/run/libctest-59-FV0r4vgr/check.py
python3 logs/run/libctest-59-FV0r4vgr/verify-focus.py
```

本轮没有定位到能使这些原断言通过的 WHU 公共实现或交付资源差异。保留 59 个原 FAIL。
当相同 ELF 在可比环境产生不同结果、定位到 WHU 公共差异，或官方测试 ELF、运行库更新时，
重开对应身份。若修复涉及产品，先复验目标项，再以同一源码运行双架构默认八套件并逐项保护
已有 809 个 PASS。当前八套件整机成绩沿用上轮，八套件线上回执仍待取得。

<a id="libctest-docker-contract-work"></a>

### 核对 Docker 中的 libctest 要求，用 F7LY 验证剩余失败（2026-11-27）

本轮按最新优先级集中处理 libctest。GitHub `xv6-test` 与本地 HEAD 均为 `f40c7817b2b36979a874eb2a84af35053a1f3765`。
逐文件核对了含工作区改动的 433 个构建输入及权限，归档 SHA-256 为
`04627ca3eee6eb68510165b2fde12ca695a8b02bc779a7c25b7cde7b697f7c19`。
复用容器 `whu-qemu-9-2-1-build`（`zhouzhouyi/os-contest:20260510`），两架构均使用
`/qemu-9.2.1/bin/` 下的 QEMU 9.2.1。WHU 复用该源码构建的发布内核，每个架构使用只读官方盘和独立辅助盘快照。
测试脚本、wrapper、ELF 和组内顺序均来自对应官方盘。双架构共 809 PASS、59 FAIL，较上轮无变化。

本批原始记录在 `logs/run/libctest-docker-contract-X5157Q8v/`。下列四个脚本依次在容器私有目录
`/tmp/whu-libctest-contract-BKbhwqSo` 运行，每次运行各自取得验证锁，批内按架构并行。

```sh
for script in run.py linux-reference.py compare-linux.py f7-run.py
do
  docker exec -w /tmp/whu-libctest-contract-BKbhwqSo whu-qemu-9-2-1-build \
    flock -w 600 /tmp/whu-validation.lock /tmp/whu-locale-build-xhicoCYy/validation-venv/bin/python "$script" || exit 1
done
```

`run.py` 执行 WHU 的完整 868 项并重放参考评分器。`linux-reference.py` 和 `compare-linux.py`
在 Debian 内核上复跑完整清单并验证工作目录 DSO、页对齐和内存限制。`f7-run.py` 在独立 ext4
测试盘上启动 F7LY 的现成内核，按原相对顺序执行 WHU 失败的 30 条 RV 和 29 条 LA glibc 命令。
`receipts.json` 记录镜像 ID、产物与底图散列及实际命令，`f7-verification.json` 记录 F7LY
参考文件和内核的散列。复核已保留的日志可在宿主执行以下命令。

```sh
cd logs/run/libctest-docker-contract-X5157Q8v
python3 audit.py matched
python3 f7-audit.py
```

两套对照均重现全部 59 个失败。本轮没有发现可移植到 WHU 并使原断言通过的 F7LY 修复。
该轮按四组合记录本地结果。随后团队确认线上只计双架构 musl，共 434 个原身份，均已在本地通过。
八套件线上回执仍待取得。[四组合实测、评分口径与 F7LY 对照](../spec/official-test-status.md#libctest-docker-contract)

<a id="unixbench-16-work"></a>

### 恢复 UnixBench 第 19 条，测量 16 路管道（2026-11-27）

libctest 的 59 项完成同 ELF 对照后，阶段 2 回到 16 路 shell。当前 `xv6-test` 与远端均为
`f40c7817`，工作区 433 个构建输入的内容和权限逐项匹配 UTF-8 候选的整机归档
`04627ca3…`。无探针轮使用上表的 `kernel-rv`、`kernel-la`。私有驱动选中原清单第 19 条，
保留 ELF、参数、计时及父进程等待与清理。各架构的无探针和诊断轮使用相同的私有辅助盘底图，
每次冷启动使用独立写盘快照。四组合在无探针轮均未在原 20 秒内完成一组。
[原判定与等待时间分解](../spec/official-test-status.md#unixbench-16-pipeline)

证据批次为 `logs/run/unixbench-pipeline-DazjyHcO/`。复用规定镜像的
`whu-qemu-9-2-1-build` 容器，QEMU 9.2.1，1 CPU、1 GiB，官方盘只读，各轮独占验证锁。
容器工作目录 `/tmp/whu-pipeline-PNcuIfuh` 中实际执行了以下命令。各轮 QEMU 参数、
内核与底图散列在对应架构的 `inputs.json`，运行时长及底图读回在同目录。

```sh
flock -w 600 /tmp/whu-validation.lock /tmp/whu-locale-build-xhicoCYy/validation-venv/bin/python run.py baseline
python3 prepare.py
flock -w 600 /tmp/whu-validation.lock sh diagnose.sh
flock -w 600 /tmp/whu-validation.lock sh sites.sh
```

宿主在批次目录运行 `python3 verify.py` 和 `python3 verify-sites.py`，分别从串口重建
各进程在原窗口内与完整生命周期的耗时，并对账睡眠通道。`receipts.json` 绑定正式输入、
实际命令和私有诊断补丁。四组合一致地显示：下游 `sort -n` 等空管道，上游 `od` 读取时
主要等 p3 的 `ext4 mount` 锁。下一项由 B 记录该锁持有者正在执行的文件操作、持锁区间内的
盘请求与阻塞，A 将这些区间与持锁任务的就绪等待对齐。候选改动按相同四组合原计时复测，
逐项检查有效 COUNT、文件内容和回收。本轮只在私有内核加入诊断，八套件及 libctest 沿用各自最近的验收记录。

<a id="unixbench-p3-owner-work"></a>

### 测量 p3 持锁者并复验第 19 条（2026-11-27）

本轮接续 16 路管道专项。远端及本地 `xv6-test` 同为 `f40c7817`，433 个工作区构建输入的内容
和权限逐一匹配归档 `04627ca3…`。复用 `whu-qemu-9-2-1-build`，QEMU 9.2.1，单核 1 GiB。
使用上轮的只读官方盘与第 19 条专用辅助盘，每次 `-snapshot` 冷启动，每台依次运行 musl、glibc。
性能实验在同一容器中独占验证锁，RV 和 LA 串行执行。采样同时记录持锁者的执行、就绪、等待盘完成
及其他睡眠时间，并对齐读取中的 `od` 在同一锁上的等待区间。

四组中，持锁者已就绪但尚未得到 CPU 的时间占 `od` 挂载锁等待的 59.6%–93.3%。
按实际读路径做了一项私有候选试验，取文件长度时直接读取已打开 inode 的元数据，省去
为刷新长度而发出的文件开头一字节读取。四组在原 20 秒内的有效 COUNT 仍为 0。
该候选只用于诊断。后续原调用优化优先核对持锁者从盘完成被唤醒到重新运行的延迟，
并用相同文件内容、原期限和无探针结果验证收益。[逐组合读数与文件核验](../spec/official-test-status.md#unixbench-p3-owner)

证据目录为 `logs/run/unixbench-p3-owner-a1xn761_/`。容器私有目录
`/tmp/whu-owner-UGUD8yP1` 内依次执行 `prepare.py`、`owner-run.py`、`size-trial.py`。
三者均在 `/tmp/whu-validation.lock` 下使用 `/tmp/whu-locale-build-xhicoCYy/validation-venv/bin/python`。
`owners.patch`、`lock_owner.c` 和 `size-trial.patch` 对应两套独立私有内核。
两架构的 `inputs.json` 记录实际构建、QEMU 参数、内核和底图散列。最后用上述容器解释器在同一锁下执行
`confirm.py`，由只读 QEMU 插件记录文件内容。宿主在批次目录运行 `python3 verify-owner.py`、
`python3 audit-trial.py` 和 `python3 analyze.py size-confirm` 复核时间、原输出和 256 份文件。

<a id="unixbench-p3-wakeup-work"></a>

### 复验辅助盘完成后的调度延迟（2026-11-27）

重新 fetch 后，GitHub `xv6-test` 与主工作区仍为 `f40c7817`。归档 `04627ca3…` 中的
433 个构建输入逐一匹配工作区内容与权限。本批复用 `whu-qemu-9-2-1-build`，镜像 ID
`85dec949…ef12d`，QEMU 9.2.1，单核、1 GiB。RV 与 LA 独占同一验证锁依次冷启动；
每台先运行 musl，再运行 glibc 的原 `./looper 20 ./multi.sh 16`。官方盘只读，计时轮使用
上轮同一辅助盘底图和独立 `-snapshot`。

本批证据在 `logs/run/unixbench-wakeup-oRAWMMfd/`。容器私有目录
`/tmp/whu-wakeup-h8iknGFM` 中运行 `python3 diagnose.py`，再用
`/tmp/whu-locale-build-xhicoCYy/validation-venv/bin/python run.py latency` 启动诊断客体。
每组采样以客体时钟的原始闹钟期限截断。宿主在证据目录执行 `python3 verify.py latency`，
逐组核对运行状态、等待任务数、调度区间的时间总和及磁盘散列。
随后在同一配置下运行 `python3 phase.py` 和 `run.py phase`，宿主用 `python3 verify.py phase`
逐组核对竞争任务处于 `execve`、`clone`、读写等阶段的时间。两轮串口、构建命令、内核散列、
QEMU 参数及关机状态保存在本批的 `latency/` 和 `phase/`。
管道和辅助盘两个对照均从 `source.tar` 单独建树，在同一验证锁下分别执行
`python3 pipe.py`、`run.py pipe`、`confirm.py pipe` 及
`python3 poll.py`、`run.py poll`、`confirm.py poll`。其中 `run.py` 与 `confirm.py`
使用上述容器 venv。插件轮按实际 ELF 绑定指令地址，将辅助盘挂在独立 qcow2 覆盖层，保留关机后的
盘供 `p3-audit.py` 与 `e2fsck -fn` 复验。QEMU 系统模拟器为 9.2.1，离线镜像工具
`qemu-img` 为 10.0.2。宿主用 `verify.py` 核对无探针轮，用 `analyze.py` 核对文件和后代，
用 `official-reads.py` 将只读盘请求与 ELF 块号关联。中断的 LA 插件轮由 `resume.py` 单独冷启动补验。
根据重复读实测，产品候选仅改动 `kernel/virtio_ro.c` 的只读块缓存。新的 433 项源码归档为
`ccc6115a6cc07e2979b8344a1791c0b10fdf5a1eeb15401dae964878b629476e`。在上述私有目录执行
`cache.py` 准备候选，用 `run.py cache` 核对首轮，`confirm.py cache` 核对文件，
再用 `repeat.py cache` 无探针复跑。发布对照执行 `control.py`。原始调用和退出见 `cache/`、`cache-repeat/` 和
`control/`，只读插件、块号统计和离线 p3 检查见 `cache-confirm/`、`cache-official-reads.json`。
[四组合调度延迟](../spec/official-test-status.md#unixbench-p3-wakeup)

同一 433 项候选在私有源码目录执行 `make -j6 all`，构建发布产物。容器 venv 运行
`full.py`，分别用仓库 `scripts/boot/unixbench-u0.py --full --sort-source full/sort.src`
从两张官方盘提取原 ELF、脚本和参数。两台单核客体并行，每台依次执行 musl 和 glibc 的
27 条原调用。第 17–19 条使用可执行的原脚本副本和经散列核对的上游 `sort.src`。
只读 QEMU 插件同时记录每次成功写入的内容、返回值及删除结果。宿主在本批证据目录执行
`python3 check-full.py`，核验计数、各轮工作量、进程回收，再与 U1 的原调用逐项比对。
`hold-full-disks.py full` 只读保留本轮实际覆盖层，在客体关机后核对 p3 和官方盘写入量。
并行整轮通过 105/108，U1 已通过的 101 条全部保留。宿主在冻结目录运行
`python3 -B scripts/test-submission.py` 和 `python3 -B scripts/test-lmbench.py`，分别通过 16 项和 9 项。
[整轮原计数与工作量](../spec/official-test-status.md#unixbench-cache-full)

同一验证锁下以容器 venv 执行 `memory.py`，用每架构的正常发布内核验证 64 MiB、1 GiB
四核并发读及缓存容量，再用单独的 `B=build/fault-<arch>-<mode>` 目录构建
`XV6_RO_FAULT=short|id|status` 的内核。四次正常启动、六次错误注入均通过。`cache-memory/`
保存专用辅助盘的构建命令、给定哈希、每轮完整 QEMU 参数、运行时长及原始串口。

正式八套件在冻结目录使用阶段 1 的 `scripts/boot/docker-submission.sh` 命令和相同的两张官方盘，
`DOCKER_BIN=docker.exe`、`WHU_SUBMISSION_JOBS=auto`、`WHU_SUBMISSION_LMBENCH=0`。详情见
`logs/run/unixbench-wakeup-oRAWMMfd/release.json` 与 `logs/run/submission-docker-siv1bqqi/reuse.json`。
正式归档 `07b0cb19…` 与 UnixBench 候选 `ccc6115a…` 的 433 个输入文件内容和权限全部一致。
两次独立构建的双架构内核入口和 LOAD 段一致，差异限于四个调试段。辅助盘 MBR、p1、p2
一致，p3 的第 0、4 个 4 KiB 格式化块不同。各自产物有独立的完整散列。宿主在诊断目录运行
`python3 -B replay-release.py`，核验正式产物、原组顺序、既有判定、评分重放及 p3 收尾。
取盘工具首次扫描无关进程时遇到权限错误，`recover-release-disks.py` 在两客体进入 iperf 前
重新持有同一启动的四个覆盖层，交接、自然关机、离线核验均已完成。
[双架构默认入口及 BusyBox 重放](../spec/official-test-status.md#eight-suite-ro-cache)

11 月 27–28 日，`serial-full.py` 用并行轮的同一内核、辅助底盘和只读插件，先 RV 后 LA
各冷启动一次。只更改两个客体的调度顺序和宿主日志位置。宿主运行 `python3 check-full.py full-serial`
核对同轮原始计数与工作量，结果为四组各 26/27。`full-serial-disks/results.json` 的两架构文件系统检查均通过。

随后在同一锁下用 `full-passive.py` 和 `prepare-passive.py` 准备客体外逐文件核验对照。
与原监督器的差异仅在三个 shell 场景的观察方式。两次串行轮的 QEMU 插件字节一致，
`full-passive/inputs.json` 和 `passive-supervisor.json` 分别绑定原产品、插件和私有监督源码。
宿主执行 `python3 check-full.py full-passive`、`python3 compare-full-shell.py` 复核。
四组原第 19 条仍为 0，串行完整轮均为 104/108，单独的第 19 条成功记录按各自启动归档。
最后用 `post-full-control.py cache` 回到最初第 19 条单项的内核、辅助盘、无插件命令，
宿主执行 `python3 verify.py cache-post-full`。此次四组合仅 RV musl 在 20 秒内完成首批。

无插件整轮在同一验证锁下执行 `full-standard.py`，复用 `full-serial` 原内核和辅助底盘，
从两套完整 QEMU 命令中去掉 `-plugin`。宿主 `standard-host.py` 复核原监督器判定、底盘、
全部 36 条 `fstime` 及文件系统恢复。四个第 19 条均为零计数，另有三个第 17 条文件抽样不全，
此轮客体独立核实 101/108。并行占用、客体内文件抽样和宿主插件均已在对照中分别排除为零计数的必要条件。
后续性能定位仍以完整轮中原 `od | sort -n` 的运行、就绪和 I/O 等待区间为准。

<a id="unixbench-p3-cache-20261128"></a>

### 比较辅助盘缓存和长度查询（2026-11-28）

本地和远端 `xv6-test` 均为 `f40c7817`。清理 Docker 后，工作区的 433 个构建输入仍与
`ccc6115a6cc07e2979b8344a1791c0b10fdf5a1eeb15401dae964878b629476e` 的冻结归档逐字节和权限相符。
复用 `whu-qemu-9-2-1-build`，镜像 ID 为 `85dec949…ef12d`，QEMU 9.2.1，单核、1 GiB。
每架构使用同一原盘、同一辅助底图和独立写盘快照，在验证锁下先 RV 后 LA 串行冷启动。
每台客体按 musl、glibc 顺序执行原 `./looper 20 ./multi.sh 16`。

批次为 `logs/run/unixbench-p3-cache-7iBDI2jb/`，容器目录为 `/tmp/whu-p3-cache-dscHmG7B`。
使用容器 venv 运行 `run.py`，分别构建原 8 项和私有 64 项的 lwext4 块缓存。两次无探针对照
按原版、64 项、64 项、原版的顺序执行。随后每版用同一份只读插件按 PID 记录实际设备请求、
成功写入的字节和文件删除，离线检查 p3。最后使用 `inode-size.py` 独立复验 inode 长度查询，
沿用原 8 项缓存。各架构的实际构建和 QEMU 参数在批次内的 `builds/` 和各运行目录中。
宿主用 `analyze.py`、`summarize.py`、`applets.py` 对账原输出、首批工作量及设备请求。
两版读取候选均有读请求下降，LA glibc 的原 20 秒计数仍为零。原版和两种候选的
宿主 `scripts/test-lwext4-host-image.sh` 检查均通过。该批的通过数绑定第 19 条独立启动。
[四组合结果与设备写入归因](../spec/official-test-status.md#unixbench-p3-cache-20261128)

<a id="unixbench-p3-write-path-20261128"></a>

### 分解第 19 条的写盘与等待（2026-11-28）

本地及 GitHub `xv6-test` 同为 `f40c7817`。本轮复核 433 个工作区构建输入，仍匹配上节的
`ccc6115a…` 归档。复用同一容器、镜像和 QEMU 9.2.1，双架构串行冷启动，均为单核、1 GiB。
每台先 musl 后 glibc，运行原 `./looper 20 ./multi.sh 16`。在容器私有目录
`/tmp/whu-write-path-nZkjeHOK` 的 `/tmp/whu-validation.lock` 下执行 `python3 -u run.py`。
每架构依次用 `make -j4 SUBMISSION=1 PROFILE=<profile> build/submission/<profile>/kernel.elf`
构建裸内核和采样内核，裸轮用 `-snapshot`，采样轮用独立 qcow2 覆盖层，官方盘始终只读。
首版探针误用了内核未提供的 `strcmp`，改用 `strncmp` 后完成四次冷启动。

在证据目录 `logs/run/unixbench-write-path-FPi2e8lx/` 用 `python3 summarize.py` 复核 20 秒窗口、
请求字节、退出、两类底图散列和采样盘的空间回收。四组合裸轮和采样轮均有正 COUNT。
glibc 的写入持锁期主要花在已就绪任务等待 CPU，inode 表写请求所占时间较小。
UnixBench 下一项候选是在安全调度点处理辅助盘完成唤醒后的就绪任务，先测完成到运行的时延和
CPU 公平性，再用同一源码和盘面串行验证原 COUNT。
第 19 条单项与整轮的运行历史不同，整轮结论仍按此前逐文件核对的 104/108 记录。
[四组合计数、写入与调度分解](../spec/official-test-status.md#unixbench-p3-write-path-20261128)

<a id="unixbench-p3-completion-dispatch"></a>

### 对照辅助盘完成后的派发顺序（2026-11-28）

远端和本地仍为 `f40c7817`，433 个构建输入再次逐项匹配 `ccc6115a…`。在镜像
`85dec949…ef12d` 的现有容器中，从 `/tmp/whu-p3-dispatch-pzxPupmT` 执行
`flock -w 120 /tmp/whu-validation.lock python3 -u run.py`。RV、LA 的裸基线、裸候选、
计时基线和计时候选共八次独立 QEMU 9.2.1 冷启动。单核、1 GiB，辅助底图相同，官方盘只读。
每次按 musl、glibc 顺序执行原 `./looper 20 ./multi.sh 16`。构建和 QEMU 参数在各轮
`inputs.json`，补丁、原日志、退出和盘面核验在 `logs/run/unixbench-p3-dispatch-ns2KLDiT/`。

候选在普通调度点优先派发已完成 p3 I/O 的任务，两次优先派发之间须有一次普通派发，
并沿用原任务锁、任务身份与地址空间校验。原窗口内的计时确认普通任务在此期间仍有派发机会；
等待 I/O 的任务重新就绪后，最多由一个其他派发先行。双架构均观察到盘完成后的等待缩短，
裸候选四组仍为零计数。性能差异仅按实际运行统计，候选留在私有快照。
[计数、分布与恢复结果](../spec/official-test-status.md#unixbench-p3-completion-dispatch)

在同一冻结输入上运行 `flock -w 900 /tmp/whu-validation.lock python3 -u reschedule-run.py`，
保持普通派发的间隔约束，并在设备 IRQ 应答、传输锁释放后或出系统调用时检查一次提早切换，
仅在单核已存在 p3 就绪任务时生效，主动让出 CPU 的频率限制为每毫秒一次。
四次独立冷启动完成，裸轮和计时轮的四组合都为零计数。四组平均等待继续下降，LA 的两个
最长样本较前一候选增加。两项调度候选保留为诊断证据，UnixBench 整轮仍按串行的 104/108 记录。
[早调度对照](../spec/official-test-status.md#unixbench-p3-early-reschedule)

<a id="unixbench-align-trials"></a>

### 双架构对齐复制与独立原第 19 条（2026-11-28）

使用相同 `ccc6115a…` 输入，在 `/tmp/whu-roadmap-closeout-Bh9h1a4A` 以
`flock -w 7200 /tmp/whu-validation.lock python3 -u string-unixbench.py` 构建和运行基线及私有候选。
双架构内核的实际 `make` 命令及散列见 `logs/run/roadmap-closeout-AXaVnyiy/builds/`。
候选对同余对齐的 `memmove` 以及 `memset` 使用字长访问，继续核对重叠方向、未对齐区间和尾部。
宿主参照测试通过，原 `./looper 20 ./multi.sh 16` 的基线与候选四组合均取到 1。
候选复跑为 1/1/1/2，均有实际等待和文件清理。复跑使用独立覆盖层，双架构的辅助盘离线核验通过。
该批仅运行第 19 条，整轮按自己的 `COUNT` 和文件读回判定。
[独立计数和 p3 证据](../spec/official-test-status.md#unixbench-aligned-copy-20261128)

<a id="unixbench-align-full"></a>

在同一私有目录持锁执行 `python3 -u unixbench-full-run.py`，按 RV 后 LA 串行冷启动，
每台先 musl 后 glibc。四组合共 108 条原调用，原 ELF、参数、脚本内容和原观察窗口保持。
两个内核完整 SHA-256、只读 QEMU 观察器构建和启动参数见
`logs/run/roadmap-closeout-AXaVnyiy/full-passive/inputs.json`、各架构 `qemu-actual.json`。
宿主运行 `python3 check-full.py`，对账原计数、管道产物和清理。首轮宿主核验沿用旧证据清单名，
修正后对同一份串口及只读证据完成校验。

RV 用时 1096.720 秒、LA 1090.402 秒，均自然关机。四组合各 27/27，原第 19 条
各有 1 个完成组。36 条 `fstime` 的 72 个阶段均完成工作量核验，监督器共回读 172032000 字节。
两架构的 p3 均恢复空闲块和 inode，四次离线 `e2fsck -fn` 退出 0。
[整轮逐项判定](../spec/official-test-status.md#unixbench-align-full-20261128)

在同一容器目录执行 `flock -w 10800 /tmp/whu-validation.lock python3 -u integrated-shell.py`，
复用[组合候选](#integrated-candidate-20261128)的专项内核，再验原 `./looper 20 ./multi.sh 16`。
四组合各取得 `COUNT|1|1|lps`，父进程均退出 0，后代及路径清理通过。两架构的 p3 底图与关机快照
均通过 `e2fsck -fn`，空闲块和 inode 复原。命令、计时与内核散列在同一证据根的 `integrated-shell/`。
[组合候选第 19 条](../spec/official-test-status.md#unixbench-integrated-shell-20261128)

<a id="cyclictest-stage-3"></a>

## 3．补实时与压力能力

以 cyclictest 的原脚本为主线。A 先用独立诊断验证单线程唤醒和统计，核对亲和性、实时策略与优先级后，
用原命令推进单线程和多线程场景。接入 hackbench 时，核对实际压力、所需 IPC、信号关闭与全部进程回收。
四种架构/libc 组合保留原场景的 min/avg/max 与结果，独立诊断按各自身份归档。
B 为涉及可写目录或后端 I/O 的压力场景提供资源与回收证据。
[cyclictest 原负载要求](../spec/official-test-requirements.md#63-cyclictest--p3)

2026-11-28 从两张官方盘只读抽取四份脚本和对应 ELF，核对了四种原场景的顺序与参数。
无压力及有压力各先跑 `-t1` 再跑 `-t8`，其余参数为 `-a -i 1000 -p99 -D 1s -q`。
原压力命令为 `./hackbench -l 100000000`，脚本发送 SIGINT 后再收尾。RV 的两份
`cyclictest` 为静态 ELF，LA 的两份 `cyclictest` 及四份 `hackbench` 分别使用镜像内对应
libc 的动态解释器。源码的 `clock_nanosleep` 等待当前由周期 tick 唤醒。原脚本、输入 SHA-256 和 ELF 依赖见
`logs/run/unixbench-p3-cache-7iBDI2jb/cyclictest-inputs.json` 及相邻提取件。

在同一容器的验证锁下运行 `cyclictest-p1.py`，使用上节的原 8 项内核，
对两架构各做一次独立冷启动。每台客体依次运行 musl、glibc 的无压力 1 线程原 ELF，
直接等待原进程并记录退出，最后关机。四次全部在调度初始化时退出 1，无延迟统计。
双架构实际命令、原始串口、退出和底图散列在同批 `cyclictest-p1/`。
随后在同一锁、同一内核和辅助盘上用 `trace-cyclic.py` 进行只读 syscall 观察，
宿主执行 `python3 verify-cyclictrace.py` 核对实际返回值。首次私有监督器漏保留生命周期辅助函数
`copy`，编译错误已修正。首次跟踪的分析器假设四组走同一调度查询路径，按实际四组轨迹更正。
[四组合首测](../spec/official-test-status.md#cyclictest-p1-20261128)

2026-11-28 在同一归档中生成私有的只读查询候选。用真实任务 TID 和上线 CPU 掩码实现
`sched_getscheduler`、`sched_getparam`、`sched_getaffinity`。在
`/tmp/whu-write-path-nZkjeHOK` 用同一验证锁依次执行 `python3 -u sched-run.py` 和
`python3 -u sched-trace.py`。双架构各做单核和四核查询专项，单核轮在查询后继续执行两组原调用，
另做独立的只读 syscall 跟踪。所有启动沿用 QEMU 9.2.1、1 GiB、只读官方盘和独立可写快照。
构建命令、CPU 掩码、候选补丁、LA musl 反汇编和串口保存在
`logs/run/unixbench-write-path-FPi2e8lx/`。三个组合的首个致命阻塞前进到实时策略设置。
LA musl 的官方 libc 在用户态直接返回 ENOSYS，后续先核对该官方构建的参考行为。
[查询专项及四组原退出](../spec/official-test-status.md#cyclictest-sched-query-20261128)

同日复用已核对散列的官方 LA musl ELF 与解释器，在宿主 Linux 用户态参考中执行原单线程参数。
实际使用 `qemu-loongarch64 8.2.2` 的 `-L` 和 `-strace`，证据在
`logs/run/unixbench-p3-dispatch-ns2KLDiT/la-reference/`。四次 affinity 查询成功后，程序仍在
用户态查询调度参数时退出 1。上游 rt-tests 2.7 的 `check_privs` 先读调度策略和参数，
再尝试把主线程设成优先级 1 的 FIFO 并恢复原策略，计时线程另设置请求的优先级。
[原盘参考结果](../spec/official-test-status.md#cyclictest-la-musl-reference)

2026-11-28 用同一冻结源码在 `/tmp/whu-p3-dispatch-pzxPupmT` 验证时钟候选，实际命令为
`flock -w 900 /tmp/whu-validation.lock python3 -u clock-run.py`。候选将 Linux 睡眠期限接入
现有硬件定时器的最早期限选择，保留周期 tick 校时、信号中断和内部等待恢复。每架构单核基线、
单核候选、四核候选分别冷启动，QEMU 9.2.1、1 GiB，官方盘只读和辅助盘独立快照。各轮先完成
64 次相对和 64 次绝对的 1 毫秒睡眠，再运行原仓库时钟 ABI 专项，均正常收尾关机。
补丁、构建、启动参数及逐次采样在 `logs/run/unixbench-p3-dispatch-ns2KLDiT/clock-deadline/`。
[绝对期限与时钟 ABI 对照](../spec/official-test-status.md#cyclictest-clock-deadline)

在同一容器目录内以 `flock -w 120 /tmp/whu-validation.lock` 持锁运行
`python3 -u cyclic-p8-pressure.py`。在同一源码快照上重建双架构调度查询候选，
每台先 musl 后 glibc，每组运行原无压力
`./cyclictest -a -i 1000 -t8 -p99 -D 1s -q`，再独立运行 `./hackbench -l 100000000`。
用原盘 ELF、QEMU 9.2.1、单核、1 GiB，官方盘只读和独立写盘快照。第一次排队耗尽等待时限，
编译首轮生成的临时监督器字符串转义有误，两项均保留日志，修正后完成原参数运行。
`cyclic-p8-pressure/` 保存实际命令、两台串口、散列及结果。四组八线程原调用仍遇到
调度初始化错误。hackbench 的默认压力前置条件由独立 `socketpair` 调用对照。
[八线程与压力前置结果](../spec/official-test-status.md#cyclictest-p8-pressure)

2026-11-28 在 `/tmp/whu-roadmap-closeout-Bh9h1a4A` 持锁执行 `python3 -u stage3-run.py`。
同一冻结基线上的私有候选实现单核 FIFO、期限唤醒、AF_UNIX 流式 socketpair，并扩充任务及
文件表。两架构的 FIFO 继承、同优先级顺序和 socketpair 错误码及对端关闭专项通过。
RV 两组和 LA musl 的原 hackbench 证明 400 个活跃 worker、CPU 时间增加、SIGINT 与回收。
无压力 P1 在 RV 两组及 LA glibc 取得真实统计。存在 7 个线程零采样、压力下 P8 超时及
LA glibc 建立 worker 时内存不足。后续候选在相同原盘检验时钟分辨率和 `/dev/shm`，
对照 FIFO 任务索引、直接唤醒和按需栈，并记录原一秒启动顺序下的实际压力规模。
[原判定、压力活动和资源限制](../spec/official-test-status.md#cyclictest-fifo-socketpair-20261128)

同日用 `flock -w 10800 /tmp/whu-validation.lock python3 -u stage3-pid-recovery.py` 在同一容器目录复测。
在前期私有候选上引入 FIFO 任务索引、期限直接唤醒和按需分配栈。两架构均验证 FIFO、socketpair 和
`clock_getres` 正向与错误分支。四组按原一秒延时启动 P1，再启动 P8，保留当时真实 worker 数及采样。
RV 两组及 LA glibc 的无压力和压力启动期均取得 1/8 个线程的统计，LA musl 均在原调度参数查询退出 1。
四组原 SIGINT 后观察到残留 worker，监督器根据启动前的清单逐正 PID 补充回收。两架构均确认 p3 恢复、
同步卸载和自然关机。构建命令、补丁、原盘与辅助盘散列、实际 QEMU 参数见
`logs/run/roadmap-closeout-AXaVnyiy/stage3-pid-recovery/` 及同批构建目录。
实时改动留作私有候选。[逐线程判定与恢复证据](../spec/official-test-status.md#cyclictest-pid-cleanup-20261128)

独立的满员压力轮复用这两份专项内核。验证锁下运行 `python3 -u stage3-ready-pid-recovery.py`，
观察到 400 个 worker 后等待一秒，再按同样原参数执行 P1/P8。首次 RV musl 和 LA glibc 在压力下等待计时进程
时监督器提前退出。随后分别持锁运行 `python3 -u stage3-ready-rv-drain.py` 和
`python3 -u stage3-ready-la-drain.py`，保留原 20 秒观察超时和原退出，同时补记压力解除后的等待与回收。
四组合均有实际满员压力和 hackbench 的原 SIGINT 回收记录。RV 两组与 LA glibc 的计时进程超时，
结束后分别留下两个和一个 `/dev/shm` 条目。LA glibc 的满员 P8 因 P1 等待未结束而没有启动。
这一批定位了满员压力下的超时和清理限制，实时候选仍在独立验证范围内。
[独立满员压力结果](../spec/official-test-status.md#cyclictest-ready-pressure-20261128)

同一验证锁下执行 `python3 -u rt-20261128-trace.py`，在原 LA glibc 满员轮复用已核验内核和辅助底图，
按原参数跟踪 `cyclictest` 的系统调用。跟踪定位到 `pthread_create` 之前的共享统计文件准备。
对照 F7LY 的调度与 `/dev/shm` 实现，在同一容器目录持锁串行运行时间片及文件后端对照。
`python3 -u rt-20261128-slice.py` 的 RV 轮在 Docker 中断前完成 musl P1/P8 的无压力和满员观察，
缺少最终资源及关机记录。`python3 -u rt-20261128-slice-la.py` 对 LA glibc 完成了对应四次原调用。
两轮均保留 100 毫秒记账 tick，将调度时间片设为 2 毫秒。随后 `python3 -u rt-20261128-native-shm.py`
复用原 100 毫秒专项内核，改在独立原生文件系统快照上为 LA glibc 建立共享目录。
LA glibc 的两种对照下，满员 P1/P8 都超时，hackbench 的原 SIGINT 均回收 400 个 worker。
两台 QEMU 都正常结束，资源断言均令客体驱动退出 1。
随后持锁执行 `python3 -u rt-20261128-disk-wake.py`。在原 100 毫秒专项内核上，
VirtIO 辅助盘完成时定向唤醒同步请求任务，单核调度为刚唤醒的请求任务提供提前派发机会，
FIFO 优先级和记账 tick 沿用原专项行为。使用与 LA 时间片对照相同的客体监督器。
无压力 P1/P8 及满员 P1 有完整统计和正常退出，满员 P8 仍超时。任务均回收，p3 恢复，底图散列一致。
持锁执行 `python3 -u rt-20261128-disk-trace.py`，复用同一内核和底图，重复得到满员 P1 通过、P8 超时。
P8 已完成共享文件创建和取消目录链接，超时前只完成七次线程创建。
持锁运行 `python3 -u rt-20261128-clone-dispatch.py --no-clone-yield`。在块 I/O 定向唤醒候选上去掉
`kclone` 发布新线程后的强制让出，复用相同的客体监督器和原调用。LA glibc 本轮无压力和满员 P1/P8
均取得原统计并退出 0，400 个 worker 和 p3 均完成回收。强制让出涉及既有线程负载，候选保留在专项验证范围。
随后用 `flock -w 900 /tmp/whu-validation.lock python3 -u rt-20261128-clone-confirm.py --confirm-both`
复核双架构。每架构单核、1 GiB，客体先 musl 后 glibc。LA glibc 的满员八线程再次通过，
RV 两组的满员单线程通过，八线程分别出现输出中断和线程零采样。LA musl 报告原 libc 调度查询失败。
四组 hackbench 原 SIGINT 回收全部 worker，两架构 p3 前后恢复并自然关机。
最后持锁执行 `python3 -u rt-20261128-clone-slice-rv.py --short-slice-rv`，沿用 RISC-V 客体监督器，
在同一候选上将调度时间片改为 2 毫秒。无压力场景仍有完整输出，满员 P1 的两组均超时。
整机达到专项原定 600 秒观察上限时，glibc P8 尚未启动，缺少最终 p3 及自然关机证据。
该对照未达到验收条件。阶段 3 仍待解决 RV 满员 P8 的启动和结束时延，以及 LA musl 的原库调度查询限制。
[共享文件准备与退出证据](../spec/official-test-status.md#cyclictest-shm-startup-20261128)

2026-11-29 在同一 Docker 验证容器和锁下运行 `python3 -u rt-20261129-rv-trace.py`，
沿用 `rt-20261128-clone-confirm` 的 RV 单核 QEMU 命令、ELF、20 秒客体观察窗和独立写盘快照。
两组满员 P8 均成功创建八个线程，最终退出仍超时。主线程存在数秒的期限等待，glibc 的原统计输出
还出现长时间串口写入。跟踪轮两组 hackbench 回收、p3 同步卸载及自然关机均有证据。
用同一底图持锁执行 `python3 -u rt-20261129-rv-deadline-wake.py`，给期限唤醒的普通任务提供与块 I/O
相同的提前派发机会，同时保留 FIFO 优先级和记账节拍。原满员八线程两组仍超时，任务与 p3 都完成回收。
在该候选上持锁执行 `python3 -u rt-20261129-rv-uart-ready.py --uart-ready`，改用实际 UART 发送就绪位判断阻塞。
musl 满员 P8 取得八条完整统计且最终退出 0，仍超过原观察窗。glibc 满员 P1 超时并在解除压力后回收，
原监督器留 glibc P8 为未运行。两组压力 worker 和 p3 均完成回收。
持锁执行 `python3 -u rt-20261129-rv-uart-quantum.py --uart-quantum`，在同一串口候选上只增加
25 毫秒调度期限，保留原 100 毫秒记账。musl 满员 P8 与 glibc 满员 P1 仍超时。两组均回收全部 worker，
p3 恢复并自然关机。保留上述专项快照及原判定，阶段 3 仍受 RV 满员超时和 LA musl 原库调度查询限制。
[按 syscall 的 RV 取证](../spec/official-test-status.md#cyclictest-rv-return-20261129)

LTP 从阶段 2 的短用例扩大到信号、线程/futex、IPC、socket、挂载以及身份权限等选定能力族。
A 维护公共语义，B 维护文件后端与挂载资源。每批先证实前置条件和可复现失败，再决定接口范围及验证组合。
优先覆盖多场景共享能力和高风险错误路径，完整 LTP 的覆盖目标由盘内清单、现有范围及实际取证逐批确定。

在同一冻结输入及验证锁下运行 `python3 -u ltp-run.py`。候选从任务分配上限导出只读
`/proc/sys/kernel/pid_max`，并支持当前无配置限额时的 `RLIMIT_DATA` 查询。14 个原 ELF 在四组合分别冷启动，
另做双架构 1/4 CPU 的进程组回归。56 次原运行均完成 p3 同步、卸载和空间恢复，32 个原调用退出 0 并有
原 TPASS。`munmap03` 到达三个原 `EINVAL` 断言，信号 48 的原警告仍保留。
`semget01`、UNIX socket、挂载设备准备和 `/proc/self/status` 的实际限制分类写入状态表。
输入清单、各轮原启动、串口及首次阻塞见 `logs/run/roadmap-closeout-AXaVnyiy/ltp-results/` 和
`ltp-verified.json`。[LTP 四组合原判定](../spec/official-test-status.md#ltp-selected-20261128)

比赛 GitLab 的独立 `cbbec0a` 候选每组采用 169 项正式清单，双架构本地重放共 1604 原始分。
PR #19 记录的最新线上截图为 1546 原始分，两组 glibc 和两组 musl 均有计分。
[运行版本、原始分与折算](../spec/official-test-status.md#ltp-online-20261128)

## 4．量化优化与最终发布

2026-11-28 用单独的 iperf 入口定位回环吞吐。复用同一验证容器，在
`/tmp/whu-write-path-nZkjeHOK` 以 `flock -w 120 /tmp/whu-validation.lock python3 -u iperf-window.py`
串行启动两台 RV 单核、1 GiB、QEMU 9.2.1 客体。冻结输入为 `ccc6115a…`，私有内核仅把 TCP
默认窗口从 4 KiB 调为 64 KiB。两轮共用同一原盘、同一辅助底图和独立 `-snapshot`，
使用原 iperf ELF、两秒客户端参数和六场顺序，每台先 musl 后 glibc。窗口对照将 TCP 吞吐提高
约 16 倍。下一项网络对照应在同一窗口下测量就绪事件唤醒，从事件路径核实 100 毫秒扫描的影响。
[原始回执与 RV 窗口对照](../spec/official-test-status.md#iperf-window-20261128)

用 `ccc6115a…` 归档在 `/tmp/whu-roadmap-closeout-Bh9h1a4A` 持锁依次执行
`python3 -u net-readiness.py riscv-qemu`、`python3 -u net-readiness.py loongarch-qemu`。
每架构按原版、就绪唤醒、就绪唤醒、原版冷启动，都用 4 KiB 窗口和相同的原 iperf/netperf 参数。
两架构原命令共 176 场全部保留真实工作量、退出和回收。候选显著提高 TCP 流吞吐，
同时 netperf 的 UDP_RR 和 TCP_CRR 均出现可重复下降，该补丁保留为私有对照。
随后持锁执行双架构 `net-stream-run.py`，只在流窗口跨越满状态时唤醒已登记等待者，保留原定期检查。
候选的四次启动共 88 场均通过原用例与清理。单路 TCP 吞吐继续改善，UDP_RR 接近原版，
TCP_CRR 的中位数仍下降 5.3%–12.9%，两项网络补丁均保留于私有对照。
[重复对照与短事务结果](../spec/official-test-status.md#network-readiness-20261128)

在同一冻结源码和验证锁下运行 `python3 -u pipe-span-run.py`，对照原管道的逐字节复制和
在同一 iovec、用户页与环段内的批量复制。每次传输并逐字节核对 2097165 字节，重复两轮。
固定工作量的中位耗时分别缩短至原版的 1/9.03（RV）和 1/8.02（LA）。双架构 1/4 CPU 的
`linux_filetest` 保留阻塞、原子写、向量读写、错误和回收断言。四组原
`./lmbench_all bw_pipe -P 1` 均输出正吞吐、退出 0 并回收。
[定量管道专项](../spec/official-test-status.md#pipe-span-20261128)

<a id="integrated-candidate-20261128"></a>

2026-11-28 冻结组合候选时，用 `git ls-remote origin refs/heads/xv6-test` 复核 GitHub，远端与主工作区 HEAD 均为
`f40c7817b2b36979a874eb2a84af35053a1f3765`。以下结果绑定冻结的工作区输入和各轮产物。
在 `f40c7817` 上的 `ccc6115a…` 本地冻结输入叠加对齐复制、管道批量复制、pid_max 与 DATA 查询。
组合源码归档为 `cff999ee086237bda5e2b57703fa9e92099a951d3b9b6bcb1a54ff5cc89498a3`。
25 项宿主检查通过。`release-abi.py` 的 RV、LA 各 1/4 CPU 均执行 `linux_filetest`、
`linux_sigwaittest` 和 `linux_socktest` 并通过。在主工作目录执行
`bash logs/run/roadmap-closeout-AXaVnyiy/run-release.sh 0`，脚本进入冻结目录后调用
`scripts/boot/docker-submission.sh` 运行默认模式。
正式 tar 与候选的 433 项内容和模式相同。完整配置和证据见 `logs/run/submission-docker-yp0nmax0/`。

RV 用时 1226.808 秒、LA 1018.106 秒，两架构各按原顺序完成 16 组并自然关机。
核对 1436 个原身份、1544 条参考断言均无回退。p3 在 iozone→iperf 交接及关机后恢复。
通过默认入口后，将三个补丁应用到主工作区，并再次逐文件核对 433 项与候选一致。
[默认八套件正式结果](../spec/official-test-status.md#integrated-eight-20261128)

本轮 Git 源码绑定为 `4d59274b45273fa34df688b5ba8aa25364ff143f`，目标分支为 `xv6-test`。
从该提交导出的 433 项构建及验收输入，其内容和文件模式均与默认八套件和显式 lmbench 的冻结输入一致。
UnixBench 验收入口随源码提供，实时和网络性能对照的限制继续按各自快照记录。
PR #19 合并后用 `git ls-remote https://github.com/sevailen/Whu-os.git refs/heads/xv6-test` 复核分支，
再次以 `git -c tar.umask=022 archive HEAD Makefile README kernel user mk mkfs scripts` 核对两个产物批次，
433 项文件的 SHA-256 与模式仍逐项相同。重新执行 `python3 scripts/test-submission.py` 和
`python3 scripts/test-lmbench.py`，分别通过 16 项和 9 项。
[两个提交模式的产物散列](../spec/official-test-status.md#github-delivery-20261128)

- A 优先测量影响整机余量或线上超时的装载、逐字符 stdio、进程和线程开销，再按实测占比考虑 Pipe、通用唤醒和调度候选。
  B 优先测量实际负载中的块请求数、同步等待及目录操作；遇到联合入口的 I/O 长尾时，按字节数、请求量和回收时间归因。
  [性能候选与既有测量](discussion-issues.md)
- 用同一镜像、QEMU 画像、输入盘和原负载，做重复的单变量串行对照。比较吞吐、中位与尾部耗时，
  同时核对读写字节、原断言、资源峰值及清理。收益稳定且双架构逐项无回退后，才纳入发布候选。
- A 归档双架构可复现构建、平台入口和本地/线上对照，B 核对辅助盘与文件数据完整性、
  第三方源码和许可。最终交付汇总真实支持范围、剩余限制、设计说明和官方要求的材料。
  [最终交付条款](../spec/official-platform-submission-requirements.md#6-2026-区域赛技术方案中的最终交付条款)

### 参赛交付材料

本地演示从默认八套件正式批次 `submission-docker-yp0nmax0` 的串口摘录，展示双架构构建、
客体组顺序、原 iperf 与 netperf 输出、回收和关机。45 秒 H.264 文件及源串口、产物散列见
`logs/run/roadmap-closeout-AXaVnyiy/whu-os-demo.mp4` 和 `demo-binding.json`。
当前提交的希冀平台试测回执待取得，演示视频待取得百度网盘分享链接后补写至根目录 `README`。
2026-11-29 重新读取 GitHub 分支，远端仍为 `090ca67`，主工作区的 `5ab8217` 增加验收记录和待审阅计划。
两者的内核与构建输入仍绑定 `4d59274`。从两套归档分别解出四个构建产物并复算 SHA-256，
逐项与验收清单匹配。演示 MP4 的 SHA-256 仍与 `demo-binding.json` 一致。
尝试以 `curl --head --max-time 18 https://gitlab.eduxiji.net/` 连接希冀 GitLab，连接超时。
[演示使用的默认入口证据](../spec/official-test-status.md#integrated-eight-20261128)

## 代码边界、验证与交接

- A 维护公共调用链、任务、VM、`kernel/ext4_rw.*` 接线、`user/contest.c`、`Makefile` 和提交工具。
  文件 SHARED 的页表、同页可见性、可睡眠缺页、脏页与 TLB 回收归 A。B 维护 `kernel/lwext4/`、后端测试、
  盘布局和元数据验证，交付稳定对象身份、mapping pin、页读写与同步、EOF/截断和失败回滚约定。
  [现有映射契约](../spec/linux-memory-mapping.md) · [p3 与 iozone 交付](iozone-public-integration.md)
- 两人各自使用独立分支。涉及共享头文件、`scripts/mkaux.py` 或公共后端接口时，由 A 统筹接线，
  B 交付可依赖的实现提交及私有盘证据。交接写清接口、锁顺序、对象归属、依赖提交、测试输入和待解决问题。
- 后续运行验证使用 QEMU 9.2.1，优先复用兼容容器和同批构建产物。每批使用冻结源码、独立日志和写盘快照，
  官方盘只读。资源充足时双架构并行，单台客体保持原套件顺序，性能对照独占资源。
  每批记录源码与产物、命令、镜像、配置、盘散列、退出和逐项结果。先跑受影响专项，在提交入口变更或阶段发布时
  做同快照整机验收。
