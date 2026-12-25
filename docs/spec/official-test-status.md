# 官方测试集最新通过情况

## 2026-12-19 线上结果与开发入口

GroveS 线上 2685.356334，较 Guard 低 2.390796。后续 Ridge `9bb1d437` 仅通过本地专项，尚无整机和线上结果。先读[性能交接](../plans/performance-handoff-20261219.md)和[本轮复盘与优化计划](../plans/performance-20261219/README.md)。下文历史状态按记录日期理解。

> 2026-11-24：NET1公共网络接线完成规定验收，400项源的完整平台libctest为800/868；8个原socket身份新增通过，原身份和评分断言零回退。NET2原iperf仍保留启动竞态，见[网络计划](../plans/loopback-network-public-integration.md)。

维护日期：2026-12-02（Asia/Shanghai）。最新线上回执为 1801.407400 分，iPerf 得 24 分，
LTP 得 2150 原始分。回执未附提交号或串口。
[最新线上回执](#gitlab-eleven-online-1801) · [01:57 归档回执](#gitlab-eleven-online-20261201-0157) · [本地恢复与扩容](#gitlab-2200-local-recovery)
2026-11-28 本地组合候选的默认八套件已在双架构自然关机。
与只读缓存基线相比，1436 个原身份和 1544 条参考评分断言逐项无变化。[完整记录](#integrated-eight-20261128)
此前 UTF-8 候选使 libctest 从 800/868 提高到 809/868，RV glibc 新增 4 项，LA glibc 新增 5 项。八套件线上回执待测。
团队已确认线上 libctest 只计 RV musl 和 LA musl，本地各通过 217/217。RV glibc 和 LA glibc
均在线上范围外，59 个历史失败结束专项跟进。BusyBox 仍按四组合核对。
[整机验收](#eight-suite-locale) · [剩余 59 项的归因](#libctest-59-closure) · [Docker 原盘、Linux 与 F7LY 实测](#libctest-docker-contract)

阶段 1 默认八套件基线冻结在 GitHub `xv6-test` 的 `f40c781`。
该次冻结源码、四个产物和运行命令见[阶段 1](../plans/team-validation-roadmap.md#默认八套件候选的源码与复现)。
两架构已跑完默认八套件并自然关机。本地 libctest 800/868，原评分重放 1460/1544，
对照 LM4 的前四套件，1252 个原身份及 1544 条参考断言逐项无变化。[八套件联合记录](#eight-suite-f40c781) ·
[LM4 默认回归](../plans/lmbench-original-workload.md#lm4-default-regression)

2026-11-27 的本地 `umask` 候选经默认八套件复验，原身份及评分断言均维持阶段 1 基线，
双架构自然关机。该候选还完成 108 条 UnixBench 原调用取证与 24 次选定 LTP 原程序执行。
[八套件复验](#eight-suite-u1) · [UnixBench 与 LTP 原判定](#unixbench-u1-20261127)

属主及权限候选的双架构八套件复验已完成。对照 U1，前四套件 1252 个原身份及
1544 条参考断言均无变化。该候选在四组合越过 LTP 初始化的 `chown`、`chmod` 后，共同阻塞于
`setpgid`。[本地整机结果](#eight-suite-owner-mode) · [LTP 原判定](#ltp-owner-mode-20261127)

进程组与 p3 候选 `6b32d55d…` 使四组合的原 `umask01`、`close01`、`time01` 均执行到断言并退出 0。
24 次 LTP 运行合计 32 TPASS、12 TBROK、8 TWARN，原有 16 个目录残留全部消失。
同源 UnixBench U0 的 12 条原调用均取得 COUNT 并退出 0。双架构默认八套件已自然关机，
与属主及权限候选相比，1436 个原身份的判定无变化，参考评分重放为 1460/1544。
[LTP 原判定与 U0 计数](#ltp-pgid-cwd) · [进程组与 p3 的八套件复验](#eight-suite-pgid-cwd)

`43548b5` 交付检查使用复用的 `zhouzhouyi/os-contest:20260510` 环境，镜像 ID 为
`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`，环境 QEMU 为 9.2.1。
构建输入归档 SHA-256 为 `655a9b1d817da6de4669848deab57db258b4f1acc2371fd47bccac164a22645c`。
普通 `make -j4 all` 和 `make -j4 all WHU_SUBMISSION_LMBENCH=1` 均导出双架构 ELF 与辅助盘。
宿主的 `scripts/test-submission.py` 16 项和 `scripts/test-lmbench.py` 9 项通过。
该次交付覆盖构建及宿主检查。

线上对照使用 NET4 七套件候选，候选的本地 libctest 为 800/868、iperf 为 24/24。
用户确认服务器与本地使用相同测试集；环境、源码绑定和原评分器仍需分别核对。
2026-11-25 的线上回执为 1309.029130934226 分，iperf 实际运行 24/24，线上计 16 分。
2026-11-28 的独立 LTP 候选截图显示平台总分为 **1560.829862900718**，LTP 原始明细合计 **1546 分**。
分组结果、折算和源码绑定边界见[独立 LTP 候选回执](#ltp-online-20261128)。
原PR #3已在P2基线上修复并合入`xv6-test`，交付提交`aa26609`。
此前NET1完整平台：libctest800/868、68个真实FAIL保留；iozone四组合各7项输出完成、1项原向量模式不支持；
相对已验收NET0快照，1252个原身份及1544个原评分断言均零回退、8增益。每项原5秒预算保持，未拼接窄测成绩。
下文E71—E76及P4分轮说明保留对应历史快照的归属，不能替代本轮整合结果。
#4/#7/#8已合入`xv6-test`；#9独立lwext4后端已合并，P4已接辅助p3，完整平台验收另记。P3增加robust、内部定向32/33及
原线程入口前置；E75补64项VMA与只读盘等待，E76接入源码构建的用户态展开库。
2026-11-19已批准分开交付：P3内核功能子阶段完成；原库符合性与P3原身份验收继续未完成。
四个原取消点FAIL及全部原判定保持；E76当时为792/868，当前网络增益见下表，分段交付记录见Git历史。
按用户要求，本轮新增验证仅使用QEMU9；10.0.2仅保留历史，不代表新源码已验证。
历史偶发超时及LA137首轮失败的首因仍未证实；本轮未将它们改写成已修复。

C250（E72）曾得到728/868但有4个条件变量旧PASS回退，因此拒绝合并。
本轮明确批准的最小REQUEUE3/131已补齐，D250原条件变量、生命周期及完整平台均验证通过；
C的失败整轮和工具收据保留，未用D成绩回填。后续P3的不同快照分别见E74/E75。

### P3交付状态（已批准分开维护）

| 项目 | 当前状态 |
| --- | --- |
| 内核功能子阶段 | 已完成；E76规定回归、E77发布绑定、E78因果证据 |
| 原glibc取消点符合性 | 未完成；四个原static/dynamic取消点FAIL保留 |
| P3原线程身份验收 | 未完成；四个原取消点FAIL保持，E76的792/868为历史，本页当前总数另见下表 |

本次仅更新交付状态，未重跑完整平台，也未把私有观察或上游修复计为官方通过。

P4四组合原入口（final3）及去探针/诊断共八轮均完成，各27项且创建量和5MB读写量已核验。
95专项、32/56生命周期、ext4全专项/冷启动及私有错误检查分别通过；这些结果绑定各自快照。
但final4完整平台发现512KiB默认栈触发原runner的100KiB设置，旧只读rlimit导致每组合
musl213项、glibc179项setup-blocked，另有4/38项FAIL，候选未通过；不把正文Pass算作通过。
随后补齐真实有界RLIMIT_STACK设置，完成双架构1/4CPU的32条专项、40个原身份窄测及完整平台：
868项全部执行，792通过/76原失败/0初始化阻塞，四个glibc取消点仍到原第141行断言；原评分1452/1544零回退。
`smaps`未支持，原零内存统计不可用；LA musl仍保留受保护brk区域的固定NONE拒绝和正常分配回退。
旧失败与修复后的整轮分开保留；final5同源libcbench八轮再次通过工作量核验，该批尚未接默认提交入口；后续P4-ENTRY已接线并复验，线上回执仍587分。

## 最新本地结果

RV=RISC-V，LA=LoongArch。每个组合为一架构×一libc，各套件单位不同。

| 测试集 / 单位 | RV musl | RV glibc | LA musl | LA glibc | 证据 |
| --- | --- | --- | --- | --- | --- |
| basic / 32程序、102原断言 | 32/32；102/102 | 32/32；102/102 | 32/32；102/102 | 32/32；102/102 | 本轮完整平台与原评分重放 |
| BusyBox / 55条原记录 | 完整55条+语义通过 | 同左 | 同左 | 同左 | 原评分各54/55。[旧 `kill 10` 评分项与盘内命令](#busybox-kill-identity) |
| Lua / 9脚本 | 9/9+语义通过 | 9/9+语义通过 | 9/9+语义通过 | 9/9+语义通过 | 本轮完整平台 |
| libctest平台9.2.1 / static107+dynamic110 | 217/217 | 187/217 | 217/217 | 188/217 | 默认八套件 809 通过、59 原失败、0 未运行、0 初始化阻塞，`setvbuf_unget` 8/8。线上范围为两个 musl 组。[组合候选](#integrated-eight-20261128) |
| 历史E76平台9.2.1 / 同上 | 215/217 | 181/217 | 215/217 | 181/217 | 源码展开资源交付；较E75零回退、4增益 |
| 历史E75平台9.2.1 / 同上 | 215/217 | 179/217 | 215/217 | 179/217 | 完整788/868；较E74零退化、2增益 |
| 历史F3平台9.2.1 / 同上 | 215/217 | 178/217 | 215/217 | 178/217 | E74；完整786/868，较E73零退化、50增益 |
| 历史D250平台9.2.1 / 同上 | 208/217 | 160/217 | 208/217 | 160/217 | E73；完整736/868，较E71零退化、18增益 |
| PR #8候选C250 libctest / 同上 | 204/217 | 160/217 | 204/217 | 160/217 | E72；728通过/140失败，14增益/4旧PASS回退，未通过合并验收 |
| 历史libctest平台10.0.2 / 同上 | 205/217 | 154/217 | 205/217 | 154/217 | E70旧快照；本轮未运行，不计D的新验收 |
| 历史P4-BASE libcbench / 原入口诊断 | 失败；17计时/10故障输出，另4项静默不完整 | 有失败；120秒观察窗未完成，3计时 | 失败；20计时/7故障输出，stdio未完成 | 原入口结束但失败；20计时/7故障输出，诊断窗未完成 | P4-BASE，非平台提交验收；计时数不是通过数 |
| 历史P4 libcbench / 27次原RUN，独立入口 | 27/27负载完成 | 27/27负载完成 | 27/27负载完成 | 27/27负载完成 | 本轮P4 final5八轮原/诊断；创建量、退出及stdio字节核对；未接默认提交，无smaps测量或新线上分数 |
| libcbench / 默认提交27次原RUN | 27条原输出完整；清理通过 | 同左 | 同左 | 同左 | 本轮完整平台，创建量/stdio字节另见P4诊断，smaps未支持 |
| iozone / 8次原调用 | 默认提交7项输出完成+1项原向量模式不支持 | 同左 | 同左 | 同左 | 本轮完整平台四组合harness/清理通过，合计28项输出完成、4项unsupported |
| lmbench / 八套件后的显式候选 | 24/24 条输出，36/36 字段 | 同左 | 同左 | 同左 | 双架构在 4200 秒本地窗口内自然关机，RV 2159.769 秒、LA 2624.215 秒。线上计分待测。[组合候选](#integrated-lmbench-20261128) · [原候选](#eight-lmbench-combined-20261128) |
| lmbench / LM4 独立提交候选 | 24/24 条输出，36/36 字段 | 同左 | 同左 | 同左 | p3 合并请求后，RV 4051.451 秒、LA 3808.239 秒，均在本地 4200 秒内自然关机。原六套件逐项零回退，线上计分待测。[预算复核](../plans/lmbench-original-workload.md#lm4-budget-closure) |
| lmbench / LM4 24 次原调用 | 诊断及无探针各 24/24 | 同左 | 同左 | 同左 | 2026-11-26，LM4 可选启动器取证。原脚本、ELF 与参数，各架构共享客体清理并关机，盘散列一致。[整套取证](../plans/lmbench-original-workload.md#lm4-suite-results) |
| lmbench / LM4 hello 资源专项 | 通过 | 通过 | 通过 | 通过 | 2026-11-26，资源补全候选。真实原 exec/shell 参数和 BusyBox cp，独立普通文件回读、冲突拒绝、清理与关机。 [验收证据](../plans/lmbench-original-workload.md#lm4-hello-and-suite) |
| lmbench / LM2 p3 工作区探针 | 通过 | 通过 | 通过 | 通过 | 2026-11-25，四组合冷启动，1 MiB 文件、映射边界及归属清理。原 lmbench 负载未在此轮执行。[源码快照与证据](../plans/lmbench-original-workload.md#lm2-workspace-check) |
| lmbench / LM2 原第 15–18 条 | 4/4 | 4/4 | 4/4 | 4/4 | 2026-11-25 最终 LM2 源码快照，原 ELF/argv，隔离 p3 布局。核验写入及回读、真实缺页、写回和资源清理。[实施证据](../plans/lmbench-original-workload.md#lm2-mapping-implementation) |
| lmbench / LM3 原第 24 条 | 8/8 档 | 8/8 档 | 8/8 档 | 8/8 档 | LM3 最终快照独立运行原 ELF 和参数，诊断逐档验证管道环和子进程回收。[实施证据](../plans/lmbench-original-workload.md#lm3-resource-budget) |
| UnixBench / 27 次原调用 | 27/27 | 27/27 | 27/27 | 27/27 | 对齐复制私有候选。同轮原 COUNT、文件字节、收尾与盘面均已核验。[108 条同轮结果](#unixbench-align-full-20261128) · [只读缓存历史](#unixbench-cache-full) |
| iperf / 原6场景×2轮，独立入口 | 11/12 | 12/12 | 12/12 | 12/12 | 普通轮47/48；一次daemon尚未listen时连接被拒绝，失败保留，不接默认入口或加入原评分分母 |
| iperf-ready / 同步诊断，6场景×2轮 | 12/12 | 12/12 | 12/12 | 12/12 | NET3-R 共享监督路径复验48/48，独立诊断身份 |
| iperf-submit / 单组提交候选，6场景×2轮 | 12/12 | 12/12 | 12/12 | 12/12 | NET4 独立身份48/48，私有无人值守入口另验24/24 |
| iperf / 七套件入口候选，原分组输出 | 6/6 | 6/6 | 6/6 | 6/6 | 2026-11-25，本地 QEMU 9.2.1 候选 24/24。线上串口同为 24/24，平台四组合各 4 分。[证据](../plans/loopback-network-public-integration.md#net4-iperf-platform) |
| netperf / 原5场景，NET3候选3 | 4/5 | 4/5 | 4/5 | 4/5 | 16/20，四个UDP_STREAM均在首个控制连接阶段失败。其余场景有真实吞吐或事务数 |
| netperf-ready / 同步诊断，5场景×2轮 | 10/10 | 10/10 | 10/10 | 10/10 | NET3-R 新身份40/40，首场 UDP_STREAM 四组合两轮均有双端消息数及正吞吐 |
| netperf-submit / 单组提交候选，5场景×2轮 | 10/10 | 10/10 | 10/10 | 10/10 | NET4 独立身份40/40，私有无人值守入口另验20/20 |
| iperf、netperf / 默认联合入口 | 6/6、5/5 | 6/6、5/5 | 6/6、5/5 | 6/6、5/5 | 已复核四组合真实输出、退出与回收。线上回执待取证。[阶段 1](#eight-suite-f40c781) · [组合候选](#integrated-eight-20261128) |
| cyclictest / LA 调度修复原盘专项 | — | — | 4/4，hackbench 计时并自然回收 | 4/4 有样本，需回收 | 原脚本，两组各 18 行有效线程采样。[调度修复](#ltp-batch-337) |
| LTP / 337 项十一套件轮本地原始分 | 1278 | 1279 | 1283 | 1279 | 共 5119 分，四组均完成并交接 lmbench。两个 glibc 组的旧 `write01` 仍超时。[337 项验收](#ltp-batch-337) |
| LTP / 337 项独立轮本地原始分 | 1278 | 1267 | 1283 | 1279 | 共 5107 分。与 265 项独立轮相比净增 1018 分，RV glibc 的旧 `times03` 少计 12 分。[337 项验收](#ltp-batch-337) |
| cyclictest / 调度修复前的 4 场景和 hackbench | 单核候选的 4 场均有有效采样 | 同左 | 4 场均在调度参数查询时退出 1 | 4 场均有有效采样 | 原一秒启动间隔处于 worker 创建期，四组均已补充回收。[原启动间隔](#cyclictest-pid-cleanup-20261128) · [独立满员压力](#cyclictest-ready-pressure-20261128) |
| LTP / 334 项独立首轮本地原始分 | 1266 | 1267 | 1249 | 1267 | 共 5049 分。69 个新增项每组贡献 243 分。旧 LA musl `times03` 超时，原 Summary 截断。[334 项结果](#ltp-batch-334) |
| LTP / 334 项调度修复前整机本地原始分 | 1254 | 1267 | 1261 | 1255 | 共 5037 分。每组 334 个退出，均交接至 lmbench 和 cyclictest。三处相对独立轮的差异集中在 `times03`。[334 项整机](#ltp-batch-334) |
| LTP / 265 项独立轮本地原始分 | 1023 | 1024 | 1018 | 1024 | 共 4089 分，1060 次原调用。新增 29 项贡献 712 分，旧 236 项四组合逐项一致。[265 项结果](#ltp-batch-265) |
| LTP / 同一 265 项源码的本地十一套件 | 1023 | 1024 | 1018 | 1024 | 共 4089 分，比上轮整机增加 724 分。新增项贡献 712 分，RV musl 的旧项 `times03` 本轮多得 12 分。[265 项结果](#ltp-batch-265) |
| LTP / 236 项独立轮本地原始分 | 843 | 846 | 842 | 846 | 共 3377 分，944 次原调用，对照 200 项无旧断言回退。[236 项结果](#ltp-batch-236) |
| LTP / 同一 236 项源码的本地十一套件 | 831 | 846 | 842 | 846 | 共 3365 分，四个启动器均退出 0 并交接给 lmbench。RV 两组 `times03` 触及原时限。[236 项结果](#ltp-batch-236) |
| LTP / 选定 14 个原程序 | 14 已运行，8 退出 0 且有 TPASS | 同左 | 同左 | 同左 | 共 520 TPASS、12 TWARN、12 TFAIL、8 TBROK。56 次均完成 p3 回收。[扩展选测](#ltp-selected-20261128) · [前期六项](#ltp-pgid-cwd) |
| LTP / GitLab `cbbec0a` 的 169 项正式清单 | 402 分 | 405 分 | 408 分 | 389 分 | 四组各记录 169 个退出状态，按原 `Summary:` 本地重放累计 1604 分。[候选与线上分数](#ltp-online-20261128) |
| LTP / 恢复及扩容候选的 170 项正式清单 | 409 分 | 411 分 | 415 分 | 412 分 | 四组各记录 170 个退出，合计 1647 原始分，两架构继续完成 lmbench 和 cyclictest。[整机结果](#ltp-expanded-20261201) |
| LTP / 文件创建候选的 172 项清单 | 417 分 | 420 分 | 423 分 | 420 分 | 四组各记录 172 个退出，合计 1680 原始分。[整机结果](#ltp-create-mode-20261201) |
| LTP / CORE 限额候选的 173 项清单 | 545 分 | 548 分 | 551 分 | 548 分 | 四组各记录 173 个退出，合计 2192 原始分。[整机结果](#ltp-core-limit-20261201) |

**2026-11-23 环境切换抽查（整合前历史）。** 内核 `2d69ea4` 在 QEMU 9.2.1 上用两张官方原盘启动（1 CPU、1 GiB）。RV、LA 各自的 musl、glibc 都执行了 lmbench 的第一条 `lat_syscall -P 1 null`，均退出 0，串口均缺少 `Simple syscall` 计时行。LTP 的 `getpid01` 在准备可写 `/tmp`、对应库路径及 musl 解释器后，四组合均在初始化时打印 `TBROK: chown(...) failed: ENOSYS (38)`，退出 2，用例主体尚未执行。公共 Linux `fchownat`（54）及其权限、属主语义接入后，需要用同一原盘复测。该抽查当时未定位 lmbench 缺计时原因，只抽查两个程序，整组记录及线上成绩沿用当时完整回执。串口和命令在 `testsuits/current/evidence/2026-11-23-kernel-2d69ea4/`，环境版本见[测试资源清单](test-inventory.md)。

**固定提交复测（`58befd5`）。** 对上述两个程序按架构和 libc 分别冷启动，共 8 次。四次 lmbench 均退出 0，均无 `Simple syscall` 计时行。四次 LTP 均在 `tst_tmpdir.c:287` 报告 `chown` 返回 `ENOSYS`，退出 2，均未到达 `getpid01` 的断言。八项结果与上次逐项一致，两张原盘的 SHA-256 在运行前后相同。命令、串口和退出码见本机 `testsuits/current/evidence/retest-58befd5/README.md`。

以上两轮属于 LM 整合前记录。随后 LM 整合候选的四组合首条均取得有效计时。该次整合未运行 LTP。2026-11-27 选定用例的初始化和原判定见 [UnixBench U1 候选与 LTP](#unixbench-u1-20261127)。

本轮LM整合候选QEMU9平台两架构均1CPU/1GiB，
官方盘x0/原生辅助盘x1、无输入执行后关机。不同轮不拼成最好成绩。
原shell/launcher0及harness通过不等于功能通过；本轮严格CLI保留1。
旧独立full（E55）为QEMU10.0.2、1CPU、RV128MiB/LA256MiB，四组合为192/154/192/153，
合691/868；本轮未重跑该独立配置，不把平台成绩回填为新独立full结果。

<a id="eight-suite-f40c781"></a>

### 默认八套件联合回归（`f40c781`）

使用[路线图记录的冻结输入与命令](../plans/team-validation-roadmap.md#默认八套件候选的源码与复现)，
两架构依序执行 basic、BusyBox、Lua、libctest、libcbench、iozone、iperf、netperf。
两台客体均报告 `nonzero=0`，init 主动关机，QEMU 退出 0。RV 用时 1145.802 秒，LA 用时 1025.384 秒，
分别余 3054.198 秒、3174.616 秒（本地每架构 4200 秒）。25 项宿主检查通过。

四组合的 basic 各 32/32、BusyBox 各 55 条原记录、Lua 各 9/9。libctest 四组合通过数依次为
217、183、217、183，包括全部 8 个原 `setvbuf_unget`。libcbench 各有 27 行计时，
iozone 各有七项支持输出及一项原向量模式不支持。对照 LM4 的相同原盘与原评分器，逐项核对前四套件
1252 个原身份、1544 个评分断言（重放 1460/1544），另核对 108 个 libcbench 及 32 个 iozone 身份。
与各自已验版本比较，iperf 的 24 个、netperf 的 20 个场景均保持原退出和判定。
严格驱动退出 1，仅报告既有 glibc libctest 失败与 iozone 向量模式，日志导出退出 0。

| 组合 | iperf BASIC_TCP / REVERSE_TCP 接收速率（Kbits/s） | netperf UDP_STREAM / TCP_STREAM 接收速率（Mbit/s） | UDP_RR / TCP_RR / TCP_CRR（事务/s） |
| --- | ---: | ---: | ---: |
| RV musl | 320 / 344 | 2.56 / 27.05 | 1612.68 / 1453.06 / 556.55 |
| RV glibc | 318 / 344 | 2.56 / 27.17 | 1905.20 / 1581.34 / 615.87 |
| LA musl | 317 / 344 | 2.48 / 36.41 | 2431.27 / 2038.56 / 760.56 |
| LA glibc | 317 / 344 | 2.56 / 38.69 | 2713.11 / 2172.37 / 730.01 |

各组的原 argv、收发数据、监听、后代关闭、路径释放及端口重绑记录见
`logs/run/submission-docker-ixkvalvk/{riscv,loongarch}-qemu/` 的 `guest.log` 与各组 JSON。
同批 `comparison.json` 保留原身份对照及评分重放。两架构的 p3 在进入网络组时和关机后均恢复
30711 个空闲块、32757 个空闲 inode。`overlay-evidence/p3-recovery.json` 保留三个时点的卷检查与根目录。

<a id="eight-suite-u1"></a>

### 加入 umask 后的八套件复验（2026-11-27）

`logs/run/submission-docker-uwfnfimf/` 的源码归档为
`cad613fc4635e45308988c69250b37f0bca85a207774f087d94e84880d2dbd22`。408 个文件的内容和模式
与 U1 专项一致。两架构各 1 CPU、1 GiB，客体完整执行八套件，每套件 musl 后接 glibc。
RV 用时 1059.209 秒、LA 用时 943.678 秒，距本地 4200 秒窗口分别余 3140.791、3256.322 秒。
init 均主动关机，QEMU 均退出 0。25 项宿主检查通过。

相对阶段 1 的 `submission-docker-ixkvalvk`，前四套件的 1252 个原身份和 1544 条原评分断言
无变化，重放仍为 1460/1544。libctest 为 800/868，原 5 秒内的 `setvbuf_unget` 为 8/8，
包括 RV glibc 动态项。libcbench 的 108 行、iozone 的 32 项状态与基线一致。
iperf 的 24 场和 netperf 的 20 场均保留直接退出 0、真实输出、回收和端口重绑证据。
下表列出网测场景的接收速率与事务率。

| 组合 | iperf BASIC_TCP / REVERSE_TCP（Kbits/s） | UDP_STREAM / TCP_STREAM（Mbit/s） | UDP_RR / TCP_RR / TCP_CRR（事务/s） |
| --- | ---: | ---: | ---: |
| RV musl | 318 / 344 | 2.56 / 32.93 | 1927.97 / 1668.22 / 701.53 |
| RV glibc | 316 / 344 | 2.81 / 31.80 | 2189.26 / 1863.82 / 684.85 |
| LA musl | 316 / 344 | 2.55 / 53.89 | 3478.84 / 3167.90 / 1064.16 |
| LA glibc | 315 / 344 | 2.58 / 55.50 | 3756.12 / 3283.27 / 1137.51 |

严格驱动因既有的 68 个 glibc 原失败及四个 iozone 向量模式不支持退出 1，导出退出 0。
两架构的 p3 在启动前、移交网络组、关机后三个时点均有 30711 个空闲块、32757 个空闲 inode；
根目录一致，六次只读文件系统检查均退出 0。每架构交接后至关机的 p3 字节散列相同。
两份官方盘覆盖层的写入范围均为 0 字节。实际命令、各组和盘证据见同批的
`reuse.json`、`comparison.json` 与 `overlay-evidence/p3-recovery.json`。本轮八套件线上回执待取证，
iperf 线上 16 分和 RV glibc 动态超时仍绑定[七套件试测](#seven-suite-online-20261125)。

<a id="eight-suite-owner-mode"></a>

### 属主与权限候选的默认八套件（2026-11-27）

两架构各在一台客体内依次跑完 basic、BusyBox、Lua、libctest、libcbench、iozone、iperf、netperf，
每套件先 musl 后 glibc。两台 init 均主动关机，QEMU 退出 0。RV 1017.406 秒、LA 892.687 秒，
在本地每架构 4200 秒窗口内分别余 3182.594、3307.313 秒。严格驱动退出 1，保留 glibc 的
68 个 libctest 原失败及四组合各一项 iozone 向量模式不支持，导出与逐项对照均退出 0。

对照 U1 的相同原盘，basic 128、BusyBox 220、Lua 36、libctest 868 个原身份全部保持，
1544 条参考断言重放仍为 1460/1544。libctest 800/868，包括 RV glibc 动态项在内的
8 个 `setvbuf_unget` 均在原 5 秒预算内通过。libcbench 的 108 行输出和 iozone 的 32 项状态保持。
网络 44 场均有原客户端参数、真实输出及退出 0，后代回收、路径清理和端口重绑通过。

| 组合 | iperf BASIC_TCP / REVERSE_TCP 接收速率（Kbits/s） | netperf UDP_STREAM / TCP_STREAM 接收速率（Mbit/s） | UDP_RR / TCP_RR / TCP_CRR（事务/s） |
| --- | ---: | ---: | ---: |
| RV musl | 318 / 344 | 2.56 / 32.18 | 1900.38 / 1692.55 / 669.11 |
| RV glibc | 316 / 344 | 2.56 / 31.70 | 2338.20 / 1840.17 / 723.54 |
| LA musl | 315 / 344 | 2.57 / 58.88 | 3920.66 / 3433.04 / 1220.30 |
| LA glibc | 315 / 344 | 2.57 / 61.74 | 4305.60 / 3658.63 / 1284.07 |

两架构的官方盘覆盖层写入均为 0 字节。辅助盘 p3 在启动前、iozone 卸载进入网络组、关机后
均有 30711 个空闲块、32757 个空闲 inode。六次 `e2fsck -fn` 退出 0，各架构后两个时点的 p3
散列相同。见 `logs/run/submission-docker-f66qviqy/` 的 `comparison.json`、`overlay-evidence/p3-recovery.json`
和 `frozen-artifacts.json`。线上两类单路 TCP 零分及 RV glibc 的动态超时沿用七套件回执，
八套件的线上网络计分与超时情况待回执。[冻结源码与重跑命令](../plans/team-validation-roadmap.md#eight-suite-owner-repro)

<a id="eight-suite-pgid-cwd"></a>

### 进程组与 p3 候选的默认八套件（2026-11-27）

两架构均依次完成 basic、BusyBox、Lua、libctest、libcbench、iozone、iperf、netperf，
各组先 musl 后 glibc。每台客体由 init 自然关机，QEMU 退出 0。RV 实际 1014.845 秒、
LA 922.576 秒，在每架构 4200 秒的本地窗口内分别余 3185.155、3277.424 秒。
libctest 为 800/868，四组合静态、动态的 `setvbuf_unget` 全部在原 5 秒预算内通过。
严格驱动在两架构均报告 glibc libctest 原失败和 iozone 原向量模式不支持。

| 组合 | iperf BASIC_TCP / REVERSE_TCP 接收速率（Kbits/s） | netperf UDP_STREAM / TCP_STREAM 接收速率（Mbit/s） | UDP_RR / TCP_RR / TCP_CRR（事务/s） |
| --- | ---: | ---: | ---: |
| RV musl | 317 / 344 | 2.56 / 35.06 | 2139.71 / 1889.49 / 722.94 |
| RV glibc | 316 / 344 | 2.56 / 35.00 | 2561.06 / 2026.32 / 780.12 |
| LA musl | 316 / 344 | 2.56 / 52.02 | 3541.84 / 3150.77 / 1100.04 |
| LA glibc | 315 / 344 | 2.57 / 54.43 | 3760.84 / 3206.41 / 1208.24 |

四组合均取得 iperf 六场、netperf 五场原输出。八套件线上回执待取证。
线上的两类单路 TCP 零分和 RV glibc 动态超时仍绑定[11 月 25 日七套件回执](#seven-suite-online-20261125)。

与属主及权限候选逐项比较，basic 128、BusyBox 220、Lua 36、libctest 868、libcbench 108、
iozone 32、iperf 24 和 netperf 20 个原身份均无判定变化。1544 条参考断言重放仍为 1460 通过，
逐项无回退。网络后代回收、端口重绑、路径清理均通过。两份官方盘覆盖层写入均为 0 字节；
两个辅助 p3 启动前、交接网络组及关机后三次均有 30711 个空闲块、32757 个空闲 inode，
各架构后两次盘面散列相同。六次 `e2fsck -fn` 退出 0。证据在
`logs/run/submission-docker-16r1s9pr/{comparison.json,overlay-evidence/p3-recovery.json}`。
[源码、产物和命令](../plans/team-validation-roadmap.md#eight-suite-pgid-cwd-repro)

<a id="eight-suite-locale"></a>

### UTF-8 交付候选的默认八套件（2026-11-27）

从本地 `8210521c…` 源码和官方盘的原程序进入默认八套件，两台客体均按 basic、BusyBox、Lua、
libctest、libcbench、iozone、iperf、netperf 的顺序执行，每组先 musl 后 glibc。
RV 用时 1290.197 秒，LA 用时 1112.803 秒，由 init 自然关机。每架构本地窗口为 4200 秒。
libctest 的 868 项全部运行。两组 musl 各 217/217，RV glibc 为 187/217，LA glibc 为 188/217。
与进程组快照逐项对照，保留 800 个 PASS，新增 `mbc` 4 项、`fgetwc_buffering` 3 项及
`swprintf` 2 项。四组合 `setvbuf_unget` 的静态、动态共 8 项均在原 5 秒预算内通过。
原严格驱动在两架构仍报告 glibc libctest 的真实失败和 iozone 的原向量模式限制。

| 组合 | iperf BASIC_TCP / REVERSE_TCP 接收速率（Kbit/s） | netperf UDP_STREAM / TCP_STREAM 接收速率（Mbit/s） | UDP_RR / TCP_RR / TCP_CRR（事务/s） |
| --- | --- | --- | --- |
| RV musl | 318 / 344 | 2.55 / 23.38 | 1530.31 / 1358.76 / 515.15 |
| RV glibc | 318 / 344 | 2.62 / 23.48 | 1749.18 / 1438.86 / 531.22 |
| LA musl | 317 / 344 | 2.55 / 34.58 | 2529.15 / 2147.03 / 800.92 |
| LA glibc | 316 / 344 | 2.57 / 38.22 | 2949.69 / 2603.20 / 781.04 |

basic 128、BusyBox 220、Lua 36、libctest 868、libcbench 108、iozone 32、iperf 24、netperf 20，
共 1436 个原身份的顺序、输入、判定逐项比较，只有上述 9 个 FAIL 转 PASS。
1544 条既有参考断言重放由 1460 提高到 1469，逐项无回退。四组网络后代、端口重绑和目录清理均通过。
两个官方盘覆盖层的写入量均为 0。两个辅助 p3 在启动前、交接网络和关机后三次的根目录、
空闲块（30711）、空闲 inode（32757）一致，交接与关机后盘面 SHA-256 相同，六次 `e2fsck -fn` 退出 0。
证据在 `logs/run/submission-docker-wxslxvgf/` 的 `comparison.json`、`overlay-evidence/p3-recovery.json`
和各架构 `qemu-runtime.json`，专项与发布产物的对应关系见 `libctest-locale-release-4fsod55i/verification.json`。

八套件尚无线上海试回执。线上两种单路 TCP 零分与 RV glibc 动态 `setvbuf_unget` 超时仍绑定
11 月 25 日的七套件候选。[七套件回执](#seven-suite-online-20261125) · [本轮源码与复现](../plans/team-validation-roadmap.md#eight-suite-locale-repro)

<a id="unixbench-u0-f40c781"></a>

### UnixBench U0 独立原调用

沿用八套件批次的双架构内核 ELF 与 init，另制私有辅助盘。独立监督程序在原 libc 工作目录执行
三个原 ELF，保留参数 `10`。下表记录原始 `COUNT` 的数值字段和 Whetstone 的原 `TIME`。
12 个原进程都由直接父进程按 PID 用 `wait4` 收割，原始状态均为 0。各项均核对客体单调时间，
四次 Whetstone 均输出校准次数及 N1–N8。

| 组合 | dhry2reg COUNT | whetstone-double COUNT（MWIPS） | Whetstone TIME（秒） | syscall COUNT |
| --- | ---: | ---: | ---: | ---: |
| RV musl | 36720445 | 824.518 | 10.831 | 60728 |
| RV glibc | 36775549 | 813.601 | 10.238 | 63494 |
| LA musl | 40347249 | 331.892 | 10.395 | 69121 |
| LA glibc | 53418798 | 392.143 | 10.430 | 77487 |

`dhry2reg` 和 `syscall` 的原行格式为 `COUNT|整数|1|lps`。四组合的 `syscall 10` 执行默认 mix，
其中 `umask(022)` 的返回值未进入原程序判定，循环仍然计数。四份原 ELF 的反汇编包含对
`umask@plt` 的调用，同内核的直接见证在 RV、LA 均返回 `-38`（`ENOSYS`）。
本轮每组合两项完成、一项有输出及语义缺口，后续 24 条原调用及完整 27 项套件待验。
两台客体均自然关机，RV 168.583 秒、LA 144.162 秒。U0 宿主判定均退出 1，唯一原因是
`umask` 缺口。原脚本、argv、ELF 散列、各项 COUNT/TIME、退出和清理见 `logs/run/unixbench-u0-toUs4GTr/`。

同轮在每架构运行一次独立的 `fstime_resources`。四份原脚本中最大文件配置 `-b 4096 -m 8000`
按 KiB 指定容量，每个文件需要 2000 个 4096 字节块。私有 p3 工作目录内两个 8192000 字节的文件
同时存在时，两架构各剩 26710 个块、32754 个 inode。文件逐个 fsync、卷同步、卸载重挂后，
逐块读回的两份内容与预期相符。满盘时一次 8192 字节写入返回 4096，重试返回 `-ENOSPC`，
写入前缀可读回。清理并重挂后空闲块与 inode 均恢复至本轮起点 30711、32757，
探针退出 0。每组合九条原 `fstime` 计分调用仍待运行。原盘清单与资源探针的独立复核见
`logs/run/unixbench-u0-fstime-5cbs8rx_/` 下的 `inventory.json` 和 `results.json`。

<a id="unixbench-u0-owner-mode"></a>

### 属主与权限候选的 UnixBench U0 复验（2026-11-27）

同一冻结候选 `dddcbf4a…b1075506` 的两台客体各按原顺序执行 musl、glibc 的前三条原命令，
再执行一次 `fstime_resources`。12 个原进程都由直接父进程等待，raw wait 均为 0，后代均已回收。
`syscall 10` 的 mix 掩码见证在两架构均返回八进制 0022。下列计数用于核对原输出。

| 组合 | dhry2reg COUNT（lps） | whetstone-double COUNT（MWIPS） | Whetstone TIME（秒） | syscall COUNT（lps） |
| --- | ---: | ---: | ---: | ---: |
| RV musl | 48950036 | 1183.059 | 10.321 | 76891 |
| RV glibc | 48393313 | 1093.812 | 10.139 | 79175 |
| LA musl | 53622116 | 461.545 | 9.967 | 97844 |
| LA glibc | 71530850 | 515.408 | 10.458 | 107408 |

两架构均在 p3 同时保存两个 8192000 字节文件，同步、卸载、重挂后全量读回。满盘时 8192 字节写入
返回 4096，重试返回 ENOSPC，已写前缀正确。清理后空闲块和 inode 由 26710 / 32754 恢复至
30711 / 32757。RV、LA 分别在 145.869、128.182 秒自然关机，两个驱动和导出均退出 0，两张官方盘
前后散列一致。本次覆盖每组合三条原调用，27 条完整轮仍归属下节 U1。
[复验命令与归档](../plans/team-validation-roadmap.md#ltp-owner-mode)

<a id="unixbench-u1-20261127"></a>

### UnixBench U1 候选与 LTP 原判定（2026-11-27）

阶段 2 的本地改动基于 `f40c781`，408 项输入归档为 `76ab3876…7600a79d`。
U0 原三项重跑均有直接父进程 wait4、正常退出、正计数和计时，两个 p3 资源探针再次通过。
下表来自同一修复候选，Whetstone 一栏依序列出原 COUNT（MWIPS）和 TIME（秒）。
[构建及专项命令](../plans/team-validation-roadmap.md#unixbench-u1)

| 组合 | dhry2reg COUNT | Whetstone COUNT / TIME | syscall COUNT |
| --- | ---: | ---: | ---: |
| RV musl | 46966106 | 1142.991 / 10.490 | 81095 |
| RV glibc | 47192215 | 1049.199 / 10.236 | 82350 |
| LA musl | 52107063 | 454.276 / 10.170 | 93962 |
| LA glibc | 70585617 | 507.647 / 10.342 | 99468 |

两台客体的掩码见证均返回 0022。独立的单核和四核权限专项共四次通过。两个资源探针均在
同步重挂后读回两个各 8192000 字节的文件，并验证真实满盘短写及重试返回 ENOSPC。
两架构的空闲块和空闲 inode 从 30711 / 32757 降至 26710 / 32754，清理后恢复到起始值。

**27 条原调用。** `logs/run/unixbench-27-LKFQTpnM/` 保存了完整一轮，使用上述两份内核，
每台客体依序执行 musl 的 27 条及 glibc 的 27 条。108 条保留原 ELF、argv 和原计时参数。直接等待状态均为 0，
无超时，后代均已关闭。RV、LA 分别于 1116.565、1098.995 秒自然关机。下表仅计通过输出和工作量检查的身份。

| 组合 | 核实 / 运行 | 原第 17、18、19 条 COUNT（1、8、16 路 shell） | 未达验收的场景 |
| --- | ---: | --- | --- |
| RV musl | 25/27 | 12 / 1 / 0 | 1 路只完整采到 9 份子任务输出，16 路计数为 0 |
| RV glibc | 26/27 | 10 / 1 / 0 | 16 路计数为 0 |
| LA musl | 25/27 | 11 / 1 / 0 | 1 路只完整采到 7 份子任务输出，16 路计数为 0 |
| LA glibc | 25/27 | 8 / 0 / 0 | 8 路和 16 路计数均为 0 |

三条 shell 使用原脚本内容的可执行副本和参考源码 `8b58dd16` 的 `sort.src`，位于私有工作区。
在原盘目录逐条另测时，四组合的 `multi.sh` 均为 0644，`sort.src` 均不存在，12 次 looper
均报子命令未能执行并退出 2，没有有效计数。第 27 条原调用 `syscall 10 exec` 使用私有盘上的 `/bin/true`，该链接指向相应 libc 的 BusyBox。完整轮的每次原输出、cwd、进程状态、工作量和资源来源见同批每架构的
`result.json`、`guest.log`、`inputs.json` 及 `artifacts.json`。这批计数用于功能取证。

四组合的第 8–16 条 `fstime` 共 36/36。72 对原始 COUNT/TIME 的阶段顺序正确，每组合在子进程退出后
读回并校验 43008000 字节。12 次 copy 的目标文件分别达到对应的 512000、2048000 或 8192000 字节。
每项结束后 p3 的块与 inode 均恢复，九项后卸载。写入量由原计数与文件回卷交叉核对，
独立读回量以实际保留的文件为准。见同批 `fstime-workloads.json`。

**shell 串行复核。** 复用完整轮的内核、init、原计时参数与已准备的同源脚本；RV 结束后才启动 LA。
关闭计时期间的文件内容采样，父进程照常等待原 PID，结束后核对后代和目录残留。第 17/18/19 条的
原 COUNT 在 RV musl 为 12/1/0，RV glibc 为 11/1/0，LA musl 为 12/1/0，LA glibc 为 9/1/0。
12 条均退出 0、后代关闭、临时文件零残留。RV、LA 分别于 146.934、161.266 秒自然关机。
四组合的 16 路均重现原 20 秒窗口内零完整迭代；LA glibc 的 8 路本次有一轮。串行客体只验证
计数和收尾，两个 musl 单路的文件内容覆盖仍以完整轮的采样缺口登记。该次复核的计数单独保存在
`logs/run/unixbench-shell-serial-cxqqg6ep/` 的 `summary.json`、各架构 `result.json` 和串口中。

<a id="unixbench-shell-progress"></a>

**进程组与 p3 候选的 shell 复核。** 冻结 `6b32d55d…` 的独占复测按原顺序运行第 17、18、19 条，
每条原计时 20 秒。RV musl 和 glibc 的 COUNT 均为 10/1/0，LA musl 为 9/1/0，LA glibc 为 7/1/0。
12 次均取得原退出 0，后代回收完成，目录无残留。RV 用时 171.233 秒，LA 用时 185.828 秒，均自然关机。
逐调用计数、实际等待及回收在 `logs/run/unixbench-shell-progress-YM7D1uXt/baseline/summary.json`。

随后在同一对内核与辅助盘上，独占运行带只读 QEMU 插件的诊断。插件按 PID、文件偏移和实际成功写入
的字节重建输出，再用固定的 `sort.src` 核对内容及删除。musl 单路在 RV 计入 9 轮、收尾 1 轮，
10 个 worker 的 40 份文件全部匹配；LA 计入 8 轮、收尾 1 轮，9 个 worker 的 36 份文件全部匹配。
每个 worker 均核对了 7 条原 BusyBox 命令。第 18 条的无探针 COUNT 四组均为 1，带插件的 LA
两组首轮分别在 21.301、21.210 秒完成，COUNT 均为 0。两轮各自保留原输出。

| 第 19 条组合 | 闹钟触发时已完成初次 sort / od 管道 / grep 管道 / rm / worker 退出（各 16 个） | 首个 16 路组退出（秒） |
| --- | --- | ---: |
| RV musl | 16 / 10 / 3 / 0 / 0 | 28.091 |
| RV glibc | 16 / 12 / 1 / 0 / 0 | 31.131 |
| LA musl | 16 / 4 / 0 / 0 / 0 | 36.293 |
| LA glibc | 14 / 4 / 0 / 0 / 0 | 43.484 |

原 20 秒期限到时，各组的 16 个 worker 均已启动，四组均没有一个完成清理退出。收尾时 64 个
worker 全部完成，256 份文件内容和删除均经核对。四组各阶段的中位耗时中，从首次 sort 退出到
`od | sort -n` 管道结束均最长，该读数包含调度等待。逐 PID 的程序退出、告警时点和内容核验在
同批 `trace/run1/validated.json`，QEMU 命令、探针散列和源码身份见 `trace/run1/launch.json` 及架构子目录。

<a id="unixbench-16-pipeline"></a>

**UTF-8 候选的 16 路管道耗时（2026-11-27）。** 使用通过八套件验收的两份发布内核，单独执行
第 19 条 `./looper 20 ./multi.sh 16`。每台客体先 musl 后 glibc，RV、LA 串行运行。沿用 U1
私有辅助盘的准备方式，包括原脚本和官方盘缺失的同源 `sort.src`。四组无探针原始输出均为
`COUNT|0|1|lps`，直接 wait 均为 0。looper 退出后，四组分别再用 7.393、10.807、10.504、
14.903 秒完成后代回收和文件清理。两台客体自然关机，全轮 108 条原调用的验收数仍绑定 U1。

同一源码的私有内核用客体时钟记录每个 BusyBox 进程从进入 `kexec` 到进入 `kexit` 的时间，
关机时统一输出。下表只取原 20 秒窗口内，每组 16 个 `od` 和 16 个 `sort -n` 的累计进程时间。
运行、就绪等待、睡眠三列合计约 100%。读取和装载两列按调用阶段统计，各自包含该阶段的三种状态，
分母相同。多个进程的等待可以同时发生。末列是在闹钟到期前两个程序都已退出的管道数。

| 组合 | 运行 | 就绪等待 | 睡眠 | 读取系统调用 | exec 装载 | 已结束管道 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| RV musl | 3.0% | 20.2% | 76.7% | 76.1% | 8.6% | 12/16 |
| RV glibc | 3.9% | 38.1% | 58.0% | 42.2% | 12.7% | 11/16 |
| LA musl | 3.1% | 20.6% | 76.3% | 67.7% | 13.8% | 10/16 |
| LA glibc | 3.5% | 32.5% | 64.1% | 41.8% | 15.4% | 10/16 |

四组第一轮的 64 个 worker 最终各自完成 7 个 BusyBox 命令。逐进程核对了装载、退出、
父 PID 和时钟，三种状态的累计值与各进程的实测起止相符。每个 `od` 实读 8546 字节并写出
34013 字节，同一管道的 `sort -n` 读入及写出各 34013 字节。逐文件内容校验见上轮对应快照的插件记录。

再用一对私有内核记录实际睡眠通道。下表是这次独立复跑在原 20 秒内的累计进程秒数，每列包含
同组 16 个同名进程。各通道的次数及时间逐项加总，与本轮的阻塞计时完全吻合。

| 组合 | `od` 读取时等 p3 挂载锁（秒） | `od` 读取时直接等辅助盘完成（秒） | `sort -n` 读取时等空管道（秒） |
| --- | ---: | ---: | ---: |
| RV musl | 71.45 | 0.62 | 131.43 |
| RV glibc | 14.49 | 0.31 | 67.39 |
| LA musl | 44.33 | 0.33 | 103.44 |
| LA glibc | 17.93 | 0.08 | 55.32 |

四组 `od` 的读取睡眠时间有 97.9%–99.5% 花在获取 `ext4 mount` 锁。`sort -n` 的读取睡眠
全部发生在等上游写入空管道。持锁任务本身的设备等待或就绪等待还需单独测量。两个诊断批次均
复现四项 COUNT 为 0，所有客体均自然关机。逐任务记录、四组合窗口统计和通道对账在
`logs/run/unixbench-pipeline-DazjyHcO/` 的 `tasks.json`、`results.json` 和 `waits.json`。
[源码、环境与实际命令](../plans/team-validation-roadmap.md#unixbench-16-work)

<a id="unixbench-p3-owner"></a>

**第 19 条的 p3 持锁者与就绪等待（2026-11-27）。** 在原 20 秒窗口内，对每个阻塞在挂载锁上的
`od` 读调用记录等待开始和结束，再按同一时刻持锁者的状态累加。多个 `od` 可同时等待，因此表中
的秒数为累计进程秒。各状态与交接间隙合计，逐时钟计数等于按每个等待者独立计算的总数。
读写请求按持锁者向辅助盘发起的实际请求计数。

| 组合 | `od` 等锁（进程秒） | 其中持锁者就绪未运行（进程秒） | 其中持锁者等待盘完成（进程秒） | 持锁期间发起盘读 / 写 |
| --- | ---: | ---: | ---: | ---: |
| RV musl | 57.718 | 34.392 | 11.690 | 4286 / 4786 |
| RV glibc | 14.618 | 12.074 | 1.782 | 716 / 1038 |
| LA musl | 37.423 | 25.542 | 6.298 | 4343 / 4890 |
| LA glibc | 24.626 | 22.973 | 1.026 | 506 / 809 |

按持锁文件操作分解，RV musl、LA musl 的读写合计占等待的 91.8%、94.4%，RV glibc 的读写
合计占 78.7%，LA glibc 的读取和打开合计占 68.7%。另用无探针内核试验从 inode 直接取得文件长度。
RV musl、RV glibc、LA musl、LA glibc 的原 COUNT 均维持 0，wait 均为 0，后代回收完成且文件无残留。
该轮相应的收尾时间为 2.206、4.141、1.521、10.668 秒。单次收尾时间的差异不计为原负载通过。
另用只读 QEMU 插件核对同一候选。四组的 64 个 worker 均完成原脚本的 7 条 BusyBox 命令，
共 256 份文件的写入字节、内容和删除均通过核验。原期限到达时四组已退出的 worker 依次为
2、0、0、0，均不足一轮的 16 个 worker。阶段 2 的整轮验收数继续绑定 U1 的 101/108。
[源码、配置与复核命令](../plans/team-validation-roadmap.md#unixbench-p3-owner-work)

<a id="unixbench-p3-wakeup"></a>

**第 19 条的辅助盘完成与调度延迟（2026-11-27）。** 在单核客体中，从 virtio 驱动确认
used ring 完成项开始，记录持有 p3 挂载锁的睡眠任务何时变为可运行，再记录调度器何时首次选中它。
只计原 20 秒窗口内由本次 I/O 唤醒的持锁任务。表中两段延迟均按请求计；末列为单次等待的最大值。

| 组合 | 完成事件数 | 完成到就绪均值（微秒） | 就绪到获调度均值（毫秒） | 就绪到获调度最大值（毫秒） |
| --- | ---: | ---: | ---: | ---: |
| RV musl | 4547 | 19.5 | 1.93 | 198.9 |
| RV glibc | 1534 | 18.0 | 6.05 | 435.5 |
| LA musl | 4270 | 9.4 | 2.33 | 579.3 |
| LA glibc | 849 | 9.9 | 12.30 | 239.5 |

四组在原窗口内等待重新调度的累计时长分别为 8.768、9.277、9.947、10.444 秒；LA musl 有一段跨过期限，
只计期限内的部分。按同期等锁读取的 `od` 数量加权，盘完成后等待调度占全部「持锁者就绪」等待的
98.97%–99.89%。四组均重现 `COUNT|0|1|lps`，直接等待状态为 0，后代及工作目录清理完成。

第二次独立冷启动按正在执行的 Linux 系统调用分解这段调度延迟。在 RV musl、RV glibc、
LA musl、LA glibc 中，其他任务执行 `execve` 分别占 2.294/7.497、3.796/8.510、
4.443/9.365、6.081/9.129 秒（30.6%、44.6%、47.4%、66.6%）。运行期间的中断开销归入
当时的任务与阶段。四个窗口分别按任务和调用阶段累计，均与该窗口的就绪到获调度总时间逐 tick 相符。

两个独立私有候选分别试了管道按页与环形缓冲区边界分块复制，以及辅助盘在进入原睡眠路径前
最多轮询 40 微秒。两者的四组无探针原调用均为 `COUNT|0|1|lps`。同一候选的只读插件轮
各自核对了 64 个 worker 的 448 次 BusyBox 调用及 256 份文件的内容和删除。两个候选的每台
客体均在 musl、glibc 结束后卸载 p3 并自然关机；离线检查的初始和最终空闲块均为 30711，
空闲 inode 均为 32757，`e2fsck -fn` 均退出 0。管道候选的首次 LA 插件轮遇到宿主中断，
该行取证使用重启后全新写盘快照的完整补跑。

在管道候选各组的原闹钟窗口中，用宿主只读插件记录 `read_sectors` 实际发出的官方盘请求，
按正在装载的 BusyBox 进程与 `debugfs` 取得的 ELF 块号交叉核验。RV musl、RV glibc、
LA musl、LA glibc 分别读了 31189、32277、56561、54745 次 BusyBox 文件块，
实际涉及 339、426、505、807 个不同的 4 KiB 块。上述四组均在相同只读盘和原 ELF 上取证。

**适配受管理内存的只读缓存。** 工作区候选 `ccc6115a…` 采用 8 路组相联缓存，1 GiB 客体的数据页上限为 4 MiB。
发布基线在宿主重启后再次冷启动，四组原 COUNT 均为 0。新候选先后两次无探针冷启动，
四组原 COUNT 均为 1。下表为同一候选单独运行只读插件的结果；每组原程序计入首轮的 16 个 worker，
闹钟后另回收已启动的 16 个 worker。

| 组合 | 第一轮 16 个 worker 全部结束（秒） | 原 20 秒内全部官方盘物理读请求 | 实验全程核实并删除的文件 |
| --- | ---: | ---: | ---: |
| RV musl | 15.692 | 339 | 128 |
| RV glibc | 16.806 | 427 | 128 |
| LA musl | 15.490 | 505 | 128 |
| LA glibc | 19.548 | 808 | 128 |

表中时刻取自首个 `multi.sh` 退出，相对于 `looper` 设置闹钟的时刻。128 个 worker 的七条
原 BusyBox 调用、512 份输出的内容和删除均经核对。每台客体卸载 p3 后，自由块 30711、
自由 inode 32757，与启动前一致，前后文件系统检查均退出 0。
[冻结输入、采样与复核方法](../plans/team-validation-roadmap.md#unixbench-p3-wakeup-work)

<a id="unixbench-cache-full"></a>

**只读缓存候选的 UnixBench 完整轮。** 源码归档 `ccc6115a…`。下表为双架构并行时每组连续
27 条原调用的实测。第 17–19 条使用原 ELF、原参数和准备好的脚本、数据。客体每 100 毫秒
抽样可能错过已删除的临时文件，“同轮核实”列另以同一启动的写入、删除及后代退出记录核对每个 worker。

| 组合 | 客体抽样核实 | 同轮核实 | 第 17、18、19 条原 COUNT | 首批 16 个 worker 结束（秒） |
| --- | ---: | ---: | --- | ---: |
| RV musl | 25/27 | 26/27 | 11、1、0 | 20.254 |
| RV glibc | 25/27 | 26/27 | 14、1、0 | 23.905 |
| LA musl | 25/27 | 27/27 | 10、1、1 | 19.671 |
| LA glibc | 24/27 | 26/27 | 14、1、0 | 21.786 |

108 条原调用均退出 0、无超时。并行轮有三个第 19 条在原 20 秒内未完成首批，合计通过
105/108。12 个 shell 场景的 197 个 worker 均有七次 BusyBox 调用、四份文件的内容和删除记录。
四组合的 36 条 `fstime` 共完成 72 个阶段，退出后逐字节读回 172,032,000 字节。
另在未准备资源的官方盘目录直跑三条 shell 命令，四组合均为脚本模式 0644、缺少 `sort.src`，
12 次 `looper` 均退出 2。两类运行的日志及判定分别保留。

同一客体中，RV 1119.246 秒、LA 1123.064 秒自然关机。官方盘覆盖层写入均为 0 字节。
两架构 p3 启动前和关机后均有 30711 个空闲块、32757 个空闲 inode，根目录内容一致，
四次 `e2fsck -fn` 均退出 0。证据在 `logs/run/unixbench-wakeup-oRAWMMfd/` 的
`full/same-run.json`、`full/validated.json`、`full/fstime-workloads.json` 和 `full-disks/results.json`。
[构建与复验命令](../plans/team-validation-roadmap.md#unixbench-p3-wakeup-work)

**相同底盘的串行对照（11 月 27–28 日）。** 同一内核、辅助盘、原监督器和只读插件逐架构冷启动，
RV 用时 1107.479 秒、LA 用时 1097.708 秒，均自然关机。四组合各核实 26/27，
整轮 104/108。第 19 条的 16 路首批分别在 20.275、21.738、20.253、20.359 秒结束，
原 COUNT 均为 0。原计时窗口结束时分别有 15、5、12、12 个 worker 已退出。12 个 shell
场景合计核实了 190 个 worker、760 份文件。36 个文件负载和 72 个阶段均通过，两架构的
p3 和只读盘覆盖层检查通过。详见同批 `full-serial/same-run.json`、`full-serial/validated.json`
与 `full-serial-disks/results.json`。

**客体外逐文件核验（11 月 28 日）。** 两架构仍串行。仅将第 17–19 条计时期间的客体内
目录扫描和持有文件描述符的抽样移到客体外。原程序、参数、闹钟、工作目录、数据和释盘检查
均沿用上一轮。相同的只读插件对每个 worker 按偏移重建四份输出，核对写入和删除的返回值及
进程归属。该轮客体继续检查目录残留，宿主将原输出、退出、回收及重建的内容逐项对账。

| 组合 | 同轮通过 | 第 17、18、19 条原 COUNT | 首批 16 个 worker 结束（秒） | 原闹钟触发时已退出的 worker |
| --- | ---: | --- | ---: | ---: |
| RV musl | 26/27 | 16、2、0 | 20.334 | 12 |
| RV glibc | 26/27 | 12、1、0 | 24.151 | 1 |
| LA musl | 26/27 | 14、1、0 | 23.230 | 0 |
| LA glibc | 26/27 | 11、1、0 | 25.372 | 0 |

四组均只剩第 19 条没有正计数。193 个 worker 的 1351 次 BusyBox 调用均正常退出，772 份
文件均核对了内容及删除。四组耗时最长的 worker 阶段中位数都在第一条 sort 退出到
`od | sort -n` 结束之间，依次为 9.608、9.479、11.293、8.634 秒；这个区间包含调度和 I/O 等待。
36 条文件负载、72 个阶段及 172,032,000 字节回读通过。RV、LA 分别在 1114.451、1113.733 秒
自然关机，官方覆盖层写入为 0，p3 空间和目录恢复，前后 `e2fsck -fn` 均退出 0。
同批证据为 `full-passive/same-run.json`、`full-passive/validated.json`、`full-passive-disks/results.json`
及按原闹钟对齐各轮的 `full-shell-timing.json`。

随后在相同镜像和容器内，以最初两次专项的同一内核、辅助底盘、QEMU 参数重跑第 19 条，
关闭宿主插件。RV musl、RV glibc、LA musl、LA glibc 的 COUNT 依次为 1、0、0、0。
四组均退出 0、回收后代且无目录残留。此前专项两次取得四个正计数，本次只重复了其中一个。
原始串口与底盘核对在 `cache-post-full/`，四个原 COUNT 在 `cache-post-full-results.json`。

**关闭宿主插件的完整轮。** 使用 `full-serial` 的同一内核、辅助盘和原监督器，QEMU 命令去掉
`-plugin`，先 RV 后 LA 各执行 54 条。两台客体分别用 1131.973、1095.853 秒自然关机。
四组合在第 19 条都报告 `COUNT|0|1|lps`，原监督器逐组完整观察到 16 个收尾 worker 的文件，
均无错误或残留。第 17 条的原 COUNT 依次为 14、10、13、11，其中前三组分别有 4、2、1 个
worker 的文件只抽样到一部分。第 18 条四组均为 1，文件抽样完整。按原监督器独立判定，
四组分别通过 25、25、25、26 条，合计 **101/108**。该轮的七项差额为四个真实零计数及三个
文件取证不全。36 条 `fstime`、72 个阶段、172,032,000 字节回读、官方盘零写入及 p3 恢复均通过。
`full-standard-results.json`、`full-standard/*-qemu/guest.log` 和 `full-standard-disks/results.json`
保留本轮独立结果。


**只读缓存内存与错误回归。** 两架构分别在 64 MiB 和 1 GiB、4 CPU 的客体中，
让两个子进程同时重读各自 libc 的原盘 BusyBox 两遍。四次冷启动均逐文件核对长度及 FNV-1a，
两个子进程均由父进程回收。`sysinfo.bufferram` 的单位为 4 KiB，64 MiB 时两架构各占 64 页，
1 GiB 时 RV 占 774 页、LA 占 1024 页，两者上限均为 1024 页。另在 128 MiB、1 CPU
的双架构上各运行三个独立故障内核。短完成、错误描述符 ID、错误状态均保留首读失败与设备下线，
校验缓冲区未变，随后打开原盘文件返回 EIO。六个客体均只分配一个缓存页。
10 次启动的 QEMU 全部退出 0，辅助底盘散列前后一致。逐轮命令、串口和观测值在同批
`cache-memory/*-qemu/` 与 `cache-memory/results.json`。

<a id="unixbench-p3-cache-20261128"></a>

**辅助盘块缓存专项（2026-11-28）。** 同一冻结源码和原第 19 条参数下，比较 lwext4 原 8 项
与私有 64 项块缓存。下表的耗时和请求均在各版独立的只读插件轮中取自首个完整 16 路组，
请求按 p3 分区范围和组内进程核对。无探针原计数另列两次。

| 组合 | 无探针 COUNT，8 项 → 64 项 | 首组用时，8 项 → 64 项（秒） | p3 读请求，8 项 → 64 项 | p3 写请求，8 项 → 64 项 |
| --- | --- | ---: | ---: | ---: |
| RV musl | 1、1 → 1、1 | 17.416 → 17.561 | 4663 → 4411 | 5368 → 5362 |
| RV glibc | 1、1 → 1、1 | 18.467 → 18.298 | 1019 → 754 | 1650 → 1648 |
| LA musl | 1、1 → 1、1 | 18.746 → 17.022 | 4634 → 4395 | 5364 → 5350 |
| LA glibc | 1、0 → 0、0 | 20.720 → 20.820 | 1006 → 754 | 1648 → 1652 |

两版插件轮的四组 COUNT 分别均为 1、1、1、0。两版共逐文件核对了 224 个 worker 的
1568 个原 BusyBox 调用及 896 份输出和删除。两张源盘散列一致，四台客体均自然关机，
关机前后 p3 的空闲块与 inode 分别为 30711、32757，八次 `e2fsck -fn` 退出 0。
扩大缓存减少了部分读请求，写请求接近原值，LA glibc 仍超出原 20 秒窗口。保留原 8 项配置。

与 p3 的 inode 表实址对账后，原 8 项缓存的 musl 首组在 RV、LA 各完成 1072 次
`sort -n` 文件写入，其中各有 560 次不超过 512 字节。每组实际输出 544208 字节，
分别触发 3568、3573 次 p3 写请求，其中 1104 次落入 inode 表。两组 glibc 的输出字节数相同，
各为 144 次文件写入，分别触发 674、672 次 p3 写请求。逐条成功写入和设备请求在
`logs/run/unixbench-p3-cache-7iBDI2jb/` 下的 `base-observed/`、`cache64-observed/`、
`summary.json` 及 `applets.json`。

**直接读取 inode 长度。** 在原 8 项配置上应用私有补丁，读取当前 inode 的文件长度，
省去长度刷新时用于触发底层读取的一字节探测。四组的首批 p3 读请求减少 37%–40%，
写请求维持在原水平。四组原计数在无探针轮和只读插件轮均为 1、0、1、0。

| 组合 | 首组用时，原版 → inode 查询（秒） | p3 读请求，原版 → inode 查询 |
| --- | ---: | ---: |
| RV musl | 17.416 → 17.390 | 4663 → 2947 |
| RV glibc | 18.467 → 21.016 | 1019 → 634 |
| LA musl | 18.746 → 15.704 | 4634 → 2930 |
| LA glibc | 20.720 → 21.321 | 1006 → 608 |

96 个 worker 的 672 条 BusyBox 调用、384 份文件及删除均在插件轮核实，两台客体自然关机，
p3 空间回收和前后四次 `e2fsck -fn` 均通过。两组 glibc 均超出 20 秒窗口，候选留为私有对照。
两次改动均验证了读请求下降，当前数据确认 `sort -n` 的小写入仍触发重复数据和 inode 表写入。
本次计数来自原第 19 条的独立启动。[四组合整轮历史结果](#unixbench-cache-full)
[构建与复现](../plans/team-validation-roadmap.md#unixbench-p3-cache-20261128)

<a id="unixbench-p3-write-path-20261128"></a>

**第 19 条的 `sort -n` 持锁写入（2026-11-28）。** 每组记录原 20 秒窗口内，`sort -n`
等待 p3 挂载锁的累计进程秒、拿到锁后发出的实际请求，以及持锁任务在四种状态的时间。
设备请求用 LBA 分类，数据区可能包含 extent 元数据。若下一轮 worker 已启动，仍在窗口内的请求一并计入。

| 组合 | COUNT 裸轮 / 采样 | 等挂载锁（进程秒） | 数据区 / 固定卷元数据 / inode 表写请求 | 持锁 CPU / 就绪 / 设备睡眠（秒） | 其中 inode 表写请求持锁（秒） |
| --- | ---: | ---: | ---: | ---: | ---: |
| RV musl | 1 / 1 | 4.400 | 2128 / 288 / 1072 | 1.463 / 0.878 / 1.098 | 0.491 |
| RV glibc | 1 / 1 | 0.000 | 160 / 288 / 144 | 0.173 / 0.632 / 0.316 | 0.151 |
| LA musl | 1 / 1 | 5.527 | 2128 / 288 / 1072 | 0.832 / 1.236 / 0.917 | 0.331 |
| LA glibc | 1 / 1 | 0.374 | 160 / 288 / 144 | 0.106 / 0.437 / 0.187 | 0.101 |

四组的其他持锁睡眠为 0。离线复核两架构采样盘前后均有 30711 个空闲块、32757 个空闲 inode，
四次 `e2fsck -fn` 均退出 0。四次冷启动均自然关机，官方和辅助底图散列一致，原监督器报告
全部后代闭合、文件残留 0。本轮单项测到的正计数保存在
`logs/run/unixbench-write-path-FPi2e8lx/` 的 `bare/`、`profile/` 和 `write-summary.json`，
整轮验收仍沿用串行 104/108。[构建与复现](../plans/team-validation-roadmap.md#unixbench-p3-write-path-20261128)

<a id="unixbench-p3-completion-dispatch"></a>

**辅助盘完成后优先派发（2026-11-28）。** 同一归档 `ccc6115a…`、相同盘面和原 20 秒
窗口，候选补丁 `1d47c8d5…` 仅在单核生效。下表的等待从文件挂载锁持有者已变为可运行起，
到重新被调度结束。尾部值为各自单次最大值。取样范围随实际工作进度变化。

| 组合 | 裸轮 COUNT 基线 → 候选 | 计时轮 COUNT 基线 → 候选 | 等待均值（毫秒） | 等待最大值（毫秒） |
| --- | ---: | ---: | ---: | ---: |
| RV musl | 0 → 0 | 0 → 0 | 0.706 → 0.455 | 117.320 → 95.286 |
| RV glibc | 0 → 0 | 0 → 0 | 4.245 → 1.563 | 134.910 → 96.916 |
| LA musl | 1 → 0 | 0 → 1 | 0.806 → 0.483 | 251.050 → 99.218 |
| LA glibc | 0 → 0 | 0 → 0 | 3.494 → 2.041 | 193.740 → 100.057 |

同一轮中候选最多有一个其他任务在就绪持锁者前获派发，基线上限为 27–30 次，仍观察到普通任务
先行派发。八次冷启动中的原调用均正常退出且无超时，全部后代闭合、残留为 0、客体自然关机。
原盘及辅助底图散列一致。四次计时轮的 p3 覆盖层离线核对通过，运行前后空闲块和 inode 相同。
证据在 `logs/run/unixbench-p3-dispatch-ns2KLDiT/dispatch-summary.json` 及相邻四个运行目录。
[命令与候选范围](../plans/team-validation-roadmap.md#unixbench-p3-completion-dispatch)

<a id="unixbench-p3-early-reschedule"></a>

**辅助盘完成后提早调度（2026-11-28）。** 在优先派发补丁之上用 `ce68eb1e…` 增加受限的
IRQ 返回及系统调用返回检查。四组合裸轮、计时轮各执行一次原第 19 条，均得到
`COUNT|0|1|lps`。下表的基线为同批只调整派发顺序的计时轮。

| 组合 | 就绪至运行均值，派发顺序 → 提早调度（毫秒） | 最长样本（毫秒） |
| --- | ---: | ---: |
| RV musl | 0.455 → 0.379 | 95.286 → 46.795 |
| RV glibc | 1.563 → 1.148 | 96.916 → 74.223 |
| LA musl | 0.483 → 0.436 | 99.218 → 147.023 |
| LA glibc | 2.041 → 1.495 | 100.057 → 244.603 |

原进程均退出 0，后代及文件闭合，四次冷启动自然关机。官方和辅助底图散列一致，
两张计时轮 p3 覆盖层离线检查及空间回收通过。实际命令、串口、候选补丁和复核汇总在
`logs/run/unixbench-p3-dispatch-ns2KLDiT/` 的 `reschedule/`、`reschedule-measured/`
和 `dispatch-summary.json`。整轮验收仍为 104/108。
[候选与复现](../plans/team-validation-roadmap.md#unixbench-p3-completion-dispatch)

<a id="cyclictest-p1-20261128"></a>

**cyclictest 无压力单线程原调用（2026-11-28）。** 原盘中四份脚本均使用
`./cyclictest -a -i 1000 -t1 -p99 -D 1s -q`。冻结源码 `ccc6115a…` 的原 8 项内核在
QEMU 9.2.1、单核、1 GiB 上分别冷启动。RV musl、RV glibc、LA musl、LA glibc
的直接等待值均为 256，对应退出 1，用时分别为 181、177、191、174 毫秒。
各组先打印 `sched_getaffinity: Function not implemented`，随后打印
`unable to get scheduler parameters`。四组无超时，后代已回收，两台客体自然关机。
没有进入延迟统计。多线程和 hackbench 压力场景尚未运行。
另以相同内核和盘面作只读 syscall 跟踪。四组最早的 ENOSYS 均为 `get_mempolicy`（236），
之后的 `sched_getaffinity`（123）也返回 ENOSYS。RV 两组及 LA glibc 随后都调用了
`sched_getscheduler`（120）和 `sched_getparam`（121），均返回 ENOSYS 后退出。
LA musl 报告相同的调度参数错误，轨迹止于这两个调用之前。四组合的原调用失败范围以这份实际返回为准。
原脚本及 ELF 散列、启动命令、串口和退出在 `logs/run/unixbench-p3-cache-7iBDI2jb/` 下的
`cyclictest-inputs.json`、`cyclictest-p1/` 与 `cyclictrace/unsupported.json`。
[复现步骤](../plans/team-validation-roadmap.md#cyclictest-stage-3)

<a id="cyclictest-sched-query-20261128"></a>

**cyclictest 调度查询候选（2026-11-28）。** 冻结源码 `ccc6115a…` 上的私有补丁
`75de6191…` 导出当前的 `SCHED_OTHER`、优先级 0 和已上线 CPU 掩码。双架构分别在单核与四核通过
查询专项，掩码分别为 `0x1` 和 `0xf`。覆盖当前任务、显式 TID、运行中的子任务、回收后的 TID、
越界 TID、短或未对齐长度及非法用户指针。四台客体自然关机，盘散列一致。

| 组合 | 单核原调用 wait / 耗时（毫秒） | 只读 syscall 跟踪观察到的首个致命阻塞 |
| --- | ---: | --- |
| RV musl | 256 / 142 | 三项查询成功，`sched_setscheduler`（119）返回 ENOSYS |
| RV glibc | 256 / 176 | 同上 |
| LA musl | 256 / 130 | `sched_getaffinity` 成功。盘内 libc 的 `sched_getparam`、`sched_getscheduler` 直接返回 ENOSYS |
| LA glibc | 256 / 284 | 三项查询成功，`sched_setscheduler`（119）返回 ENOSYS |

四组 `get_mempolicy` 仍返回 ENOSYS，原程序继续执行到表中的阻塞。LA musl 的动态导入和
库实现由官方 ELF 与 `/musl/lib/libc.so` 的符号和反汇编交叉核对，两处实现均无 syscall 指令。
原调用四组均无超时，进程已回收，无延迟统计。证据在
`logs/run/unixbench-write-path-FPi2e8lx/` 的 `sched-queries/`、`sched-trace/` 和 `la-musl-*`。
[构建与复现](../plans/team-validation-roadmap.md#cyclictest-stage-3)

<a id="cyclictest-la-musl-reference"></a>

**LA musl 官方 ELF 的 Linux 用户态参考（2026-11-28）。** 使用同 SHA-256 的 `cyclictest` 和
`/musl/lib/libc.so`，在宿主以 QEMU 用户态 8.2.2 运行原
`./cyclictest -a -i 1000 -t1 -p99 -D 1s -q`。四次 `sched_getaffinity` 均成功，随后
用户态输出 `unable to get scheduler parameters` 并退出 1。参考轨迹与盘内反汇编一致。
实际命令、解释器及 ELF 散列、原始 trace 和退出在
`logs/run/unixbench-p3-dispatch-ns2KLDiT/la-reference/`。WHU-OS 的目标环境结果沿用
QEMU 系统模拟器 9.2.1 的[调度查询专项](#cyclictest-sched-query-20261128)。

<a id="cyclictest-clock-deadline"></a>

**cyclictest 前置时钟专项（2026-11-28）。** 同一 `ccc6115a…` 冻结输入的私有候选
`597da4cb…` 用最早的睡眠期限触发硬件定时器。探针按客体单调时钟记录 64 个连续的绝对
1 毫秒期限，另测 64 次相对 1 毫秒等待，下表时间为返回时超出期限的量。

| 架构与配置 | 绝对超期最小 / 平均 / 最大（毫秒） | 相对平均超期（毫秒） |
| --- | ---: | ---: |
| RV 单核基线 | 34.425 / 63.503 / 92.723 | 98.140 |
| RV 单核候选 | 0.207 / 0.295 / 0.513 | 0.355 |
| RV 四核候选 | 0.179 / 0.259 / 0.405 | 0.313 |
| LA 单核基线 | 38.452 / 68.480 / 98.565 | 97.540 |
| LA 单核候选 | 0.141 / 0.209 / 0.493 | 0.257 |
| LA 四核候选 | 0.153 / 0.227 / 0.494 | 0.239 |

六轮的 `linux_clocktest` 均退出 0，覆盖非法指针/参数、绝对期限、信号中断、剩余时间和长等待。
双架构在线掩码、快照前后散列、子任务回收和客体关机均已核对。结果归属于独立时钟探针，
原 cyclictest 的实时策略、亲和性设置和压力下延迟仍待验收。
[环境与实际命令](../plans/team-validation-roadmap.md#cyclictest-stage-3)

<a id="cyclictest-p8-pressure"></a>

**cyclictest 无压力八线程与原 hackbench（2026-11-28）。** 使用 `ccc6115a…` 及调度查询候选
独立执行四组原 `-t8` 无压力命令和四组 `./hackbench -l 100000000`。八个原进程均退出 1，
直接 wait 值为 256，无超时。双架构关机、后代回收、官方盘和辅助底图散列均通过复核。

| 组合 | 八线程原调用，耗时与诊断 | hackbench，耗时与诊断 |
| --- | --- | --- |
| RV musl | 146 毫秒，无法设置调度策略 | 187 毫秒，`Creating fdpair` 报 ENOSYS |
| RV glibc | 371 毫秒，无法设置调度策略 | 169 毫秒，同上 |
| LA musl | 121 毫秒，无法读取调度参数 | 110 毫秒，同上 |
| LA glibc | 278 毫秒，无法设置调度策略 | 339 毫秒，同上 |

四份 hackbench 均报告默认进程模式和 400 个目标任务。两架构独立调用
`socketpair(AF_UNIX, SOCK_STREAM)` 都得到 `-38`。原压力进程在创建端点时退出，压力下
的 1/8 线程原调用待验收。实际任务规模和原脚本的 SIGINT 回收需在端点可用后核对。
完整证据在 `logs/run/unixbench-p3-dispatch-ns2KLDiT/cyclic-p8-pressure/`。
[复现步骤](../plans/team-validation-roadmap.md#cyclictest-stage-3)

<a id="unixbench-aligned-copy-20261128"></a>

**UnixBench 第 19 条对齐复制对照（2026-11-28）。** 同一 `ccc6115a…` 输入、双架构单核、1 GiB，
顺序运行两种内核。四组合仍使用原启动参数 `./looper 20 ./multi.sh 16`。

| 内核 / 运行 | RV musl | RV glibc | LA musl | LA glibc |
| --- | ---: | ---: | ---: | ---: |
| 原内核 | 1 | 1 | 1 | 1 |
| 对齐复制 | 1 | 1 | 1 | 1 |
| 对齐复制复跑 | 1 | 1 | 1 | 2 |

六个客体均自然关机，四组合原父进程退出 0 并回收。候选复跑的两个 p3 覆盖层各在离线
`e2fsck -fn` 检查前后保持 30711 个空闲块和 32757 个空闲 inode。串口原 `COUNT`、
等待和清理见 `logs/run/roadmap-closeout-AXaVnyiy/` 的 `base/`、`string/`、`string-repeat/`。
这批运行只含第 19 条，其计数对应各自冷启动。
[构建与命令](../plans/team-validation-roadmap.md#unixbench-align-trials)

<a id="unixbench-align-full-20261128"></a>

**对齐复制完整轮（2026-11-28）。** `ccc6115a…` 加 `062753a5…` 补丁，用 QEMU 9.2.1 在
各架构单核、1 GiB 的隔离客体上串行验证。两个官方盘只读，p3 使用独立覆盖层。
宿主只读观察核对 346 个 shell worker、2422 个原 BusyBox 调用与 1384 份文件的字节和删除。
原第 19 条在 RV musl、RV glibc、LA musl、LA glibc 的首个完整组耗时分别为
13.999、13.063、15.565、14.200 秒。原 `COUNT` 四组均为 1。

36/36 条 `fstime` 原调用共同完成 72 个测量阶段，监督器在退出后累计回读并核验 172032000 字节。
两架构的 p3 均恢复 30711 个空闲块、32757 个空闲 inode，前后四次 `e2fsck -fn` 退出 0。
两个客体自然关机，原盘与辅助底图散列一致。客体驱动将三个 shell 场景留给宿主逐文件审计，
两个驱动各独立判定 48 个数值负载。宿主补齐两架构各六个 shell 工作量，合计 108/108。
证据位于 `logs/run/roadmap-closeout-AXaVnyiy/full-passive/` 的 `same-run.json`、`validated.json`、
`fstime-workloads.json` 和两个架构的 `p3.json`。
[运行命令及构建](../plans/team-validation-roadmap.md#unixbench-align-full)

<a id="unixbench-integrated-shell-20261128"></a>

**组合内核的第 19 条复验（2026-11-28）。** 复用 `cff999ee…` 组合源码构建的两套 ABI 专项内核，
用相同 QEMU 9.2.1、单核、1 GiB、独立覆盖层串行冷启动。四组原 `./looper 20 ./multi.sh 16`
各取得 `COUNT|1|1|lps`，均退出 0、完成后代与临时路径回收。RV 用时 96.706 秒、LA 93.311 秒，
两台均自然关机。四次 `e2fsck -fn` 退出 0，p3 空闲块 30711、空闲 inode 32757 保持。
实际命令、构建与盘面证据见 `logs/run/roadmap-closeout-AXaVnyiy/integrated-shell/`，
`verified.json` 汇总四组计时，27 条原调用的完整判定沿用上方独立整轮。

<a id="cyclictest-fifo-socketpair-20261128"></a>

**单核 FIFO 与原压力场景（2026-11-28）。** 独立监督器先执行原无压力 1/8 线程，随后启动原
`./hackbench -l 100000000`。观察到 400 个活跃 worker 后再按 1/8 线程顺序执行压力轮。
下表每格保留原退出和实际统计，完整 min/avg/max 与工作进程采样见 `stage3-verified.json`。

| 组合 | 无压力 P1 | 无压力 P8 | 有压力 P1 / P8 | hackbench |
| --- | --- | --- | --- | --- |
| RV musl | 退出 0，真实采样 | 退出 0，7 线程零采样 | P1 有采样，P8 监督超时 | 400 worker，收到 SIGINT，`Time: 99.862`，回收 |
| RV glibc | 退出 0，真实采样 | 退出 0，7 线程零采样 | P1 有采样，P8 监督超时 | 400 worker，收到 SIGINT，`Time: 112.128`，回收 |
| LA musl | 退出 1，调度参数查询 | 同左 | 两次原调用退出 1，同一阻塞 | 400 worker，收到 SIGINT，`Time: 33.299`，回收 |
| LA glibc | 退出 0，真实采样 | 退出 0，7 线程零采样 | 压力前置失败 | 创建 worker 返回内存不足，原父进程退出 1，监督器收尾未完成 |

三个组合的两种压力轮中，各从 25 个共同 PID 的样本汇总观察到 CPU 时间增加。
两架构 FIFO 与 socketpair 特性探针均通过。
LA musl 官方运行时的调度参数查询沿用同 ELF、同解释器的 Linux 参考结论。
主机要继续核对多线程派发及 LA glibc 内存，判定沿用原计时、压力与实际清理。
[实现与命令](../plans/team-validation-roadmap.md#cyclictest-stage-3) · [LA musl 参考](#cyclictest-la-musl-reference)

<a id="cyclictest-pid-cleanup-20261128"></a>

**原一秒启动间隔的逐 PID 回收轮（2026-11-28）。** 私有单核候选叠加 FIFO 任务索引、期限直接唤醒及按需栈。
用原 `cyclictest` 参数分别执行无压力及 `hackbench` 启动期间的 P1/P8。按每线程原统计和等待记录判定如下。

| 组合 | 无压力 P1/P8 | 启动期 P1/P8 | 一秒时 worker 数 | SIGINT 后补充信号次数 |
| --- | --- | --- | ---: | ---: |
| RV musl | 均退出 0，1/8 个线程各有样本 | 均退出 0，1/8 个线程各有样本 | 124 | 1 |
| RV glibc | 同上 | 同上 | 23 | 15 |
| LA musl | 原 libc 调度参数查询退出 1 | 同一处退出 1 | 125 | 17 |
| LA glibc | 均退出 0，1/8 个线程各有样本 | 均退出 0，1/8 个线程各有样本 | 29 | 8 |

四组原 hackbench 父进程均收到 SIGINT 并由监督器等待，原输出均未到达 `Time:`。
观察期间 worker 仍在启动，抽样的共同 PID CPU tick 增量为 0。该轮确认原启动顺序、实际任务规模和早停回收。
四组在原 SIGINT 后均留有 worker，监督器仅对启动前清单之外的已观察正 PID 发送补充信号。
有采样的原 cyclictest 仍报告 `/dev/cpu_dma_latency` 缺失和高分辨率定时器警告。
`clock_getres(CLOCK_MONOTONIC)` 专项在 RV 和 LA 分别取得 100 ns、10 ns。
两架构挂载的 p3 空闲块 30711、空闲 inode 32757 及目录条目前后相同，成功同步和卸载。
两台 QEMU 分别在 97.490 秒、82.050 秒自然关机，原盘和辅助底图散列一致。
逐线程 min/avg/max、原退出、释放记录和源码补丁见 `logs/run/roadmap-closeout-AXaVnyiy/` 中的
`stage3-pid-recovery/`、`stage3-pid-recovery-builds/`、`stage3-pid-recovery-verified.json`。
[构建、原命令与清理](../plans/team-validation-roadmap.md#cyclictest-stage-3) · [LA musl 参考](#cyclictest-la-musl-reference)

<a id="cyclictest-ready-pressure-20261128"></a>

**独立 400-worker 满员压力轮（2026-11-28）。** 沿用逐 PID 回收轮的内核与原盘，等待任务就绪后再运行
原参数的 P1/P8。首次运行中，LA musl 的 hackbench 达到 400 个 worker，25 个共同 PID 在两个区间的
累计 CPU tick 分别增加 30 和 110。两次原 cyclictest 均在 libc 调度查询退出 1。hackbench 收到 SIGINT 后
输出 `Time: 55.234`，原父进程退出 0，全部 worker 回收。RV musl 和 LA glibc 启动了 P1，监督器未等到
完整退出记录便退出 125，p3 的最终核验缺失。该轮保留为 `stage3-ready-pid-recovery/`。

恢复等待复验在 RV 两组均观察到 400 个 worker 和共同 PID 的 CPU tick 增量。
原 P1/P8 均超过监督器的 20 秒观察窗，P1 发送 SIGKILL 后回收，P8 在解除压力后才完成等待，四次均为原始
wait 状态 9。hackbench 两组通过 SIGINT 退出 0，分别输出 `Time: 169.247` 与 `Time: 210.750`，
四次计时进程及两组压力进程均关闭。两次 P8 各留下一个 `/dev/shm/cyclictest<PID>` 条目，
p3 空闲 inode 从 32757 降为 32755，驱动退出 1。客体随后关机，官方盘及辅助底图散列一致。
原串口、输入和重放在证据根的 `stage3-ready-rv-drain/` 及 `stage3-ready-rv-drain-verified.json`。

LA glibc 的单独复验同样达到 400 个 worker。P1 超出 20 秒观察窗，解除压力后取得原始 wait 状态 9。
P1 在压力下仍未关闭，监督器结束本轮压力以回收任务，P8 留为未运行。原 hackbench 收到 SIGINT，输出
`Time: 84.117` 后退出 0，worker 全部回收。p3 留有一个 `/dev/shm/cyclictest406` 条目，空闲 inode
降为 32756。驱动退出 1 后关机。记录见 `stage3-ready-la-drain/` 及对应的 `-verified.json`。

<a id="cyclictest-shm-startup-20261128"></a>

**LA glibc 满员启动链路取证（2026-11-28）。** 在同一专项内核及独立写盘快照上，用只读 QEMU 9.2.1
插件记录原 P1/P8 的系统调用边界。两次均成功完成调度查询和策略设置，随后在创建计时线程之前准备
`/dev/shm/cyclictest<PID>`。对应的 `openat` 从进入到返回分别经过 13.301 秒和 14.647 秒，包含睡眠和
再次被调度的时间。原程序在 20 秒观察窗内未获得计时结果，SIGKILL 后各留下一个共享文件。
hackbench 通过原 SIGINT 回收 400 个 worker，输出 `Time: 107.875`。p3 空闲 inode 为 32755，驱动退出 1。

RV 的私有对照将调度时间片单独设为 2 毫秒，保留原 100 毫秒记账 tick。musl 无压力 P1/P8 退出 0，
满员 P1/P8 均超时。Docker 服务中断，RV 该轮缺少最终关机和 p3 验收记录。
LA glibc 对照继续在 QEMU 9.2.1 单核、1 GiB 客体上运行。各轮都用原 ELF、只读官方盘、独立写盘快照和原 20 秒观察窗。

| 对照 | 原 `cyclictest` P1/P8 | 原 hackbench 与资源 | 关机 |
| --- | --- | --- | --- |
| 2 毫秒调度时间片，p3 ext4 | 无压力均退出 0，耗时 1310/1319 ms。满员均超时，原始 wait 状态均为 9 | SIGINT 回收 400 个 worker，`Time: 247.126`。p3 余 30710 块、32756 inode，留有 `cyclictest417` | 驱动退出 1，QEMU 退出 0，253.745 秒 |
| 100 毫秒原 tick，原生卷 `/dev/shm` | 本轮执行满员 P1/P8，均超时，原始 wait 状态均为 9 | SIGINT 回收 400 个 worker，`Time: 74.974`。原生卷由 1887 块、183 inode 变为 1886 块、180 inode，两个共享文件导致目录删除返回 ENOTEMPTY | 驱动退出 1，QEMU 退出 0，85.050 秒 |
| 100 毫秒原 tick，p3 VirtIO 完成定向唤醒 | 无压力 P1/P8 均有原统计且退出 0，耗时 1307/1220 ms。满员 P1 取得 1000 个样本且退出 0，P8 仍超时，原始 wait 状态 9 | SIGINT 回收 400 个 worker，`Time: 63.916`。p3 仍为 30711 块、32757 inode，目录恢复，成功同步和卸载 | 驱动退出 0，QEMU 退出 0，70.155 秒 |

同一产物的只读跟踪复验得到相同的 P1/P8 判定。P8 的共享文件 `openat` 用时约 15 毫秒，
`ftruncate` 用时约 1.907 秒，`unlinkat` 成功。超时前只返回七次成功的 `clone`，
其中六次从进入到返回历时 1.81 至 2.09 秒，期间包括可能的让出和重新调度时间。
复验同样完成任务回收、p3 恢复和自然关机，QEMU 耗时 55.774 秒。表中 `Time:` 为原压力程序通过 SIGINT 结束时打印的耗时。
官方盘和辅助底图的 SHA-256 前后相同。原始跟踪、配置、退出状态和盘面证据在
`logs/run/rt-closeout-20261128/` 的 `rt-20261128-trace/`、`rt-20261128-slice/`、
`rt-20261128-slice-la/`、`rt-20261128-native-shm/`、`rt-20261128-disk-wake/`、`rt-20261128-disk-trace/`。

**LA glibc 线程创建对照。** 在同一块 I/O 定向唤醒候选上只移除 `kclone` 发布线程后的主动让出。
无压力 P1/P8 分别耗时 1308/1320 毫秒，均退出 0。满员 P1 取得 999 个样本，
满员 P8 的八个线程各有 208 至 996 个样本，均为优先级 99，两次原程序皆退出 0。
两次观察前后均有 400 个 worker，25 个共同 PID 的 CPU tick 分别增加 50、80。
hackbench 经 SIGINT 等待退出 0，输出 `Time: 37.686`，未使用补充信号。
p3 空闲块、inode 和目录恢复，完成同步和卸载。驱动和 QEMU 均退出 0，43.554 秒自然关机。
源码差分、原输出、双盘散列和逐线程验证见 `rt-20261128-clone-dispatch/` 和对应的 `-verified.json`。

**双架构同源码复核。** 仍用官方 ELF 和 20 秒观察窗，客体内按 musl、glibc 顺序执行。

| 组合 | 无压力 P1/P8 | 400-worker 满员 P1 | 400-worker 满员 P8 |
| --- | --- | --- | --- |
| RV musl | 均退出 0，各线程有采样 | 999 样本，退出 0 | 只输出两条完整统计，随后 SIGKILL，原始 wait 状态 9 |
| RV glibc | 均退出 0，各线程有采样 | 1000 样本，退出 0 | 超过观察窗，wait 最终为 0。八条统计中一个线程零采样 |
| LA musl | 原 libc 调度参数查询退出 1 | 同一处退出 1 | 同一处退出 1 |
| LA glibc | 均退出 0，各线程有采样 | 999 样本，退出 0 | 八个线程各取得 196 至 998 个样本，退出 0 |

四组均观察到满员和共同 PID 的 CPU tick 增长，原 hackbench 收到 SIGINT 后退出 0，全部 worker 回收。
两架构 p3 均恢复至 30711 个空闲块、32757 个空闲 inode，根目录一致，完成同步和卸载。
驱动和 QEMU 均退出 0，RV、LA 分别在 246.024 秒、87.214 秒自然关机。
原程序保留 `/dev/cpu_dma_latency` 缺失和 `mlock` 未实现的提示。
源码、构建及 QEMU 命令、盘散列、原串口和逐场判定见 `rt-20261128-clone-confirm/` 和对应的 `-verified.json`。

**RV 短时间片补充对照。** 同一候选和客体监督器，独立将调度时间片设为 2 毫秒，保留记账 tick。
两组无压力 P1/P8 均取得完整采样并退出 0。musl 满员 P1/P8 和 glibc 满员 P1 均超出 20 秒观察窗，
原始 wait 状态均为 9。musl 的原 SIGINT 回收 400 个 worker，`Time: 406.608`。
宿主在 600.149 秒结束 QEMU，glibc P8 尚未运行，glibc worker 的最终回收和 p3 恢复未取得。
官方盘和辅助底图的散列前后一致。原串口、输入、退出和散列见 `rt-20261128-clone-slice-rv/`。
[对照命令与范围](../plans/team-validation-roadmap.md#cyclictest-stage-3)

<a id="cyclictest-rv-return-20261129"></a>

**RV 满员原调用的只读跟踪（2026-11-29）。** 复用 11 月 28 日的单核候选内核、监督器和同一辅助底图，
在 QEMU 9.2.1 启用只读 syscall 插件。两组无压力 P1/P8 和满员 P1 有完整采样且退出 0，
两组满员 P8 超时并以原始 wait 状态 9 回收。八次 `clone` 在两个主线程上均返回成功，
单次从系统调用进入到返回约 1–2 毫秒。下列耗时是含睡眠、再次派发和跟踪开销的墙钟时间。

| 满员 P8 | 线程创建 | 退出前的观测 |
| --- | --- | --- |
| RV musl | 从主线程首个可见调用计，第八次 `clone` 在 15.46 秒返回 | 最后一条完整的 `nanosleep` 用时 3.450 秒。原统计尚未出现 |
| RV glibc | 从主线程首个可见调用计，第八次 `clone` 在 7.27 秒返回 | 连续两次 `clock_nanosleep` 用时 2.017、3.883 秒。随后串口 `write` 用时 8.048 秒，仅返回 175 字节并留下两条完整统计 |

两组 hackbench 经原 SIGINT 退出 0，400 个 worker 分别全部回收。p3 恢复至 30711 个空闲块、
32757 个空闲 inode 及原目录，成功同步和卸载。QEMU 259.514 秒自然关机，双盘底图散列前后一致。
原始跟踪、盘散列及 QEMU 命令见 `logs/run/rt-closeout-20261129/rt-20261129-rv-trace/`。

**期限唤醒派发对照。** 同一 RV 专项源码上，期限到达的普通任务与同步块 I/O 已唤醒任务共享一次提前派发机会。
原 FIFO 队列优先，普通派发恢复下一次机会，记账 tick 和观察窗沿用基线。两组无压力 P1/P8 和满员 P1 均退出 0，
满员 P1 有 1000、999 个样本。两组满员 P8 均超时，wait 为 9，串口没有完整统计行。
两组经 SIGINT 回收 400 个 worker，p3 恢复、同步并卸载。QEMU 226.216 秒自然关机，双盘底图散列保持。
构建和运行记录见 `rt-20261129-rv-deadline-wake/` 及 `rt-20261129-rv-deadline-wake-verified.json`。

**串口就绪对照。** 在期限唤醒候选上改为按 UART 的 LSR 发送就绪位决定何时阻塞，保留传输中断与原输出路径。
两组无压力 P1/P8 均通过。musl 满员 P1 有 1000 个样本，退出 0。
musl 满员 P8 的八个线程均有采样（153–999），进程最终退出 0，仍超过原观察窗。
glibc 满员 P1 超时，解除压力后以原始 wait 状态 9 回收，P8 留为未运行。
两组原 hackbench 均通过 SIGINT 回收 400 个 worker。p3 完成同步和卸载，空闲块、inode 与目录恢复，
双盘散列保持，QEMU 162.587 秒自然关机。证据见 `rt-20261129-rv-uart-ready/` 及对应的 `-verified.json`。

**25 毫秒调度时间片对照。** 在串口就绪候选上单独加入 25 毫秒调度期限，保留原 100 毫秒记账 tick。
两组无压力 P1/P8 均通过。musl 满员 P1 取得 998 个样本并退出 0，P8 超时且 wait 为 9。
glibc 满员 P1 超时，解除压力后以 wait 9 回收，P8 未运行。
两组 hackbench 均经原 SIGINT 退出 0，各回收全部 400 个 worker。p3 恢复，完成同步与卸载，
QEMU 571.103 秒自然关机。候选内核、官方盘及辅助底图散列均已核对。
证据见 `rt-20261129-rv-uart-quantum/` 及对应的 `-verified.json`。
[对照复现](../plans/team-validation-roadmap.md#cyclictest-stage-3)

<a id="ltp-selected-20261128"></a>

**LTP 扩展选测（2026-11-28）。** `ccc6115a…` 加 `ltp-policy.patch`，使用双架构 QEMU 9.2.1、
真实只读原盘及每轮独立 p3，原 ELF 无附加参数执行。四组各 14 个原程序的判定一致，共 56 次。

| 每架构/libc 的判定 | 原程序或首个受限接口 |
| --- | --- |
| 八个程序退出 0 且有 TPASS | `getpid01`、`umask01`、`close01`、`time01`、`read01`、`sigaction01`、`clone01`、`futex_wait01` |
| 原主体有 TPASS、退出 4 | `pipe04` 两条；`munmap03` 三条 `EINVAL`。两者均有信号 48 的 TWARN。 |
| 原功能 TFAIL | `semget01` 遇到 ENOSYS；`socket01` 的 AF_UNIX datagram 创建失败，另有一条原 EPROTONOSUPPORT 断言得到 ESOCKTNOSUPPORT。 |
| 前置 TBROK | `mount01` 创建 `test_dev.img` 遇到 ENOSYS；`getuid03` 读取 `/proc/self/status` 遇到 ENOENT。 |

合计 520 TPASS、12 TWARN、12 TFAIL、8 TBROK。56 次均有退出、后代关闭、p3 同步和卸载证据，
路径与空闲块和 inode 恢复。双架构 1/4 CPU 的四个进程组回归通过。
`logs/run/roadmap-closeout-AXaVnyiy/ltp-verified.json` 提供逐用例原退出及首个限制。
[运行命令与范围](../plans/team-validation-roadmap.md#cyclictest-stage-3)

<a id="eight-suite-ro-cache"></a>

**只读缓存候选的默认八套件。** 正式源码归档
`07b0cb19d93e3c9abecdc0993a142679731b6840c29ed2c4ae2d068b1dcb8af2`。在 QEMU 9.2.1 各用单核、
1 GiB、独立快照运行，每架构完整执行 16 组。RV 在 1261.564 秒、LA 在 1070.910 秒自然关机，
均在每架构 4200 秒本地窗口内。与 UTF-8 候选相比，1436 个原身份的顺序和判定相同。
前四套件的 1544 条参考评分断言逐项保持，重放结果 1469/1544。两个线上范围内的 musl
libctest 组各通过 217/217。严格驱动退出 1，两架构分别保留已有的 glibc 组失败和两个 libc
各一条 iozone 向量模式不支持。

四组 BusyBox 各 55 条命令的真实成功记录齐全。当前盘第 23 条按后台 PID 发信号；
归档评分器各给 54/55，对齐清单的本地评分器各给 54/54 个不同命令名。四组 iperf 共 24/24 场，
netperf 共 20/20 场，网络组均核对了退出与资源回收。按 RV musl、RV glibc、LA musl、LA glibc
顺序，iperf `BASIC_TCP` 接收端原速率分别为 318、317、319、318 Kbits/sec，`REVERSE_TCP`
分别为 344、344、343、344 Kbits/sec。八套件线上回执仍待取得。

两架构的 iozone→iperf 交接及关机后 p3 均恢复初始空闲块、inode 和根目录，
六次 `e2fsck -fn` 均退出 0，交接与最终 p3 散列相同。两个官方盘覆盖层写入均为 0，
宿主及容器底盘散列前后一致。正式归档在 `logs/run/submission-docker-siv1bqqi/`，
四产物散列、组顺序、逐项差分和盘面证据分别见 `artifacts.before.sha256`、架构目录的
`guest.log`、`comparison.json` 和 `overlay-evidence/p3-recovery.json`。
[可复现命令](../plans/team-validation-roadmap.md#unixbench-p3-wakeup-work) · [BusyBox 评分项来源](#busybox-kill-identity)

<a id="eight-lmbench-combined-20261128"></a>

**原八套件加 lmbench（2026-11-28）。** 沿用上述候选的 433 项输入内容和权限，正式归档
`68311844fc56820a7827b12093a089cb0dd10dfddcb4512d468840209855786f`。复用官方工具链镜像，
QEMU 9.2.1 各用单核、1 GiB。两架构均完成八套件及其后的两个 lmbench 组，并自然关机。

| 架构 | 关机耗时（秒） | 4200 秒本地窗口 | musl lmbench | glibc lmbench |
| --- | ---: | --- | --- | --- |
| RV | 4902.713 | 超出 702.713 秒 | 24 项输出、36 字段 | 24 项输出、36 字段 |
| LA | 4161.383 | 剩余 38.617 秒 | 24 项输出、36 字段 | 24 项输出、36 字段 |
| LA 同产物串行复跑 | 4240.738 | 超出 40.738 秒 | 24 项输出、36 字段 | 24 项输出、36 字段 |

两架构原 1436 项身份合计无新增回退，前四套件的 1544 条参考断言分别重放仍为 1469/1544。
iperf 24/24、netperf 20/20，原参数、真实输出、退出及后代、路径和端口回收均已核对。
libctest 维持 217/187/217/188，两个 musl 组各 217/217，四组合的 `setvbuf_unget` 原身份均通过。
RV 严格校验新增超预算判定，两架构仍保留 glibc 历史失败和 iozone 原向量模式不支持。
两架构关机后 p3 均有 30711 个空闲块、32757 个空闲 inode，根目录条目与各自底图一致，
运行前后四次 `e2fsck -fn` 退出 0。两张官方盘在覆盖层的写入长度均为 0，源盘散列保持。
四个冻结产物的打包前后散列一致。盘面证据是启动底图与最终快照。
LA 串行轮的 718 个原身份判定逐项保持，四产物、QEMU 参数和底盘散列与并行轮一致。
串行覆盖层复验同样恢复 p3 空闲计数和根目录，官方盘写入 0 字节，见 `serial-verification.json`。
证据见 `logs/run/submission-docker-jkkp4f79/` 中的 `comparison-lmbench.json`、
`schedule.json`、`overlay-evidence/p3-recovery.json`、`frozen-artifacts.sha256`、双架构目录中的
`guest.log` 和 `qemu-runtime.json`。
[源码与实际命令](../plans/team-validation-roadmap.md#eight-lmbench-closeout)

<a id="integrated-eight-20261128"></a>

**组合候选的默认八套件（2026-11-28）。** 在 `ccc6115a…` 上叠加对齐复制、管道批量复制和
LTP 查询接口。正式归档 `ff0272daf09fd8341d1f70f2a1d9b42da5ef9e6c24e9b89108527575b2333cf7`
与组合候选的 433 项文件内容和模式相同。规定 Docker 镜像与 QEMU 9.2.1 下，两个客体均为单核、
1 GiB，按原顺序完成 16 组并自然关机。RV 1226.808 秒、LA 1018.106 秒，均在 4200 秒本地窗口内。

1436 项原身份与 1544 条参考断言全量复核无回退，参考重放 1469/1544。iperf 24/24、
netperf 20/20，保留原参数、真实输出、退出和端口回收。两个 musl libctest 各 217/217，
`setvbuf_unget` 四组合的静态和动态调用均通过。

| 组合 | iperf BASIC_TCP（kbit/s） | iperf REVERSE_TCP（kbit/s） | netperf UDP_STREAM（Mbit/s） | netperf TCP_STREAM（Mbit/s） | UDP_RR（次/s） | TCP_RR（次/s） | TCP_CRR（次/s） |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| RV musl | 317 | 344 | 2.56 | 29.99 | 2049.07 | 1680.55 | 648.08 |
| RV glibc | 316 | 344 | 2.58 | 29.34 | 2173.12 | 1702.67 | 668.66 |
| LA musl | 319 | 344 | 2.55 | 49.24 | 3084.68 | 2933.26 | 990.72 |
| LA glibc | 310 | 343 | 2.70 | 48.86 | 3311.91 | 2654.41 | 936.40 |

表中吞吐取接收端。四组 netperf UDP_STREAM 均报告正消息数和零发送错误。
严格驱动退出 1，原因为既有 glibc 判定及四次 iozone 向量模式不支持。
两架构 p3 在网络交接及关机后均恢复空闲块、inode 和根目录，六次 `e2fsck -fn` 退出 0，
官方盘覆盖层写入均为 0 字节。产物散列、串口、评分重放和盘面证据位于
`logs/run/submission-docker-yp0nmax0/`。[构建与当前工作区绑定](../plans/team-validation-roadmap.md#integrated-candidate-20261128)

<a id="integrated-lmbench-20261128"></a>

**组合候选的八套件加 lmbench（2026-11-28）。** 同一 `ff0272daf…` 冻结归档在规定 Docker 镜像和
QEMU 9.2.1 下启用 `WHU_SUBMISSION_LMBENCH=1`。双架构并行，各用单核、1 GiB，按原顺序执行 18 组。
四个 lmbench 组均按原 ELF 和参数得到 24 项输出、36 个字段，组退出 0，后代及资源闭合。

| 架构 | 自然关机耗时（秒） | 4200 秒本地窗口余量（秒） | lmbench musl / glibc 客体 tick |
| --- | ---: | ---: | ---: |
| RV | 2159.769 | 2040.231 | 2887 / 6381 |
| LA | 2624.215 | 1575.785 | 7943 / 7737 |

两架构严格驱动均保留既有 glibc 失败和 iozone 原向量模式不支持，QEMU 均退出 0。
1436 个原身份和 1544 条参考断言逐项无回退，参考重放保持 1469/1544。iperf 24/24、
netperf 20/20 和两组 musl libctest 各 217/217。原盘与辅助底图的散列前后一致。
底图、iozone→iperf 交接及关机后三个时点，p3 空闲块、inode 和根目录均恢复。
六次 `e2fsck -fn` 退出 0，官方盘覆盖层写入 0 字节。两次构建及打包后的四产物散列一致。
批次证据位于 `logs/run/submission-docker-sdwxhnu8/`，其中 `comparison-lmbench.json` 记录逐项重放，
`overlay-evidence/p3-recovery.json` 与 `source-and-artifacts-verified.json` 分别记录盘面、源码和产物，
架构目录下的 `guest.log`、`command.json` 和 `qemu-runtime.json` 记录原输出、实际参数和单调时钟耗时。
线上 36 字段的识别和实际计分等待同版本回执。
[构建与命令](../plans/team-validation-roadmap.md#eight-lmbench-integrated-repro)

<a id="github-delivery-20261128"></a>

**Git 源码和已验产物绑定（2026-11-28）。** `xv6-test` 上的源码提交 `4d59274b45273fa34df688b5ba8aa25364ff143f`
可用 `git archive` 导出 `Makefile README kernel user mk mkfs scripts`。核对结果为 433 项文件内容和模式逐项匹配
两个本地联合批次的冻结输入。下表按批次记录 QEMU 实际加载的四个产物 SHA-256。源码及复现规则随仓库交付。
从 Git 提交重新导出后，在规定 Docker 镜像中用 `WHU_SUBMISSION_LMBENCH=0` 和 `=1` 各执行一次 `make -j4 all`，
均生成双架构 ELF 和辅助盘。`scripts/test-submission.py` 的 16 项、`scripts/test-lmbench.py` 的 9 项及
`scripts/test-lwext4-host-image.sh` 均通过。客体实测时间沿用上表对应的同输入联合批次。
PR #19 合入 `090ca67` 后再次从 Git 导出，两个联合批次各 433 项文件的内容及模式均保持一致，
两套宿主脚本的 25 项检查均重新通过。

| 产物 | 默认八套件 `yp0nmax0` | 追加 lmbench `sdwxhnu8` |
| --- | --- | --- |
| `kernel-rv` | `8bbd5ac03884ae53676a37414e72c02449d0c1b4f9901d5c49cffa2699b56a53` | `85f85a9ca73df1af3d82507450071ab58285ddd3163923d9fd291cc69bae91b2` |
| `kernel-la` | `47f1cdbc4d17003adccf319ffeaad3cf09ea604b08d17819e21ba07981260903` | `5bfc8e205e164f71c0193e48b81093d93519c9c42216a753de58be2e657276bd` |
| `disk.img` | `5fe35872fb29a0e675ed775b4792935600760ee279a7313e92521181b1ebcd96` | `936a8f1a8f251901305fb3b605304d24bdca8d520615b9b52ace4d8af6d52cb1` |
| `disk-la.img` | `790bceb24a64e09ec17bfafe000fe468116b6488534300de589f834013b4d0a4` | `06ac9972e1e2c80e4c2ddb705f75d1fd3a0469373fc508cdc63defd56f5f49be` |

希冀平台的实际成绩仍需对应版本的试测回执。
[提交环境和入口](platform-submission.md#docker-复现) · [Git 交付范围](../plans/team-validation-roadmap.md#integrated-candidate-20261128)

**U1 的 LTP 原判定。** U1 的 `umask` 候选在每个架构/libc 组合对以下六个原 ELF 分别冷启动，真实 p3 挂作 `/tmp`。
四组合结果一致。下表每行给出**每个组合、每个程序**的原日志判定及退出码。

| 原程序 | 原日志 | 原始 wait / 退出码 | 首个阻塞或警告 |
| --- | --- | --- | --- |
| getpid01、umask01、close01、time01 | 各 1 TBROK | 512 / 2 | 建立临时目录后 `chown(...,-1,0)` 返回 ENOSYS，各主体均未执行 |
| pipe04 | 1 TWARN、2 TPASS | 1024 / 4 | 安装信号 48 处理器返回 EOPNOTSUPP；随后两个写管道子进程均达到原断言 |
| munmap03 | 1 TWARN、2 TBROK | 1536 / 6 | 同一信号警告，随后 `getrlimit(RLIMIT_DATA)` 返回 EOPNOTSUPP，原日志将剩余项标记 broken |

共 24 次原程序执行，产生 8 条 TPASS、8 条 TWARN、24 条 TBROK，TFAIL、TCONF 均为 0。
每次均由直接父进程回收，客体完成同步、卸载并关机。RV musl 首轮的 6 个 exec 均因私有启动器
准备了 UnixBench 的 `-sf` 解释器名而返回 ENOENT，退出 127。核对 6 个原 ELF 的 PT_INTERP 后按
`/lib/ld-musl-riscv64.so.1` 单独补跑，原 ELF 与内核散列一致。首轮串口在 U1 证据根的 `targeted/`，
补跑在 `rv-musl-loader/`，24 个原判定及对应串口路径见 `ltp-results.json`。

<a id="ltp-owner-mode-20261127"></a>

### LTP 临时目录属主、权限及原判定（2026-11-27）

同一官方盘上的原 `getpid01`、`umask01`、`close01`、`time01` 在 U1 均于 `chown` 处中止。
加入 `fchownat` 的中间候选四组合各四项均转至 `chmod(...,0777)` 返回 ENOSYS。
再加入 `fchmodat` 后，这 16 次原调用均成功完成临时目录的属主与权限设置，随后在
`tst_test.c:1650` 的 `setpgid(0,0)` 返回 ENOSYS，主体仍未执行。
[两份源码、Docker 环境及复现命令](../plans/team-validation-roadmap.md#ltp-owner-mode)

| 最终候选的原程序 | 每组合、每程序的原始判定 | 原始 wait / 退出码 | 首个阻塞及清理 |
| --- | --- | --- | --- |
| getpid01、umask01、close01、time01 | 1 TBROK、1 TWARN | 512 / 2 | `setpgid` 中止初始化，随后 LTP 删除临时目录时报告 EBUSY |
| pipe04 | 1 TWARN、2 TPASS | 1024 / 4 | 安装信号 48 处理器返回 EOPNOTSUPP，两个管道写入子进程达到原断言 |
| munmap03 | 1 TWARN、2 TBROK | 1536 / 6 | 同一信号警告，随后 `getrlimit(RLIMIT_DATA)` 返回 EOPNOTSUPP |

两架构分别在私有辅助盘写入 UID `0xfedcba98`、GID `0x87654321` 和 mode `06754`。专项覆盖
原生 v3、p3、跟随与保留符号链接、已打开文件重命名或删除、同名替代文件、非法参数和官方只读盘。
宿主检查 v3 inode 原始字段并用 `debugfs` 读取 p3；每架构第二次冷启动从同一覆盖层读回并清理数据。
LTP 则为每个原程序新开一个写盘 snapshot。其目录删除警告保留在原串口中，各次监督器独立等待、
同步、卸载、关机。退出后目录残留数未测量。证据在 `logs/run/ownership-ltp-4RczibUF/` 下的
`chown54-r2/summary.json` 和 `chmod53/summary.json`。最终 24 次原程序执行共记录
8 条 TPASS、24 条 TBROK、24 条 TWARN（删除目录 16 条、信号 48 共 8 条），TFAIL、TCONF 均为 0。

<a id="ltp-pgid-cwd"></a>

### LTP 进程组与 p3 清理（2026-11-27）

四组合均用同一份原盘清单逐 ELF 冷启动。下表为最终源码 `6b32d55d…` 上**每组合、每个程序**的结果。
每架构另以 1、4 CPU 运行 `linux_threadtest pgid`，四次均由父进程收回状态 0，客体自然关机。
[冻结源码、诊断命令与环境](../plans/team-validation-roadmap.md#ltp-pgid-cwd)

| 原程序 | 原始 wait / 退出码 | 原程序实测判定 |
| --- | --- | --- |
| getpid01 | 512 / 2 | 1 TBROK。在正文 `getpid01.c:19` 读取 `/proc/sys/kernel/pid_max` 返回 ENOENT。 |
| umask01 | 0 / 0 | 1 TPASS，原程序检查创建的文件权限。 |
| close01 | 0 / 0 | 3 TPASS，分别关闭文件、管道和 socket 描述符。 |
| time01 | 0 / 0 | 2 TPASS，验证返回值及写入调用方的值。 |
| pipe04 | 1024 / 4 | 2 TPASS、1 TWARN。信号 48 处理器返回 EOPNOTSUPP。 |
| munmap03 | 1536 / 6 | 2 TBROK、1 TWARN。信号 48 报警，`getrlimit(RLIMIT_DATA)` 返回 EOPNOTSUPP。 |

仅加入进程组的中间候选：四组合合计 32 TPASS、12 TBROK、24 TWARN。
16 次删除目录的 EBUSY 各对应一个真实残留的空目录，各少一个空闲块和一个空闲 inode。
其中 12 个原进程退出 0 也留下了目录。加入 p3 修复后，24 次的原始 wait 及其他原判定逐一相同，
16 条清理警告全部消失，最终为 **32 TPASS、12 TBROK、8 TWARN**，TFAIL、TCONF 均为 0。
每次退出后 `/tmp` 所有目录项、inode、mode 和大小与启动前一致，均恢复到 30711 个空闲块、
32757 个空闲 inode。24 个监督器均完成后代回收、同步、卸载与自然关机。
逐次串口和对照位于 `logs/run/ltp-setpgid-eCalhFeY/` 的 `a-only/summary.json`、
`final/summary.json` 与 `comparison.json`。

**同源码 UnixBench U0。** 12 次原调用的参数均为 `10`，直接父进程等到原 PID，
原始 wait 均为 0，全部取得原 COUNT。下表为本次功能取证。双架构均验证满盘短写、同步重挂后
两个 8192000 字节文件的内容，清理后空闲块和 inode 均恢复。RV 在 144.069 秒、LA 在
131.409 秒自然关机。原输出、Whetstone 校准和八个子项在
`logs/run/ltp-pgid-cwd-t23s7qb8/u0/<profile>/{guest.log,result.json}`。

| 组合 | dhry2reg（lps） | whetstone-double（MWIPS / TIME 秒） | syscall（lps） |
| --- | ---: | ---: | ---: |
| RV musl | 49166462 | 1191.802 / 10.186 | 78592 |
| RV glibc | 50153346 | 1118.107 / 10.339 | 80670 |
| LA musl | 54260285 | 468.816 / 10.196 | 95915 |
| LA glibc | 72393503 | 532.260 / 10.164 | 104352 |

<a id="libctest-identity-locale"></a>

### libctest 的 68 个原失败身份与 UTF-8 资源对照（2026-11-27）

八套件基线 `submission-docker-16r1s9pr` 的两组 musl 各 217/217，两组 glibc 各 183/217。
在 `logs/run/libctest-identity-SqnZP5eW/identities.json` 中，每份记录含架构、静动态模式、
原参数、顺序、判定、原始串口区间及散列、首条断言或客体故障、原程序和动态依赖散列、参考版本及结果。
直接运行同一 ELF 的 Linux 参考使用盘内运行库。WHU 的通过情况仍按原 `runtest.exe -w` 逐项计。

| 名称 | 身份数 | 对照结果 |
| --- | ---: | --- |
| `clocale_mbfuncs`、`dn_expand_empty`、`dn_expand_ptr_0`、`fnmatch`、`fscanf`、`fwscanf`、`regex_ere_backref`、`sscanf`、`strftime`、`strtol`、`wcstol` | 44 | 两架构的同 ELF 无 locale 参考均重现原断言位置或故障。LA 静态 `fwscanf` 在 WHU 先发生用户态故障（ERA 为 0），Linux 参考以 SIGSEGV 退出，具体故障原因待查。 |
| `pthread_cancel_points` | 4 | 原第 141 行的非阻塞 join 断言在双架构同 ELF 的 QEMU-user 9.2.1 参考中复现。沿用已核对的 BZ33717 记录。 |
| `daemon_failure` | 4 | 见下文的逐调用对照。 |
| `mbc`、`fgetwc_buffering`、`regex_escaped_high_byte`、`swprintf` | 16 | 两架构无 locale 时均失败。加入标准目录资源后的逐项结果见下表。 |

RV 的 30 项复用了此前已核对 ELF、DSO、原日志散列和断言位置计数的 QEMU-user 8.2.2 记录。
其余使用已有的 4 项 9.2.1 取消点参考以及本轮补跑的 34 项 9.2.1 Linux 参考。后者在独立根目录
运行，使用官方 ELF、加载器和 DSO、真实 `/dev/null`、256 个 fd 限额，另为 4 项 daemon 保留了
`-strace`。33/34 的原断言位置序列相同，另 1 项为上表的 LA 静态故障。

**daemon。** 四个原身份均在 `dup(1)` 耗尽 fd 后成功 `setsid()` 和 `chdir("/")`。
随后 `openat(AT_FDCWD,"/dev/null",O_RDWR)` 返回 EMFILE，glibc 调用 `close(-1)` 后得到 EBADF，
再用 `dup3` 成功恢复输出。WHU 与 Linux 同 ELF 均触发原第 52、54、73 行。源码注明失败前禁止
fork 属于 musl 的约定。WHU 的私有诊断只对冻结内核附加 `trace.patch`，四次原 wrapper 的
原始 wait 均为 256，均无超时和残留。两架构自然关机，官方盘与辅助盘底图前后散列一致。
容器和命令在同批 `launch.json`、`guest/commands.json` 与各架构 `binding.json`。
用 `python3 identity.py` 和 `python3 verify-daemon.py` 可在该证据目录重建核对结果。

**locale 私有盘对照。** RV 的原 glibc 2.35 搜索 `/usr/lib/locale`，LA 的原 glibc 2.38
搜索 `/usr/lib64/locale`。两张官方盘均缺少 UTF-8 locale 数据。用 Ubuntu `locales 2.39-0ubuntu8.12`
的源码输入离线运行 `localedef`，两次生成的 12 类数据逐文件相同。在各架构私有盘放入
`C.utf8` 目录后，动态链接原 libc 的探针均从 `setlocale=NULL`、ASCII、欧元转换失败，
变为 `setlocale=C.UTF-8`、`CODESET=UTF-8`、3 字节解出 U+20AC。
两架构分别进行了有、无资源对照，共 32 次原 wrapper 调用，原单项预算为 5 秒。

| 原用例 | 无数据时通过 | 有数据时通过 | 有数据后剩余的原判定 |
| --- | ---: | ---: | --- |
| `mbc` | 0/4 | 4/4 | 四身份均通过 |
| `fgetwc_buffering` | 0/4 | 3/4 | LA 静态程序触发 SIGSEGV |
| `regex_escaped_high_byte` | 0/4 | 0/4 | 四身份的 `regcomp` 均返回成功，原第 19 行要求 REG_BADPAT |
| `swprintf` | 0/4 | 2/4 | LA 两项通过。RV 两项仍触发第 128 行并以 SIGABRT 退出 |

私有目录批次在 `logs/run/glibc-locale-EtYLctEd/round-8oErLCJ5/`，原命令、两次构建散列、
各架构串口和逐项断言见 `launch.json`、`first.json`、`second.json` 和各架构的 `cases.json`。
用相同的 12 类文件补跑 16 次同 ELF 的 QEMU-user 9.2.1 Linux 参考，9 项退出 0，
其余含 LA 静态 `fgetwc_buffering` 的 SIGSEGV、RV 两项 `swprintf` 的第 128 行及 SIGABRT，
以及 4 项 regex 的第 19 行。每项的参数、退出、文件散列在身份审计目录的 `with-locale/runs.json`。

单归档产品专项使用相同的准备和清理函数。双架构均确认已有 locale 目录不会被挂载遮盖，
p3 同名归档内容保留，损坏 gzip 的失败路径会删除本次创建的文件并卸载。正常解包后在客体内
读回的 470080 字节归档 SHA-256 为 `5939dec3d9f664bbe64eeb9ba55d418331224991451452d5bdf91711c181e0c9`，
16 个原身份逐项复现上表。各 p3 的根目录和空闲计数均恢复，四次 `e2fsck -fn` 退出 0。
缓存原样复用时保留文件修改时间，破坏后的重建恢复相同 SHA-256。
原命令及结果见 `logs/run/glibc-locale-EtYLctEd/product-MMbhcbW8/` 的 `launch.json`、
`cache.json`、`original-elf.json` 和各架构 `results.json`、`closure.json`。

<a id="libctest-59-closure"></a>

### UTF-8 候选剩余 59 个失败的逐项归因（2026-11-27）

在 RV 和 LA 两套比赛画像上，使用上轮整机验收的内核，私有辅助盘仅替换最外层
`contest` 以单独启动两组 libctest。每台客体仍先 musl 后 glibc，使用已交付的启动器、
脚本、ELF、locale 归档、展开库和原 5 秒期限，官方盘显式只读。868 个身份与八套件基线的
顺序、原命令、判定及退出类型逐项相同。RV 为 217+187，LA 为 217+188，合计 **809/868**。
RV、LA 分别在 122.390 秒和 132.268 秒自然关机。清理状态通过，底图散列前后一致。

在规定镜像的 QEMU-user 9.2.1 下，分别建立私有 Linux 根目录，直接运行同一份 glibc entry ELF。
目标加载器和 DSO 取自对应官方盘，locale 和展开库取自发布盘 p1。两个架构的 59 个失败身份
均重现相同退出类型（55 个状态 1、2 个 SIGABRT、2 个 SIGSEGV）。其中 49 个身份的源断言
输出逐行逐字节相同，8 个只在进程号或非法进制下打印的指针差值上有异，另外 2 个在首条断言前
故障。额外对照的 9 个 locale 增益和 4 个 `argv` 身份均退出 0。下表每个身份只计一次。

| 原用例 | 失败身份 | 原断言或程序停止的原因 |
| --- | ---: | --- |
| `clocale_mbfuncs` | 4 | 显式选择 `C` 后，原断言要求高位字节可逆转换。两份 glibc 的 `C` 均为 ASCII，`mbrtowc` 对 0x80 返回 EILSEQ。 |
| `fnmatch` | 4 | 两架构的五条差异均出在括号表达式、字符类或尾部反斜线的匹配结果。 |
| `fscanf`、`sscanf` | 8 | 截断在 `0x` 的字段、不完整的指数或不足字段宽度的字符输入，盘内扫描器的赋值数及读取位置与原预期不同。`sscanf` 使用内存字符串。 |
| `fwscanf`（RV 两项、LA 动态） | 3 | 原第 71 行起，宽字符扫描器对不完整浮点、整数记号的赋值数和消费位置与断言不同。 |
| `fwscanf`、`fgetwc_buffering`（LA 静态） | 2 | 原静态 ELF 的宽字符流缓冲分配函数槽为零，两项首次使用该槽时都触发 SIGSEGV。见下文链接对照。 |
| `strftime` | 4 | 固定 `struct tm` 输入，年份的正号、零填充、字段宽度及极大年份格式与期望不同。首条是 `+10009` 与 `10009`。 |
| `strtol`、`wcstol` | 8 | 基数 37 时，两个 glibc 都返回 0、设置 EINVAL，调用者的结束指针保持初值 NULL。原断言要求它指回输入起点。独立探针直接比较指针，避开原失败消息中的指针相减。 |
| `dn_expand_empty`、`dn_expand_ptr_0` | 8 | 原程序用内存包解码 DNS 根名，目标仅 1 字节。glibc 返回 −1，原断言分别要求消费 1 或 2 字节并写入空串。 |
| `regex_ere_backref` | 4 | 对 ERE `(a)\1`，盘内库匹配 `aa`，第 22 行要求 REG_NOMATCH。 |
| `regex_escaped_high_byte` | 4 | 在可用的 `C.UTF-8` 中，盘内库对反斜线后的单个非法高位字节返回编译成功，第 19 行要求 REG_BADPAT。 |
| `swprintf`（RV 静态、动态） | 2 | 原第 128 行的截断字符串保留尾部 `x`，随后均以 SIGABRT 退出。原参考源码随后把 500 个宽字符的字节数作为字符数传入。RV 动态原 ELF 可见 `__swprintf_chk` 的请求长度 2000、对象容量 500。 |
| `pthread_cancel_points` | 4 | 同 ELF 在非阻塞 `pthread_join` 路径未兑现挂起取消，均到第 141 行。盘内 glibc 2.35/2.38 与已取证的 BZ33717 对应。 |
| `daemon_failure` | 4 | 耗尽 fd 后，glibc 子进程打开 `/dev/null` 得 EMFILE，随后 `close(-1)` 得 EBADF，父子身份也已改变。四项均复现第 52、54、73 行。[逐调用记录](#libctest-identity-locale) |

**LA 静态宽字符流。** 在只附加寄存器记录的私有内核上，两个原 wrapper 均记录同一调用返回地址
和宽流表地址。Linux 参考在对应调用处读取的槽与原 ELF 文件中的值均为零。匹配工具链的
`libc.a` 将该槽标作 `_IO_wfile_jumps` 的弱引用 `_IO_wfile_doallocate`。补齐匹配的 gconv
目录后，两份原调用仍在相同位置故障。再用测试参考源码 `8b58dd16` 私有重链，默认静态链接
两项均 SIGSEGV。只显式链接该分配函数，`fgetwc_buffering` 退出 0，`fwscanf` 越过故障并在
第 71 行报告扫描差异、退出 1。原盘判定仍计两个 FAIL。

**复核范围与记录。** 初次隔离 Linux 根目录缺少 x86 模拟器本身运行线程所用的展开库，四个取消点
参考提前中止。保留这些日志，仅补齐宿主架构 DSO 后，目标 ELF、目标展开库和搜索路径按发布配置
复跑，四项均到原断言。首次启动客体的私有驱动在两组脚本结束后直接从原生 `main` 返回，
导致外层退出异常。最终 `guest3` 显式调用 `exit` 并完成关机。线上成绩和上轮八套件证据继续绑定各自候选。

原始证据在 `logs/run/libctest-59-FV0r4vgr/`。`identities.json` 绑定每项的原参数、两轮串口
字节区间、原 ELF 与运行库散列、参考原文和退出，`verification.json` 汇总逐项重放。
`guest3/` 保存双架构实际命令和串口，`reference/`、`cancel-reference/` 保存直接 ELF 参考，
`stdio2/`、`stdio/`、`causal/` 与 `libc-observe/` 保存故障定位与独立对照。
[冻结源码、产物与复核命令](../plans/team-validation-roadmap.md#libctest-59-work)

<a id="busybox-kill-identity"></a>

### BusyBox 第 23 行与旧评分项 `kill 10`（2026-11-27）

官方清单原先使用固定 PID。2025-06-04 的提交 `ad995b96` 将它替换为
`sh -c 'sleep 5' & ./busybox kill $!`，让 shell 取刚启动的后台进程 PID。当前四份盘内清单
第 23 行都是这条新命令。原脚本执行时展开 `$!`，打印结果时保留命令原文。
11 月 25 日七套件线上回执的两个架构、两种 libc 都给新命令 1 分，同时给旧名称
`busybox kill 10` 记 0 分。四份原始串口都只执行了清单里的新命令。
[官方清单改动](https://github.com/oscomp/testsuits-for-oskernel/commit/ad995b96c3dd97f5321640557a0f9509d1aea0bd)

使用同一发布内核、规定 Docker 和 QEMU 9.2.1，为每个架构和 libc 单独冷启动一次。私有驱动确认
自己的活子进程确实是 PID 10，再以该组合的原盘 BusyBox 执行字面命令 `kill 10`。四次 BusyBox
均退出 0，父进程均以 wait 状态 15 回收到目标子进程。再次探测均得到 ESRCH，再执行同一命令
均退出 1。以上对照在原 BusyBox 组开始之前执行，使用独立写盘快照。随后四台客体各运行原
BusyBox 脚本，55 条记录逐项成功，后台进程回收检查通过，客体自然关机。首次私有驱动构建
在 RV 生成了无法作为原生启动入口装载的静态 PIE，LA 驱动的调试段占满了原生盘的可用空间。
最终验证使用固定地址并剥离调试段的私有驱动，发布内核、BusyBox 和测试脚本均沿用冻结产物。

公开参考评分器 `44fa7ac6` 先按输出中的命令名计分，再为期望清单中缺失的名字添加 0 分。
它的清单仍写着 `kill 10`。将该行与当前盘内清单同步后，分别用七套件线上串口、八套件本地串口和
本次独立冷启动串口重放，三批四组合均从 54/55 变为 **54/54 个不同命令名**。每组仍有 55 条真实记录，其中
`echo "bbbbbbb" >> test.txt` 执行了两次。将新命令的成功记录改成失败或完全移去该条记录，
修正后的评分器均给该项 0 分。公开评分器补丁、正反对照和串口散列保存在
`logs/run/busybox-kill-contract-ztjd09hs/` 的 `busybox-judge.patch`、`replay.json`。
补丁适用当前初赛盘，平台部署版本及新线上分数待回执确认。
[公开评分器](https://github.com/oscomp/oskernel-testsuits-cooperation/blob/44fa7ac65f292580c3974a8252f533c4484ebe6b/judge/judge_busybox.py)

<a id="libctest-docker-contract"></a>

### Docker 原盘 libctest 与 Linux、F7LY 双架构复验（2026-11-27）

WHU 完整执行 **868 项，通过 809 项**。规定容器提供工具链，实际测试入口是两块官方盘上各自
`/musl`、`/glibc` 里的 `libctest_testcode.sh`。四组各 107 条 static、110 条 dynamic，
名称与顺序逐条匹配参考源码 `8b58dd16` 的 `static.txt`、`dynamic.txt`。
`runtest.exe -w entry-{static,dynamic}.exe <case>` 使用原 5 秒期限，参考实现将子进程栈设为 100 KiB。
wrapper 打印 `Pass!` 后也会返回 1，组脚本可以退出 0。下表按每个原 START/END 之间的判定计数。

| 架构与 libc | WHU 通过 / 全部 | Linux 整机通过 / 全部 | WHU 失败项在 F7LY 上复现 |
| --- | ---: | ---: | ---: |
| RISC-V musl | 217/217 | 217/217 | 无待复验项 |
| RISC-V glibc | 187/217 | 185/217 | 30/30 |
| LoongArch musl | 217/217 | 217/217 | 无待复验项 |
| LoongArch glibc | 188/217 | 186/217 | 29/29 |

**WHU 与参考评分器。** 原有 809 个 PASS 逐项保持。四组启动器、shell 和资源清理均正常，
RV、LA 分别在 128.262 秒、137.132 秒自然关机，两台的内核及磁盘底图散列前后一致。
合作仓库的参考评分器 `44fa7ac6` 每组期望 220 项，逐项重放为 **809/880**。
每组多出的 static `crypt`、static `pleval`、dynamic `crypt` 都没有盘内调用。
在 Linux 中于组外显式传入这三个名称，四组合共 12 次均得到原 wrapper 的 `[status 255]`。
本轮无线上回执。

**Linux 整机。** 两台使用原 BusyBox ash、脚本、wrapper、entry 和目标 libc，以及 WHU 交付的
locale。首次制作参考根目录时漏了工作目录的 `dlopen_dso.so`、`tls_get_new-dtv_dso.so`。
上表取补齐这两个原盘文件后的完整重跑。RV 使用 4 KiB 页的 Debian Linux `6.12.117+deb13-riscv64`。
LA 使用 16 KiB 页的 `7.0.13+deb14-loong64`。其加载器拒绝按 4 KiB 对齐的发布展开库，
当时 LA glibc 为 184/217，涉及三个动态 pthread 用例。用相同目标文件先重现 4 KiB 版未剥离产物散列，
再仅将链接器页对齐改成 16 KiB，确认库加载成功。两个用例恢复 PASS，`pthread_cancel_points`
到原第 141 行并退出 1。表中 LA Linux 一栏采用此次私有对照库。WHU 和 F7LY 使用原发布展开库。

在表列 Linux 组合中，WHU 的 59 个失败均重现相同退出类型，合计 55 个退出 1、2 个 SIGABRT、
2 个 SIGSEGV。Linux 额外的四个失败都来自 glibc `setvbuf_unget` 静态和动态调用。原程序循环执行
`ungetc` 直到返回 EOF。Linux 默认环境中四次均超时，仅给每次调用设 `RLIMIT_AS=32 MiB` 后四次
均在原期限内通过。WHU 对 brk 和 mmap 有各自的 32 MiB 限制，四个正式结果均为 PASS。
该实验说明可用内存会影响这个用例的完成时间，历史线上超时仍须用对应候选的回执核实。

**F7LY。** 本地 `os-companion` 快照的 `user/user_lib/user_test.cc` 中，
`pre_test()` 只调用 `libc_test("/musl/")`。它保留的 LA 串口有 216 个 musl PASS，
缺少官方动态项 `tls_get_new_dtv`。该快照没有 Git HEAD，本轮用内核和所读源码文件散列固定版本。
通过现成双架构内核的用户态启动入口，在私有盘调起 glibc BusyBox，运行上述 59 条原命令。
从私有盘读回核验了目标 ELF、wrapper、libc、DSO、locale 和展开库。两台均完成并自然关机。
59 项中取得 PASS 的为 0，退出类型及可比较的源断言与 WHU 逐项一致，比较时归一了 PID 及
非法基数用例打印的指针差。两个 LA 静态宽流用例均在输出断言前触发 SIGSEGV。
F7LY 自带的 LA LL/SC 补丁针对 musl 二进制，WHU 两组 musl 已全部通过。

本轮没有产品代码变更。59 项仍计 FAIL，包括官方 LA 静态 ELF 中宽流分配槽为零的两项。
此前私有重链只补入缺失的分配函数，`fgetwc_buffering` 即退出 0，`fwscanf` 则继续到独立的扫描断言。
按随后确认的线上范围，这 59 项保留为本地历史结果。
[16 个用例的具体失败位置](#libctest-59-closure) · [源码快照、实际命令和串口记录位置](../plans/team-validation-roadmap.md#libctest-docker-contract-work)

### 剩余失败与评分差异

E76每个musl组合仍只剩socket static/dynamic两项FAIL；glibc每组合36项FAIL。
E76当时新增通过为RV/LA的dynamic `pthread_cancel`与`pthread_exit_cancel`；本轮P4按相同原身份复验，零回退、零新增。
每架构P3相关只剩static/dynamic `pthread_cancel_points`，都到达原第141行
`res == PTHREAD_CANCELED`非阻塞join断言FAIL，未再以缺展开库中止。
双架构相同原static/dynamic ELF在QEMU-user9.2.1 Linux参考均复现同一断言；
这支持运行库行为分类，不能替代WHU原runner通过或豁免POSIX取消点要求。
LA dynamic取消的Linux参考另有SIGSEGV/inconclusive，不外推；WHU完整平台该身份已真实PASS。
不延迟clear-TID、修改官方ELF或删除断言来改变此结果，完整P3原身份门槛仍未满足。
E78追加取证已将该零TID取消点行为与上游glibc BZ33717相互核对；上游注明2.43修复，
当前原盘RV为2.35、LA为2.38。四组私有因果对照共12条观察为fast=normal、显式检查/阻塞路径=canceled；
这是机制与库行为诊断，不计原身份通过，完整P3仍未满足原门槛。
E76当时的socket、locale、libc和会话失败按历史分类保留。当时本地原评分重放为1452/1544：
basic408+BusyBox216+Lua36+libctest792，较E75零退化、4增益；线上最新回执仍587分。

以下E75为历史缺口与因果证据；当时的缺展开库问题已由E76源码资源接线解除，不再列作当前缺口：

E75每个musl组合仍仅socket static/dynamic两项FAIL，原线程/TLS身份通过。
glibc每组合38个FAIL，其中P3相关每架构4项：static `pthread_cancel_points`，dynamic
`pthread_cancel_points`、`pthread_cancel`、`pthread_exit_cancel`。最终原正文逐项确认：
三个dynamic身份都明确报告缺少libgcc_s并abort，后续取消断言尚未完成；static均在第141行
非阻塞join的PTHREAD_CANCELED断言失败。RV还有G0历史原同ELF Linux-user参考的同一断言，
已核对ELF/trace SHA；该参考使用QEMU-user8.2.2直接entry，不是本轮WHU测试、不计PASS。
LA没有该同ELF参考，不能外推；宿主Linux/glibc2.39同源重编译失败另作补充。
其余socket、locale、libc和会话失败分别保留，不能都归线程；不向盘或运行目录补工具链库。
完整P3原身份全部通过的验收门槛未降低，仍不能标记完整P3验收完成。

本轮只扩VMA至64项并将大快照移入有界页，保持32MiB上限；双架构原dynamic TLS已在完整平台转PASS。
取消超时已追到装载libgcc前的冷lookup；每512B首轮yield在忙循环peer下放大为约100ms。
私有同tracer、同64扇区序列A/B中，读等待合计由RV3.298秒/LA2.501秒降至约7ms，
采用1ms短轮询后原取消从timeout转为上述明确缺库FAIL，不算新增PASS，也不宣称一般性能收益。
原2秒设备超时与完成项校验保持。E75原评分重放1448/1544：basic408+BusyBox216+Lua36+libctest788；
较E74身份/断言零回退、2增益。这是本地参考重放，线上最新回执仍587。

E75同源验收：54条双架构1/4CPU线程/futex/信号/VM专项、4组真实ext4映射专项、
32场景/8启动exec信号、56场景/8启动futex生命周期、公开产品入口19/19（含原生usertests、
最高核数、负向及既有perf）均通过；两次准备分配失败共64次、读盘三类坏完成及慢可见性共10启动为
明确标注的私有故障证据，不加入官方分母。未插桩产品341项内容/mode与归档一致。
首个LA完整protect的NX外层超时符合固定9.2.1 PNX环境限制；首次mapping缺盘配置失败亦保留，
补挂真实盘后的mapping和容量均通过，原normal未冒记PASS。全部新增实测只用QEMU-system9.2.1。

以下F3为历史E74，保留其当时尚未闭合的诊断，不当成E75当前缺口：

F3每个musl组合仅static/dynamic的socket两项FAIL，原清单中的线程、robust、取消与TLS身份通过。
glibc每组合39项FAIL：仍有既有socket、libc断言、locale和会话差异；线程相关保留static取消点，
dynamic取消点/取消/退出取消，以及动态TLS的dlopen失败。不能把这些都称为内核线程故障：
原static取消点的non-blocking pthread_join断言在固定Docker的本机Linux/glibc2.39上也失败；
该对照是同测试源码、不同架构/ELF，支持库契约差异分类，不是原RV/LA ELF的等价运行证据。
dynamic取消点和退出取消明确报告缺libgcc_s.so.1。私有轨迹确认动态TLS的dlopen在mprotect分段
准备处返回ENOMEM：RV已有32项VMA，LA已有31项但仍需拆分；后续64/128MiB malloc请求另受
32MiB映射上限限制，不能倒置为dlopen首因。dynamic取消已走到创建/信号量唤醒/32处置登记，
随后仍超时且未观察到定向32发送，首因尚未确认。原盘、库与脚本不改，未注入工具链libgcc_s。
F3原评分重放1446/1544：basic408+BusyBox216+Lua36+libctest786；相对E73原身份与断言零退化、50增益。
这是本地保留版本评分器重放，线上最新回执仍为587。

D每个musl组合9项FAIL：static/dynamic的pthread_cancel_points、pthread_cancel、socket、
pthread_robust_detach，以及static pthread_cancel_sem_wait。动态TLS和两模式cond_smasher
已由E71的FAIL转PASS；两模式pthread_cond原PASS均保持。glibc每组合57项FAIL仍含线程/
取消、socket、库契约、locale资源及会话模型，不能全部归因于内核。完整pthread仍未实现。
E71当时musl各12、glibc各63失败；P2既有增益与本轮增益分别记账，不倒填历史。
G1时musl每组合25失败=23线程/TLS/futex+2socket；S时glibc的63失败=25线程/futex、4额外futex
消费者、2socket、24libc契约差异、6locale资源/libc、2会话模型。用户将线程/futex/robust/
取消与socket的完整模型留到后续阶段；仍执行原清单并计真实失败，未跳过。
首轮I在此基础上还有setvbuf的2/1个超时；同环境I/S原5秒冷暖窄对照12/12通过（2.321—3.189秒）。
随后固定I源码、原预算和资源，单工作负载串行完成两版原完整清单，均718通过；原超时未回填。
首轮full曾与压力回归并发，尚未通过profile证实其超时原因。

历史独立LA glibc dynamic printf_fmt_g_zeros、旧平台9.2.1 RV glibc dynamic setvbuf_unget
各有一次原5秒timeout。E66平台9.2.1的后者通过，比更早轮多1个PASS；
本轮G1对E66无状态变化，不将该历史增益归给G1；未证明偶发超时根因已消除。
LA两RAM冷暖窄复核4次Pass（E64）仍不改原整轮；RV历史串行8次
7Pass/1次9.2.1 dynamic暖启动5.165秒timeout（E63），根因未证明。原setvbuf反复ungetc
到EOF、无循环次数上限；未profile前不能定性并发、QEMU或某个分配路径。
窄复核的私有launcher/生命周期与full环境差异保留；启动观察预算不是case5秒预算。

pread/seek/zero修复使fflush_exit、lseek_large、syscall_sign_extend共24个旧FAIL转Pass。
34次原glibc ELF的Linux参考诊断支持库/locale分类；不计WHU通过，不借宿主库。盘无locale/
gconv数据与真实futex98缺口分开；daemon_failure同时涉及setsid157和musl特定不fork假设。

参考libctest每组合220身份，盘仅217，缺static crypt/pleval、dynamic crypt；不补造。
BusyBox55记录含提示及重复命令，原wrapper未记录的逐命令exit仍未知；参考评分期待盘中
没有的busybox kill 10，故各54/55。补充false/追加/后台/回收语义另计。
D完整原字节日志参考重放为1396/1544：basic408+BusyBox216+Lua36+libctest736；
原评分逐case及basic逐断言零退化、18增益。J历史重放为1378/1544：basic408+BusyBox216+Lua36+libctest718；
与E70 QEMU9的逐case及basic逐断言一致，原身份未删改。I历史两版完整重放也均1378。
首轮I的10.0.2为1376、9.2.1为1377；历史S两版均1378。各批原日志与评分分别保留。
G1及E66两版均为1352；更早平台为10.0.2总1352、9.2.1总1351。
各批次分别记录，均不是新线上得分。

## libcbench首轮诊断（P4-BASE）

2026-11-19、`1fdd842`加私有launcher/诊断工具，规定镜像及QEMU9.2.1，双架构1CPU/1GiB，
日常磁盘顺序、非提交构建。四组合原内核与诊断各一轮，8次尝试；源盘只读、原生snapshot及前后SHA一致。
产品内核未改，原libctest792/868、四项原库FAIL及线上587保持；本批未重跑旧套件，不把E76成绩当本批新实测。

原指令确认四份ELF各27次RUN。RV musl原脚本结束并返回0，但诊断wait记录10个SIGSEGV，
另2项忽略线程创建失败、2项stdio仅写274432字节而非5000000字节，均不计通过。
LA musl脚本0、20条计时，诊断7个SIGSEGV及2项相同stdio缺口。
RV glibc在120秒外层诊断窗内未完成，原/诊断都只有3条计时且已有真实失败；
LA glibc原入口结束、20计时/7次故障输出，诊断版本在同观察窗未结束。
该观察窗不是官方逐项期限；不将诊断扰动或未完成直接当新内核回退，也不拼接模式填补未运行项。

原始栈帧约80KB/260KB超过64KiB；RV旧musl的clone SP低位8被通用16字节检查拒绝；
LA的50线程负载在64项VMA处失败，任务槽观测仅38。glibc线程分配反复请求被拒的64MiB映射，
但大块malloc能经较小mmap超过32MiB brk上限，不能仅靠上限推定分配失败。
smaps缺失的0统计不可用；clone3的ENOSYS已有220成功回退，不单列为致命点。
具体失败、未到达身份、采样限制及后续修复见[合作计划第14.6节](https://github.com/sevailen/Whu-os/blob/5bd0604392247698a649c4f132ba6460e9f3b70d/docs/plans/next-stage-linux-compatibility.md#146-p40首轮诊断与续接2026-11-19)。
证据`logs/run/p4-libcbench-20261119-03/verification.json`及`items.json/items.csv`，归档输入SHA与环境命令见同目录；
本批诊断完成不等于完整P4或libcbench通过，尚未接入自动提交入口。

## libcbench默认提交接线（P4-ENTRY）

381项正式产品输入归档为`logs/run/submission-docker-iu8gfkj_/source.tar`，SHA256
`8b82cfb521d69733500b510476578ed1e857d68b4245968483d642dc40bcbfee`。
两架构source-only双构建、产物替换/增量一致、平台磁盘顺序、无输入串行五套件、自然关机与源盘SHA检查完成。
正式四组合各27条原标签及正计时、真实shell/launcher0、后代闭合和卸载/删除自建目录均核验。
原套件的1252身份和1544断言零回退、零新增；libctest792/868、76真实FAIL、0未运行/初始化阻塞，
原评分1452/1544，严格CLI仍1。四个glibc取消点保留原第141行FAIL。

证据根`logs/run/p4-submission-20261121/`：`verification.json`总收据，
`platform-comparison.json`原身份/原评分；`narrow-negative-evidence.tgz`为4组真实launcher及18异常检查。
`observation-evidence.tgz`为同一产品归档加私有诊断后的两个libc组：四组合共108项原负载，
实际创建量按RV/LA原差异核对且零失败，两项stdio各写/读5,000,000字节；没有重跑旧四套件，
不把该诊断冒充第二次完整默认链。`observation-details.json`保留LA musl的23条首次固定NONE mmap拒绝与正常回退，
以及smaps未支持；它只跟踪benchmark任务，不与上一批全进程26条记录合并，不宣称零错误。

本批内核源码不变；正式ELF的全部可装载段与已验收P4一致，全ELF散列的非装载差异另记，
旧入口19/19保留为原快照证据，未说成本轮新执行。测试仅用规定镜像ID与QEMU9.2.1、1CPU/1GiB及snapshot。
正式QEMU墙钟约RV462秒、LA518秒（1秒退出观察精度），只作预算；服务器总时限数值仍未知。
初次编译告警和诊断工具导入/后处理错误保留且不计通过；未改官方盘、原脚本/ELF、循环、线程数或5秒原runner。
线上回执仍587；未提交、合并或推送本批成果。下一步规划与边界见[合作计划14.14](https://github.com/sevailen/Whu-os/blob/5bd0604392247698a649c4f132ba6460e9f3b70d/docs/plans/next-stage-linux-compatibility.md#1414-默认libcbench提交接线2026-11-21已批准实施)。

## P4文件负载与资源收口

最终已测代码快照379项输入，SHA256为
`1c92ec9939c24f95b102f1b7b182a548de920a32cbda0457af880e64d0beab8e`。

验收后只更新vendor README的状态/链接，交付文档差异另记`delivery/documentation-delta.json`；运行源码未改变。
证据根为`logs/run/p4-resources-20261120/`，`final5/source.tar/source.json`包含本轮未提交源码，
`rlimit2/targeted-evidence.tgz`为相同源码的32专项与40个原身份窄测。
`final5/bench-results/`、`semantic-audit.json`为八轮原入口及108条原RUN的独立工作量核验：
线程创建量保持原RV/LA差异且零失败，两项stdio各读写5,000,000字节，27条计时均为真实正值。
LA musl的受保护brk区域固定NONE请求仍拒绝，库正常回退，未将错误数伪报为零。

同源入口19/19见`logs/run/firmware-validation-zqwbfpve/`，总收据为证据根的`verification.json`。
同源无输入平台见`logs/run/submission-docker-d3t7orxc/`，两架构均正常关机，源盘散列不变，
源码379项与final5逐项一致。逐身份/原评分见证据根的`platform-comparison.json`：
1252身份、1544原断言零回退；868项792通过/76原FAIL/0初始化阻塞，原评分1452/1544。
`retained-libc-defects.json`保留四个取消点到达原第141行的记录。严格CLI仍为1，未抹去FAIL。

final4的旧平台候选完整失败记录在`logs/run/submission-docker-m_0zvrla/`：
每架构musl213、glibc179为setup-blocked，4/38为FAIL；这是512KiB默认栈引出的真实设置缺口，
修复后使用独立整轮验证，没有隐藏诊断或改评分器。早期夹具错误及编译失败不计通过。

文件合同专项为`e11/retained-evidence.tgz`的双架构完整IO/ENOSPC/回收及冷启动；
`final/retained-evidence.tgz`为读写/FLUSH与真实释放后close报错的私有注入、租约及e2fsck。
RLIMIT前的95公共专项与32/56生命周期另见`final4/`；它们与最终源码的差异单列，未拼成同一轮成绩。
仅使用规定Docker镜像ID `sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`
及QEMU9.2.1；原生专项128/256MiB、1/4CPU，原入口与平台1GiB/1CPU。命令、工具、盘与版本均随收据保存。
`smaps`、新后端exec/mmap、完整软链接与socket未因此开放；独立libcbench不冒充已接默认提交或新线上得分。

## P3源码展开资源（E76）

373项产品源码及mode归档SHA256：
`c15a72a74681e1b90bf2cb30c9aee4286c043859c49109efaf5f8f86c5624454`。
相对E75只修改`Makefile`和`user/linux_libctest.c`，新增`user/runtime/`下32份源码/许可/清单/构建文件。
固定GCC13.2 C unwinder离线构建，RV36864B、LA40960B，仅随linux_libctest安装到自有辅助盘；
原盘、原脚本、runner及5秒期限不变，不使用预编译工具链库或展开stub。

| 验证 | 实际结果 |
| --- | --- |
| 默认/选装、缓存、复现与失败恢复 | 双架构通过；损坏/缺标记重建、真实编译失败不发布成功、重试恢复 |
| LA默认原生盘容量 | 仍余334KiB；选装launcher与展开库后余279KiB，未改变文件系统几何 |
| 私有资源/生命周期矩阵 | 双架构1/4CPU共36项通过；含真实ENOSPC、借用、身份替换拒删与未知后代defer；不计官方分母 |
| 完整平台与原评分 | 792/868；1252原身份及评分断言零回退、4增益；严格CLI仍退出1，真实FAIL保留 |
| 同源专项及入口 | 54条专项、4组真实ext4映射、32场景exec/信号、56场景futex生命周期及公开入口19/19均通过 |

证据根为`logs/run/p3-cancel-resource-hxa2abbt/`。构建见`candidate1-results/build-validation.json`，
36项见`resource-negative-results/verification.json`，完整原身份和原评分见`final-comparison.json`。
运行复用规定镜像`zhouzhouyi/os-contest:20260510`，镜像ID
`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`；全部新增客体测试仅用QEMU9.2.1。
最终汇总见`verification.json`，原始收据见`final-results/verification.json`；373项内容/mode与归档一致，
两架构官方盘前后SHA一致。命令及工具/资源绑定见`environment.json`、`final-driver.py`和逐项`*-command.json`。
首轮私有inventory的旧inode宽度检查器错误保留，修正后有效结果见`candidate1-resume.log`；
Linux-user参考单列，不计WHU通过数。该批保留原P3失败边界，不自动转入P4/lwext4公共接线。

## 分段交付绑定（E77，非完整平台重跑）

分段提交按各自暂存树独立取源码：robust、内部信号、映射资源及只读等待四批各完成
双架构构建与1/4CPU对应专项；展开源码单独离线构建两架构库，大小/SHA与E76一致。
接线批次重新source-only `make all`，双架构原musl/glibc dynamic argv均通过。
既有`vt_reset`纯格式差异未纳入提交；发布树双架构内核全部ALLOC段的地址、属性、尺寸及字节
与E76内核相同，证明该格式差异不影响交付代码。源码相同与二进制等价检查不冒充一次新的完整平台实跑。
最新792/868仍只对应E76，原四个取消点FAIL及完整P3未完成状态保持。
分批提交、暂存树、独立命令、作者及发布SHA绑定见`logs/run/whu-p3-publish-ek7_ucik/verification.json`。

## 剩余PR最终整合（E73，D250；约定验收完成、已合并）

250项产品源码及权限归档SHA-256：
`1cef80a46a912b82c956d19da8e7bf634f2116d75857337af82521ec3c973607`。
保留当前P2并行/组生命周期，采用#4真实匿名DONTNEED及ENOMEM/EAGAIN、#7独立exec/信号矩阵，
并适配#8持久futex等待、真实key引用与获准的最小REQUEUE3/131。未扩大到CMP_REQUEUE/PI、
robust、取消、socket；不宣称完整P3完成。#5/#6因P2已替代而关闭、未Merged。

| 验证 | D250实际结果 |
| --- | --- |
| 公共futex及REQUEUE | 双架构1/4CPU四组启动+probe全部通过，源码清单精确250项；真实入睡/迁队、计数/错误、mask/原期限、跨mm原生SHARED及current key pin回收 |
| futex exec/STOP生命周期 | 56场景+8启动通过（原36+新20）；同节点、原WAIT参数/期限和真实target key见证；ABORT领取迁队后WAKE/到期，COMMIT清理，STOP/CONT恢复 |
| 原条件变量窄诊断 | 双架构musl两模式cond/cond_smasher共8/8；仅私有launcher白名单/选择器扩展，原ELF、runner5秒及断言未改，源盘散列前后一致 |
| exec/信号矩阵 | 32场景+8启动通过；公开/私有用户ELF一致，生产无测试hook |
| 完整入口 | 19/19；含双架构默认盘原usertests及既有采样，不作性能改善结论 |
| 完整平台 | 736/868 libctest；132真实FAIL保留，严格CLI仍1；基本/BusyBox/Lua全部原记录及语义保持 |
| 逐身份与原评分 | 原1252身份和basic原断言零退化、18增益；1396/1544参考重放，不是新线上得分 |

本轮Docker固定为`zhouzhouyi/os-contest:20260510`，实际镜像ID：
`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`。
只用QEMU9.2.1，RV二进制SHA为`21636c04ee2c84ffaaff2b3be8ce083e1f26bd2ee68e762202c1aa280dcc4e25`，
LA为`8942b2e0de8b16c533955d21e20bf5d65ba8910040937514f293a0f6a6c4901e`。
公共probe及两矩阵覆盖1/4CPU、256MiB；原cond诊断为1CPU、RV128MiB/LA256MiB；
完整入口沿原矩阵、原usertests240秒；平台1CPU/1GiB，各case原5秒。官方源盘只读，
原生盘独立snapshot；源盘前后SHA和增量四产物均一致，未修改原测试/评分器。

复现沿用`SMOKE_TEST_PROGRAMS=linux_futextest`与`docker-smoke.sh`，
两个矩阵的`--source`指向同一D归档并用`--cpus 1 4`；随后串行完整入口和
`docker-submission.sh <RV官方盘> <LA官方盘>`。设置QEMU9只读工具卷、实际Docker客户端
及两条QEMU二进制路径；完整argv、资源、时间和日志统一在E73收据。
冻结D内容/权限精确绑定执行源码；入口运行时清单249项漏mkfs.c，由250项完整归档和
执行前后绑定补齐，未伪称清单覆盖它。C阶段专项只作为C证据，不算D新验收。

独立PR7完整验收曾因用户批准统一D修复而停止，仅停止自有容器并保留当时日志，
记superseded-cancelled、不是内核FAIL，未启动其平台测试。最终采用上述D完整验收。
源码及约定验收均完成，交付`5021055`。原PR #4/#7/#8已由GitHub确认Merged，
#5/#6为被当前P2替代而关闭、未Merged；未强推、未删除分支。下一批合作方案另待审阅。

## 剩余PR候选完整试验（E72，C250；验收未通过）

源码250项内容/权限归档SHA-256：
`26c77dc4ef63a8196f92eac5f7b85709fe48ec001f4f13a721ad5cc2de418ac9`。
本候选包含#4的匿名DONTNEED/分配错误与#7测试适配，再接入#8初始futex；当时未包含REQUEUE。
仅QEMU9.2.1、固定Docker镜像ID与既有只读官方盘，平台双架构各1CPU/1GiB，原5秒预算。
官方源盘前后散列一致，增量四产物一致；原1252身份及评分器逐项重放，未改原调用/断言。

| 验证 | 实际结果与版本 |
| --- | --- |
| #4 VM/分配窄验 | B各7/7、C各3/3；含ENOMEM、真页回收与64轮双worker同页首次缺页；见原快照收据 |
| #7 exec/信号矩阵 | 原245快照及C250分别32场景+8启动全部通过；公开与私有ELF相同，生产无插桩 |
| #8公共futex | B248双架构1/4CPU通过；C250四核组合回归也通过，覆盖真实入睡后clear-TID WAIT=0 |
| #8 exec/STOP | C250双架构1/4CPU共36场景+8启动通过，检验原节点/期限与资源恢复 |
| 最终组合 | C250双架构各21/21，含P2、VM、文件/信号/时钟及futex；选装盘不代替默认盘usertests |
| 完整入口 | C250 19/19，包含默认盘双架构原usertests及既有采样；不作性能增益结论 |
| 完整平台 | C250 libctest728/868；14个旧FAIL转PASS、4个旧PASS转FAIL；原评分1388/1544，逐身份验收拒绝 |

两架构均为musl204/217、glibc160/217；musl的static/dynamic `pthread_cond`都真实timeout。
每架构其余增益为musl dynamic tls_get_new_dtv，glibc两模式iconv_open/iconv_roundtrips及
pthread_condattr_setclock，共7项。增益不改变4项回退的阻塞地位，完整pthread仍未完成。
basic原断言各102/102，BusyBox原记录55条/原评分各54/55，Lua各9/9保持。
参考评分1388不是新线上分数；最新线上仍为587。

原G0条件变量实调用需要REQUEUE；已批准将最小3/131作为#8合并前置，修复后另冻新快照验证。
C250失败整轮与后续修复结果分列，不用未来重跑回填。首次比较工具提前读取尚未写完的host
散列收据而失败；等待整轮完成后重新比较，源盘并未改变，失败工具收据仍保留。
完整入口运行时散列含249项产品及两份无关pycache、漏列mkfs.c；250项冻结归档与执行前后
产品绑定补齐，未声称该运行时清单全覆盖。未把其他分支或QEMU10历史结果计入本候选。

复现使用已有`firmware-entry-test.sh`、`docker-smoke.sh`、`exec-signal-matrix.py`、
`futex-exec-matrix.py`及`docker-submission.sh`，设置QEMU9只读工具卷与两个二进制路径。
完整命令、时间、image/输入/源码散列、资源及原日志在E72收据；原生盘为独立snapshot。
当时#5/#6已关闭为被P2替代、未Merged，#4/#7源修复已推送；其后统一整合结果见E73。

## P3线程批次（E74，F3）

起点`a196966`，未提交源码归档`logs/run/p3-threads-7uj311qe/final3-source.tar`，341文件及mode清单，
SHA-256=`517872261d5e980d0fea038b82ab4322da04bdfc064fc927b261e3d9801d658b`。
固定Docker镜像ID与QEMU9二进制SHA沿用E73所列值，并在本批实测重新核对。
复用既有空闲容器；官方盘只读提取为核验SHA的输入副本，guest始终snapshot，前后散列相同。
平台采用同一源码的源码构建、旧产物覆盖、双架构导出与增量散列核对，再运行原submission.py，
保留原无输入串行清单、磁盘顺序、1CPU/1GiB和自动关机。
原docker-submission.sh仍是新建容器入口，本轮以显式docker exec执行等价内部步骤，不宣称包装脚本已支持复用。

- 非PI robust99/100、退出/exec原子owner-death、内部32/33及MAP_STACK/运行目录前置已实现。
- 双架构1/4CPU共54条raw线程/信号/VM专项命令通过，含坏链/pending/真实唤醒、普通与非leader exec、
  clone/退出/资源耗尽、TLS/多核并行、guard/mprotect/discard和未知flag拒绝。
- exec/信号32场景、futex/REQUEUE/暂停56场景分别通过，各8次启动；私有插桩仅在离线副本。
- 两架构basic各64程序、BusyBox各两组55记录、Lua各两组9脚本和libctest各434身份完整结束。
  严格平台driver仍返回1，因为原libctest仍有82个真实FAIL；shell/launcher/lifecycle均通过。
- 正式逐身份及原评分重放见`final3-comparison.json`；1252身份、1544原断言零退化，50增益。
- 完整入口首次驱动误保留私有快照cwd，已中止并排除；从匹配F3的未插桩产品快照重跑后19/19通过，
  包括双架构原生usertests、单/多核、负向、服务与原性能门槛。公开版证据在`public-entry/`，被排除现场另存。

F2为补MAP_STACK和目录前置之前的完整候选，746/868、10增益、零旧PASS回退，证据另存，
不将F3结果倒填该轮。更早的编译/旧边界断言修正也保留原日志。
F3专项和平台证据在`logs/run/p3-threads-7uj311qe/`，原测试脚本和评分器未放宽。
动态TLS资源诊断的原调用与RANGE-FAIL在`tls-diagnostic3-results/`、`tls-diagnostic4-results/`；
这些是带明确source-delta的私有观察副本，未计作F3产品通过，也未更改F3整轮失败记录。

## 本轮PR #3文件同步整合（E71，快照J）

交付提交`aa26609`，产品243项内容及权限归档SHA-256：
`3990322d24be92fe130580e94e775b96440f289d42c0a7e86156870dfd60c5e4`。
原PR已合并到`xv6-test`；本轮用户明确免除队友review，保留提交历史及指定身份，本轮未强推或删除分支。
修复跨mm的SHARED缓存同步、稀疏截断与P2无分配exec预检适配，以及只读fd/负length错误分支。

所有新增实跑仅使用QEMU9.2.1及Docker镜像
`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`。
专项为双架构4CPU、RV128MiB/LA256MiB；持久化/错误场景为4CPU/256MiB；平台为1CPU/1GiB。
完整入口使用既有单/多核矩阵与原240秒usertests预算。源盘只读、增量四产物等价、原5秒用例预算均核验。

| 验证 | 本轮实际结果 |
| --- | --- |
| 文件/映射/线程专项 | 两架构各16/16（含启动）；原mount/pread、跨mm同步、RO稀疏、mprotect/exec及P2线程模式 |
| 完整入口 | 19/19；含双架构默认盘usertests、启动/服务、负例及既有性能采样，不作性能提升结论 |
| 冷盘持久化 | 两架构通过；另一mm持有脏映射时fsync，SIGKILL本QEMU，新进程读同一私有可写盘逐字节一致 |
| 因果负例 | 同测试ELF仅移除inode缓存同步，两架构均在预期字节断言真实FAIL并exit1；不计官方PASS |
| FLUSH错误 | 真实QEMU blkdebug注入flush_to_disk EIO，未改内核；fsync/fdatasync均真实返回-5 |
| 写回失败与回收 | 真实填满native盘后重复EIO/失败munmap保留内容；释放空间重试成功，Cached与临时引用回到基线 |
| 完整平台与原评分 | 718/868 libctest、1252身份零退化/零增益；原评分1378/1544，basic各102/102、BusyBox各54/55、Lua各9/9 |

持久化是QEMU进程冷重启证据，不外推主机断电；当前设备均协商FLUSH，未协商特性分支仅静态核对。
native底层数据I/O沿用原故障模型，不能宣称所有设备错误均转errno。纯只读缓存不分配块，
`may_dirty`是生命周期内的保守标记；同步不提供并发写的原子文件快照。
入口旧脚本的运行时散列清单漏记未改动mkfs.c；实际tar输入包含它，冻结归档及执行前后源码绑定补齐，未伪称清单全覆盖。

复现按[平台契约](platform-submission.md)选择QEMU9卷与两个二进制，并设置实际Docker客户端：
`bash scripts/boot/docker-submission.sh <RV官方盘> <LA官方盘>`；
专项使用`SMOKE_TEST_PROGRAMS='linux_pread linux_preadtest linux_mounttest linux_synctest linux_threadtest'`
配合`docker-smoke.sh`、4CPU和对应只读官方盘，完整命令/资源/日志见E71收据。
冷盘/FLUSH/ENOSPC及逐身份评分对照使用同证据目录的私有runner，未改官方盘或评分器。

## 历史整合回归（E70，快照I）

该历史快照242项产品源码归档SHA-256为`f158701aadb75e663b1513bf5f415d8bae17af3c73f24114833e037bc7dc861c`。
远程清TID helper按P2合同统一用于退出和成功exec；新增68与mount专项已接入，不接入stage/p1—p6链。
所有实跑绑定I源内容/权限、固定Docker镜像ID、CPU/RAM与真实磁盘；环境启动失败单独记录，未当内核失败。

| 验证 | 本轮结果与边界 |
| --- | --- |
| pwrite/native/FAT/raw与原linux_task | 双架构8/8，含启动；新clear-TID子入口安全调用，原断言保留 |
| 官方mount/umount专项 | 双架构8/8，同guest重复挂卸；不代替真实后端专项 |
| G4/映射故障、晚清TID、PID1 | 110/110、24/24、2/2；原资源/磁盘断言保留 |
| 同mm真正并行 | 双架构新纯版/见证均64轮且低于50ms；历史同ELF负例另列 |
| 功能机制70项 | 同源分组复核70项通过；首轮LA137真实失败未回填，根因未证实 |
| 默认原生/入口 | RV通过；LA原生及入口首轮均240秒超时，入口首轮18/19 |
| LA同配置原预算复核 | 4CPU I228.873秒、S232.391秒；12CPU I221.318秒，均在240秒内通过 |
| 完整平台 | 最新串行两版均718/868；首轮716/717另存，原5秒预算/CLI1/源盘SHA检查均保留 |

LA137首轮在500ms等待后的mask/pending断言失败，初次未采到具体数值；原ELF复核、
私有时序诊断与新跑旧S控制均未重现，不能称已修复。复测保留500ms与1.5秒原守卫。
LA usertests首轮最后unlinkcwd已OK，但未在240秒内打印总通过；4/12CPU同预算隔离复测通过。
输出区间与源码表明countfree的统计发布开销值得后续测量，未证明它就是首轮超时根因，未实施性能优化。
setvbuf窄诊断之后，两版完整平台在无其他guest/build并发时串行实跑并各获718/868；
两架构内核及辅助盘四产物与首轮I的SHA全部相同。新完整结果单列，不回填首轮FAIL。
这些项目复核、窄诊断与官方整轮分开，不用局部PASS提高正式成绩。

## 历史P2项目回归（E69，最终S）

本节记录最终S的raw ABI/项目诊断，不加入上表官方分母。241项产品源码归档SHA-256为
`b2036795de4067ec30e32f4dd41a0bbce08e3d538e38f0ea5da2fa1d7b8c676b`。
最后三文件修复后重新运行专项、原生、入口和两版平台；没有借用B/R的通过数。
每份诊断保留固定源码、私有补丁、实际命令和镜像ID；插桩未进入产品。

| 验证项 | RISC-V | LoongArch | 证据 |
| --- | --- | --- | --- |
| 单/四核10模式raw线程 | 20/20模式+2启动 | 20/20模式+2启动 | E69；clone、清TID、退出、exec、耗尽、信号、VM及组统计 |
| 同地址用户复制/撤映射竞态 | 通过 | 通过 | E69；短前缀、EFAULT及逐次字节守恒 |
| USED发布取消与回收 | 32组/64次取消 | 32组/64次取消 | E69；空闲页/进程数稳定，三轮槽容量恢复60 |
| 文件SHARED组exec及故障回滚 | 40/40 | 40/40 | E69；零空闲磁盘块、晚清TID、预提交EIO与尾页append |
| 外组内核晚清TID因果对照 | 新S12/12；旧R2个真实FAIL | 新S12/12；旧R2个真实FAIL | E69；同一用户ELF、独立mm/OFD落盘读回、跨块/跨页/alias及资源恢复 |
| FIXED三类原故障断言 | 15/15 | 15/15 | E69；各5轮，页/PTE/VMA/引用/偏移/重试断言保留 |
| PID1非leaderexec与孤儿回收 | 通过 | 通过 | E69；最终S双架构4CPU、旧init槽复用及孤儿wait |
| 六类等待的exec续接/真实信号/COMMIT | 单/四核通过 | 单/四核通过 | E69；原期限、remaining、mask及poll保存页回收 |
| 同mm真正并行 | 通过 | 通过 | E69；S新纯版/见证均64轮且小于50ms，CPU/cookie/TF/CSR正确 |
| 原133/137/prlimit/proc专项 | 4/4 | 4/4 | E69；原消费者及运行器未改，时限和load断言保留 |
| 原生usertests | 4/8CPU通过 | 4/12CPU通过 | E69；默认盘保留writebig，完整入口19/19 |
| 完整NX故障投递 | S通过 | 未重跑已知环境阻塞 | E69；本轮LA覆盖mapping；历史B的PNX寄存器证据另存 |

功能机制统一70/70（56模式+14启动），G4/FIXED统一110/110；外组晚清TID另计24个S场景。
旧R因果负例在资源/guards稳定后读到真实非零TID并失败，S复核copy_seq后重刷并读到0。
并行旧75b内核约11秒的负例是历史R执行，按每架构用户ELF字节相同明确复用；S正例/见证为新跑。
E59派生归档的tar头不同，但241项内容及权限相同，不能据此声称所有tar字节相同。

旧候选保留真实失败：native收缩边界曾使lazy_copy失败，修复后按原断言通过；
旧THREAD拒绝、OOM错误折算及exec执行者清TID预期已按冻结契约精确更新。
历史B的LA稀疏专项初次60秒预算超时，隔离延长诊断预算后通过且空闲页64541前后一致；
S默认原生已重新通过，未延长官方libctest的5秒预算。完整LA保护的历史B环境取证显示
实际PC停在NX页，沿用已有PNX限制，不计S的完整NX通过；本轮LA使用现有mapping范围。
历史mapping初跑遗漏官方盘导致资源缺失，补挂只读盘后通过；S原生也挂只读官方盘重新通过。

## GitLab 十一套件试测候选（2026-11-30）

GitLab `whu-os` 的提交入口按 basic、BusyBox、Lua、libctest、libcbench、iozone、iperf、
netperf、LTP、lmbench、cyclictest 执行。LTP 沿用已审核的 169 条官方盘命令。两种 libc
均保留原工作负载，libctest 的 glibc 组仍按既有线上规则处理。
[构建与运行契约](platform-submission.md#自动执行)

独立 LTP 复核中，两架构、两种 libc 均记录 169 个退出状态。原 `linkat02` 的超容量
预分配请求返回 ENOSPC，保留用例失败并继续后续命令。两组 glibc 的 `write01`
仍有原时限超时。正式套件接力由 LTP 独占、回收 p3 后再交给 lmbench。

独立 cyclictest 双架构的启动器均完成回收，底盘散列一致。LA musl 的原程序仍在库内
调度参数查询失败。RV musl 有压力的 8 线程场景在整组时限内未完成，回收后继续运行 glibc。
双架构 glibc 均有四场原采样，原压力程序未给出 `Time:`，由启动器补充回收，严格验收保留失败。
证据在 `logs/run/online-cyclictest-20261130/integrated-target-aiY3qumF/`。

首个公开试测提交 `15d07f1` 的 LA 原生 p1 初始空闲 58 块。glibc BusyBox 递归读取原盘目录时，
可写层目录材料化耗尽 p1，Lua 和 libctest 随后因 ENOSPC 提前结束。`1ff97b2` 仅省去提交盘内原生
用户程序的 DWARF 段。RV 与 LA 的初始空闲分别为 1146、938 块；两架构各 59 个用户 ELF 的入口、
ABI 和实际装载段一致。四个 BusyBox 组的 55 条盘内命令及补充语义均通过，LA 越过原中止位置。
初次与增量构建的四产物散列一致。失败原日志和复验分别在 `logs/run/submission-docker-2pg1voib/`
和 `logs/run/submission-docker-j5fr11hi/`。

GitLab `whu-os` 已核对为 `1ff97b2`。该提交的 443 个归档构建输入与 Git 对象逐字节一致。
修正版联合轮两架构均完成前八套件及两组 LTP，LTP 四组共 676 个退出，公开评分器重放
1407 原始分。两台均进入 lmbench 后 Docker Desktop 停止，未取得本轮 lmbench、cyclictest
或整机自然关机判定。恢复原容器后导出了中断前的原串口。源码与产物散列及重放结果在
`logs/run/full-verified-siNmWqVa/`。

同提交的第二次本地联合轮完成录制。LA 在 3981.165 秒关机，22 个分组闭合，两组 lmbench
均有 24 条输出和 36 个字段。RV 在 5668.001 秒关机，超过 4200 秒本地窗口，musl lmbench
有 23 条输出和 28 个字段，glibc 为 24 条和 36 个字段。RV musl cyclictest 的原压力 P8
触发外层看门狗，glibc cyclictest 未启动。原八套件的 1436 个结果身份和判定与先前归档一致。
LTP 四组各 169 个退出，公开重放为 336／340／356／336，共 1368 原始分。
完整本地记录在 `logs/run/submission-docker-l7f8m7t9/`。

## 最新线上回执

<a id="gitlab-eleven-online-1801"></a>

### iPerf 调优期间的 LTP 增分记录

最新线上总分为 **1801.4074000751937**，比 01:57 归档的回执高 **51.233804 分**。LTP 原始分从 **1619 升到 2150**。其中 glibc 两架构合计 1081，musl 合计 1069，按平台规则折算为 293.913105 分，比上轮多 56.231173 分。其余套件合计 1507.494295 分，复算与总表一致。[公开总分聚合代码](https://github.com/oscomp/autotest-for-oskernel/blob/d1bb3a3c4b27274e196a2648518525c1a304e339/kernel/postwork.py#L229-L246)

| 测试点 | glibc-la | glibc-rv | musl-la | musl-rv | 总分 |
| --- | ---: | ---: | ---: | ---: | ---: |
| basic | 102 | 102 | 102 | 102 | 408 |
| busybox | 54 | 54 | 54 | 54 | 216 |
| cyclictest | 4.461141340103252 | 4.0 | 0.0 | 4.0 | 12.461141340103252 |
| iozone | 20.0 | 20.0 | 20.0 | 20.0 | 80.0 |
| iperf | 6.0 | 6.0 | 6.0 | 6.0 | 24.0 |
| libcbench | 33.017487274533075 | 28.945668851375547 | 29.930067486034197 | 27.066485234183602 | 118.95970884612643 |
| libctest | - | - | 217 | 216 | 433 |
| lmbench | 39.81252446239205 | 39.33876090739513 | 39.89037742610139 | 39.513784860286194 | 158.55544765617475 |
| ltp | 547 | 534 | 538 | 531 | 2150 |
| lua | 9 | 9 | 9 | 9 | 36 |
| netperf | 5.445564516129032 | 5.035087719298246 | 5.037344705186354 | 5.0 | 20.51799694061363 |
| 总分 | 820.7367175931574 | 802.3195174780689 | 1020.8577896173219 | 1013.5802700944698 | 1801.4074000751937 |

本地合并实验中，四组 LTP 都执行了 173 项，原始分合计 2193。同一份 173 项清单在队友的本地验收已经得到 2192 原始分。队友从 172 项扩到 173 项时，`waitpid01` 在四组恢复 504 分，新增的 `getrlimit02` 一共得 8 分。这些是有逐项记录的 LTP 变化。最新线上总表未附被测提交号、时间及串口，无法用它确定线上新增的 531 分分别来自哪些用例，也无法归因到 iPerf 调优。[队友本地 LTP 验收](#ltp-core-limit-20261201) · [iPerf 实验合并验收](https://gitlab.eduxiji.net/T2026104869912830/Whu-os/-/blob/826c68d8fb98bc976e8b0cff993e746a048e49b3/docs/spec/official-test-status.md#2026-12-01-iperf-与队友十一套件入口的合并验收)

iPerf 本地正式入口复算为 30.391959 分。最新线上回执四组各 6 分，合计 24 分。要定位这 6.391959 分的差异，需核对被测提交和各场的接收端吞吐。

<a id="gitlab-eleven-online-20261201-0157"></a>

### 2026-12-01 01:57 归档的 GitLab 十一套件回执

用户成绩表及 Windows 下载中的 RV、LA 两份串口已归档至
`logs/run/gitlab-online-20261201-0157-TjnaXP9Z/`。串口记录双架构各 1 CPU、1 GiB，
官方盘 x0、辅助盘 x1。测试客体时间晚于 00:47 核验的 `whu-os` 发布提交
`82057fdde34ee4890013f0065b745ecc2ed5b5d6`，四组各 170 个命令的顺序与已发布候选
逐项一致，含 `faccessat201`。平台回执未附构建提交、产物散列或 QEMU 版本。

运行 `python3 -B logs/run/gitlab-online-20261201-0157-TjnaXP9Z/replay.py`，以公开评分规则
`d1bb3a3` 核对两架构各 948 行成绩明细。LTP 的 musl、glibc 原始分分别为 809、810，
折算合计 237.681932 分。其余套件合计 1512.491664 分，总分 **1750.173596**，
比 11 月 30 日 22:00 轮增加 271.555254 分。

| 回执 | RV musl LTP | RV glibc LTP | LA musl LTP | LA glibc LTP | LTP 原始合计 | lmbench | cyclictest |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 11 月 30 日 22:00 线上 | 401 | 0 | 407 | 96 | 904 | 0 | 0 |
| 12 月 1 日 01:57 归档线上 | 395 | 399 | 414 | 411 | 1619 | 158.182501 | 13.451033 |

四组各记录 170 个真实退出，LTP 启动器均退出 0。四组 `link05` 都在原 30 秒时限退出 137，
随后清理并继续执行。RV 两组的 `times03`、RV musl 的 `umask01` 也超时。相对同源码
本地完整轮的 1647 分，少 28 原始分，来自两项 `times03` 各 12 分、RV musl
`umask01` 1 分，以及 RV musl、LA 双 libc 的 `link05` 各 1 分。四组 `dup202`
和 `faccessat201` 均退出 0，原始串口无连续 `execve EIO`。

两架构均记录 22 组开始、结束和关机。四组 lmbench 启动器均退出 0，LA glibc `lat_ctx`
缺 24、32、64 档原输出，其余评分字段有正分。cyclictest 四组均完成清理，LA musl
四场仍为零分。iperf 四组共 24 分。逐项核对、源盘串口和评分输入散列见同目录
`comparison.json` 及 `inputs.sha256`。

<a id="gitlab-eleven-online-20261130-2200"></a>

### 2026-11-30 22:00 GitLab 十一套件试测

附件成绩表和 Windows Downloads 中带 `(3)` 的两份原始串口已归档到
`logs/run/gitlab-online-20261130-2200-lSsqJfLo/`。串口记录双架构各 1 CPU、1 GiB，
官方盘在 x0，辅助盘在 x1。客体时间为北京时间 21:28，运行晚于 21:24 核对的 GitLab
`whu-os` 发布提交 `6958a72`。新增的 LTP 诊断也与该候选吻合。GitHub
`xv6-test` 的 `9cb6a21` 与其源码树一致。线上导出缺少平台构建 SHA、产物散列和
QEMU 版本，实际线上构建保留待绑定。

在仓库根目录用 `python3 -B logs/run/gitlab-online-20261130-2200-lSsqJfLo/replay.py` 离线重放。
公开分派和计分规则以 `d1bb3a3` 为基准，逐项核对两架构各 946 行成绩明细，含未启动组
的零分占位。输入散列见 `inputs.sha256`，逐项计分、启动标记和差异见 `comparison.json`。

| 回执 | RV musl LTP | RV glibc LTP | LA musl LTP | LA glibc LTP | LTP 原始分 | LTP 折算分 | 总分 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 11 月 28 日独立 LTP 候选线上 | 401 | 391 | 407 | 347 | 1546 | 229.274074 | 1560.829863 |
| 11 月 30 日 12:07 线上 | 313 | 0 | 82 | 0 | 395 | 66.049761 | 1399.523060 |
| 11 月 30 日 22:00 线上 | 401 | 0 | 407 | 96 | 904 | 136.666193 | 1478.618342 |
| `6958a72` 同源码本地联合重放 | 402 | 405 | 408 | 400 | 1615 | 237.229096 | 1785.420059 |

线上 LTP 的 musl 808 分与 glibc 96 分分别折算后相加。其他套件合计
1341.952148 分，本次重算总分比当天 12:07 高 79.095282 分。
两架构均闭合前八套件的 16 个分组，basic 408、BusyBox 216、Lua 36、musl libctest 434、
libcbench 123.368106、iozone 80。BusyBox 四组的 `kill $!` 均计分，旧清单的 `kill 10`
仍各为 0。iozone 的向量模式回退输出也被公开评分器计分，原向量调用继续记为不支持。
[BusyBox 评分身份](#busybox-kill-identity) · [公开总分聚合规则](https://github.com/oscomp/autotest-for-oskernel/blob/d1bb3a3c4b27274e196a2648518525c1a304e339/kernel/postwork.py#L221-L256)

- **RV LTP。** musl 169 条原调用均有退出。组末私有 `TMPDIR` 的回收子进程达到 15 秒时限，
  被终止后返回 137，p3 仍有 `whu-ltp-16814`，空卷检查报 `ENOTEMPTY`。本轮还记录
  `link05` 超时和 `linkat02` 创建测试镜像时的 `ENOSPC`。具体残留内容和回收耗时来源待取证，
  glibc 组未启动。串口见 `riscv-serial.txt` 第 6283–6295、7364–7371 行。
- **LA LTP。** musl 169 条原调用均有退出并闭合组。glibc 前 22 项合计 96 分，此后从
  `dup202` 起 147 次 `execve` 连续返回 `EIO`，子进程记录 127。组末卸载成功后删除
  原生 `/tmp` 挂载点也返回 `EIO`。该删除路径还要检查官方盘的下层同名项，现象符合
  x0 的后续查询持续失败。首个失败的块请求及状态待取证。串口见 `loongarch-serial.txt`
  第 7287、7682–7686、8123–8128 行。
- **与本地逐项差异。** musl 两组均只有 `link05` 的退出及计分不同，各少 1 原始分。
  RV glibc 未启动少 405 分，LA glibc 连续启动失败使 73 个本地正分项归零，少 304 分。
  两架构的 LTP 启动器均返回 2 并触发主动关机。排在 LTP 后的 lmbench 和 cyclictest
  均未启动，本地重放的两项合计 181.940210 分。
- **网测。** iperf 四组合各 6 分，合计 24 分。两种单路 TCP 的八个接收结果从上一轮
  314–354 Kbit/s 提高到 3.61–5.50 Mbit/s，公开评分器成功识别且各给 1 分。
  netperf 20 场均有实际输出和正分，合计 20.584042，上一轮为 21.176570，
  同源码本地联合重放为 26.969131。

<a id="gitlab-eleven-online-20261130"></a>

### 2026-11-30 12:07 GitLab 十一套件入口试测

11 月 30 日 12:07 下载的两架构串口均完成前八套件的 16 个分组，随后在 musl LTP 内中止，
记录 `runner exit=2; powering off`。远端 `whu-os` 在核对时指向 `1ff97b2`。
下载材料缺少平台构建提交、产物散列及 QEMU 版本。公开评分器 `d1bb3a3c` 与原计分表逐项核对，
原输入、SHA-256 和重放结果在 `logs/run/gitlab-online-20261130-nbh966cs/`。

| LTP 原始分 | RV musl | RV glibc | LA musl | LA glibc | 合计 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 11 月 28 日独立 LTP 候选线上 | 401 | 391 | 407 | 347 | 1546 |
| 本次版本的最终本地联合轮 | 336 | 340 | 356 | 336 | 1368 |
| 11 月 30 日线上 | 313 | 0 | 82 | 0 | 395 |

本次两组 musl 均缺 LTP 结束标记。公开分派器在日志结束时结算当前组，保留已经输出原生
`Summary: passed` 和用例结束行的得分。RV 启动 151 条，取得 150 个退出状态。
此前 `open04` 与 `times03` 超时后已回收。最后 `umask01` 在 8 秒用例时限和 2 秒回收期限后
未能确认后代闭合。与本地最终联合轮相比，150 条已结束用例的分数一致，后续未运行项合计少 23 分。

LA 记录全部 169 个退出状态。前 28 条进入用例，`execve01` 至 `writev07` 连续 141 条返回
127，合计比本地少 274 分，其中 `getpid01` 少 100 分。最后辅助 p3 报 `/tmp cleanup failed`。
启动器在 `execve` 返回时用 127 退出，串口缺少原始 errno。清理日志也合并了删除、目录核验及卸载错误，
因此具体出错环节待取证。此前 LA 的 p1 空间故障日志本轮未出现，两组 BusyBox 各 54 线上分。

两架构的 glibc LTP、lmbench 和 cyclictest 均未启动。LTP 原始 395 分按平台公式折算为
66.0497609583 分，其他套件合计 1333.4732989569 分，重算总分 1399.5230599151。
历史 LTP 线上 1546 原始分折算为 229.2740735001 分。本轮 iperf 24 场均有实际输出，
总分 16。8 场单路 TCP 的接收速率为 314–354 Kbit/s，超出公开评分器接受的输出单位范围。
两组 musl libctest 仍各为 217 分，glibc libctest 沿用原线上范围。

<a id="gitlab-2200-local-recovery"></a>

### 22:00 回执的本地恢复验证

基准为 `9cb6a2166e5707c350a9d757fb48a1249f02456f`。专项使用比赛镜像
`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`、
QEMU 9.2.1、单核 1 GiB、原盘 x0 和独立辅助盘 x1。各轮快照、命令与宿主检查见
`logs/run/online-recovery-20261130-QJNy4mPs/`。

- RV 将私有 x1 限为每秒 60 次写入。基准的原 `link05` 在 30 秒时限触发后退出 137，
  目录内有 1000 个硬链接名。清理在 15.164 秒内删除 455 项，之后超时，工作区残留
  549 项。此时 p3 仍有 30702 个空闲块。原 `linkat02` 请求的测试镜像超出 p3 容量。
  修复用成功的删除推进清理，限速复验的 musl、glibc 分别在 33.754、33.785 秒清理完成，
  两次 `link05` 均保留原超时和退出。常速复验中两组 `link05` 均退出 0，清理均为
  0.104 秒。两轮 p3 均恢复 30711 个空闲块、32757 个空闲 inode，根目录仅有 `lost+found`，
  且通过 `e2fsck -fn`。强制清理停滞时，15.128 秒触发终止，清理子进程退出 137，
  启动器报告残留并退出 2。收据为 `logs/run/ltp-rv-p3-recovery-H9xlZZhs/verification.json`。
- LA 自然短测的 glibc 原前 28 项全部启动，`dup202` 至 `dup207` 均退出 0。在
  `dup202` ELF 首个数据块注入单次 QEMU 后端 EIO，基准首个失败请求为扇区
  7960576、4096 字节，完成项 ID 0、长度 4097、设备状态 1。设备仅报告一次错误，旧驱动
  随后停用 x0。28 个实际退出逐项匹配线上同一前缀，`/tmp` 删除也返回 EIO。该对照
  绑定本地故障扩散路径，线上首个设备请求状态待平台实测。收据为
  `logs/run/la-x0-recovery-20261130-hotBS7Rw/read-witness.json`。
  修复后在同一扇区复验，第一轮仅 `dup202` 保留真实 `execve` EIO 和退出 127，
  后续用例继续执行。同客体第二轮 `dup202` 重新读入成功并退出 0。两轮启动器均退出 0，
  客体自然关机。三个短测的逐项核验见同目录 `verification.json`。

联合接力短测使用两项恢复修复，完整执行四组 169 项原 LTP，随后执行 lmbench 的首条原命令
`./lmbench_all lat_syscall -P 1 null` 及整组原 cyclictest。四组 LTP 启动器均退出 0，
与同源健康基准的 676 个身份逐项比较，退出、超时和公开评分无差异，四组原始分为
402／405／408／400。四次 lmbench 命令均有计时和 p3 清理回执，两个客体均进入两组
cyclictest 并完成清理及自然关机，RV 用时 426.339 秒、LA 用时 292.459 秒。
两份 p3 的空闲块、空闲 inode、根目录及 `e2fsck -fn` 均恢复到基准。
接力短测收据为 `logs/run/online-recovery-20261130-QJNy4mPs/handoff/`。

### LTP 的 faccessat2 扩容

双架构双 libc 短测原 `faccessat01`、`faccessat02`、`faccessat201`。
基准的 LA glibc 前两项有 5 条 ENOSYS 断言失败，其余三个组合前两项通过。
四组合的 `faccessat201` 均因系统调用 439 缺失退出 32。补齐 `faccessat2` 后，
四组合三项均退出 0，分别输出 3、2、7 条 TPASS，合计由 15 增至 48。
RV、LA 的私有 ABI 断言各 33 条全部通过。另测的原 `faccessat202` 在 bad-address
mmap 准备阶段退出 2，继续作为专项诊断。

正式清单加入 `faccessat201`，用盘内原 ELF、`faccessat201` 原参数行和 8 秒时限。
四份盘内清单均核对原 169 项的身份、顺序、参数和时限。整组看门狗按新增项的
8 秒执行和 2 秒回收增至 2510 秒。接口契约见[系统调用 ABI](syscall-abi.md)，窄测结果和实际
命令见 `logs/run/ltp-faccessat2-20261130-WrB9w1s9/`，清单对照及 178 项宿主检查见
`logs/run/online-recovery-20261130-QJNy4mPs/final/`。

<a id="ltp-expanded-20261201"></a>

#### 170 项清单的完整十一套件复验

冻结归档 SHA-256 为 `32be79f9ab1e58bcde0fcac5d083bc5abaf698677e7510fd31635e5b4dd080f6`。
正式入口 `WHU_SUBMISSION_JOBS=auto WHU_SUBMISSION_LMBENCH=1 bash scripts/boot/docker-submission.sh <RV盘> <LA盘>`
实际并发为 2，固件、磁盘顺序与工作负载沿用提交画像。四个构建产物在首次和增量构建时
散列一致。RV、LA 分别在 4196.726、3675.766 秒闭合 22 组并自然关机，QEMU 均退出 0。
四组 LTP 各记录 170 个退出并交接 lmbench。四组 lmbench 通过原输出和清理核验，两台随后
执行两组原 cyclictest 并回收 p3。严格驱动综合既有 glibc libctest、iozone 原向量模式及
cyclictest 的缺口退出 1，结果导出退出 0。

前八套件的 1436 个原结果身份与 1544 条参考评分断言逐项相同。LTP 公开重放从基准
1615 分增至 1647 分。新增项贡献 28 分，LA glibc 两项旧身份恢复 5 分。RV glibc
`link05` 在原 30 秒期限触发后退出 137，回收成功，本轮少 1 分。其余 673 个原 LTP
身份的退出、超时和判定一致。两张官方盘的快照写入均为 0，宿主和容器底盘散列一致。
两份 p3 通过 `e2fsck -fn`，恢复到 30711 个空闲块和 32757 个空闲 inode，根目录仅有
`lost+found`。

串行复核使用相同归档及正式轮的 RV 内核和 LTP 启动器，私有入口直接运行两组 170 项 LTP。
两组 `link05` 在原 30 秒期限内退出 0，两组启动器均退出 0。相比并行轮的 RV 两组，
340 个身份只有 glibc `link05` 的退出、超时和评分改变。串行原始分为 409／412，
194.052 秒自然关机，盘面及散列核验通过。收据为
`logs/run/ltp-rv-serial-u8icoCd0/output/verification.json`。

准确环境、构建归档、逐项对照和盘面见 `logs/run/online-recovery-20261130-QJNy4mPs/final/`，
其中 `batch.path` 指向正式验收原始目录。以上为本地复验。

2026-12-01 00:47（Asia/Shanghai）比赛 GitLab `whu-os` 已快进至
`82057fdde34ee4890013f0065b745ecc2ed5b5d6`，推送后重新核对远端分支。443 个发布构建输入
与本地完整复验逐文件内容和可执行位一致。随后取得[01:57 归档的线上回执](#gitlab-eleven-online-20261201-0157)。
发布收据为 `logs/run/gitlab-online-recovery-publish-20261201-zylZ5wsd/publication.json`。

<a id="ltp-create-mode-20261201"></a>

### 普通文件创建权限与 creat 扩容候选

基准为已发布的 `82057fdde34ee4890013f0065b745ecc2ed5b5d6`。四组合的原
`open01` 均因 `O_CREAT` 丢失 sticky 位退出 1。修复普通文件创建用的权限掩码和
原生 inode 持久化后，四组原 ELF 均退出 0，各取得 2 条 TPASS。新增的原
`creat01`、`creat03` 每组分别取得 6、1 条 TPASS。对照的 `chmod01`、
`open03`、`umask01` 逐项判定一致。双架构各通过 58 条私有 native／p3 检查，
覆盖 `umask`、特殊位、原 inode 重开与截断、访问模式、`O_EXCL` 和目录创建。
两架构自然关机，短测 p3 恢复空闲计数并通过 fsck，官方盘无写入。
[ABI 契约](syscall-abi.md)

四份官方盘清单核对原 170 项的参数、顺序和时限。新增两项各用 8 秒用例时限和 2 秒
回收预算，组看门狗增至 2530 秒。178 项宿主检查通过。短测命令和对照收据为
`logs/run/ltp-extension-harness-20261201-ap32zFQW/`，冻结差分及清单核对为
`logs/run/ltp-create-mode-20261201-EeH1TZZs/final/`。

完整十一套件复验使用同一份 443 个构建输入的归档，SHA-256 为
`f8b61d6861f4070cc4177e3a20a0baafa943faeec4b5dea6d2ef3c4d15bfc6c1`。
正式入口并行运行双架构 1 CPU／1 GiB，RV、LA 分别用时 3486.557、3353.044 秒，
各闭合 22 组并自然关机。四组共记录 688 个 LTP 退出，启动器均退出 0。与基准完整轮相比，
原 680 个身份无回退，`open01` 四组共增加 4 分，两个新增项共增加 28 分，RV glibc
`link05` 本轮完成增加 1 分。公开评分重放为 417／420／423／420，合计 1680 原始分。
前八套件的 1436 个原结果身份和 1544 条参考评分断言逐项一致，四组 lmbench 通过
原输出和清理核验，cyclictest 均完成交接及清理。严格驱动保留原 glibc libctest、
iozone 向量模式及 cyclictest 缺口，退出 1，结果导出成功。两张官方盘快照写入均为零，
两份 p3 恢复 30711 个空闲块和 32757 个空闲 inode，根目录仅有 `lost+found`，
均通过 `e2fsck -fn`。

正式命令、盘面与逐项对照见同一收据目录的 `command.log`、`overlay-evidence/p3-recovery.json`
和 `comparison.json`。172 项候选为本地结果。

<a id="ltp-core-limit-20261201"></a>

### 禁用 core dump 时的限额与信号退出状态扩容

基准为 172 项完整复验。线上 RV 两组的 `times03` 均在原 8 秒期限内完成前 8 条断言，
随后在子进程计时断言及原汇总出现前超时。原用例串行执行父子两段负载，均包含
一秒闹钟和按整秒判断的系统调用循环。本地四组均交付 12 条断言及原汇总。
逐项对照见 `logs/run/ltp-core-limit-20261201-esdlQQf4/times03-comparison.json`。

172 项本地轮及线上回执的四组原 `waitpid01` 均在查询 `RLIMIT_CORE` 时收到
`EOPNOTSUPP` 并退出 2。当前内核禁用 core dump，`prlimit64` 将该资源的软硬上限
报告为 0。在四组合原 ELF 短测中，`waitpid01` 执行两种发信号方式各 21 种信号，
每组取得 126 条关于返回 PID、信号终止和实际信号的 TPASS，退出 0。每组保留两条
原 core dump TCONF。新增原 `getrlimit02` 检查无效地址 EFAULT 和无效资源 EINVAL，
四组各取得 2 条 TPASS。原 `waitpid03` 判定一致。双架构各通过 26 条私有限额 ABI
检查，含别名、拒绝提高上限、错误优先级及相邻资源查询。[限额契约](syscall-abi.md)

正式清单增加到 173 项。四份官方盘逐项核对原 172 个命令的参数、顺序和单项时限，
新增项使用 8 秒执行及 2 秒回收，组看门狗增至 2540 秒。178 项宿主检查通过。
短测及运行命令见 `logs/run/ltp-core-limit-20261201-OLHpsp3H/`，冻结差分和清单核对见
`logs/run/ltp-core-limit-20261201-esdlQQf4/final/`。

完整十一套件复验归档为 443 个构建输入，SHA-256 为
`a5ec41d42553ae87939725aa8a2a44a9ccee4870da18a83e846b3554d0641e79`。
QEMU 9.2.1 双架构各 1 CPU／1 GiB，并行运行原负载。RV 用时 3727.830 秒，LA 用时
3537.439 秒，均在 4200 秒窗口内闭合 22 组并自然关机。四组共记录 692 个 LTP 退出，
启动器均退出 0，公开评分重放为 545／548／551／548，合计 2192 原始分。相对 172 项
基准，`waitpid01` 恢复 504 分，`getrlimit02` 新增 8 分，其余 684 个旧身份逐项一致。
前八套件的 1436 个结果身份和 1544 条参考评分断言一致。

两台均完成 lmbench、cyclictest 的接力及回收。严格驱动因既有 glibc libctest、iozone
原向量模式和 cyclictest 缺口退出 1，结果导出成功。官方盘写入为零，源盘散列一致。
两份 p3 恢复到 30711 个空闲块、32757 个空闲 inode 和仅含 `lost+found` 的根目录，
通过 `e2fsck -fn`。正式命令、逐项对照及盘面见候选收据内的 `command.log`、
`comparison.json`、`overlay-evidence/p3-recovery.json`。173 项候选为本地结果。

<a id="github-integration-20261201"></a>

### GitHub `xv6-test` 联合快照（2026-12-01）

GitHub `xv6-test` 从 `9cb6a2166e5707c350a9d757fb48a1249f02456f` 快进至
`2fcd7c4064b4caef5d30ebad1f05156053d27c14`，推送后已核对远端 SHA。
联合快照在 173 项 LTP 基础上纳入 `kernel/proc.c` 的 SMP `sysinfo` 和 exec PREPARE、COMMIT
扫描上界优化。Git 归档与运行器归档的 443 个构建输入及可执行位逐文件一致。178 项宿主检查通过，
RV、LA 的 4 核原生 `linux_systemtest` 和 `linux_threadtest exec` 均通过。

推送时整机复验仍在运行。QEMU 9.2.1 上的 RV、LA 分别用时 4415.717、3917.802 秒，
各闭合 22 组并自然关机。RV 超出本地 4200 秒预算。前八套件的 1436 个结果身份和 1544 条
参考评分断言与 173 项基线一致。四组 LTP 启动器均退出 0，公开评分器重放为
544／547／551／548，共 2190 原始分。RV 两组的 `link05` 保留原 30 秒时限并超时，
其余 690 个身份的评分、退出和超时状态一致。RV 使用相同内核和 LTP 启动器单独运行两组
173 项时，两次 `link05` 均按原时限通过，串行轮的其余 344 项结果一致。

四组 lmbench 各有 24 条输出、36 个计分字段，均完成清理。RV musl cyclictest 的
`STRESS_P8` 原脚本返回成功，其中一条线程没有有效采样，严格验收保留该项失败。
此前 01:57 线上回执已有同类零采样记录。复用联合轮原 RV 内核和 cyclictest 启动器，独立运行
两组官方脚本用时 209.569 秒。两组各四场均有有效采样并完成回收，收据见
`rv-cyclic/output/verification.json`。两张官方盘的快照写入均为零，源盘散列一致。
两份 p3 恢复空闲计数，根目录仅有 `lost+found`，均通过 `e2fsck -fn`。
Docker 在整机关机后重启，结果由复用容器重新导出。推送、命令、运行时对照及盘面收据见
`logs/run/github-integration-20261201-zafAEoXj/`。联合快照的完整 F7LY 发布矩阵待复验。

<a id="ltp-execve-expansion-20261201"></a>

### execve 参数和动态库扩容

从 GitHub 联合快照开始，四组原 `execve04/05` 在资源复制时失败。试验临时 shell 和
`cp` 别名后失败仍在。盘内 libc 的 `system()` 调用路径使用当前 clone 接口未支持的
`CLONE_VFORK`，`execve04` 继续留在专项清单。已选的 `execve05 -i 5 -n 32` 保留原
30 秒时限和失败记录。

两组原 glibc `execve01` 的子进程替换环境后找不到 `libc.so.6`。LTP 启动器在本组内
为原库提供加载器默认路径，RV 为 `/lib/libc.so.6`，LA 为 `/usr/lib64/libc.so.6`。
四组合的原 `execve01` 均退出 0，各取得 1 条 TPASS。原 `execve06` 使用空参数向量，
基准四组均退出 1。补齐 Linux ABI 的空 `argv[0]` 后四组均退出 0，各取得 1 条 TPASS。
双架构独立探针同时确认空向量指针和库别名清理。双架构 4 核原生 exec 线程、错误返回和脚本
回归共六项通过，178 项宿主检查通过。[ELF 参数契约](linux-dynamic-elf.md#初始栈与事务)

四份官方清单核对保留原 173 项的命令、顺序和时限。新增盘内原 `execve06` 使用 8 秒时限，
组看门狗为 2550 秒。双架构独立 LTP 轮共取得 696 个退出，四个启动器退出 0，公开重放
为 546／550／552／550，共 2198 原始分。相对 GitHub 联合轮，`execve01` 恢复 2 分，
`execve06` 新增 4 分，RV 两次 `link05` 完成增加 2 分。其余旧用例无回退。
原盘快照无写入，两份 p3 恢复空闲计数并通过 `e2fsck -fn`。本轮为独立 LTP 验证，
十一套件结果见[联合串行复验](#ltp-174-reparent-integration-20261201)。实际命令与逐项结果见
`logs/run/ltp-execve-20261201-ry3jxvbc/`，其中 `selection-174/verification.json` 记录四组结果，
`product/selection-verification.json` 绑定正式清单和被测源码。

<a id="ltp-174-reparent-integration-20261201"></a>

### 174 项 LTP 与进程收养优化的联合串行复验

以 GitHub `2fcd7c4064b4caef5d30ebad1f05156053d27c14` 为基准，在 174 项候选中纳入
性能线已交接的 `reparent` 扫描上界。仅从同一私有快照构建和运行，两架构共用
443 个输入。正式运行器归档 SHA-256 为
`5e2e927154922451f841955b55599a6ce5c23b8e349187b9b65ac513bdabfeaf`。
双架构 4 核线程生命周期及原生 `usertests reparent` 共四项通过，178 项宿主检查通过。

以 `WHU_SUBMISSION_JOBS=1 WHU_SUBMISSION_LMBENCH=1` 调用 `scripts/boot/docker-submission.sh`。
比赛镜像和 QEMU 9.2.1 沿用上轮，RV、LA 各 1 CPU／1 GiB，使用原测试盘 x0 和独立的 x1 快照。
RV、LA 分别用时 2146.280、1778.806 秒，各闭合 22 组并自然关机。两架构均在 4200 秒预算内。
四个产物的首次与增量构建散列一致，四组 LTP 启动器退出 0。四组 696 个用例的退出、超时和评分
逐项匹配独立 174 项复验，公开重放为 546／550／552／550，共 2198 原始分。

前八套件的 1436 个身份及 1544 条参考评分断言与 GitHub 173 项基线一致。四组 lmbench 各交付
24 条输出和 36 个计分字段，均完成回收。RV musl cyclictest 四场均有有效采样。
严格驱动保留既有 glibc libctest、iozone 向量模式及 cyclictest 缺口，退出 1，结果导出退出 0。
两份官方盘快照零写入，源盘散列不变。两份 p3 恢复 30711 个空闲块、32757 个空闲 inode，
根目录仅含 `lost+found`，均通过 `e2fsck -fn`。实际命令与逐项结果在
`logs/run/ltp-174-reparent-20261201-S2hdUM5t/`。

<a id="ltp-anon-mmap-20261201"></a>

### 匿名 mmap 的 fd 与不可访问地址用例

174 项四组合的日志中，11 个原用例在准备 `PROT_NONE` 缓冲区时传入匿名映射 fd=0。
允许匿名映射忽略 fd 后，四组合的 14 项专项各从 4 分升至 48 分。已有 `close01`、
`execve06` 对照通过，`setrlimit05` 四组合各取得一条 `EFAULT` 断言的 TPASS。
双架构原生 `linux_vm` 覆盖 fd=0 的映射、拒绝访问及非零偏移的错误返回，178 项宿主检查通过。
[ABI 契约](syscall-abi.md#内存边界)

正式清单新增原 `setrlimit05`。四份盘内清单的旧 174 项命令、顺序和时限一致。新增项
执行时限为 8 秒，组看门狗为 2560 秒。独立 175 项轮四个启动器均退出 0，各记录 175 个用例。
RV glibc 的 `times03` 在输出 12 条 TPASS 后触发原 8 秒限时，缺原汇总，首轮合计 2362 分。
复用本轮 RV 内核、启动器和原时限再跑两组，`times03` 返回 0。RV 复测和原 LA 结果合计
590／594／596／594，共 2374 原始分。相对联合 174 项基线，八个旧用例合计增加 172 分，
新增项贡献 4 分，复测未发现已有通过项回退。两轮结果均保留。

官方盘无写入，两份 p3 恢复空闲块和 inode 计数，并通过 `e2fsck -fn`。175 项候选的
正式十一套件整机验证待运行。测试绑定冻结的 174 项联合快照，后续并行 `wait_common` 差分
仍在共享工作区。实际命令与结果在 `logs/run/ltp-anon-mmap-20261201-Nweqivnp/`，其中
`selection-175/verification.json` 和 `rv-175-recheck/verification.json` 保留首轮与复测结果。

<a id="ltp-batch-200-20261201"></a>

### 200 项 LTP 的批量扩容

以已验证的 175 项快照为功能对照，工作分支为 `xv6-test`，基准提交为
`820524733e508509b15520415f2ac6bc1ca4d056`。先对 36 个新 tag 和 3 个旧对照
在 RV musl、RV glibc、LA musl、LA glibc 上执行两轮相同的官方原命令。首轮公开重放为
93／93／92／93，修复后为 116／116／115／116。四个原 `preadv01/02`、`pwritev01/02`
在每个组合分别通过 3、8、3、7 条断言。`chdir04` 与 `statvfs02` 的超长路径断言均已恢复。
旧项专项中，`fchmodat02` 每组从 5 分升到 6 分，`link04` 从 10 分升到 12 分，其后续身份切换仍受限。

正式清单新增 25 项。21 项在四组合均退出 0 并报告原生通过断言，其中旧框架的
`mkdirat01` 每组有 5 条 TPASS，公开重放为 0 分。`fcntl05`、`getrlimit01`、
`sched_get_priority_min01` 和 `sched_get_priority_max01` 均保留部分失败，分别涉及文件锁、
资源限额和调度策略查询。其余 11 项保留首扫的逐项结果。原 175 项命令、相对顺序、时限保持一致。
200 项最坏组预算为 2808 秒，组限 2810 秒。首扫和复测记录在
`logs/run/ltp-batch-plan-20261201-IAgYi7SA/first-scan/`、
`logs/run/ltp-batch-expansion-20261201-ar319kGc/second-scan/`，完整筛选表为后一个收据根目录的 `admission.json`。

冻结产品共 443 个构建输入，归档 SHA-256 为
`10f497a2d396f4835ccf810be4fcf588555c1847f93be759498627596355a3d8`。
独立 LTP 轮四组合各记录 200 个退出，启动器均返回 0。公开重放为
694／697／699／697，共 2787 原始分。相对 175 项的同产物 RV 复测与首轮 LA
合计 2374，25 个新项贡献 401 分，两个旧项恢复 12 分。按原生通过断言、退出、超时和分数
核对旧项，四组合均无回退。结果与首轮 175 项的单独对照保存在
`logs/run/ltp-batch-expansion-20261201-ar319kGc/release/ltp/`。

178 项宿主检查通过。原生回归首轮发现仓库的 `linux_filetest` 仍期待普通文件创建时去掉
setuid/setgid。按已验收的创建契约修正这条预期后，两架构的文件与路径、定位读写、
exec 错误码、解释器和挂载各 5 项全部通过。实际创建参数为 `06777`，umask 为 `0022`，
读回权限位为 `06755`。复测串口和测试盘 ELF 散列在
`logs/run/ltp-batch-native-20261201-Du7FRRji/run-ioNPKQJL/results/`。[创建权限契约与原验收](#ltp-create-mode-20261201)

200 项整机的四组 LTP 启动器均返回 0，四组各 200 个退出、原生通过断言位置及公开重放分数与同源独立轮一致。两架构均闭合十一套件的 22 个组并自然关机。前置 1436 个既有身份和 1544 条参考评分断言逐项一致，两张 x0 零写入，两个 p3 均恢复并通过文件系统检查。

整机仍有两处偏差。RV 墙钟 4259.495 秒，超过 4200 秒窗口 59.495 秒。与 174 项相比，RV 两个 LTP 组合共增加 27.3 客体秒，两个 lmbench 组合共增加 1946.3 客体秒。LA 墙钟 3439.839 秒，musl cyclictest 清理返回 0，但原 hackbench 在 SIGINT 后输出 `No measurements available`，缺原测量值。原运行器退出 1，收据完整导出。逐项结论和原命令在 `logs/run/ltp-batch2-full200-audit-dC4TLaXD/verdict.md`。两次 LA musl 均已创建 400 个 worker。官方 ELF 在父进程读完全部 ready 通知后才开始计时。串口未记录 SIGINT 时读到第几个通知，归因边界及两次原输出在 `logs/run/ltp-hackbench-la-20261201-fjw2dXIv/report.md`。

<a id="ltp-batch-337"></a>

### LA musl cyclictest 修复与 337 项 LTP

初赛只读盘 LA musl libc 的调度查询直接返回 ENOSYS。参照 BoaROS 的初赛启动方式，在辅助盘提供从源码构建的调度运行库，转发 118–121 号系统调用。首版内核直接调用检查通过，但原 libc 仍忽略预载库，四场均无样本。补齐 Linux 初始栈的 UID、EUID、GID、EGID 和 AT_SECURE 后，原始栈、两套调用对照和原 cyclictest 通过核验。双架构单核、四核裸调用合计通过 162 个检查。运行环境及身份语义见[提交契约](platform-submission.md#cyclictest-提交入口)和[系统调用表](syscall-abi.md)。

LA musl 的无压力单线程、八线程及有压力单线程、八线程分别产生 1、8、1、8 行有效样本。本地重放归档的公开评分器分别为 1.670784、1.326835、1.400000、1.861895。hackbench 收到 SIGINT，输出 `Time: 98.101`，启动器退出 0。LA glibc 的四场也有有效样本，hackbench 缺最终计时，启动器回收后退出 1。x0 零写入，p3 前后均有 30711 个空闲块、32757 个空闲 inode。源码绑定、原始串口、探针和判分位于 `logs/run/cyclic-la-musl-sched-kRKW7wSd/auxv/verdict.json`。

15 条调度专项原命令在四组各获 49 分。新纳入的 `sched_setparam01/03/04` 每组增加 12 分，四组合计 48 分。LA musl 原有四项调度用例恢复另外 10 条通过断言。337 项冻结产品 SHA-256 为 `a8ce0b802db7253e7b758afe21e44d8cfa8844ff231b7c51d23aa95b66585d67`，沿用 334 项全部单项时限和盘内原参数。专项逐项断言在 `logs/run/ltp-sched-setparam-wave-9aIEXZnb/arms/auxv/native-summary.json`，337 项的归档、命令和本机验收收据在 `logs/run/ltp-cyclic-sched-hO1EEQmv/combined/`。

独立轮中四组各记录 337 个退出，启动器均返回 0。RV musl、RV glibc、LA musl、LA glibc 的公开重放分别为 1278、1267、1283、1279，共 5107 分。对照 265 项独立轮，72 个新用例每组增加 255 分，四组共 1020 分。LA musl 旧调度项增加 10 分，RV glibc 的旧 `times03` 少计 12 分，其余旧项逐项一致。两架构均自然关机，178 项宿主检查通过。逐项差异在 `combined/compare-ltp-expand265-MKrNrsm1.json`，新增用例的四组原生断言和分数在 `combined/independent-added.json`。

十一套件轮已完成四组 LTP，各记录 337 个用例退出，启动器均返回 0，四组均交接给 lmbench。
本地重放依次为 1278、1279、1283、1279，共 5119 分，较 334 项整机增加 82 分。
增量包括 3 个新调度用例共 48 分、LA musl 原 4 个调度用例恢复 10 分，
以及 RV musl、LA glibc 的旧 `times03` 在本轮得到完整 Summary 共 24 分。已有原生通过断言无回退。
新增的 72 个用例每组 255 分，逐项结果复现入选前短测。`link05` 与 `dup202` 四组均退出 0，
整段未出现 exec 退出 127。两个 glibc 组的旧 `write01` 仍超时。四组原串口及对照在
`logs/run/ltp-cyclic-sched-hO1EEQmv/combined/checkpoint/ltp-four-combinations.json`。
RV 两组 lmbench 各完成 24 条原负载及 36 个计分字段，随后两组 cyclictest 各取得四场有效采样。
RV musl 的 hackbench 输出计时并自然结束，RV glibc 的启动器在清理遗留进程后返回 1。
双架构整轮关机、盘面和严格验收结果仍待归档。

<a id="ltp-batch-334"></a>

### 334 项 LTP 扩容

在 265 项冻结源码上，按三批短测验证了 69 个四组合均原生通过的新增项。官方 ELF、原参数以及 265 个旧项的相对顺序和时限均已核对。334 项正式产品归档 SHA-256 为 `07de1194897ca3bc9344e7afdc71513a2fa77abac0f0077128a8fe1c2c73f3fe`，444 个构建输入中仅清单与组预算有变更。每组理论最坏 4148 秒，看门狗 4150 秒。正式候选的四组合共 276 份新增 ELF 身份见 `logs/run/ltp-supported-release-EwNLLlce/formal-334/identities.json`，三批原命令、串口和盘面收据见 `logs/run/ltp-supported-screen-7YJ7I6UF/replay.md`。

独立轮各记录 334 个退出，RV musl、RV glibc、LA musl、LA glibc 分别为 1266、1267、1249、1267 分，共 5049 分。69 个新增项四组合均逐项复现短测，合计新增 972 分。对照 265 项独立轮，旧 LA musl `times03` 已打印 12 个 TPASS，随后在 Summary 之前触及原 8 秒时限，退出 137，公开重放少计 12 分。这一组合在历史 169 项整机也曾出现同样截断。本次首轮保存在 `formal-334/compare265.json`，新增项在 `formal-334/independent-added.json`。

同源十一套件整机的四组 LTP 分别为 1254、1267、1261、1255，共 5037 原始分。相比上述独立轮，RV musl 和 LA glibc 的 `times03` 各少计 12 分，LA musl 的同项恢复 12 分。其余逐项结果一致。四组 LTP 均有 334 个退出，启动器均返回 0。之后四组 lmbench 均执行 24 条命令并产生 36 个字段。两架构各完成 22 组并自然关机，RV 用时 3607.084 秒，LA 用时 3862.995 秒。两张 x0 顶层快照各写入 0 字节，两个 p3 均恢复。

本轮仍使用原 LA musl 调度库，cyclictest 四场无有效样本。相比 265 项整机，LA musl 的原 hackbench 缺少 SIGINT 后的有效计时，脚本需要启动器回收。严格驱动退出 1。宿主会话中断后从原容器导出两架构串口，并通过 Docker Engine 取回原进程退出码。逐项、盘面与计时见 `logs/run/ltp-supported-release-EwNLLlce/formal-334/audit/verdict.json`。

<a id="ltp-batch-265"></a>

### 265 项 LTP 扩容

以 `xv6-test` 提交 `976b3d4945033068f5974c032bed98b68d3e0cb7` 为基线。从第三批实际执行的 34 个候选中纳入 29 项。23 项在四组合完整通过，另外 6 项（`accept01`、`accept4_01`、`fcntl13`、`mmap06`、`sched_setscheduler01`、`sigpending02`）保留部分失败或配置跳过。`clone03`、`clone04`、`getitimer02`、`getrusage01`、`mmap08` 继续留在专项中。四组合逐一核对 116 份新增官方 ELF，原 236 项的参数、盘上相对顺序及单项时限全部保持。候选源码归档 SHA-256 为 `9ef11174229ee1cefbcfb436ba09477eb977580ff62649bea17ca178c2630620`，444 个构建输入中仅正式清单与组预算发生变化。

独立轮四个启动器各记录 265 个退出。RV musl、RV glibc、LA musl、LA glibc 的新增分分别为 180、178、176、178，共 712 分。各组新增项的退出、超时、原生断言及公开评分和短测相同。四组旧项对照 236 项独立轮也逐项相同。RV 和 LA 分别在 247.510 秒和 222.723 秒自然关机。本机收据为 `logs/run/ltp-expand265-MKrNrsm1/`，其中 `compare236.json` 对照旧项，`independent-added.json` 对照新增项，`original-elf-audit.json` 记录原盘只读核验。

同源十一套件的四组 LTP 与独立轮逐项一致，公开规则本地重放共 4089 分。对照 236 项整机的 3365 分，新增 29 项贡献 712 分，RV musl 的旧项 `times03` 从超时 0 分变为正常退出 12 分。RV glibc 的同项也在原时限内正常退出，仍为 12 分。两套 glibc 的旧项 `write01` 仍超时。四组均记录 265 个退出，启动器均退出 0，未见 exec 失败。两架构各按顺序完成 22 组并自然关机，RV 用时 1968.191 秒，LA 用时 1721.538 秒，距 4200 秒上限分别余 2231.809 和 2478.462 秒。

前八套件的 1436 个身份与 1544 条公开参考断言顺序一致。四组 lmbench 均完成原 24 条命令并取得 36 个字段，随后进入 cyclictest。RV musl 四种模式均有样本，两套 glibc 的四种模式也有样本，但脚本仍需回收。LA musl 四种模式仍无有效样本，本轮已观察到 hackbench 在 SIGINT 后完成。相对 236 项整机，两架构均无新增严格错误；glibc libctest、iozone 向量模式及 cyclictest 的上述缺口使严格驱动仍退出 1。双架构 x0 顶层快照均写入 0 字节。p3 根目录及空闲量恢复至运行前状态，空闲块 30711、空闲 inode 32757，前后 `e2fsck -fn` 均退出 0。

同目录的 `replay.md` 记录实际命令，`audit/verdict.json` 汇总整机验收，`formal-added.json` 对照新增项，`checkpoint-hashes.txt` 核对四段运行中保存的 LTP 输出与最终串口分段。首次整机因宿主重启中断，原串口保存在 `interrupted-first-run/`。上述整机数据全部来自同一份冻结源码的完整重跑。

<a id="ltp-batch-236"></a>

### 236 项 LTP 扩容与四项旧失败修复

以 200 项冻结功能快照为对照，四组合分别短测同样的 46 个身份。修复前的公开重放为 209／236／228／236，修复后为 269／269／263／269，顺序为 RV musl、RV glibc、LA musl、LA glibc。每组 `fcntl05` 从 4/6 恢复到 6/6，`getrlimit01` 从 4/16 到 16/16，`sched_get_priority_min01` 和 `sched_get_priority_max01` 各从 2/6 到 6/6。四项全部退出 0。此前全失败的 `fchmod01` 每组通过 8 项模式检查。

37 个候选中纳入 36 个，四份官方清单、原参数、144 个新 ELF 的散列和每项时限均已核对。

| 新身份 | 个数 | 修复后四组合短测结果 |
| --- | ---: | --- |
| 完整通过 | 27 | 四组均退出 0，有原生 TPASS，原汇总无失败或跳过 |
| LA musl 跳过部分变体 | 3 | `sched_getparam01`、`sched_getparam03`、`sched_getscheduler02` 在四组均退出 0。LA musl 各保留 2、3、1 个 TPASS。 |
| 部分断言失败 | 6 | `waitpid04`、`setitimer02`、`socket01`、`socketpair01`、`getsockopt01`、`setsockopt01` 在四组均取得原断言分并退出 1 |
| 留待后续修复 | 1 | `wait402` 在四组均退出 1，原评分为 0。原 ELF 对本客体 pid_max 加一得到 INT_MIN，且当前 wait4 无成功返回 rusage 的实现。 |

首版 236 项产品归档 SHA-256 为 `e5b02cc794bec84d52ed2a2a30d9f3790c2d9d5eaa59729ac9e5a36e41c94f44`，共 444 个构建输入。正式产品额外保护正在复制只读盘 cwd 的子任务，防止挂载覆盖。共享工作区另含性能线的 wait_common 差分。专项原串口、准入判定、源码绑定和重放命令在 `logs/run/ltp-batch2-20261201-vbqZXFyz/`。这一候选的线上成绩待回执绑定。

首版 236 项独立轮在四组合各执行 236 项，公开重放为 842／846／842／846。相对 200 项，RV 两组的旧 `link05` 均在打印原硬链接计数 TPASS 后触及 30 秒超时。RV glibc 已打印完整 Summary，LA 两组正常退出。两架构的 9 组原生回归通过。首轮回归收据保留在 `logs/run/ltp-batch2-20261201-vbqZXFyz/release/`。

随后将 p3 具名查找改为一次取得 inode 与 mode。真实 ext4 镜像上，按原 `link05` 的 999 次建硬链接、1000 次 stat 和 999 次 unlink 重放，父目录逐项枚举调用从 1,538,463 次降至 0，块读回调从 48,247 次减至 38,013 次，写回调均为 4,006 次。四组合短测使用相同的六个原用例。表内为串口起止标志的实际墙钟范围。

| `link05` | RV musl | RV glibc | LA musl | LA glibc |
| --- | ---: | ---: | ---: | ---: |
| 首版，秒 | 27.535–27.576 | 25.887–25.927 | 19.377–19.417 | 20.619–20.659 |
| 修复后，秒 | 10.157–10.198 | 9.786–9.827 | 10.163–10.203 | 9.771–9.811 |

两臂四组 `link05` 均退出 0，修复版保留原 `link05.c:56` 通过断言和 1/1 原始分。x0 零写入，p3 经写入、空闲计数、根目录和 `e2fsck -fn` 检查通过。除 `kernel/lwext4/backend/namespace.c` 外，两份正式产品的 443 个构建输入相同。修复版产品归档 SHA-256 为 `03652bdd2aac679d79af56dab8bf739fdfa81779c73ac1bf7f5d8373c83e3e11`。A/B 完整收据在 `logs/run/ltp-link05-ab-20261201-WpIh0Iq3/lookup/verdict.json`。

修复版的独立 236 项轮在四组共执行 944 个原 ELF，公开重放为 **843／846／842／846，共 3377 分**。相对 200 项独立基准的 2787 分增加 590 分，其中新增身份贡献 127／127／121／127，共 502 分，四个修复的旧身份贡献 88 分。逐项比较旧原生 TPASS 位置、有效分、退出和超时，四组合无回退。两组 glibc 的旧框架 `sysconf01` 还各恢复一个 TPASS 并退出 0，公开重放仍为 0 分。独立轮 RV、LA 的 QEMU 实际墙钟为 188.430、180.655 秒。逐项收据在 `logs/run/ltp-batch2-20261201-vbqZXFyz/storage/compare200.json`。

同一产品从十一套件正式入口运行，四个 LTP 启动器各记录 236 个退出后正常结束，`link05` 和 `dup202` 四组均退出 0，无 exec 退出 127。公开重放为 **831／846／842／846，共 3365 分**，比 200 项整机的 2787 分增加 578 分。与本版独立轮逐项比，只有 RV 两组 `times03` 有变化。musl 打印 8 条 TPASS 后触及原 8 秒时限，缺少 Summary，得 0 分。glibc 在同一时限前已打印 12 项全通过的 Summary，保留 12 分。两次退出均为 137。LA 的两组逐项结果与独立轮完全相同。两组 glibc 原有的 `write01` 超时仍在。四组原始串口与独立对照分别保存在 `logs/run/ltp-batch2-20261201-vbqZXFyz/storage/checkpoint/`。

RV 和 LA 均闭合 22 组并自然关机。RV 墙钟为 3864.402 秒，距 4200 秒上限余 335.598 秒。LA 为 3584.536 秒，余 615.464 秒。前八套件 1436 个原身份和 1544 条参考评分结果及顺序一致。四组 lmbench 各完成 24 条命令、36 个计分字段，启动器和清理均为 0，随后进入 cyclictest。两架构 x0 快照写入均为 0 字节，官方盘前后散列一致。p3 归还到 30711 个空闲块和 32757 个空闲 inode，根目录只余 `lost+found`，`e2fsck -fn` 均退出 0。

这份本地回执的正式驱动、导出、盘面审计、原 verifier 和逐项离线重放分别退出 1、0、0、1、1。相比 200 项整机，严格错误清单无新增，RV 清除了整机超窗。相比 174 项，LA musl 的 hackbench 仍缺 SIGINT 后的计时值。LA musl 的四个 cyclictest 模式未得有效样本，两架构 glibc 的 cyclictest 均需回收，原 glibc libctest 与双 libc iozone 向量模式的缺口仍在。RV 的两处 `times03` 回退保留在独立与整机逐项对照中。双架构各 9 组原生回归和 178 个宿主检查通过。本机整机判定为 `logs/run/ltp-batch2-full-audit-3K3Re6HL/final-236/verdict.json`，实际命令索引为 `logs/run/ltp-batch2-20261201-vbqZXFyz/replay.md`。

<a id="gitlab-eleven-recovery-20261130"></a>

### 2026-11-30 十一套件恢复候选

以 `1ff97b2201838bb3f5251dc9e365b01b81e12e9f` 为基线。以下专项复用
`zhouzhouyi/os-contest:20260510`，镜像 ID 为
`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`，
使用 QEMU 9.2.1、原盘原 ELF 与独立写盘快照。每个收据目录分别记录源码、
实际 QEMU 命令、产物散列和原串口。

- **LTP。** 保留原 169 条命令及各用例时限，额外回收使用组内预留。启动器记录
  `execve` 的原始 errno，并由受监督的子进程清理本组私有目录。专项四组均记录
  169 个退出状态且启动器退出 0。RV `umask01` 与 LA musl `execve01` 退出 0，
  四组均无连续 127。glibc 的 RV `times03`、RV 和 LA `write01` 仍超时，均完成回收。
  两台分别在 118.737、114.119 秒自然关机。p3 快照均通过 `e2fsck -fn`，只保留
  `lost+found`，分配为 11 个 inode 和 2057 个块。公开评分器重放 RV musl/glibc
  为 350／341，LA 为 356／348，合计 1395 原始分。线上 LA 连续 127 未在专项复现，
  旧串口缺少 errno，历史内核故障点待取证。收据为
  `logs/run/ltp-recovery-target-UQkAcnOy/`。
- **网络。** 同源双架构 A/B 只提高 IPv4 TCP 的默认缓冲区。两臂各 24 场 iperf 和
  20 场 netperf 均有原输出、退出与回收。八个单路 TCP 接收速率从 285–344 Kbit/s
  提升至 4.77–5.50 Mbit/s，公开评分器本地重放由 20 升至 24，八个字段均有正分。
  12:07 的 16 分和 22:00 的 24 分分别绑定各自线上回执。专项收据为
  `logs/run/loopback-window-mHlbBMFo/`。
- **lmbench 管道专项。** 两轮交替执行 RV musl 盘内原
  `lat_ctx -P 1 -s 32 2 4 8 16 24 32 64 96`，管道等待计数是两臂的唯一内核差分。
  四台均有 8 档正计时、原退出及回收，盘散列一致。对照／候选的 64 进程档
  分别为 81.07／53.46、84.84／52.97 μs，整机用时分别为 148.647／147.581、
  142.176／148.209 秒。旧联合轮的缺档未在独立基线复现。
  原始命令与数据在 `logs/run/pipe-latctx-pair-7yZchgS2/`。
- **cyclictest。** 双架构专项的四组原脚本均退出，清理成功，两台分别在
  113.290、42.754 秒自然关机。RV musl、RV glibc、LA glibc 四场均有有效采样。
  RV musl 的 hackbench 达到 400 个 worker，原 `Time: 77.943` 在脚本组结束后、
  启动器确认后代闭合前输出。宿主验收器按此边界识别唯一原计时。两组 glibc 分别
  完成 160、360 个 worker 时收到原 SIGINT，缺原 `Time:`，启动器随后回收残留。
  LA musl 的四场仍在库内调度查询退出，沿用[同 ELF 参考证据](#cyclictest-la-musl-reference)。
  公开评分器本地重放四组合分别为 6.212854、6.075853、0、6.271092 分。收据为
  `logs/run/cyclic-combined-cmJGppnL/`，严格结果见 `cyclictest-strict-replay.json`。

修订过期宿主样例后，basic、BusyBox、iozone、libctest、lmbench、Lua 和提交检查
共 178 项通过。实际 sleeplock 源码的宿主模型通过普通及 ASan/UBSan 两种构建，各
完成 8000 次并发获取，所有持有计数归零。清理函数宿主专项使用真实目录
系统调用，覆盖多批目录项、外链目标保留、额外根目录项、替换目录拒绝及 127 字节
路径，记录为 `logs/run/host-ltp-cleanup-K2taIlXt/`。

十一套件完整复验使用
`WHU_SUBMISSION_JOBS=auto WHU_SUBMISSION_LMBENCH=1 bash scripts/boot/docker-submission.sh "$RV_IMG" "$LA_IMG"`。
构建归档共 443 个文件，SHA-256 为
`365c4ac93196605708ce7979ac203f6e6fccbc12a80dae0114bccfac6b025384`。
两架构均完成新建和增量构建，四个产物前后散列相同。以两个单核 1 GiB 客体并行，
12:53 开始复验。收据为 `logs/run/submission-docker-23aou9sx/`，驱动与 p3 观测在
`logs/run/integrated-recovery-I1ZYSISi/`。此轮冻结后补入的 cyclictest 宿主验收修正
以原串口单独重放。两架构均自然关机，QEMU 退出 0。RV 用时 2809.266 秒，LA
3249.424 秒，均低于 4200 秒。两架构各闭合 22 组，1436 个旧结果身份及判定均保持。
辅助 p3 关机后只保留 `lost+found`，各有 30711 个空闲块和 32757 个空闲 inode，
两张官方盘快照的写入范围为 0 字节，底盘散列前后一致。旧源码归档的严格驱动
因既有 libctest、iozone 限制及下文 lmbench、cyclictest 缺口退出 1。

本轮客体串口已完成双架构前八套件及四组 LTP，每组各记录 169 个退出状态，
启动器均退出 0，随后交接 lmbench。RV `umask01` 及 LA musl `execve01` 退出 0，
四组均未发生启动器返回 127。公开评分器按原串口重放 RV 为 350／353、LA 为
356／348，合计 1407 原始分。前四套件的 1544 条旧参考评分断言逐项保持。
两架构 musl lmbench 均完成 `lat_ctx` 八档输出、后代闭合及清理。RV 64 进程档
为 146.24 μs，旧联合轮缺此计时。阶段性原串口和对照报告在联合轮的驱动收据内。

另对照 `cbbec0a` 的源码和原失败日志。当前分支在 p3 的 `utimensat` 返回
EOPNOTSUPP，四组合中的九个用例受影响。
分支同时缺失 `/proc/<pid>/status`、`getpgid` 及 `getsid`。针对这三组接口的
修复已在本地候选接入，完整修复源码归档为
`dff9f529cc4bb9d2b0d215ef7b227cd5c6cd6cbc31705e9d8951f9def908732a`。
同一来源的私有快照已完成四组 169 条原调用。两份辅助盘的 fsck 和回收通过。
RV、LA 的 proc 原生断言、p3 时间戳和原 ext4 接口检查均退出 0。两台分别在
150.659、167.532 秒内自然关机。两组 glibc 中既有的 `write01` 仍按原时限
超时且成功回收。收据为 `logs/run/ltp-compat-recovery-6QilNMA5/run-WlqiMjuX/`。

以 `cbbec0a` 的准确内核及原启动器复跑独立 LTP，四组同收据为
401／405／408／401，合计 1615。两台在 270.317、248.322 秒自然关机。
与本轮联合版 1407 逐项比较，p3 时间戳缺失对应少 146 分，进程组及会话查询
缺失对应少 40 分，进程 status 缺失对应少 20 分。另两分来自单核 `getcwd04`
的历史混合判定，新版按原用例要求报告 TCONF。历史 1604 本地结果及 1546
线上回执仍单列。对照收据为 `logs/run/ltp-history-PicX0H2r/cbbec0a-vs-integrated.json`。

恢复三个接口后的专项按公开评分器重放为 RV 402／405、LA 408／400，合计
1615，对首轮联合的 1407 增加 208 分。对历史同批 1615 逐项比较，仅 RV
两组 `link05` 各多一分、glibc 两组单核 `getcwd04` 各少一分。四组
原 `chmod01`、`link05` 均实际退出 0。差异报告在
`logs/run/ltp-compat-recovery-6QilNMA5/{score-delta,historical-delta}.json`。

四组原 `lat_ctx` 均输出 8 档，两架构的全部 20 场 netperf 均有正分，iperf 本地
公开重放 24 分。四组公开 lmbench 各有 36 个计分字段。本轮试验省略部分已处理
访问故障的串口诊断，四组原 `lat_sig prot` 均缺 `Protection fault:`。该工具将
故障时间扣除信号处理参考时间，差值非正时省略输出。公开评分器没有该字段，
本地原工作量验收仍要求原计时。已撤回日志试验，保留历史故障诊断并安排原 ELF 对照。
按四组合的原第十条 `./lmbench_all lat_sig -P 1 prot lat_sig` 独立对照，
静默臂的四组均省略该行，历史诊断臂四组均恢复。RV 为 306.6365／276.6558 μs，
LA 为 248.6211／245.2715 μs，计时含串口诊断开销。所有客体原脚本退出、
后代闭合和 p3 清理通过。RV 墙钟从 156.131 到 161.179 秒，LA 从
156.128 到 158.397 秒。收据为 `logs/run/lmbench-protection-signal-ZIymaTPs/`。

cyclictest 的 RV musl 严格重放通过。两组 glibc 四场均有有效采样，因原 hackbench
未完成全部 worker 启动而缺 `Time:`，启动器回收了残留。LA musl 仍是盘内 libc
调度查询限制。公开评分器本地重放 RV 为 6.461678／5.937003，LA 为 0／5.675421。
另对候选的早期 FIFO 抢占与剩余普通任务时间片做了隔离对照。RV glibc 完成的
worker 从 120 增至 160，LA glibc 两臂均为 160，两组仍缺原 `Time:`。
对照 RV 的关机证据受该专项的宿主观察期限截断。该调度改动仍在独立实验中，
收据为 `logs/run/cyclic-fifo-ab-UHQ2P01S/pair-report.json`。

受控设备读错复用本轮的两个精确内核产物，使用独立辅助盘及 QEMU blkdebug。
两架构分别确认首扇区和后续跨块读取返回 EIO，失败 exec 保留旧程序并释放候选引用。
原接口检查、自然关机和盘面恢复通过，证据在 `logs/run/p3-exact-eio-RuI5ygKL/`。
同一整机快照的双架构单核、四核原生 `linux_vm`、`usertests -q` 均通过。
另 12 个 futex、线程 VM、SysV 共享内存专项均通过。旧原生驱动漏挂官方盘、
未识别 p3 两个预期 SIGBUS，并在原 RV 保护用例的 60 秒宿主观察限结束。
原子用例和回收断言保持，独立观察确认 RV 保护单核、四核通过，且四组
p3 原接口均退出 0。记录在 `logs/run/stage3-integrated-llUouNEk/` 与
`logs/run/stage3-abi-followup-9WvUXUo8/`。

使用最终修复归档补挂匹配官方只读盘后，双架构单核、四核的
`linux_filetest` 均通过真实跨后端断言。LA 单核、四核的
`linux_protect mapping` 通过官方 libm、EOF 保护、映射生命周期等原检查。
收据分别为 `logs/run/stage3-native-file-5LeOt2Zs/` 和
`logs/run/stage3-la-protect-Tpa0P01n/`。

同一归档再补双架构单核、四核的 `linux_vm`、`usertests -q`、futex、线程 VM、SysV 共享内存
和 p3 原接口，以及 RV 单核、四核的完整 `linux_protect`。这 26 次原生执行均通过。
复用同一 Docker 验证容器和 QEMU 9.2.1，两架构各用独立盘写快照，每架构按原顺序运行。
收据为 `logs/run/stage3-exact-native-AA7U6n5e/verified.json`，同目录保留实际命令和逐例串口。

UnixBench 用该整机快照按原顺序串行验证。RV、LA 分别在 1025.088、1021.639 秒
自然关机，108 条原调用均退出 0 且完成后代回收。36 条 `fstime` 实际读回
172032000 字节，四组均释放 p3。RV 有 48/54、LA 有 49/54 通过严格核验。
剩余 11 个 shell 情形的客体抽样未覆盖全部短暂文件。最终源码的原 shell 专项
沿用 QEMU 旁路逐 worker 取证，12 条原调用均取得正 COUNT、真实预期退出、
逐 worker 内容和回收证据。核对 1251 个 worker、5004 份文件和 54434763 字节，
两份 p3 均通过离线审计。专项收据为
`logs/run/stage3-unixbench-shell-mCfr3XyJ/full-passive-shell/validated.json`。串行整轮收据在
`logs/run/stage3-integrated-llUouNEk/stage3-unixbench-ha6qr6Pq/verification.json`。

#### 最终十一套件本地结果

最终联合复验归档的 443 个构建文件逐字节匹配完整修复归档。实际启动归档
SHA-256 为 `42c2fb340bd7a464727986060a6cbef372f9d6769e2c6611e7093d21166e9f1a`。
新建和增量构建的四份产物散列一致。两架构各按顺序闭合 22 个分组后自然关机，QEMU
均退出 0。RV 用时 4067.725 秒，LA 为 3620.472 秒，均在每架构 4200 秒本地窗口内。
前八套件的 1436 个结果身份及 1544 条参考评分断言逐项一致。两组线上范围内的
musl libctest 各通过 217/217，四组 BusyBox 的原 55 条命令均完成。
两份 p3 盘面通过 `e2fsck -fn`，关机后各有 30711 个空闲块、32757 个空闲 inode，
根目录保留 `lost+found`。两张官方盘的快照写入均为 0 字节，底盘散列一致。
整机收据为 `logs/run/submission-docker-y8uz8arx/`，构建输入与盘面核验在
`logs/run/final-submission-recovery-dzXV6cqG/`。

复用整机的两个精确内核和各自的私有 p3，在文件首扇区及后续跨块读中注入设备错误。
两架构均记录实际 VirtIO 读结果 `-5`、设备状态 `1`。失败 exec 保留旧程序并释放候选
引用，原 ext4 接口、预期 SIGBUS、p3 离线核验和自然关机均通过。输入与实际读错收据在
`logs/run/p3-exact-eio-final-NG4JjNgv/`。

最终联合轮的四组 LTP 各记录 169 个退出，启动器均退出 0，未出现 127。
公开评分器本地重放 RV 为 402／405、LA 为 396／400，合计 1603 原始分。
比接口专项少的 12 分均来自 LA musl `times03`，它输出了全部 12 条原 TPASS，
在测试框架输出汇总前触及 8 秒用例时限，随后完成回收。两组 glibc `write01`
在 12 秒内未完成原文件负载，均已回收。原 ELF 按 `BUFSIZ` 到 1 字节逐次写入，
glibc 每组 8192 次、33558528 字节，musl 每组 1024 次、524800 字节。
原串口与重放在 `logs/run/final-submission-recovery-dzXV6cqG/live-ltp-replay.json`。

`write01` 另做双架构单变量对照。候选以 inode 查询取得文件长度，省去写入前读取首数据
扇区。四个对照臂均使用原 glibc ELF、参数和 12 秒期限，实际退出 137 并完成回收。
两臂的追加别名、截断、空洞读回、`fsync` 和实际 VirtIO 写 EIO 后重试均通过。该改动保留在
独立实验，整机结果继续绑定冻结快照。收据为 `logs/run/p3-write-size-phases-yXDYwSLg/`。

| 公开评分器本地重放 | RV musl | RV glibc | LA musl | LA glibc | 合计 |
| --- | ---: | ---: | ---: | ---: | ---: |
| LTP 原始分 | 402 | 405 | 396 | 400 | 1603 |
| iperf | 6 | 6 | 6 | 6 | 24 |
| lmbench | 40.431637 | 40.217838 | 41.558117 | 41.245932 | 163.453523 |
| cyclictest | 5.228835 | 5.266889 | 0 | 4.523866 | 15.019591 |

四组 netperf 的 20 场原输出均有正分，合计 25.543964 分。四组 lmbench 均通过 24 条原
输出、36 个计分字段、八档 `lat_ctx` 及退出和回收核验。原 `Protection fault:` 计时
依次为 307.9606、330.6547、276.8735、278.2957 μs，含原故障诊断开销。

RV musl 的原 hackbench 启动并回收 400 个 worker，输出 `Time: 82.778`。有压力的八线程
场景中第 1 号线程的实际采样数为 0，严格验收失败。RV、LA 的 glibc 均有四场有效采样。
原 SIGINT 到达时，hackbench 按已完成的 40-worker 小组累计报告 80、40 个 worker，
未到达 400 个 worker 全员就绪后的计时点。启动器回收了剩余任务。
LA musl 仍在官方 libc 调度参数查询处退出，沿用[同 ELF 参考证据](#cyclictest-la-musl-reference)。
四组均完成 p3 清理，无组级看门狗超时。整机严格验证因 cyclictest、既有 iozone 向量模式
限制及本地 glibc libctest 判定退出 1。该候选仍待取得 GitLab 线上回执。

该快照的 18 次独占冷启动在 28 个优先性能格中达到 F7LY 底线 27 格，达到同架构
Linux 延迟目标 3 格。四份独立构建的内核与提交产物装载段一致。[固定参照三轮对照](../plans/linux-candidate-performance-roadmap.md#固定-f7ly-和-linux-三轮对照)

#### 单核 sysinfo 纳入后的联合复验

单核 `sysinfo` 扫描范围改动另经双架构 A/B 和原生 1/4 CPU `linux_systemtest` 验证后纳入。
443 个构建文件只有 `kernel/proc.c` 变化。源码归档为
`a922a21452f0573b8666b7006006d17fade09cf37d792d82ce8c6dae4f2921ff`，实际启动归档为
`a1db1ef4b677941e2dddf994950b98156aba3e5c6ad05af093f53d5f1950dc44`。178 项宿主检查全通过。
收据为 `logs/run/submission-sysinfo-final-idk7D0Tn/`。

联合 LTP 四组均记录 169 个实际退出，启动器全部退出 0，未出现 127 或清理错误。
RV musl／glibc 重放为 402／405，LA 为 408／400，合计 1615 原始分。LA musl `times03`
本轮在原 8 秒内输出 12 条 TPASS 和计分汇总。两组 glibc `write01` 仍超时并完成回收。
与 `dff9f529…` 的结果逐项对照，676 个身份中 675 项的原退出、超时和重放判定相同。
差异收据为 `logs/run/submission-sysinfo-final-idk7D0Tn/ltp-vs-previous.json`。

四个新建和增量构建产物逐字节一致。两台客体分别在 QEMU 驱动计时 2393.011 秒和
2669.505 秒闭合 22 组，自然关机且退出 0。旧八套件的 1436 个结果身份与 1544 条参考
计分断言一致。两份 p3 通过 `e2fsck -fn` 并恢复原空闲数及根目录，官方盘快照写入 0 字节。
宿主在运行期间出现墙钟跳变，验收使用驱动记录的单调时钟区间。完整串口和产物在
`logs/run/submission-docker-m98z9su8/`，逐项核验为上述复验收据的 `validation.json`。

iperf 24/24 正分，重放 24 分，netperf 20/20 正分，重放 26.969131 分。四组 lmbench 各取得
24 条原输出、36 个评分字段、八档 `lat_ctx` 和正的保护故障计时，重放合计 168.677396 分。
cyclictest 在 RV 两组和 LA glibc 重放有正分，合计 13.262814 分，四组均完成 p3 清理。
RV musl 的原 400-worker hackbench 输出 `Time: 21.804`，八线程压力场景的实际采样数为
1／0／0／0／0／0／0／0。两组 glibc 有四场有效采样，原 hackbench 全员就绪前收到 SIGINT。
LA musl 仍在原 libc 调度查询退出。严格驱动记录这些缺口、原 iozone 向量模式与本地
glibc libctest 判定，退出 1。19:44 远端核对仍为 `1ff97b2`，21:24 发布核对为 `6958a72`。
该候选与 [22:00 线上回执](#gitlab-eleven-online-20261130-2200) 的对应依据见回执记录。

相同两份精确内核的 p3 受控读错均验证到两个实际 VirtIO EIO，原进程保留、候选引用释放、
预期 SIGBUS 和盘面恢复均通过。宿主重启发生在 LA 自然关机、盘面证据落盘之后，恢复脚本
用留存串口、设备 trace 和独立盘核对剩余断言。收据为 `logs/run/p3-exact-eio-sysinfo-yixbq4Hw/`。

同源发布性能复验取得 18 次有效冷启动，F7LY 优先探针 16/16，原 `lat_proc` 12/12。
相对归档 WHU 原版的 24 个保护格全部通过，同架构 Linux 延迟目标为 4/28。
最终性能及其产物绑定见[单核 sysinfo 扫描范围复验](../plans/linux-candidate-performance-roadmap.md#单核-sysinfo-扫描范围复验)。

<a id="ltp-online-20261128"></a>

### 2026-11-28 LTP 候选的本地验收与线上回执

比赛 GitLab 的 `ltp-169-submit-20261128` 候选为 `cbbec0a1b2f5384ce6bdc8ff6a94ca616dc3cd1a`。
PR #19 记录其 416 个构建输入与候选提交一致。用同一对官方盘、规定比赛镜像和 QEMU 9.2.1 启动，
四组各记录 169 个退出状态，两架构正常关机。最新线上截图提供四组分数，缺少平台构建 SHA、产物散列和原始串口。
GitHub `xv6-test` 的默认八套件及显式 lmbench 联合轮仍待取得可绑定的独立线上回执。
[PR #19 验收记录](https://github.com/sevailen/Whu-os/pull/19) · [比赛候选源码](https://gitlab.eduxiji.net/T2026104869912830/Whu-os/-/tree/cbbec0a1b2f5384ce6bdc8ff6a94ca616dc3cd1a)

| LTP 明细 | RV musl | RV glibc | LA musl | LA glibc | 原始合计 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 32 项基线 | 103 | 103 | 103 | 103 | 412 |
| 169 项本地候选 | 402 | 405 | 408 | 389 | 1604 |
| 最新线上截图 | 401 | 391 | 407 | 347 | 1546 |

本地两份清单重合的 32 项逐项得分一致，新增 137 项贡献 1192 分。两组 glibc 各两项超时，
超时项计 0 分并回收。两组 musl 无超时。`linkat02` 四组因临时卷容量不足退出，得 0 分。
本地与线上相差 58 个原始分，待原始串口确定具体用例。libctest 的线上范围为 RV musl 和 LA musl，
LTP 的四个架构/libc 组合均参与计分。[原始调查与评分证据](../../LTP%20调查报告.md)

| 最新线上截图 | RV musl | RV glibc | LA musl | LA glibc | 明细合计 |
| --- | ---: | ---: | ---: | ---: | ---: |
| basic | 102 | 102 | 102 | 102 | 408 |
| BusyBox | 54 | 54 | 54 | 54 | 216 |
| Lua | 9 | 9 | 9 | 9 | 36 |
| libctest | 217 | — | 217 | — | 434 |
| libcbench | 27.4325 | 29.5744 | 29.4274 | 32.9683 | 119.4027 |
| iozone | 20 | 20 | 20 | 20 | 80 |
| iperf | 4 | 4 | 4 | 4 | 16 |
| netperf | 5.4260 | 5.4379 | 5.5804 | 5.7088 | 22.1531 |
| lmbench | 0 | 0 | 0 | 0 | 0 |
| cyclictest | 0 | 0 | 0 | 0 | 0 |
| LTP | 401 | 391 | 407 | 347 | 1546 |

官方聚合器 `d1bb3a3` 先将相同 libc 的双架构 LTP 原始分相加，再分别应用
`500 × log10(1 + 9 × raw / 10000)`，其中 `raw` 限于 0 到 10000。glibc 的 738 分和 musl 的
808 分合计折算为 229.274073500089，加上其他套件的 1331.555789400628，得到截图总分
**1560.829862900718**。当日 08:30 回执的原始 412 分折算为 73.8649，平台总分为 1405.3819026244967。
最新截图的 LTP 原始明细较该次回执增加 1134 分。[官方总分聚合代码](https://github.com/oscomp/autotest-for-oskernel/blob/d1bb3a3c4b27274e196a2648518525c1a304e339/kernel/postwork.py#L221-L256)

同日下午的较早回执为 430 分，四组 basic 各 102，两个 musl BusyBox 组各 11。公开评分器按
`dmesg`、`du`、`expr` 截断本地串口时依次给出 10、11、12 分。重新构建的双架构短测均越过
`du` 和 `expr`，BusyBox 四组各 54 分。较早回执缺少原始串口，实际中断位置待核实。
[PR #19 回执说明](https://github.com/sevailen/Whu-os/pull/19)

<a id="seven-suite-online-20261125"></a>

### 2026-11-25 七套件试测

2026-11-25 14:48–15:45 的 GitLab `whu-os` 七套件试测回执为 **1309.029130934226** 分。
发布提交为 `ddf8622`。线上下载日志显示双架构 1 CPU/1 GiB、完整七套件和关机记录，
组序、原参数及分组契约与本地候选一致。下载材料未附服务器的提交哈希或产物 SHA。

| 套件 | RV musl | RV glibc | LA musl | LA glibc | 线上总分 |
| --- | --- | --- | --- | --- | --- |
| basic | 102 | 102 | 102 | 102 | 408 |
| BusyBox | 54 | 54 | 54 | 54 | 216 |
| Lua | 9 | 9 | 9 | 9 | 36 |
| libctest | 217 | — | 217 | — | 434 |
| libcbench | 27.4268 | 29.6218 | 29.1412 | 32.8394 | 119.0291 |
| iozone | 20 | 20 | 20 | 20 | 80 |
| iperf | 4 | 4 | 4 | 4 | 16 |
| cyclictest | 0 | 0 | 0 | 0 | 0 |
| lmbench | 0 | 0 | 0 | 0 | 0 |
| LTP | 0 | 0 | 0 | 0 | 0 |
| netperf | 0 | 0 | 0 | 0 | 0 |

- 两架构日志均通过本地结构校验并到达关机。basic、BusyBox、Lua 逐项一致。用同一份归档参考评分器重放，
  线上串口为 1459/1544，本地候选为 1460/1544。唯一变化为 RV glibc 的动态 `setvbuf_unget`，
  本地通过，线上在原预算内超时。四组合的 libctest 串口通过数为 217/182/217/183，共 799/868。
  本次回执的 glibc 两栏均为“—”，也没有 glibc 评分明细，平台端原因未确认。
- iperf 两边都实际完成 24/24。四组合的 `BASIC_TCP`、`REVERSE_TCP` 均为 0 分。线上接收端速率
  分别为 313–325 Kbits/sec 和 343 Kbits/sec，与本地接近。其余四场景每组合各计 1 分。
  `PARALLEL_TCP` 的 RV musl 五路各约 324 Kbits/sec，合计 1.62 Mbits/sec，对应回执基准
  1310.72 Mbits/sec，仍取得 1 分。两类单路 TCP 的回执基准分别为 796、792 Mbits/sec。
  并行汇总和单路显示使用不同单位，回执未提供已解析的实测值。11 月 29 日使用公开评分器和原分组正文
  重现这一判定。当前源码 TCP 默认窗口为 4 KiB，`pselect6` 和 `ppoll` 的
  就绪重扫间隔由 100 毫秒 tick 决定。每 tick 传一个满窗口约为 0.328 Mbit/s，与线上单路量级吻合。
  [公开评分器重放](#public-score-replay-20261129)
- libcbench 每组合均有 27 条真实输出。iozone 每组合仍为 7 次支持输出和 1 次向量模式不支持，
  串口保留 `Selected test not available on the version.`。线上表虽有对应的性能分数，向量模式支持状态沿用串口判定。
  lmbench、LTP、netperf 和 cyclictest 未进入此次提交入口，回执均为 0。
  libcbench 的 108 个计时中有 88 个只得 1 分。两类逐字符 stdio 用例的线上耗时约为回执基准的
  27–127 倍。该性能数据归档于 `libcbench-performance.json`，暂无同宿主同配置的内核归因对照。

原评分回执、两架构串口哈希、逐项差异和重放结果归档在 `logs/run/iperf-online-nOm0APyZ/`，
见 `comparison.json` 与 `reference-comparison.json`。

<a id="public-score-replay-20261129"></a>

### 2026-11-29 公开评分器重放

使用公开仓库提交 `d1bb3a3c4b27274e196a2648518525c1a304e339` 的评分分发函数及原网络、lmbench 评分器。
输入分别为 11 月 25 日七套件线上串口和两套本地正式归档的原串口。
原分发函数与独立截取 START/END 之间正文的重放结果逐字段相同。
[公开分组函数](https://github.com/oscomp/autotest-for-oskernel/blob/d1bb3a3c4b27274e196a2648518525c1a304e339/kernel/run.py#L221-L279)

| 原串口来源 | iperf 重放 | netperf 重放 | lmbench 重放 |
| --- | ---: | ---: | ---: |
| 11 月 25 日七套件线上 | 16，四组各 4 | 未运行 | 未运行 |
| `yp0nmax0` 默认八套件 | 16，四组各 4 | 26.6286，20/20 场有正分 | 未运行 |
| `sdwxhnu8` 八套件加 lmbench | 16，四组各 4 | 26.7952，20/20 场有正分 | 169.3416，四组各 36 项实测字段均被读入 |

公开 iperf 评分器只匹配接收端的 Mbits/sec 和 Gbits/sec。三个批次的四组 `BASIC_TCP` 与
`REVERSE_TCP` 均以 Kbits/sec 输出真实速率，原评分器对缺失值给 0，其余四场解析出的正值低于基准，各给 1 分。
对离线输入副本做等值单位换算后，每组从 4 分变为 6 分。超过基准的吞吐才会在该公开公式中高于 1 分。
另将组外服务端诊断一并送入评分脚本，解析器会把并行 TCP 的汇总错读为反向 TCP，得到每组 5 分。
原分发函数按组边界结束输入，重放应使用组内正文。[公开 iperf 评分器](https://github.com/oscomp/autotest-for-oskernel/blob/d1bb3a3c4b27274e196a2648518525c1a304e339/kernel/judge/judge_iperf-musl.py)

本表记录固定公开版本的离线读数。11 月 25 日的重放分数与回执一致，八套件及显式 lmbench 仍待
对应版本的希冀回执确认。原串口与评分源散列、脚本、逐案读数和发布归档审计位于
`logs/run/roadmap-closeout-20261129/`。[本地收口判定](../plans/team-validation-roadmap.md#validation-closeout-20261129)

<a id="memory-perf-20261129"></a>

### fork/exec 内存性能专项（2026-11-29）

以 `xv6-test` 的 `102cbd1` 为基线，在既有竞赛 Docker 镜像和 QEMU 9.2.1 中执行私有探针。
基线和按需栈候选各覆盖 RV、LA 单核及四核，每种配置三次冷启动，各 2592 条样本。
24 个客体均自然关机，官方盘和辅助底图前后散列一致。候选少占 128 页，
16 MiB fork+exec 在 RV 单核、RV 四核及 LA 单核的中位数上升，
两架构 1/4 CPU 的原 VM 测试也都触发普通映射容量从 8192 降为 8191 的回退。候选停在专项评估。
本轮官方套件沿用已验收的源码与产物绑定。
[性能样本、回归与命令](../plans/kernel-memory-performance-roadmap.md#执行记录) ·
[下一轮写时复制计划](../plans/linux-fork-memory-followup.md)

<a id="fork-cow-20261129"></a>

### Linux 私有堆页 COW 专项（2026-11-29）

私有候选源于 `102cbd1`。QEMU 9.2.1 下，首版缩减 4096 张 16 MiB fork+exec 和只读负载的
观测附加页，也观察到逐页写的缺页与同步开销。采用定向 TLB 同步的补丁在 RV 128 MiB、
LA 256 MiB 的四种架构/CPU 配置通过栈限额、COW 隔离、内存耗尽回填重试、原 VM、
futex 和线程 VM 测试，两架构四核的原并行测试通过。例行宿主检查 25/25。
后续批量继承候选与基线、F7LY 的三方对照完成 36 次冷启动和 7776 条样本。
4/16 MiB fork+exec 和只读共 16 格，候选有 14 格的汇总中位数领先 F7LY。
两组 LA 4 MiB 只读尚待改善。16 MiB 逐页写仍为本项目基线的 7.2–7.9 倍耗时。
候选四组合的 12 个原 `lat_proc` 顶层均退出 0，p3 恢复且双架构自然关机，
各项原计时仍高于相应 F7LY 参照。原生 `usertests -q` 双架构四核通过，LA 用默认盘独立复验。
性能与正确性证据按补丁 SHA 绑定，正式套件成绩按其已验收源码记录。
[源码、性能与私有验收](../plans/linux-fork-memory-followup.md#2026-11-29-执行记录)

<a id="linux-candidate-20261129"></a>

### Linux 候选基线与固定开销诊断（2026-11-29）

以 `102cbd1` 和已验的 `cow-batched.patch` 启动路线，使用规定 Docker 镜像和 QEMU 9.2.1。
私有计数器构建在双架构 1/4 CPU 的四轮冷启动中完成 864 个样本，自然关机且底盘散列一致。
LA 4 MiB 只读的 `uvmcopy` 每次复制约 130 张非堆页。RV Linux 4 KiB 的原探针在全系统空闲页数
相等的断言处提前退出，部分计时不进入比较。已冻结修订后的双架构共用 ELF，保留 WHU 和 F7LY
的逐批页回收核验。LA Linux `7.0.13` 已在 1/4 CPU 确认 4 KiB 页、官方 BusyBox 实际退出与自然关机。
原 LA ELF 的内联 syscall 缺少临时寄存器 clobber，修订后按同一 ELF 重取配对。RV、LA 单核原
`lat_proc` 的 12 项分段运行均完成并自然关机，共核对 14867 个后代的派发、退出和释放，p3 回收通过。
双架构共用 ELF 的四方配对已完成 48 次冷启动和 10368 个样本，全部自然关机且输入散列一致。
当前堆页 COW 的 16 个优先格有 11 个达到 F7LY 底线，LA 四格只读与 RV 单核 4 MiB 只读待收口。
LA 四核 16 MiB 只读达到同架构 Linux 中位数和 P95 目标。栈页 COW 私有候选在 RV 128 MiB、
LA 256 MiB 的单核和四核通过 34 条专项命令。另有 24 次冷启动和 5184 条普通构建样本，
全部自然关机，16 个优先格相对堆页 COW 的汇总中位数和 P95 下降，八个只读格各少占 127 页。
单核小 exec 和逐页写的 P95 回退保留原值。原 `lat_proc` 的 RV 和 LA 各三轮三方对照通过有效性核验，
18 台客体均自然关机。起点的堆页 COW 在 12 格均未通过 F7LY 三轮门槛。
另跑双架构 Linux musl 的原 exec/shell 内部退出诊断，实际 helper 退出为 0，等待、后代闭合和自然关机均通过。
LA 原 `lat_proc` 的首对栈页 COW 普通构建六项计时均下降，两个客体自然关机且 p3 回收通过。
常驻 ELF 页共享候选在 RV、LA 单核、四核通过 42 条专项命令。两个保护用例的观测附加页，
RV 均由 86 降到 14，LA 均由 89 降到 16。
LA 原 `lat_proc` 两轮普通交替对照中，叠加 ELF 页共享后 fork 和 exec 四项均更快。
glibc shell 连续两轮上升 9.3% 和 6.3%，musl shell 两轮方向不同。
RV 首对 fork 和 exec 四项也更快，glibc shell 上升 1.6%。所有客体自然关机且 p3 回收通过，
需按三轮正式门槛复核。
LA 原 `lat_proc -P 1 exec` 的两组普通定位读对照通过，p3 回收和底盘散列一致。
两轮 musl 耗时下降 18.4%–19.4%，glibc 下降 23.4%–23.8%。
LA `sysinfo` 计数对照的 2592 条样本完整，4 MiB 只读的开读前区间缩短，单核、四核的总延迟 P95 均上升。
RV 的 `sysinfo` 原生单核、四核审计也通过。每个基线、候选客体均有 27 条记录，四核覆盖 CPU 0–3。
LA 的零用户目标 TLB 候选在 12 次普通冷启动中降低 16 MiB 逐页写的中位数和 P95，64 KiB exec 的 P95 上升。
在该候选上增加连续写批量分裂后，LA 12 次普通冷启动和 2592 条样本有效，16 MiB 逐页写中位数
降至 26.798／27.447 ms（1／4 CPU）。原版参照为 14.096／13.731 ms，最终同轮原版回归待验。
LA 稀疏写对照另有 12 次有效冷启动，16 MiB 的观测峰值两臂同为 280 页，逐批页回收相同。
只读盘 ELF 页复用的两组 LA 原 shell 交替配对通过，候选 musl 为 13.920–14.340 ms，
glibc 为 13.982–14.615 ms。四台自然关机，实际等待、p3 回收和散列通过。
双架构 R/O ELF 页隔离专项共 10 次有效启动，四核证实仍被多个进程持有的缓存页发生换出，读写隔离和回收通过。
按 F7LY 复现的初始栈按需驻留通过 RV 128 MiB、LA 256 MiB 各单核及四核八次启动和 64 条专项命令。
空栈页首次读提交、权限、并发、100 KiB 限额及回收通过。LA 普通单变量首轮的六项原 `lat_proc`
均缩短，按需版 musl/glibc `exec` 为 5.113／4.662 ms。冻结组合的 RV 和 LA 首轮共 12 项原 `lat_proc`
均领先同轮 F7LY，六台客体自然关机且资源核验通过。双架构探针 48 次冷启动全部有效，
F7LY 三轮门槛通过 14/16 格，Linux 中位数与 P95 达标 2/16 格。
LA 两个单核只读格的 P95 在该快照仍高于 F7LY。后续批量继承快照另过 LA 三轮 8/8 格，Linux 达标 3/8 格。
此后开发轮复用冻结 F7LY 实测。新入口首次运行只启动一台 LA WHU，216 条探针样本和资源检查通过，
单核 9 格的中位数和 P95 均低于对应的固定 F7LY 数值。RV 批量继承快照的两次 WHU 客体取到
432 条探针样本，8 个优先格均低于固定参照。RV 原 `lat_proc` 的一次 WHU 客体六项均低于固定中位数。
最新批量继承冻结组合另以同源双架构构建各跑一次原 `lat_proc`。两台自然关机，12 项真实等待、
后代闭合和 p3 恢复通过。固定 F7LY 中位数对照 RV 6/6、LA 5/6 领先，LA musl `fork+execve`
为 5.199／5.107 ms。堆页 COW 草稿 PR #20 的独立构建通过 RV/LA 单核和四核的 30 条专项
及 25 项宿主检查。本轮无更新 LTP 成绩，原线上 1546 分沿用对应回执。
在同一批量继承快照上增加 p3 首扇区复用，双架构单轮 `lat_proc` 12 项均领先固定 F7LY，
LA 与 RV 的 musl `fork+execve` 分别为 3.572 和 4.539 ms。真实等待、后代闭合、p3 恢复及自然关机通过。
批量继承快照另做两轮 RV 单核短负载复测，432 条有效样本的 9/9 格汇总中位数和 P95 均领先固定 F7LY，
含上一轮 P95 落后的 64 KiB 读写两格。
重基的 32 页批量分裂候选通过 RV 的低内存 OOM 和四核 TLB 确认专项。以同一单核探针跑三臂首轮，
RV/LA 的 16 MiB 逐页写中位数分别从组合基线的 134.538／104.627 ms 降至 14.227／12.964 ms，
当轮 WHU 原版为 19.156／17.155 ms。六台客体的总 1296 条样本、逐批回收与自然关机有效。
RV 同轮稀疏写三臂另取得 648 条样本。候选 16 MiB 稀疏写较组合基线更快，峰值页数相同，
64 KiB 稀疏写和 16 MiB 只读的单轮 P95 上升，继续保留原样本及复验项。
RV 单核三轮复测的 1944 条样本均有效，16 MiB 只读的候选／组合基线 P95 为 3.152／2.394 ms，
上轮 9.141 ms 未重现。LA 稀疏首轮三臂各 216 条有效样本，低内存单核、四核的 19 项专项通过。
组合候选 `gate-xzBedXgd` 双架构 exec 和 p3 的 8 条实际运行及 25 项宿主检查通过。
原 `lat_proc` 单轮的 12 格均领先固定 F7LY，两台自然关机且 p3 恢复。
该快照的 LA 单核和四核探针首轮 18/18 格领先。RV 的四核补测两轮 9/9 格领先，
4 MiB 只读 P95 为 1.219 ms，含首轮的三次四核样本汇总为 1.580 ms。
另在独立 512 槽、AF_UNIX `socketpair` 候选运行原 hackbench。四组合均达到 400 个活动 worker，
原 SIGINT 后等待状态为 0。两台客体自然关机，p3 恢复。正式 cyclictest 运行和线上成绩仍待验收。
该压力候选在 RV 64 KiB 的 exec、读、写及 LA 64 KiB、4 MiB 只读尚未达到固定 F7LY 单轮参照。
发布门槛以最终候选的逐格三轮配对判定。

GitLab 开发候选的构建输入固定于 `fb39e52`。QEMU 9.2.1 双架构提交构建、再构建散列及 25 项宿主检查已通过。
默认轮的前四套件共 1252 个结果身份与既有基线一致，musl libctest 双架构均为 217/217。
RV、LA 的 glibc libctest 本地结果分别为 187/217、188/217，继续按既定线上范围处理。
默认轮剩余套件及显式 lmbench 的完整联合验收仍在进行。线上结果沿用各自的历史快照。
[GitLab 快照及运行记录](../plans/linux-candidate-performance-roadmap.md#gitlab-开发候选快照)

[命令、输入散列与配对状态](../plans/linux-candidate-performance-roadmap.md#2026-11-29-实施记录)

<a id="iperf-window-20261128"></a>

### 2026-11-28 RV iperf 默认窗口对照

同一冻结源码、官方原盘、辅助底图和 iperf 原参数，两轮只改变内核中 TCP 默认收发窗口。
表中均为接收端报告，五路 TCP 使用汇总行，速率以 Mbit/s 记录。

| 组合与窗口 | 单路 TCP | 五路 TCP 合计 | 单路反向 TCP |
| --- | ---: | ---: | ---: |
| RV musl，4 KiB | 0.317 | 1.58 | 0.344 |
| RV musl，64 KiB | 5.07 | 25.4 | 5.50 |
| RV glibc，4 KiB | 0.317 | 1.58 | 0.344 |
| RV glibc，64 KiB | 5.06 | 25.3 | 5.49 |

两轮各 12 场成功退出，UDP 接收速率保持到原输出精度。两个客体均报告后代回收和端口重绑成功，
自然关机，官方盘和辅助底图散列一致。窗口增大后吞吐近似同比增加，支持默认窗口限制吞吐的判断。
就绪唤醒需要独立对照，线上单位识别和实测值到得分的映射仍待验证。
实际命令、源码改动、产物散列和串口归档于 `logs/run/unixbench-write-path-FPi2e8lx/iperf-window/`。

<a id="network-readiness-20261128"></a>

### 2026-11-28 同 4 KiB 窗口的就绪通知对照

双架构各按原版、候选、候选、原版执行独立冷启动。每台各 12 场 iperf 和 10 场 netperf，
从串口验证原参数、正流量或事务计数、原退出、服务器与后代回收、路径和端口重绑。
八台客体均自然关机，盘散列相同。下表为两次接收端读数和候选相对基线的中位数倍数。

| 组合 | BASIC_TCP 原版 → 候选（Mbit/s） | REVERSE_TCP 原版 → 候选（Mbit/s） | netperf TCP_STREAM | UDP_RR | TCP_CRR |
| --- | --- | --- | ---: | ---: | ---: |
| RV musl | 0.317 / 0.317 → 27.9 / 28.8 | 0.344 / 0.344 → 27.5 / 28.0 | 2.65× | 0.80× | 0.73× |
| RV glibc | 0.316 / 0.317 → 28.7 / 29.5 | 0.344 / 0.344 → 26.9 / 26.4 | 2.73× | 0.79× | 0.75× |
| LA musl | 0.316 / 0.316 → 37.9 / 39.6 | 0.344 / 0.344 → 38.2 / 40.1 | 2.01× | 0.80× | 0.74× |
| LA glibc | 0.316 / 0.316 → 39.1 / 39.1 | 0.344 / 0.344 → 38.1 / 37.8 | 2.02× | 0.79× | 0.73× |

同窗口下的结果表明 100 毫秒重扫影响单路 TCP 吞吐。短事务的下降使该候选留在独立试验中。
实际命令、补丁和逐场串口在 `logs/run/roadmap-closeout-AXaVnyiy/net-readiness/` 及同级
`poll.patch`、`net-readiness-verified.json`。线上评分仍待同版本回执。

后续对照使用同一 4 KiB 窗口，流缓冲满或重新可写时只通知登记的等待者，沿用定时检查其他状态。
双架构各两次冷启动，88 个原场景及回收均通过。四组合 `BASIC_TCP` 为 30.3–43.3 Mbit/s，
`REVERSE_TCP` 为 30.2–40.9 Mbit/s。UDP_RR 中位数为原版的 0.965–0.999 倍，TCP_CRR 为 0.871–0.947 倍。
短连接仍有下降，结果保留为性能取证。逐场串口见同批 `net-stream/`，复算见 `net-stream-verified.json`。

<a id="pipe-span-20261128"></a>

### 2026-11-28 管道批量复制的定量对照

同一 `ccc6115a…` 输入和工具链，用 QEMU 9.2.1、单核、1 GiB 和独立覆盖层冷启动。
原版及批量复制候选各冷启动两次，每次完成两轮 2097165 字节传输并逐字节验证。
四核验证和四组合原 `bw_pipe -P 1` 单项另行冷启动。

| 架构 | 固定量原版范围（秒） | 固定量候选范围（秒） | 中位耗时倍数 | 原 bw_pipe 候选 musl / glibc（MB/s） |
| --- | ---: | ---: | ---: | ---: |
| RV | 12.284–12.472 | 1.298–1.526 | 9.03× | 1.51 / 1.53 |
| LA | 5.733–5.858 | 0.705–0.749 | 8.02× | 3.15 / 3.23 |

所有受测启动都通过 `linux_filetest` 的 OFD、向量、管道、原子写、元数据和命名空间断言；
原 bw_pipe 父进程退出 0 并回收全部后代。12 台客体均自然关机，原盘和辅助底图散列一致。
构建、重复读数、原盘 ELF 与命令见 `logs/run/roadmap-closeout-AXaVnyiy/pipe-span/` 及同级
`pipe-span.patch`、`pipe-span-verified.json`。整机预算使用独立的同源码联合运行判断。

<a id="setvbuf-unget-20261125"></a>

### 2026-11-25 本地 `setvbuf_unget` 复核

基线为 `xv6-test` 的 `3f24ad8` 工作快照，源码归档 SHA-256
`a78bad79393d399479ce10359e75235dc4c465e393cb23a3b7d75c155262ff26`。
QEMU 9.2.1、1 CPU/1 GiB，复用规定镜像 `zhouzhouyi/os-contest:20260510`，镜像 ID
`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`。
私有选择启动器保留原 ELF、`runtest` 参数、cwd、libc 环境及 5 秒期限。官方盘只读，辅助盘用独立 snapshot。
RV glibc 基线动态冷暖 6/6、静态 2/2 通过。私有计时中，动态子进程用时约 2.05–2.57 秒，
exec 和文件 mmap 合计约 0.50–0.67 秒，用户 CPU tick 约 1.4–1.6 秒。glibc 缓冲持续扩大，到
现有映射及堆边界后正常退出，父进程消费 SIGCHLD 后打印原 `Pass!`。

在同一 CPU 和同一辅助盘以 ABBA 顺序对照驱动改动前后，各自使用独立快照。无额外竞争时，
动态均 6/6 通过，串口 START 到 END 的中位数从 1.809 秒降为 1.597 秒。两个人为宿主竞争任务
与客体同核时，旧版动态 0/6，改单次块读后 4/6。仍有两次超时，线上真实宿主的首因及再次评分待确认。
该对照与正式六套件验收分别记录。命令、源码、私有补丁、原用例清单、分段计时、串口和盘散列
见 `logs/run/setvbuf-online-Zz7Ais58/`。

正式六套件验证使用 `bash scripts/boot/docker-submission.sh <RV官方盘> <LA官方盘>`，
405 项源码归档 SHA-256 为
`d61507341322e9b0bfa294670a86a0ec3ed9d20a368389207685e19c3d02c930`，
与本轮复现基线的 405 项内容及模式比较，唯一变化是 `kernel/virtio_ro.c`。
同镜像、QEMU 9.2.1 各 1 CPU/1 GiB，双架构在一批内并行，各客体按原顺序执行六组并自然关机。
官方盘和辅助盘散列一致，双架构产物增量构建前后散列一致。
四组合 libctest 为 217/183/217/183，共 800/868，所有静态和动态 `setvbuf_unget` 共 8/8。
相对 NET3，1252 个原身份和 1544 个原评分断言零回退，评分重放为 1460/1544。
严格 CLI 因 68 个已知 glibc FAIL 和 4 个原 iozone 向量模式不支持退出 1，证据导出退出 0。
正式命令配置、盘散列、产物和结果见 `logs/run/submission-docker-v77r8q6j/` 的
`reuse.json`、`schedule.json` 和双架构日志。逐项对照见
`logs/run/setvbuf-online-Zz7Ais58/platform-comparison.json`。

同一源码归档的 13 项私有驱动检查均有客体 PASS、退出 0 及盘散列一致的回执。
范围为损坏长度/ID/状态、仿真 512 字节盘尾跨块读取、越界拒绝、双架构 4 CPU 启动、
RV modern transport 及缓存页分配失败回退。外层 Docker 命令报告退出 1，工作日志未给出错误；
容器内和导出后的完整回执 SHA-256 一致。证据在 `logs/run/setvbuf-online-Zz7Ais58/checks/`。

### 2026-11-15 历史回执

2026-11-15用户回执587及下载原输出归档于E47，原参考评分器离线重放一致。

| 评分单位 | RV musl | RV glibc | LA musl | LA glibc |
| --- | --- | --- | --- | --- |
| basic原断言 | 102/102 | 102/102 | 102/102 | 102/102 |
| BusyBox参考分 | 53/55；组240秒超时、缺最后find | 未运行 | 54/55 | 54/55 |
| Lua | 未运行 | 未运行 | 9/9 | 9/9 |
| libctest | 当时未接入 | 当时未接入 | 当时未接入 | 当时未接入 |
| 合分 | 155 | 102 | 165 | 165 |

RV最后完成rm后组超时，后续组没有START；不能把零分记成已运行失败或断言find死锁。
LA与当时本地一致。服务器未提供源码/产物/盘SHA及完整QEMU构建信息，不能独立证明
线上二进制与某一本地冻结逐字节相同。阶段9锁优化和阶段10接入的线上结果仍待用户复测。

## 源码与环境绑定

### G1单成员组与稳定身份（E68，约定验收完成）

本轮在生命周期修复基线上实现独立group附件/TGID、可见TID访问器和64位稳定cookie，
迁移scheduler、sleep owner及proc/prlimit/信号身份消费者；未新增syscall、THREAD或组退出/exec。
产品A/B各240项，A归档SHA-256为
`5aa55403851c20253a7220b426a823ba590d7da0930d5ed322eb783643537d29`，B为
`0a19244419913e986b1acc663d719a704fda0df34d70879523d1c9661c669da6`。
两者仅选装的linux_systemtest源码不同；两次实际default make all的双内核/辅助盘
四产物逐字节一致。A运行不能记为B重新实跑，源清单、实际产物与等价性证明分别保留。

A的双架构1CPU identity、4CPU完整linux_task/fd/VM/信号/usertests -q均通过，
另有双架构4CPU prlimit通过。B的干净源码完整入口19/19，运行前240项清单含mkfs全部匹配。
首轮A入口的239项与额外pyc记录另存，不代替最终B完整绑定。初次systemtest在proc目录类型断言失败，
同一旧断言已在E66基线实跑复现；B按名称严格验证self/exe链接类型、inode、目标与目录计数，
保留原偏移/权限/快照/内存/负载断言后，两架构4CPU完整systemtest均通过。
初次失败与历史复现保留为FAIL，没有回填PASS；未修改官方测试脚本、输入盘或有效断言。
生产sleeplock真实C代码的optimized和ASAN/UBSAN host压力均通过，各8000次获取，
该模型不计guest成绩。每task增加一页group的回收由原生资源失败/回收及多核实际路径覆盖。

固定Docker镜像/ID沿用下文；专项RV128MiB/LA256MiB，1/4CPU；平台两架构各1CPU/1GiB，
原runner每项5秒。两版均完成basic/BusyBox/Lua/完整libctest及自动关机，逐身份与各自E66
输入/资源相同、零回退零状态变化；每版libctest仍692/868，原评分重放各1352。
10.0.2使用A，9.2.1使用B，实际默认产物等价性已核对。完整脚本因真实libctest缺口保留driver exit1，
不能把G1基线不退化写成完整libctest已通过。线上仍为旧587分回执。

### 生命周期修复基线（E66）

基点`0af6cd338e1156ba1a23958af1a637d22446a446`加生命周期批次修复，产品源码240项。
实际源码归档SHA-256为
`d536a2d720ab1fc30b43a96ca9c4070eb1367c6451f161bd966e04ef30e4cffe`；
产品补丁SHA-256为`96b06f32078dfc97d4cbbb61f2ccc31205a19bdd7128d2f307ba102e29fd05ed`。
两版平台与四组专项的容器源码清单均逐文件匹配该候选；未以单一HEAD代替未提交源码身份。
两版的官方源盘前后SHA不变，容器内官方/辅助盘前后SHA也相同，辅助盘使用独立snapshot；
增量`make all`与首次构建导出产物逐字节相同。

Docker仍为下文固定镜像/ID；专项为RV128MiB、LA256MiB，单核和4CPU；
平台为两架构1CPU/1GiB、QEMU10.0.2及9.2.1，原libctest每项5秒保持。
实际运行现有`docker-smoke.sh`、`firmware-entry-test.sh`及`docker-submission.sh`，
使用可用Docker客户端，官方盘只读挂载；客户端路径适配、完整命令/参数、源码与输入散列均存E66。
没有把QEMU10的结果当QEMU9结果，也没有重写官方盘或断言。

与各自旧平台逐身份、顺序及输入清单对照：10.0.2零退化、零状态变化；
9.2.1零退化，仅上述setvbuf_unget从旧timeout转PASS。原评分器源码及输入/输出散列保留。
两轮共1736次libctest调用均实际执行；每轮仍有176个真实FAIL，未计成通过。

### G0合同取证（E67，不是WHU测试成绩）

产品240项逐文件仍匹配E66候选；本批只维护现有plan/spec/ADR，没有构建或重跑guest。
从两份只读官方盘核对四组合8份entry ELF、原runner/脚本及真实libc/解释器，保存SHA和
反汇编。固定Docker镜像/ID沿用E66，Linux原生raw SYS_clone参考为x86_64 Linux6.6.87.2，
容器256MiB/2CPU/96pid，35秒上限；43条记录的16项一致性检查成立。
原ELF的Linux-user参考使用另记的QEMU8.2.2：RV56次，48次exit0、5次exit1、3次SIGABRT；
LA12次，2次exit0、2次exit1、6次超时、1次SIGSEGV、1次SIGABRT。
这些是合同观察，均不计上方WHU通过率，亦不替代原runner的5秒验收。

robust参考受工具99/100返回ENOSYS限制；glibc动态取消在已核对的原盘默认库布局缺
libgcc_s.so.1时中止，未补工具链库。解释器别名只为参考运行建立在抽取目录，官方源盘
只读且SHA保持不变。原指令、动态到达、未触达、工具/资源阻塞均在矩阵中分开。
结论见[目标规格§1.1—1.4](next-stage-functional-contract.md#11-g0-原调用矩阵与证据边界)，
G0交付时G1—G6尚未实施；后续G1实测见E68，线上回执仍单独保留。

### 阶段10历史绑定（不代表本轮重新运行）

阶段10实测产品共240项，B archive SHA为
`83716eebf7467188852c6c222d0b41c930769b5d88c2a32be1933c111428f922`；
A archive SHA为`333e4dd5d4557e174ac19e21c416c931f278083fd8fea20842f5469b5bc83324`。
归档位于E62同总目录candidate-final-a/b，均含逐文件manifest。
2026-11-16发布C240仅去除linux_exetest.c、linux_preadtest.c各一行EOF空白，语句/断言不变。
C archive SHA为806c0e7d5cf1adb20c026b7797325e7be4f233b2a21c9851ea4b7c0d909bbd3a，
清单与双架构实际产物绑定见logs/run/publish-main-20261116/release-source/和release-build/；
双内核、各55用户ELF和双原生盘共114产物实际构建与B逐字节相同。产品提交为1dd86a7。
根README、Makefile与其余238项B输入不改；提交时按C索引逐项核对。无新guest实跑，
不将旧B/A的成绩改写成C重新运行。两EOF专项本来不在提交NAMES，提交路径仍采用既有B绑定。

完整full/平台为A实跑；B唯一源码差异为未被原脚本调用的user/linux_filetest.c项目断言：
改验真实64位seek、EOF不回绕、INT64_MAX+1溢出且位置不变。B专项/入口另实跑。
独立full的B build只对实际采集的RV内核/launcher与LA内核/init/sh/linux_run/launcher
逐字节比较，辅助盘hash不同，不宣称全盘或未采集ELF相同；E55同目录supplement保存
后续证据，原A收据不改。平台全部执行输入及布局另由E56独立重建绑定。
**A实跑+B产物绑定不等于B重新运行完整清单或平台。**

Docker：zhouzhouyi/os-contest:20260510，ID
`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`。
官方盘只读、原生盘独立snapshot；路径/完整盘SHA见[清单](test-inventory.md)。
旧worktree的HEAD dbf2172不包含当时未提交阶段9/10，归档manifest才是历史实测依据。
本次发布提交见Git与交付回执；整合到主目录后不把同一证据冒充主目录新实测。

## 项目回归与证据入口

本轮E66：双架构4CPU的`linux_task lifecycle`、`linux_fd`、`linux_vm`、`linux_signaltest`与
完整`usertests -q`通过；单核完整`linux_task`（含既有断言及新增压力）均通过。
新增用例覆盖共享files成功/失败exec、两阶段各6000次pipe失败/槽复用、24轮共享mm与
匿名/文件VMA的exec/exit/reap和写回。旧基点仅替换同一回归程序后，单核RV确定性在
父CLOEXEC保留断言失败，修复版通过；竞态压力不宣称旧版每轮必失败。
完整入口19/19通过，含最高RV8/LA12核、原生测试及负向/电源。入口脚本的源码收据记录239项，
遗漏的仅是未修改的`mkfs/mkfs.c`；专项和平台完整240项清单另外核验，不伪称入口脚本自身记录了240项。
初稿曾有诊断PASS标记不匹配、选错VM测试入口及RV诊断程序隐式库调用的失败；均保留原记录，
不计为最终通过。最终候选重新构建并完成上述验收，没有改原测试断言或延长libctest时间。

以下为阶段10历史项目回归：

B240入口19/19、FDT37/37、负向27/27，RV8CPU/LA12CPU默认usertests -q及writebig
通过。双架构4CPU各12项专项通过；RV完整linux_protect含NX/icache通过，空闲页31714
前后一致，normal仅用native盘，ext4由mapping专项覆盖。LA完整NX固定环境限制仍未记通过。
FIXED三类故障注入共30/30，host解析器67+5+17+26共115通过；它们不加入官方分母。
实际guest pread锁等待EINTR未单独测到，yield不证明跨CPU迁移，host模型不代替客体证据。

以下相对仓库根；长日志不进Git。本机主目录保留必要证据副本，复制清单和来源记录于
logs/run/publish-main-20261116/。旧历史细节可查备份/Git，不在此重复维护所有旧通过数。

| 编号 | 证据路径 |
| --- | --- |
| E39 | logs/run/stage8-getrandom-host-review-tekATO8h/verification.json：未变随机源的算法/边界历史host证据 |
| E47 | logs/run/stage8-server-comparison-p6mgcbue/verification.json：线上587原字节、评分重放与差异 |
| E48 | logs/run/stage9-traversal-profile-27de6eqd/verification.json：匹配插桩、候选否决及du/find收益 |
| E49 | logs/run/sleeplock-host-0gev1t6z/verification.json：真实c/h竞争host模型 |
| E55 | logs/run/stage10-libctest-execution-2y2qu5za/full-final-a/verification.json；同目录supplement-verification.json及b-build-binding/verification.json |
| E56 | logs/run/stage10-platform-5ojzndt6/verification.json及A-runtime-B-build-equivalence.json：两版平台、原评分、CLI1 |
| E57 | logs/run/stage10-final-b-entry-native-sWmW3yKr/verification.json：B入口/默认多核；原缺一条收尾收据及同源补跑分别保留 |
| E58 | logs/run/stage10-libctest-execution-2y2qu5za/final-b-probes/verification.json及rv-full-protect/riscv-qemu/result.json |
| E59 | logs/run/stage10-mmap-faults-ohRKUM3y/verification.json：读EIO/旧SHARED写回EIO/目标PT预分配ENOMEM，各架构各5轮，私有499不属ABI |
| E60 | logs/run/stage10-glibc-audit-ZLs0dvHn/verification.json：资源/原断言及34次Linux参考诊断 |
| E61 | logs/run/stage10-default-fs-capacity-9wHWUz54/verification.json：仅vmtest去DWARF，全部ALLOC/PHT/entry不变 |
| E62 | logs/run/stage10-libctest-execution-2y2qu5za/verification.json：阶段10整体交付与保留缺口 |
| E63 | logs/run/stage10-platform-5ojzndt6/serial-setvbuf-verification.json：8有效身份7Pass/1timeout，误构建4static另存不计 |
| E64 | logs/run/stage10-libctest-execution-2y2qu5za/printf-g-zeros-recheck/verification.json：4窄复核Pass，原full timeout不改 |
| E65 | logs/run/stage10-libctest-execution-2y2qu5za/host-parser/verification.json：115host原stdout/真实退出/SHA |
| E66 | logs/run/lifecycle-evidence-o4tk4dtc/verification.json：本轮源码/补丁绑定、单/多核生命周期、入口19/19、双QEMU平台、逐身份比较及原评分器重放 |
| E67 | logs/run/g0-contract-82sj6y4o/verification.json：四组合原ELF/库ABI矩阵、Linux参考、当前消费者、状态/引用/锁序合同；非WHU成绩 |
| E68 | logs/run/g1-identity-ku9epbmg/verification.json：G1身份/锁/生命周期、单/多核、入口与平台回归；A/B及旧专项失败复现分别绑定 |
| E69 | logs/run/p2-thread-groups-j0nrradn/verification.json：P2最终S同源汇总、70功能/110映射/24因果场景、入口/原生/双QEMU逐身份与原评分、并行正例和历史同ELF负例；241项内容及权限绑定 |
| E70 | logs/run/p2-remote-integration-5nvo19ji/verification.json：远程c24与P2整合、I242源码/权限、最新串行平台718/718及首轮716/717、原评分、核心专项及首轮失败/独立复核；窄诊断不替代整轮 |
| E71 | logs/run/pr3-fs-integration-OUoR35dw/verification.json：J243源码、QEMU9专项/入口、冷盘/同ELF因果负例、真实FLUSH-EIO/ENOSPC与完整平台逐身份及原评分；已合并原PR #3 |
| E72 | logs/run/pr4-pr8-integration-u9HKu2GH/verification.json：C250完整试验及分版本专项，728/868、14增益/4条件变量旧PASS回退，合并验收未通过；后续最小REQUEUE修复另列 |
| E73 | logs/run/pr4-pr8-integration-u9HKu2GH/verification.json：D250最小REQUEUE、公共/56生命周期/8原cond、入口19及最终736/868完整平台，1252身份/原评分零退化18增益 |
| E74 | logs/run/p3-threads-7uj311qe/：F3 robust/内部取消、MAP_STACK与运行目录前置；54专项、32/56生命周期、产品入口19及786/868平台；final3-comparison.json为1252身份/原评分零回退50增益 |
| E75 | logs/run/p3-completion-tl624pqm/verification.json：64VMA/页快照/无分配清理、RO等待修复；341项最终归档e537bb56…90869，54专项+4映射、32/56生命周期、入口19、64准备OOM/10 RO私有故障；788/868，1252身份与原评分零回退2增益；原取消8身份仍FAIL |
| E76 | logs/run/p3-cancel-resource-hxa2abbt/verification.json：373项源码展开资源接线，C1离线构建/缓存/恢复、36私有资源检查、54专项/4映射、32/56生命周期及入口19/19；完整平台792/868，1252原身份和评分断言零回退4增益，原取消点4身份仍FAIL |
| E77 | logs/run/whu-p3-publish-ek7_ucik/verification.json：分段暂存树双架构独立检查、展开库SHA及内核ALLOC等价、文档检查与发布提交绑定；非新一次完整平台实跑 |
| E78 | logs/run/p3-join-boundary-nhxwzesk/verification.json：四份原ELF/DSO指令、上游BZ33717及双架构1/4CPU三场景12条私有因果观察；原盘和产品零漂移，未新增官方PASS；已批准内核子阶段收口，原库符合性与原身份验收继续未完成 |
| E79 | logs/run/llvm-mo-u8jdfxbb/verification.json：GCC/Clang MO关/开三组RV构建、6组单/四核回归、两组原basic各64/64、QEMU9七轮微基准与组合负载；LOAD少4KiB，组合负载中位+3.44%，候选未采纳，默认工具链及完整平台成绩不变 |
| P4-BASE | logs/run/p4-libcbench-20261119-03/verification.json：8次四组合原入口/私有诊断、四份原ELF各27次调用指令及108条子项账目；源码374项，373产品输入零漂移。真实故障、静默clone/stdio失败和120秒外层观察未完成均保留；源盘/原生输入不变，未改内核或新增官方PASS |
| P4-FINAL | logs/run/p4-resources-20261120/verification.json：379项最终源码1c92ec…ab8e；真实栈限额32专项/40原身份、八轮原libcbench各27项工作量、入口19/19；同源平台792/868，1252身份与1544断言零回退；原76FAIL及原四库缺陷保留，默认libcbench提交接线未实施 |
| P4-ENTRY | logs/run/p4-submission-20261121/verification.json：381项正式源码8b82cf…bfee；默认接入两组原libcbench，无输入双架构自然关机，4组合/18异常检查；原1252身份/1544断言零回退，792/868保留；另行私有诊断核验108项真实创建量/5MB读写，无smaps或新线上分数 |
| E69-B/R | logs/run/p2-thread-groups-j0nrradn/B-platform-verification.json、R-platform-verification.json：保留中间平台记录；不代替最终S |

后续每次正式验收更新对应身份、日期、源码、环境及真实退出，未运行没有通过率；
纯文档整理不使产品实测失效。线上回执单列，不用本地重放覆盖；各套件与项目回归不混分母。
下一步范围见[计划](https://github.com/sevailen/Whu-os/blob/5bd0604392247698a649c4f132ba6460e9f3b70d/docs/plans/f7ly-followup-implementation.md)，阶段总结见[入口](../plans/README.md)。


## IO-CORE与IO-ENTRY（2026-11-21）

公共内核最终输入`final8`含最小SysV IPC_PRIVATE 194—197、真实sync81、零fd pselect6(72)、
可写ext4执行pin/PRIVATE页源与EOF洞/SIGBUS，并补shmat/shmdt的VM/RSS发布。
384文件归档SHA256为`36581e56743b9f4921263130e4c3cf569504c2449ebf7c224fade3f3559cc22b`。
镜像ID为`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`，仅QEMU9.2.1；
复用现有容器、独立构建/日志、官方盘只读、辅助盘snapshot，源盘SHA保持。

| 验收 | 当前实测与证据 |
| --- | --- |
| 公共专项 | 双架构1/4CPU共28条：SysV跨fork/别名/分片/FIXED/exec/退出/RMID/VM-RSS，128MiB真实OOM回滚；B4执行/PRIVATE/EOF/SIGBUS/冻结大小；72等待与futex、exec errno/script。全部通过。 |
| 生命周期矩阵 | 32条exec/信号、56条futex/exec通过，见`logs/run/iozone-20261121/final8/interfaces-and-matrix-evidence.tgz`。 |
| 内存补充 | 双架构4CPU的VM/稀疏/保护映射6项通过，见同目录`vm-evidence.tgz`；LA未运行的normal NX不计通过。 |
| 完整入口 | `logs/run/firmware-validation-v9r_4sej/`19/19，RV1/3/8核auto/SBI、LA1/4/12核、usertests、故障/关机及既有perf；逐文件输入与final8一致。 |
| 五组正式平台 | `logs/run/submission-docker-phwb_zxi/`双架构无隐藏源码构建、增量/导出校验、无输入执行与自动关机；libctest792/868、76原FAIL、0初始化阻塞。与P4-ENTRY原1252身份/1544断言零退化零增益，原评分1452/1544。严格driver因真实FAIL退出1。 |
| 原身份对照 | `logs/run/iozone-20261121/platform-compare/platform-comparison.json`；原libcbench四组合27条输出和清理完整。以上没有纳入新iozone产品启动器。 |
| io-entry2候选 | 归档`ef89b197f72b632725acffe82510b87f6715c6df42177519e2e27bcbeb294d6a`；双架构构建成功。双架构共6个启动器负向准备/回滚场景通过；四组合各7项输出完成、1项向量模式不支持，后代closed/清理成功，源盘及辅助盘SHA均不变。证据`io-entry2/entry-evidence.tgz`。 |

IO-ENTRY已在Makefile/contest/init与host协议接入第六组，两libc均使用原脚本及8个argv。
389项实际输入归档SHA256为`bb19d5e99df45b962c560a3df80474e2ed6df39906280ae8ed3d8e0c3ffccd5d`，
证据`logs/run/submission-docker-byjwdkux/`；双架构无隐藏源码构建、旧产物替换、增量四产物一致、
无输入六组串行运行与自然关机均完成。官方盘/辅助盘前后SHA保持，资源仍为1CPU/1GiB、QEMU9.2.1。
原1252身份、1544评分断言逐项零回退零增益，重放1452/1544；四组合libctest为215/181/215/181，
合792/868、76原FAIL、0初始化阻塞。四组合libcbench各27条原标签/正计时与清理完整；
不从这些输出推断本轮创建量/IO字节或smaps统计，原工作量诊断仍绑定此前P4快照。
四组合iozone各7项输出完成+1项原向量模式不支持，shell/launcher0、后代closed、清理完整。
严格driver仍退出1，错误精确为每架构两组libctest原FAIL和两组iozone原模式unsupported；
没有初始化、组序、正文协议、生命周期或清理错误，不改为全PASS。

总收据`logs/run/iozone-20261121/verification.json`，逐身份/原评分对照见
`entry-platform-compare/platform-comparison.json`；新六组全部原正文按当前验证器重放一致。
公共内核与final8逐文件相同，两个新内核ELF的SHF_ALLOC节地址/大小/内容亦相同；
全ELF散列不同，不将旧19项入口记为本轮新跑。新增host检查67+5+11项通过。
独立四组合与默认六组分别验收，不将b4-7诊断或IO0失败记录回填为当前成绩。

第8条原命令请求11/12，但四份原ELF未编入preadv/pwritev实现，实际只回退普通写入。
必须保留unsupported，不能把8个exit0当8/8。原默认stonewall允许最小吞吐/传输为0；
聚合吞吐不证明每个worker完整读写1MiB，也不作为本批性能增益证据。
严格输出验证器固定原输入SHA/架构/PT_INTERP、8个argv及各阶段/清理顺序；
四组合真实日志重放已通过harness，功能状态仍为7项输出完成+1项unsupported。

历史失败和中间输入的完整索引移至[iozone计划](../plans/iozone-public-integration.md#7-验证证据以快照为单位)，未删除原日志：
IO0四组合普通/诊断8轮为0/32（RV首项EFBIG、LA首项ENOSPC、28项shmget ENOSYS/exit119）；
b4-3暴露72重试，b4-4/5有真实等待断言失败，b4-6的glibc因超EOF映射限制8次loader exit127。
b4-7 RV glibc诊断原脚本单列7项完成+1项不支持，所有父/worker真实exit0；
`b4-7/iozone-first-reviewed.tgz`保留原argv/逐worker记录，未借给最终产品快照。
旧63—66字节计含loader读、未计67/68，不是总IO字节；约854秒仅观察时长。
源码统计小修后的旧普通轮主动停止，未记完成。线上最新回执仍587，暂无新分数。


## PR13文件整合与新基线构建绑定（2026-11-23）

本批只接通p3可写ext4的真实符号链接公共路径，保留链接自身元数据与创建失败回滚；
不加入网络或新的默认套件。完整实跑389项产品输入的归档SHA256为
`641d8a648a1db59dd9605fc333445dd8b4f77ce43872d46ffb5216e9ee715c79`，
专项归档为`47be6d1787391e7363d7a75efee1d4a355d4b3839a7e8ca425933c14bfb27355`；
逐文件内容及权限相同。规定镜像ID、QEMU9.2.1、命令及资源见[整合计划第9节](../plans/iozone-public-integration.md)。

| 证据 | 本批实际结果 |
| --- | --- |
| 后端与客体专项 | 后端私有镜像通过；双架构1/4CPU公共文件接口、完整专项与另一次启动的冷读共8条通过，四次p3离线检查通过。`logs/run/pr13-filesystem-20261123/final/evidence.tgz`。 |
| 完整入口 | `logs/run/firmware-validation-370fuwvu/`19/19，含原生、多核、负向、电源及既有perf门槛；不据此宣称性能提升。 |
| 六组完整平台 | `logs/run/submission-docker-lgpkvdw7/`，两架构无输入执行并自然关机，源盘及辅助盘前后SHA不变，导出成功。libctest792/868、76原FAIL、0初始化阻塞；libcbench各27条完整；iozone各7项输出完成、1项原模式不支持。 |
| 原身份与评分 | `logs/run/pr13-filesystem-20261123/platform-compare/platform-comparison.json`，1252原身份/1544原断言零回退零增益，评分重放1452/1544。六组正文按现有验证器重放一致；严格driver仍因两架构各两组libctest原FAIL和两组iozone unsupported退出1，未改判全PASS。 |

验证期间远程前移到`b174257`并单独加入同一后端与Python3.8/GCC布局修复，原#13/#14由作者关闭、未整体合并。
新组合389项归档为`5079666bdeae98d4f4fbb5e3d35d911918695711f17b8b23a97c809b5225829e`，
与上述实跑仅两份构建/运行脚本不同。新组合双架构构建通过；内核所有PT_LOAD/SHF_ALLOC、
入口及ABI一致，原生/FAT分区和展开库逐字节相同；完整ELF仅调试节变化。
p3仅格式化时间及未启用目录索引的hash seed不同，逐字段记录后其余全部字节相同，两份新p3检查通过。

此项是新基线构建绑定，**不是新一次完整平台实跑，也不是辅助盘或完整ELF散列相同**。
证据在`logs/run/pr13-filesystem-20261123/updated-base/`；总索引为同级上层`verification.json`。
本批没有另跑Python3.8/GCC12、网络或LM新候选；B的其他版本回执不冒记为本批实测。
原glibc取消点等FAIL及iozone模式限制保留，没有新增线上总分。


> 以下LM记录对应整合前的独立候选；本次新基线验收见lmbench计划第13节。

## LM0原入口观察（2026-11-22）

只完成原输入核验、失败基线与最小建议，没有产品内核改动或新增官方PASS。
LM0当时389个产品输入与IO-ENTRY完全一致，原六组未重跑，既有792/868等结果绑定原快照；下节LM1-A另记新源码验收。
运行源码归档`bf508906…01ee97e`；同源私有reference/diagnostic双架构构建通过，
使用既有服务容器、规定镜像ID`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`、
QEMU9.2.1、1CPU/1GiB、官方盘x0 readonly/辅助盘x1 snapshot，网络关闭。

四组合各普通/诊断一轮执行原脚本，均在180秒外层观察窗结束时未到原END；
外层观察窗不是原测试时限，不据此判定所有24项FAIL。下表只按诊断中的原主程序exec次序记账：

| 组合 / 24次顶层调用 | 公共框架缺口 | 观察未完成 | 未到达 |
| --- | ---: | ---: | ---: |
| RV musl | 9 | 1 | 14 |
| RV glibc | 8 | 1 | 15 |
| LA musl | 8 | 1 | 15 |
| LA glibc | 5 | 1 | 18 |

30项观察到公共管道等待的pselect6(72)正数nfds返回EOPNOTSUPP，原主程序可退出0但不产生有效测量；
getrusage(165)和清理用setitimer(103)还返回ENOSYS，不将最早出现的165直接当作致命首因。
另有RV musl原第一条的60秒窄诊断，明确闭合相同72路径及原退出0，不能代替原整脚本或其他组合。
普通4轮无逐项生命周期可见性，不用诊断账目倒填；到达数量、诊断时长均不作架构性能比较。

原四份lmbench_all/脚本/BusyBox/hello/lat_sig及源盘身份已核验；原hello与辅助资源的静态缺口
见[计划第7节](../plans/lmbench-original-workload.md#7-lm0取证结果2026-11-22取证完成)，不冒充已到达的子exec失败。
最初交互诊断的逐次165日志及一次磁盘角色错配启动失败保留为准备阶段记录，不计进上述8轮。

证据根`logs/run/lmbench-lm0-20261122/accepted/`：`verification.json`、`items.json`、`runs/`、
`source.json`、`build.json`、`build-and-private-source.tgz`、`environment.json`与`final-artifacts.json`。
两盘串行profile批次前后SHA、辅助盘逐轮SHA及最终产物散列均保持；host新重放/防误计5项检查通过，
其代码、运行逻辑不变证明与后续391项交付归档另见`host-tools.json`及`../delivery/`。
这是LM0取证完成，旧30/4/62账目仅属于LM0快照，不能作为LM1-A的新逐项结论；线上最新回执仍587分。

## LM1-A fd集合等待（2026-11-22）

本批补入pselect6正数fd的read/write/except集合；不新增timer/stat接口、文件SHARED、任务容量或网络。
392项实际源码输入归档SHA256为`ff764d7db284073a39e5ac21e6ae6b141ad1900260cf45e02d3eec9754eac2d7`，
含本批未提交的内核/用户回归修改；规定Docker镜像ID与上节一致，仅QEMU9.2.1。
原lmbench沿1CPU/1GiB、x0 readonly官方盘/x1辅助snapshot独立冷启动，原ELF/argv/脚本/工作量不变。

四组合原首条`lat_syscall -P 1 null`均生成正且有限的`Simple syscall`结果，真实等待子进程并退出0；
这是原首条有效测量，不将数值视为性能收益。120秒为外层观察窗，未改原harness参数。
随后原完整脚本各用180秒外层观察窗，结果如下：

| 组合 | 有效测量输出的观察 | 原完整脚本 |
| --- | --- | --- |
| RV musl | 六种Simple + select100 + signal install/catch，共9条 | 观察未完成，未到END |
| RV glibc | 六种Simple + select100，共7条 | 观察未完成，未到END |
| LA musl | 六种Simple + select100 + signal install/catch，共9条 | 观察未完成，未到END |
| LA glibc | 前五种Simple，截至fstat，共5条 | 观察未完成，未到END |

普通模式无逐项生命周期证据，输出条数不当作完整原身份通过数；不将剩余调用统记FAIL或精确未到达。
103/165仍未支持，但本次不再阻断首条有效结果；资源/文件映射/容量等后续缺口按计划另行取证。
未接第七组默认入口，未重跑LM0四轮诊断，也未将其旧账目写成新结果。

双架构1/4CPU的sigwait/fd集合、futex及线程signal共12项通过；新增select/exec切点12项、
私有受控scratch分配失败4项、原exec/信号32项及futex/exec56项均通过。候选1的观察者采样失败保留，
候选2仅在采样前yield，仍要求真实S状态；各批快照与私有overlay分别绑定，不能回填原失败候选。
完整入口19项通过，证据为`logs/run/firmware-validation-bdwa7ryi/`。
六组平台`logs/run/submission-docker-9zx3sm6t/`完成双架构构建、平台盘序、无输入串行执行与自然关机；
入口/平台输入均与最终392项逐文件一致，官方源盘和辅助backing盘前后SHA保持。
相对IO-ENTRY，1252个原身份和1544个原断言零回退、零增益，原评分1452/1544；
libctest仍792/868、76原FAIL，iozone仍合计28项输出完成/4项不支持。
严格driver退出1，报告只含原libctest未全通过及iozone原向量模式不支持，不记为六组全通过。

证据根`logs/run/lmbench-lm1a-20261122/`，含候选失败、`candidate2/evidence.tgz`、
`final/source.json`、`final/first-measurements.json`、`final/runs/`、`final/original-evidence.tgz`、
`final/select-matrix-evidence.tgz`、`final/mechanisms-evidence.tgz`、`final/platform-compare/`和`final/verification.json`。
具体合同和续接边界见[LM1-A计划](../plans/lmbench-original-workload.md#lm1-a-validation)。

## LM1后续原调用取证（2026-11-22）

本批只改诊断/host检查及文档，产品输入相对已验收LM1-A未变；六组未重跑，
表内792/868、原评分1452/1544及iozone28项输出完成/4项不支持继续绑定原LM1-A快照。
新增诊断仅QEMU9.2.1、1CPU/1GiB、规定镜像，复用空闲服务容器，官方盘readonly、辅助盘snapshot。

| 原调用 | 本轮范围与真实结果 | 不能据此推断 |
| --- | --- | --- |
| 10 lat_sig prot | 四组合独立：open成功；R/SHARED 4KiB为EOPNOTSUPP，worker1、主程序0 | 主程序0不计通过，尚未测保护故障工作量 |
| 11 lat_pipe、12 lat_proc fork | 四组合各独立去探针：真实退出0、正且有限的原指标 | 未据计时推断所有worker工作量或性能收益 |
| 24 lat_ctx | 四组合独立保留2…96参数：最大96的overhead准备先ENFILE(-23)，worker1、主程序0 | 各档上下文尚未测量，未倒填为原整脚本已到达 |

另做RV musl原整脚本900秒外层诊断观察：19条启动、18个主程序退出0，第19条观察未完成，20—24未到达。
其中11条仅记完成待工作量复核；7条有真实缺口：10为上述共享映射，13/14的`/tmp/hello`子exec缺失且
裸`cp`未找到，15原1MiB写出现`wanted=8192 got=4096`短写但仍打印带宽，16/17随后报文件太小，
18出现inode不足与块空间不足但仍有指标。未将这7条的主程序0改为PASS，也未将未到达项填FAIL。
103/165仍ENOSYS，不能凭首个错误或观察窗截断确定其他调用的首因；本批未新增timer/stat机制。

初次独立ctx因包装层超过原生sh MAXARGS而未启动，作为工具失败保留；修正为冻结argv/序号传输后才得到上述ENFILE证据。
pipe原清理SIGKILL、fork原子进程exit1按真实参考调用关系区分，未一概判作失败。最终9项host范围保护检查通过。
本批不新增官方PASS，完整lmbench和第七组入口仍未验收，线上最新回执仍587分。

证据根`logs/run/lmbench-followup-20261122/`：`verification.json`、`final/`的原调用/900秒观察/原失败、
`context-final/`的修复后ctx、实际私有overlay/构建与源盘前后SHA，以及两批源码/产物记录。
输入SHA分别为`31a60bb3…d352981`与`c04090a2…d150beb`，完整值及续接见
[原计划第10节](../plans/lmbench-original-workload.md#lmbench-followup-diagnosis)；F7LY只读对照不作运行成绩。
该批结束时LM2-R仍待审阅；随后已获批准，最新实现与独立验收见下节，不改写上述历史失败。

## LM2-R只读共享页（2026-11-22，规定验收完成）

产品已实现官方只读ext4的NONE/R/RX SHARED；稳定卷/文件/页身份、独立128页表、
file身份pin及逐PTE页引用见[映射契约](linux-memory-mapping.md#文件映射)。
双架构1/4CPU的32项新增私有检查通过：同帧/真实冷读竞争、第二冷页受控分配/读取失败回滚、
携带只读共享映射的exec PREPARE/ABORT/COMMIT及MemFree/Cached恢复。
受控错误不等同于真实物理I/O故障；初版注入工具自身失败另存，不计产品失败或通过。

最终候选公开16项完成；四组合原第10条普通/诊断共8轮完成，原store、真实映射地址、
重复保护故障及正常worker退出已核验。原exec/信号32项、futex生命周期56项、完整入口19项通过；
六组平台首轮因Docker引擎退出中断；部分结果不计整轮完成，恢复同一容器后重跑平台链。
最终重跑`logs/run/submission-docker-thc8r3bb/`完成双架构自然关机和盘前后SHA核对；
入口与平台的392项源码内容/模式均与专项一致，入口证据为`logs/run/firmware-validation-59l73jn3/`。
相对LM1-A，1252身份/1544原评分断言零回退、零增益，原评分1452/1544；
libctest792/868、76原FAIL保留，iozone四组合仍各7项输出完成/1项原模式不支持。
libcbench各27条原输出完整、清理通过；工作量与smaps限制沿原证据分开记录。
严格driver真实退出1，不标整套全通过。线上最新回执仍587，lmbench整套及第七组仍未验收。
证据根为`logs/run/lmbench-lm2r-20261122/`，最终运行输入在`final2/source.tar`，
完整输入SHA为`5aaa9093a8969057df28fb649b1c92ff1a4cd1d5721416b1692f6a5777808ddf`；
`final2/verification.json`及`platform-compare/`绑定实际命令、环境、私有补丁、客体输出和原断言重放。
RV4项目VM首轮240秒观察超时保留，600秒观察下原负载/断言完成，未改变官方5秒预算或原程序。
本批未提交、合并或推送；实现、范围、后续资源/容量候选见[阶段计划](../plans/lmbench-original-workload.md#lm2-r-proposal)。

## LM1-A/LM2-R最新基线整合验收（2026-11-23）

本节回到当前整合候选，前述LM0/LM1-A/LM2-R独立记录仍保留各自快照归属。
基点为`ea5e8be`，393项实际输入的专项归档SHA256为
`447bc286bf7ebf6221bc89d99cb6998f4a13eb4b19a9373f19725a8b55d5516b`，含未提交的公共等待、
只读共享页及对应回归/工具。入口与平台归档SHA均为
`4f796a2bf00b9f0a681fffa33560a0b635c3fa94fe8a5d6894a80d77ef3092d6`，393项内容及模式完全相同。

规定Docker镜像ID仍为`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`，
仅QEMU9.2.1、平台1CPU/1GiB、官方x0只读及辅助x1 snapshot。复用容器并串行执行，
两架构完整六组、清理、自然关机及源盘/backing盘前后SHA均核对，导出成功。
完整入口为`logs/run/firmware-validation-pn_nvpre/`的19/19；本次完整平台为
`logs/run/submission-docker-89qpkzq6/`，替换页首当前表的证据归属。

相对PR17固定平台，basic/BusyBox/Lua/libctest的1252个原身份、1544个参考断言均零回退、零增益，
本地原评分仍1452/1544。libctest792/868、76个原FAIL、0未运行及0初始化阻塞；
libcbench四组合各27条原输出完整，iozone各7项输出完成/1项原模式不支持，原清单及清理通过。
后两组另行核对，不增加原评分分母，未新增每worker字节量或smaps测量。
严格driver仍退出1，仅报告两架构既有的libctest未全通过及iozone原模式不支持。

公共/私有机制、exec等待生命周期及原首条/第10条专项结果见
[整合计划](../plans/lmbench-original-workload.md#lm-mainline-integration)；完整lmbench仍未验收、未接第七组。
本轮不改写历史失败或新增线上成绩，最新线上回执仍587分。
证据根为`logs/run/lm-integration-20261123/`，含`verification.json`、`source-bindings.json`、
`formal-results.json`、`platform-compare/`及保留失败收据的同轮审计修复。
实现交付提交为43770d4、6a5162b，取证工具5c768bb；393输入逐项内容/模式与已验收快照一致，该核对不计为新一轮客体测试。


## NET1公共网络与会话身份整合（2026-11-24）

本轮400项实际输入归档SHA256为
`f971ab255da40440a0c676566b50089e9bb854ce56ff6f52af66d8afc7e8aaa1`。
实现提交6c3ba79、b50098a、f505b2c，私有切点工具2d09375；后续文档不改变这些运行输入。
发布树与`final-source.json`、入口和平台两份归档逐项内容/模式一致，未用另一分支成绩代替。
源清单、每轮候选与原始证据统一在`logs/run/net-integration-20261124/`。

使用规定镜像ID`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`，
仅QEMU9.2.1，复用既有空闲服务容器，测试串行、构建与可写盘隔离。
公共专项为双架构1/4CPU、256MiB；候选5共32项通过，另有40个候选4私有网络/exec切点通过。
候选2新增检查漏接调用的编译失败、候选3真实OOM后的清理分配失败均保留；
后续保留brk清理空间，未取消ENOMEM、错误回滚或资源恢复断言。
各分段提交另行独立构建与专项，具体命令、源版本及盘散列见`staged-validation.json`。

正式命令沿`bash scripts/firmware-entry-test.sh`与
`bash scripts/boot/docker-submission.sh <RV官方盘> <LA官方盘>`；实际argv、环境和退出见`formal-results.json`。
入口19/19通过；两架构均1CPU/1GiB、原平台盘序、无输入执行六组并自然关机，源盘与辅助backing散列不变。
完整libctest原868身份全部执行：musl两组合各217通过，glibc两组合各183通过/34失败，
共800/868、68原FAIL，零初始化阻塞与未运行。八项增益恰为四组合static/dynamic socket。
1252原身份、1544原评分断言零回退；原评分重放1460/1544，比NET0增加8。
libcbench各27条输出完整，iozone各7项输出完成/1项原模式不支持；未新增每worker字节量或smaps验证。
严格CLI退出1仅报告两架构的glibc原FAIL和iozone原向量模式不支持；导出0，未把整组写成全通过。

原iperf按1CPU/1GiB、原脚本/ELF/argv独立执行，普通轮第一轮24/24、第二轮23/24，合47/48。
RV第二轮musl BASIC_UDP连接被拒绝，其余真实流量、并行/反向、超时回收和端口重绑均核对。
私有RV诊断两轮各12/12不计入普通成绩；时间线观察到连接返回-111后daemon才完成第二次fork和listen。
不改变connect错误或调度迫使通过，NET2稳定原负载验收继续未完成，NET3/NET4未启动。
原glibc取消点四项FAIL、其余库差异和最新线上587分回执均保持。

**NET2 Linux参考补充（2026-11-24）。** 在同一规定Docker镜像中使用QEMU Linux-user9.2.1，
四份原iperf静态ELF的普通daemon后首条UDP客户端均完成；另外四次受控检查先确认daemon父进程退出0，
将服务端暂停在Linux真正执行listen之前，客户端均退出1并报告ECONNREFUSED。
恢复真实listen后，相同客户端四组均完成；普通及恢复运行的双端正字节/速率、UDP报文均经原解析器核验。
原musl有两次fork、glibc一次，均无监听就绪保证；源盘散列相同、后代清理及TCP/UDP重绑通过。
前台`--forceflush`就绪行另完成四组管道预核验。证据为`logs/run/net2-startup-20261124/`的
`reference/verification.json`、`independent-checks.json`与`ready-preflight/`，基点9feaa06，未改产品源码。
这些属于Linux参考与新参数诊断，不增加WHU通过数，不测竞态概率或性能；原iperf仍47/48，
libctest仍800/868，完整平台本轮未重跑。[NET2-R同步验证](../plans/loopback-network-public-integration.md#net2-r)已另行批准，验收状态独立维护，不回填原身份。

**NET2-R独立同步诊断。** 最终候选4的401项输入归档为
`d299bb7a3062be7b8e4f6a8fc87d44105db8047815bc7e752c4d41f4e25960ce`。
同一规定镜像/QEMU9.2.1，双架构1CPU/1GiB，四组合各六场景两轮，共48/48，严格CLI均退出0；
双端正字节/速率、UDP计数、五路并行和反向均核验。两架构强制1秒运行期限的清理/端口重绑及同guest重跑通过，
另有双架构1/4CPU的44项私有用户态故障检查、8次旧exec模式及10份旧原日志解析一致性检查通过。
新身份8份完整日志在原身份解析下均被拒绝；候选1重置失败、候选2超时验证缺口及候选3编译失败保留。
证据统一见`logs/run/net2-startup-20261124/verification.json`及`candidate4-results/`、`candidate4-matrix/`。
内核LOAD字节及布局与NET1正式候选相同，原测试盘未改。本次未重跑默认六组，
因此800/868、原iperf47/48与线上587分保持；NET2-R完成不表示原NET2或默认网络入口验收完成。

**NET3前置取证。** `5bd0604`的401项实际输入重新独立构建，原netperf四组合共20场景得到
0通过、11失败、2超时、7未运行；45秒整组观察、1CPU/1GiB、规定镜像与QEMU9.2.1，CLI两架构均1。
musl真实调用103尚未实现，glibc安装alarm handler返回EINVAL；LA musl首条在netserver监听前连接失败。
后代回收及端口重绑成功，官方盘前后散列不变。日志与源码/命令在`logs/run/net3-netperf-20261124/baseline-results/`
及同目录的`baseline-source.json`、`baseline-commands.json`。这些是修复前基线，不是完整六组新成绩。
原生Linux及QEMU-user9.2.1的私有语义参考单列。NET3已按批准的[设计](../plans/loopback-network-public-integration.md#net3-design)
增加真实ITIMER_REAL和SA_INTERRUPT兼容。

**NET3原netperf。** 候选3四组合各4/5，合16/20，0超时、0未运行。四个UDP_STREAM都在首个
控制连接报错，随后日志才出现服务端就绪行。TCP_STREAM、UDP_RR、TCP_RR、TCP_CRR均完成，
两架构回收及TCP/UDP端口重绑通过。前两轮候选分别17/20和19/20，各保留当轮结果。
输入、命令和逐组结果见`logs/run/net3-netperf-20261124/candidate3-source.json`、
`candidate3-commands.json`及`candidate3/results/`。

**NET3完整平台。** 404项输入归档`0f1a84e27c8d8ba2631253273edf4a89b92b9e72eb3b60d3a9ab4b2dd55043a8`，
与候选3逐文件一致。完整入口19/19；同镜像、QEMU9.2.1，双架构各1CPU/1GiB，官方盘x0与辅助盘x1。
两架构默认六组均完成并自然关机，源盘前后散列一致。原身份1252项、原断言1544项与NET1均零回退、
零增益，重放结果1460/1544，线上587分仍沿用原回执。原glibc 68个FAIL及四个iozone原向量unsupported
使严格driver退出1。证据见`logs/run/net3-netperf-20261124/formal-results.json`及`platform-comparison.json`。

**NET3-R 独立同步诊断。** Docker/QEMU 9.2.1，双架构各 1 CPU、1 GiB，两套 libc 各两轮。
监听就绪后的 netperf 五场共 40/40，iperf-ready 回归 48/48。四次强制超时均在运行阶段回收，
验证后代清理、脚本删除、端口重绑及同 guest 续跑。双架构 1/4 CPU 的私有故障检查共 80/80。
官方盘前后散列一致，原日志解析 29 份结果一致。证据见 `logs/run/net3-ready-p6lggdg9/verification.json`。
新记录使用同步诊断身份。原 netperf 16/20、原 iperf 47/48、libctest 800/868 和线上回执继续独立记录。

**NET4 单组提交候选。** 同一 404 项输入在规定 Docker/QEMU 9.2.1 下，双架构两套 libc 各两轮共 40/40。
双架构强制超时保留退出码 124，并验证端口重绑和同客体续跑。私有无人值守提交副本另外运行 20/20，
两架构自然关机，官方盘和辅助盘散列一致。私有故障验证 52/52，40 项解析反例检查通过。
证据见 `logs/run/netperf-submit-kisx9065/verification.json`。候选身份独立，原测试及默认入口成绩沿用前节。

**NET4 iperf 单组候选。** 2026-11-25 在规定 Docker/QEMU 9.2.1 验证两架构。四组合两轮共 48/48，
两架构均完成强制超时清理、TCP/UDP 端口重绑和同客体续跑。私有无人值守副本另验 24/24 并自然关机，
官方盘和辅助盘散列前后一致。共享启动器的 netperf-submit 回归 20/20，故障矩阵 68/68，解析反例 56 项均被拒绝。
证据见 `logs/run/iperf-submit-xl5hpesc/verification.json`。原 iperf 47/48 与默认六组成绩继续独立记录。

## LLVM MO 独立实验（E79）

2026-11-19 的 RISC-V 快照在 GCC、Clang MO 关闭和 Clang MO 开启三种配置下通过单核与四核回归。
Clang 的两种配置各通过 64/64 项 basic。开启 MO 后 LOAD 减少 4 KiB，文件组合负载与 Sstc 计时出现回退信号。
默认构建仍使用 GCC。E79 按独立实验记录，最新官方成绩以对应平台快照为准。[实验输入与结果](../plans/llvm-mo-feasibility.md)
