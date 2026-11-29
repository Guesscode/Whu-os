# 官方测试集最新通过情况

> 2026-11-24：NET1公共网络接线完成规定验收，400项源的完整平台libctest为800/868；8个原socket身份新增通过，原身份和评分断言零回退。NET2原iperf仍保留启动竞态，见[网络计划](../plans/loopback-network-public-integration.md)。

维护日期：2026-11-27（Asia/Shanghai）。当前工作分支改用官方盘 `runtest/syscalls` 启动 LTP，双架构专项已跑完。
以下六套件数据仍绑定 LM4 已验源码快照，网络成绩也沿用各自试测版本。
libctest 800/868，原评分重放 1460/1544，相对 LM3 的 1252 个原身份及评分断言逐项零新增回退。
[LM4 默认回归](../plans/lmbench-original-workload.md#lm4-default-regression)

本次 GitHub 交付检查使用复用的 `zhouzhouyi/os-contest:20260510` 环境，镜像 ID 为
`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`，环境 QEMU 为 9.2.1。
构建输入归档 SHA-256 为 `655a9b1d817da6de4669848deab57db258b4f1acc2371fd47bccac164a22645c`。
普通 `make -j4 all` 和 `make -j4 all WHU_SUBMISSION_LMBENCH=1` 均导出双架构 ELF 与辅助盘。
宿主的 `scripts/test-submission.py` 16 项和 `scripts/test-lmbench.py` 9 项通过。
本次交付记录构建及宿主检查，八套件联合客体回归和线上计分仍待验收。

线上对照使用 NET4 七套件候选，候选的本地 libctest 为 800/868、iperf 为 24/24。
用户确认服务器与本地使用相同测试集；环境、源码绑定和原评分器仍需分别核对。
**2026-11-26 线上回执为 1332.1401782965274 分**，其中 LTP 为 0，Netperf 为 22.5517095635，iPerf 为 16。该回执未附提交 SHA。

### 2026-11-27 首次将 LTP 接入提交（`6e7b955`）

`6e7b955` 将 `linux_ltp` 加入 `SUBMISSION=1` 构建，并在 `contest` 的网络组后按 musl、glibc
顺序遍历官方盘 `ltp/testcases/bin/` 的全部普通文件。启动器建立 `/dev/shm`，将辅助盘 p3
ext4 挂载为 `/tmp`，每组 watchdog 为 3600 秒；提交验收器记录逐项名字和退出码，LTP 组标为
`completed-unscored`，不把本地退出码或 TPASS 数换算成官方分数。

新增 `user/linux_ltp.c` 已在比赛 Docker 镜像中分别通过 RV、LA 交叉编译。尚未运行完整提交客体，
因此解释器链接、p3 挂载及全盘执行的 guest 行为仍待验证；线上最新 LTP 得分仍为前述 0 分回执，
不属于本次新代码的成绩。

### 2026-11-27 线上回执与 LTP 卡点复现

用户提供的最新评测从 12:36:19.100369 跑到 14:12:44.456577（UTC+8），耗时 1:36:25.356208，
总分 1331.3933616650318。LTP 四列仍为 0。与 11-26 回执相比总分减少 0.7468166315，变化来自
libcbench（-0.5423455579）和 Netperf（-0.2044710736）；其他项目分数一致。回执未给提交 SHA，
因此暂不绑定到 `6e7b955`。

按 `6e7b955` 的源码做单项本地复现：
`SUBMISSION_QEMU_VOLUME=whu-qemu-9-2-1 PLUS_TIMEOUT=300 LTP_CASE_TIMEOUT=120 LTP_CASE_FILTER=cpuctl_fj_cpu-hog scripts/docker-run-plus.sh riscv-qemu ltp-full`。
RISC-V musl、glibc 两组均记录 `timeout`，单项上限 120 秒；完整日志位于
`logs/run/docker-plus-hSQTHZ1r/riscv-qemu/ltp-full/`。对应 LTP 源码
`testcases/kernel/controllers/cpuctl_fj/cpuctl_fj_cpu-hog.c` 先安装 SIGUSR1 handler，再调用
`sigsuspend()` 等信号。该程序是 `run_cpuctl_test_fj.sh` 后台启动并由父测试发信号的辅助子进程；
旧提交启动器把目录内每个普通文件单独运行。执行到这个辅助程序时，没有父脚本负责发信号，
它就一直停在 `sigsuspend()`。

另一份合并后完整本地扫描 `logs/run/docker-plus-0JHYtdaV/` 在 11,320 个组合用例中出现 59 次
单项超时及客体重启，常见复现名有 `cpuctl_fj_cpu-hog`、`doio`、`fork_exec_loop`、
`cgroup_regression_fork_processes`、`kill08`、`kill10`、`pthserv`、`timed_forkbomb`；这些名称横跨
RISC-V/LoongArch 与 musl/glibc。当前分支新跑的全盘扫描在 RISC-V/musl 的第 327 个文件附近
复现该等待后已停止，单项限时版本分别确认 musl、glibc 都超时。

若线上运行 `6e7b955`，一个辅助程序卡住就可能耗完 LTP 一小时的整组限时。这能解释为什么线上先收到
前序套件的分数，整轮却用了 96 分钟。回执缺少串口和提交 SHA，线上最后运行的用例以及计分过程仍待确认。

### 2026-11-27 改用 runtest 清单

提交启动器现在核对盘内 `runtest/syscalls` 中的 29 条审核命令，按清单顺序及原始参数逐条执行。
原先单独运行的 `cpuctl_fj_cpu-hog` 没有进入这份启动清单。单项默认限时 30 秒，`pipe04` 为 75 秒。
超时后确认后代进程释放资源，再继续下一项。文件职责与运行约定见[提交契约](platform-submission.md#ltp)。

比赛 Docker 镜像与 QEMU 9.2.1 下，`make -j4 all` 生成双架构四个提交产物。随后在交互客体中
直接调用同一个 LTP 启动器，两架构的 musl 和 glibc 都按官方盘顺序完成 29 项，共 116 条退出记录、0 次超时。
每架构 musl 有 11 项退出码为 0，glibc 有 10 项。记录位于 `logs/run/ltp-runtest-onY5cqNr/`。
在 `logs/run/ltp-runtest-timeout-l21YWh0T/` 的隔离副本中，将 `execve05` 的时限设为 0 秒，
RISC-V 两组均记录超时和信号 9 对应的退出状态 137，余下命令完整结束。

`scripts/boot/docker-submission.sh` 的正式入口复测归档在 `logs/run/submission-docker-exWNf6VJ/`。
两架构均执行完 58 条 LTP 命令，四组无超时，`contest` 汇总 `ltp-groups=2` 并正常关机。
LTP 两组客体计时合计为 RV 14.3 秒、LA 14.4 秒。官方源盘散列前后一致，增量构建产物散列一致。
整体验收仍因 glibc libctest 及两套 libc 的 iozone 向量模式返回 1。LTP 逐项校验没有报错。

推送 `d1f51ef` 后收到 2026-11-27 16:48 至 17:24（UTC+8）的线上回执。总分为 1331.0402035074699，
LTP 四列仍为 0。总耗时从 1 小时 36 分 25 秒降到 35 分 45 秒，约缩短一小时。与上一轮相比少 0.3532 分，
来自 libcbench 和 Netperf。回执未附被测 SHA 或串口。本地复测中四组共记录 42 次退出码为 0。

### LTP 公开评分器重放

GitLab `ltp-b-role-20261127` 指向 `d1f51ef`。以公开评分器 `d1bb3a3` 重放该分支的本地正式提交串口，
两架构两套 libc 各识别 29 项，四组得分均为 0。四组共有 404 条 `TPASS`，没有原生 `Summary:`。
评分器取 `Summary:` 中的 `passed` 数。`connect01` 使用旧 LTP 框架，会输出七条 `TPASS` 和退出码 0。
`getuid01` 和 `execve05` 使用新框架，但在共享结果区初始化时遇到 `/dev/shm` 上的 `chmod` 返回
`ENOSYS`，提前以 `TBROK` 结束。之前 11,320 项本地扫盘日志也没有原生 `Summary:`。

重放结果和评分器散列位于 `logs/run/ltp-public-judge-453eC9FN/`。四组的盘内脚本与提交日志使用相同的
libc 组名和逐项结束格式。线上仍待用原始串口确认是否收到 `Summary:` 以及平台评分器的具体版本。

### LTP 新框架初始化回归

添加 `fchmodat` 后，四组 `getuid01` 和 `wait01` 初始化的第一个失败从共享文件 `chmod` 变为子进程 `setpgid(0,0)`。
接通进程组后，两项均开始执行真实断言，每项每组原生输出 `passed 1`。五项定向回归的公开评分为每组 11 分，
合计 44 分，其中 `getpgid01` 每组 8 分，`getsid01` 每组 1 分，旧框架 `setpgid01` 为 0 分。
记录为 `logs/run/docker-plus-XUY5tSaJ/`，使用公开评分器 `d1bb3a3`。

随后接通所有者更新、可写 ext4 的路径时间更新及进程组信号。扩大回归使用两种架构、两套 libc 的同一批 97 条接口用例，
选择记录位于 `logs/run/ltp-compat-selection-4QRBQU8m/cases.txt`。同一评分器重放旧扫盘的对应日志时，四组各 97 项都是 0 分。
新一轮记录位于 `logs/run/docker-plus-7QhgfXT0/`，RISC-V musl 的 `chmod01` 已原生输出 `passed 32`。
同一次运行中 RISC-V musl 和 glibc 分别获得 223、227 分，LoongArch musl 和 glibc 分别获得 229、222 分，合计 901 分。
四组各启动 97 项、计分 87 项、超时 10 项。超时项保留串口并单列为未核分。源码归档 SHA-256 为
`22a16a3f7aa8d6475efc74114dc0c95e01bba752fdcc0966c73b3548b3b6fd52`。

**2026-11-28 本地回归。** 新增真实的 `/proc/<pid>/status` 和 `/proc/sys/kernel/pid_max` 后，沿用这 97 项、
同一评分器和 QEMU 9.2.1 重跑。四组各启动 97 项，87 项计分、10 项超时未计分。

| 组合 | 旧扫盘重放 | 补齐初始化接口 | 补齐 `/proc` 后 |
| --- | ---: | ---: | ---: |
| RISC-V musl | 0 | 223 | 335 |
| RISC-V glibc | 0 | 227 | 339 |
| LoongArch musl | 0 | 229 | 341 |
| LoongArch glibc | 0 | 222 | 334 |
| 合计 | 0 | 901 | 1349 |

四组的 `getpid01` 都自行打印 `passed 100` 并退出 0。此前缺少任一 `/proc` 文件而中止的 9 项在四组均退出 0。
40 次未计分运行发生在测试块设备准备期间，最后的串口记录包含 `fallocate(47)` 返回 `ENOSYS`。
LTP 默认尝试创建 300 MiB 的测试设备镜像，`fallocate` 失败后改用普通写入。本轮 `/tmp` 在 128 MiB 辅助分区上。
当前证据只能定位到该准备阶段。

`logs/run/docker-plus-DVbxOiDC/` 保存此次 `ltp-full` 过滤运行的四组原始串口与评分文件。
源码归档 SHA-256 为 `07a4bc7f4ae77d98354064e6c83d28a3b19db33583e8fc153de6809ed67115b0`。
本轮覆盖固定的 97 项，并保留 40 次超时。

**正式提交对照基线。** 2026-11-28 08:30 的线上回执四组各 103 分，合计 412 分。提交分支当时指向
`cdb1295`。使用 `d1bb3a3` 重放 `logs/run/submission-docker-gSACs9KG/` 的正式入口串口，四组分数完全一致。
每组均按盘内命令顺序结束 32 项，超时 0 项。重放前校验运行项和退出记录，诊断目录中的日志不进入正式参考分。
在比赛 Docker 镜像和 QEMU 9.2.1 中保留原内核及 32 项清单重跑四组，分数和覆盖一致。
复跑目录为 `logs/run/submission-docker-vSOSvNeP/`，逐项结果见 `ltp-replayed-scores.json`，两张测试盘的散列前后一致。
[回执差异调查](../../LTP%20%E8%B0%83%E6%9F%A5%E6%8A%A5%E5%91%8A.md)

**169 项候选第一次正式复测。** LoongArch musl、glibc 和 RISC-V musl 均按原顺序执行完 169 项，分别得到 406、399 和 400 分。
RISC-V glibc 在第 83 项 `linkat02` 超时后未确认其后代进程退出，启动器中止。该组无分数，此次不产生四组合计。
`linkat02` 原程序请求一张 300 MiB 的测试设备映像，临时卷只有 128 MiB。`gettimeofday02` 的原测试窗口为 10 秒，
首次候选的外层 8 秒时限不足。原记录见 `logs/run/ltp-formal-candidate-BOSxGfCS/source/logs/run/submission-docker-aS8mC6sx/`。
修正后使用原版用例定向复测 RISC-V 的两种 libc。`linkat02` 在设备准备阶段报告 `ENOSPC` 并退出 6，保留失败状态。
`gettimeofday02` 执行完整的十秒检查，原生打印 `passed 1` 并退出 0。定向日志在 `logs/run/docker-plus-FR8HGPJW/`。
第二次正式复测保留全部 169 项，运行目录为 `logs/run/submission-docker-heYWVbty/`。

**第二次正式复测完成，LTP 从 412 分增至 1604 分。** 两架构均用比赛 Docker 镜像
`zhouzhouyi/os-contest:20260510` 和 QEMU 9.2.1 从源码运行 `make all`，启动正式提交入口并主动关机。
基线与候选使用同一对官方盘、相同的 QEMU 命令，以及公开评分器 `d1bb3a3`。两张源盘的散列在测试前后均一致。
四组都按盘内命令顺序执行到末尾，逐组记录完整的 169 条退出状态。

| 架构与 libc | 基线分 | 本轮分 | 增量 | 超时 |
| --- | ---: | ---: | ---: | --- |
| LoongArch glibc | 103 | 389 | 286 | `times03`、`write01` |
| RISC-V glibc | 103 | 405 | 302 | `link05`、`write01` |
| LoongArch musl | 103 | 408 | 305 | 0 |
| RISC-V musl | 103 | 402 | 299 | 0 |
| 合计 | 412 | 1604 | 1192 | 4 |

基线的 32 项在四组中的原始参数、单项时限和逐项得分均保留，新增的 137 项贡献全部 1192 分。
四次超时均回收成功并各计 0 分。`linkat02` 四组都因临时卷容量不足报告 `ENOSPC`，退出码为 6，各计 0 分。
`gettimeofday02` 在四组均完成十秒检查，各得 1 分。

逐项差异、盘散列和评分器散列见本轮目录的 `ltp-comparison.json`。源码清单 `source.sha256` 的
SHA-256 为 `834cdce928f0f4ec113e2e7a65657c564343f25a9fe7d73f8681d0da1568ab7d`，工作区中
19 个改动的非文档文件与该清单一致。两架构的 QEMU 均以 0 退出。提交复现脚本最终返回 1，
两架构的验收报告均保留 glibc libctest 未全过及两套 libc 的 iozone 向量模式不支持。
1604 是本地正式入口的 LTP 明细分。

**2026-11-28 15:04 线上回执。** 在 `ltp-169-submit-20261128` 推送 `cbbec0a` 后收到，总分 430，
历时 3 分 18 秒。basic 四组各 102 分；BusyBox 两个 musl 组各 11 分、两个 glibc 组均为 0 分。
LTP 四组均为 0 分，后续其他套件也没有得分。回执未附实际提交 SHA、串口或 QEMU 退出状态。
基线和候选的本地 musl BusyBox 串口经公开评分器重放，两架构截到 `du success` 均为 11 分，
加入下一条 `expr 1 + 1 success` 均为 12 分，完整均为 54 分。正式入口先跑两组 basic 和两组
BusyBox，LTP 位于网络测试之后。线上分数与前置 BusyBox 输出在 `du` 附近中断的模式吻合。
实际中断位置和原因需由线上两架构的原始串口及退出状态确认。

以 `cbbec0a` 的干净归档重新构建，用比赛镜像、QEMU 9.2.1 和既有平台日志中的参数顺序运行。
两张官方盘使用隔离副本，去掉本地复现器的 `-snapshot`，副本散列前后相同。两架构均越过
`du` 和 `expr`，两个 libc 的 BusyBox 都完整结束且各得 54 分。探针在 musl Lua 启动时结束，
LoongArch 用时 43.478 秒，RISC-V 用时 56.607 秒。命令、串口和终止记录见
`logs/run/online-430-repro-gzKMlYbE/`。这轮短测未复现线上 11 分。

**2026-11-28 后续线上截图。** LTP 按 glibc-la、glibc-rv、musl-la、musl-rv 顺序为
347、391、407、401，明细合计 1546，较 412 分基线增加 1134。平台总分为 1560.829862900718。
同一截图里 iozone 四组各 20 分，iPerf 四组各 4 分，Netperf 合计 22.15307491221649 分；
lmbench 与 cyclictest 四组均为 0 分。
截图没有附评测时间和提交 SHA。本地正式候选对应四组为 389、405、408、402，合计 1604。
逐项的 58 分差额需要线上串口定责。

官方评测器的 `postwork.py` 在 2026 年 6 月 5 日的 `d0a208e` 开始对 LTP 按 libc 折算。
明细仍使用原始分。最新截图的 glibc 738 分折算为 110.602758837002，musl 808 分折算为
118.671314663087。与非 LTP 的 1331.555789400628 相加后，结果与平台总分一致。
用同一版公开聚合代码重放 412 分回执，也得到原平台总分 1405.3819026244967。
本地审计核对了提交启动器和官方使用说明。详见[调查报告](../../LTP%20%E8%B0%83%E6%9F%A5%E6%8A%A5%E5%91%8A.md#平台按-libc-折算-ltp再与其他套件相加)。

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
| BusyBox / 55条原记录 | 完整55条+语义通过 | 同左 | 同左 | 同左 | 本轮完整平台，原评分各54/55 |
| Lua / 9脚本 | 9/9+语义通过 | 9/9+语义通过 | 9/9+语义通过 | 9/9+语义通过 | 本轮完整平台 |
| libctest平台9.2.1 / static107+dynamic110 | 217/217 | 183/217 | 217/217 | 183/217 | 本轮完整平台，800通过、68原失败、0未运行、0初始化阻塞，`setvbuf_unget` 8/8 |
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
| lmbench / LM4 独立提交候选 | 24/24 条输出，36/36 字段 | 同左 | 同左 | 同左 | p3 合并请求后，RV 4051.451 秒、LA 3808.239 秒，均在本地 4200 秒内自然关机。原六套件逐项零回退，线上计分待测。[预算复核](../plans/lmbench-original-workload.md#lm4-budget-closure) |
| lmbench / LM4 24 次原调用 | 诊断及无探针各 24/24 | 同左 | 同左 | 同左 | 2026-11-26，LM4 可选启动器取证。原脚本、ELF 与参数，各架构共享客体清理并关机，盘散列一致。[整套取证](../plans/lmbench-original-workload.md#lm4-suite-results) |
| lmbench / LM4 hello 资源专项 | 通过 | 通过 | 通过 | 通过 | 2026-11-26，资源补全候选。真实原 exec/shell 参数和 BusyBox cp，独立普通文件回读、冲突拒绝、清理与关机。 [验收证据](../plans/lmbench-original-workload.md#lm4-hello-and-suite) |
| lmbench / LM2 p3 工作区探针 | 通过 | 通过 | 通过 | 通过 | 2026-11-25，四组合冷启动，1 MiB 文件、映射边界及归属清理。原 lmbench 负载未在此轮执行。[源码快照与证据](../plans/lmbench-original-workload.md#lm2-workspace-check) |
| lmbench / LM2 原第 15–18 条 | 4/4 | 4/4 | 4/4 | 4/4 | 2026-11-25 最终 LM2 源码快照，原 ELF/argv，隔离 p3 布局。核验写入及回读、真实缺页、写回和资源清理。[实施证据](../plans/lmbench-original-workload.md#lm2-mapping-implementation) |
| lmbench / LM3 原第 24 条 | 8/8 档 | 8/8 档 | 8/8 档 | 8/8 档 | LM3 最终快照独立运行原 ELF 和参数，诊断逐档验证管道环和子进程回收。[实施证据](../plans/lmbench-original-workload.md#lm3-resource-budget) |
| UnixBench / 27次调用 | 未运行 | 未运行 | 未运行 | 未运行 | — |
| iperf / 原6场景×2轮，独立入口 | 11/12 | 12/12 | 12/12 | 12/12 | 普通轮47/48；一次daemon尚未listen时连接被拒绝，失败保留，不接默认入口或加入原评分分母 |
| iperf-ready / 同步诊断，6场景×2轮 | 12/12 | 12/12 | 12/12 | 12/12 | NET3-R 共享监督路径复验48/48，独立诊断身份 |
| iperf-submit / 单组提交候选，6场景×2轮 | 12/12 | 12/12 | 12/12 | 12/12 | NET4 独立身份48/48，私有无人值守入口另验24/24 |
| iperf / 七套件入口候选，原分组输出 | 6/6 | 6/6 | 6/6 | 6/6 | 2026-11-25，本地 QEMU 9.2.1 候选 24/24。线上串口同为 24/24，平台四组合各 4 分。[证据](../plans/loopback-network-public-integration.md#net4-iperf-platform) |
| netperf / 原5场景，NET3候选3 | 4/5 | 4/5 | 4/5 | 4/5 | 16/20，四个UDP_STREAM均在首个控制连接阶段失败。其余场景有真实吞吐或事务数 |
| netperf-ready / 同步诊断，5场景×2轮 | 10/10 | 10/10 | 10/10 | 10/10 | NET3-R 新身份40/40，首场 UDP_STREAM 四组合两轮均有双端消息数及正吞吐 |
| netperf-submit / 单组提交候选，5场景×2轮 | 10/10 | 10/10 | 10/10 | 10/10 | NET4 独立身份40/40，私有无人值守入口另验20/20 |
| iperf、netperf / 默认联合入口 | 未运行 | 未运行 | 未运行 | 未运行 | 本轮源码接线。此前 iperf 线上回执和 netperf 独立结果各自绑定原快照。[接线记录](../plans/loopback-network-public-integration.md#net4-default-network) |
| cyclictest / 4场景+hackbench | 未运行 | 未运行 | 未运行 | 未运行 | — |
| LTP / musl2820、glibc2840候选普通文件 | 未运行 | 未运行 | 未运行 | 未运行 | 候选含辅助程序，非有效用例分母 |

**2026-11-23 环境切换抽查（整合前历史）。** 内核 `2d69ea4` 在 QEMU 9.2.1 上用两张官方原盘启动（1 CPU、1 GiB）。RV、LA 各自的 musl、glibc 都执行了 lmbench 的第一条 `lat_syscall -P 1 null`，均退出 0，串口均缺少 `Simple syscall` 计时行。LTP 的 `getpid01` 在准备可写 `/tmp`、对应库路径及 musl 解释器后，四组合均在初始化时打印 `TBROK: chown(...) failed: ENOSYS (38)`，退出 2，用例主体尚未执行。公共 Linux `fchownat`（54）及其权限、属主语义接入后，需要用同一原盘复测。该抽查当时未定位 lmbench 缺计时原因，只抽查两个程序，整组记录及线上成绩沿用当时完整回执。串口和命令在 `testsuits/current/evidence/2026-11-23-kernel-2d69ea4/`，环境版本见[测试资源清单](test-inventory.md)。

**固定提交复测（`58befd5`）。** 对上述两个程序按架构和 libc 分别冷启动，共 8 次。四次 lmbench 均退出 0，均无 `Simple syscall` 计时行。四次 LTP 均在 `tst_tmpdir.c:287` 报告 `chown` 返回 `ENOSYS`，退出 2，均未到达 `getpid01` 的断言。八项结果与上次逐项一致，两张原盘的 SHA-256 在运行前后相同。命令、串口和退出码见本机 `testsuits/current/evidence/retest-58befd5/README.md`。

以上两轮属于整合前记录；本轮候选四组合原首条均已有有效计时，见最新整合验收。LTP本轮未运行，初始化缺口仍保留。

本轮LM整合候选QEMU9平台两架构均1CPU/1GiB，
官方盘x0/原生辅助盘x1、无输入执行后关机。不同轮不拼成最好成绩。
原shell/launcher0及harness通过不等于功能通过；本轮严格CLI保留1。
旧独立full（E55）为QEMU10.0.2、1CPU、RV128MiB/LA256MiB，四组合为192/154/192/153，
合691/868；本轮未重跑该独立配置，不把平台成绩回填为新独立full结果。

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

## 最新线上回执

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
  当前资料无法判定零分来自单位识别还是其他评分规则。
- libcbench 每组合均有 27 条真实输出。iozone 每组合仍为 7 次支持输出和 1 次向量模式不支持，
  串口保留 `Selected test not available on the version.`。线上表虽有对应的性能分数，向量模式支持状态沿用串口判定。
  lmbench、LTP、netperf 和 cyclictest 未进入此次提交入口，回执均为 0。
  libcbench 的 108 个计时中有 88 个只得 1 分。两类逐字符 stdio 用例的线上耗时约为回执基准的
  27–127 倍。该性能数据归档于 `libcbench-performance.json`，暂无同宿主同配置的内核归因对照。

原评分回执、两架构串口哈希、逐项差异和重放结果归档在 `logs/run/iperf-online-nOm0APyZ/`，
见 `comparison.json` 与 `reference-comparison.json`。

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

**2026-11-27 LTP 全盘本地扫描（合并前源码快照，非官方计分）。** 运行 `SUBMISSION_QEMU_VOLUME=whu-qemu-9-2-1 LTP_CASE_TIMEOUT=120 PLUS_TIMEOUT=7200 scripts/docker-run-plus.sh both ltp-full`，按盘内清单顺序遍历两架构、两 libc 的 11,320 个普通文件。四组合均完整扫描；逐项超时由宿主结束 QEMU 并重启客体，共重启 46 次。每组合的扫描数、退出码、TPASS token 和严格通过数如下：

| 组合 | 普通文件 | 退出码 0 | TPASS token | 严格通过 | 客体重启 |
| --- | ---: | ---: | ---: | ---: | ---: |
| RISC-V musl | 2,820 | 62 | 126 | 13 | 14 |
| RISC-V glibc | 2,840 | 68 | 142 | 16 | 16 |
| LoongArch musl | 2,820 | 69 | 133 | 16 | 14 |
| LoongArch glibc | 2,840 | 8 | 6 | 0 | 2 |
| 合计 | 11,320 | 207 | 407 | 45 | 46 |

严格通过表示至少有一条 TPASS、无 TFAIL/TBROK/TCONF/TWARN 且退出码为 0。官方脚本直接对普通文件无参数调用；其中包含辅助程序和要求参数的二进制。抽查 LoongArch glibc 的 `nfs_flock` 时，程序打印需要四个参数的用法并退出 2，因此不能把每个非零退出都解释为内核失败。退出码 0 数只与本地包装脚本的判据相近，不能换算成官方 LTP 分；当前线上 LTP 回执仍为 0。

该全盘运行的源码归档 SHA-256 为 `30460a38e6ae4d74277ba32d2faf3f2c3655bc7ec22272f88ee78e5bd028d994`，基于合并前的 `dec08c5` 和当时未提交的 B runner 改动。随后合并的 `origin/xv6-test` 九个新提交未做全盘复测。合并后用相同 28 项 smoke 清单复测，证据 `logs/run/docker-plus-QBPxDgXj/`；四组合均为 202 个 TPASS token、21 个退出码 0、18 项严格通过，与合并前相同清单结果一致。全盘逐项记录见 `logs/run/docker-plus-MR1N9LTD/`。

全盘日志中的“未实现 syscall”诊断按普通文件身份计数如下（全盘结果基于合并前快照）：

| 组合 | 输出含 syscall 53 未实现的文件运行 | 输出含 syscall 54 未实现的文件运行 |
| --- | ---: | ---: |
| RISC-V musl | 1,169 | 71 |
| RISC-V glibc | 1,179 | 63 |
| LoongArch musl | 1,169 | 52 |
| LoongArch glibc | 234 | 15 |

这些是日志诊断命中数，不是独立有效测例数、失败数或可得分数；有些运行在初始化早期就中止，也有些 syscall 只是非致命探测。短回归确认 syscall 53/54 分别对应 LTP 初始化里 `chmod` / `chown` 的阻塞路径；实现公共接口后必须重跑清单并依据原断言重新计数。

**2026-11-27 LTP 临时目录清理复核（本地运行器修正，非官方计分）。** `ltp-full` 在每个二进制前清理 `/tmp/LTP_*` 与 `/dev/shm/ltp_*`，并支持 `LTP_CASE_FILTER` 短范围复现。全盘基线 LoongArch musl 的 `linkat02` 因 `mkdtemp()` ENOSPC 无法建立测试目录；清理后四组合的 `linkat02`、`fallocate02` 均不再报 ENOSPC，而是在 LTP 建临时目录时被 `chown(...,-1,0)` syscall 54 ENOSYS 阻断；`chmod01`、`chown05` 在 `/dev/shm` chmod syscall 53 ENOSYS 阻断。记录：四组合 `logs/run/docker-plus-Vit3pswl/`，最终独立清理实现的 LoongArch 双 libc 复核 `logs/run/docker-plus-McBpu4I6/`。这是运行环境修正和 A 侧 syscall 缺口定位，不是测试通过。

随后 LTP 单项、批处理和全盘 runner 都改为把辅助盘 p3 ext4 挂载到 `/tmp`，沿用 lmbench 已使用的可写临时卷。合并后 28 项批处理四组合仍为 404 TPASS token、36 项严格通过，与 p3 挂载前相同；记录 `logs/run/docker-plus-UciqoZ6Z/`。这说明挂载准备成功且没有回归，但当前清单没有新增通过。随后已在 p3 `/tmp` 环境完成合并后全盘扫描，见本节末尾记录；合并前分类不能作为合并后结果。清理循环与用例合并执行的实验在 `logs/run/docker-plus-cU4jGptH/` 超时，已经撤回，不用于结论。线上 LTP 回执仍为 0。

**LTP `/dev/shm` 布局定向复核（2026-11-27，本地诊断）。** 曾将 `/dev/shm` 软链接到 p3 ext4 `/tmp`，双架构批处理没有新增通过，`getuid01` 仍在 syscall 53 `ENOSYS` 中止（`logs/run/docker-plus-1JjgeUWU/`）；由于 ext4 不等价于 tmpfs，软链接已撤回。正式布局下的双架构双 libc 四项复测（`linkat02,fallocate02,chmod01,chown05`）见 `logs/run/docker-plus-lsptcEHo/`：四组合均 TBROK，前两项因 chown syscall 54、后两项因 chmod syscall 53 返回 ENOSYS；没有新增 PASS。公共 syscall 接线属 A 待实现项，B 后端 host 专项通过不等于 guest 路径完成。线上 LTP 仍为 0。

**2026-11-27 GitLab 合并后的 LTP 全盘扫描（完整，本地诊断）。** 2026-11-27 使用 `SUBMISSION_QEMU_VOLUME=whu-qemu-9-2-1 LTP_CASE_TIMEOUT=120 PLUS_TIMEOUT=7200 scripts/docker-run-plus.sh both ltp-full`。源码快照基于本地 merge commit `9381dd7`，含未提交 B 改动；`source.tar` SHA-256 为 `8f83b727f873010feaef90513cf6419e30ed17c301f22746ea93f4b72c9ca6de`。运行目录 `logs/run/docker-plus-0JHYtdaV/`。四组合完整执行 11,320 个普通文件，runner 最终返回 1，表示 LTP 用例失败，不是扫描中断。

| 组合 | 文件 | 退出码 0 | TPASS token | 严格通过 | 客体重启 |
| --- | ---: | ---: | ---: | ---: | ---: |
| RISC-V musl | 2,820 | 65 | 128 | 15 | 13 |
| RISC-V glibc | 2,840 | 68 | 142 | 16 | 16 |
| LoongArch musl | 2,820 | 72 | 134 | 18 | 14 |
| LoongArch glibc | 2,840 | 68 | 141 | 16 | 16 |
| 合计 | 11,320 | 273 | 545 | 65 | 59 |

退出码 0 是本地包装脚本 PASS 判据代理；严格通过要求有 TPASS、无 TFAIL/TBROK/TCONF/TWARN 且退出码为 0。TPASS token 是测试断言数，不能直接折算为官方点数。全盘日志中 4,696 个普通文件运行报告 syscall 53 未实现，600 个报告 syscall 54 未实现；大量用例在主体开始前被阻断。线上最新 LTP 回执仍为 0，未绑定本轮源码 SHA。完整逐项结果见各架构的 `ltp-full/{musl,glibc}/`、`ltp-pass-counts.json` 和 `summary.json`。
本轮源码快照基于本地 merge commit `9381dd7`，工作树包含未提交 B 改动，结果不能绑定到纯 Git commit。线上 LTP 回执仍为 0，尚无提交此源码快照后的官方成绩。

| 组合 | 文件 | 退出码 0 | TPASS token | 严格通过 | 客体重启 |
| --- | ---: | ---: | ---: | ---: | ---: |
| RISC-V musl | 2,820 | 65 | 128 | 15 | 13 |
| RISC-V glibc | 2,840 | 68 | 142 | 16 | 16 |
| LoongArch musl | 2,820 | 72 | 134 | 18 | 14 |
| LoongArch glibc | 2,840 | 68 | 141 | 16 | 16 |
| 合计 | 11,320 | 273 | 545 | 65 | 59 |

退出码 0 是本地包装脚本 PASS 判据代理；严格通过要求有 TPASS、无 TFAIL/TBROK/TCONF/TWARN 且退出码为 0。TPASS token 是测试断言数，不能直接折算为官方点数。全盘日志中 4,696 个普通文件运行报告 syscall 53 未实现，600 个报告 syscall 54 未实现；大量用例在主体开始前被阻断。线上最新 LTP 回执仍为 0，未绑定本轮源码 SHA。完整逐项结果见各架构的 `ltp-full/{musl,glibc}/`、`ltp-pass-counts.json` 和 `summary.json`。
本轮源码快照基于本地 merge commit `9381dd7`，工作树包含未提交 B 改动，扫描结果不能绑定到纯 Git commit。线上 LTP 回执仍为 0，尚无提交此源码快照后的官方成绩。
