# LTP 调查报告

WHU-OS 的线上 LTP 明细先从 0 分提高到 412 分，扩大正式清单后又达到 **1546 分**。最新回执的 **1560.8299 总分**可用官方公开评分器精确复算。平台保留明细原始分，把 glibc 和 musl 的 LTP 分数分别做对数折算后计入总分。

## 正式提交的每组 103 分从哪里来

LTP（Linux Test Project）用测试程序检查 Linux 接口的行为。公开评分器读取每个程序原生 `Summary:` 里的 `passed`。同一个程序可以检查很多次，所以程序运行数和得分是两个不同的数字。旧框架的 `connect01` 输出了 7 条 `TPASS` 并退出 0，但它没有 `Summary:`，重放得分为 0。[公开评分器](https://github.com/oscomp/autotest-for-oskernel/blob/d1bb3a3c4b27274e196a2648518525c1a304e339/kernel/judge/judge_ltp-musl.py)

| 用例 | 每组得分 | 实际检查 |
| --- | ---: | --- |
| `getpid01` | 100 | 检查 100 个子进程的 PID |
| `getppid01` | 1 | 父进程号在允许范围内 |
| `getuid01` | 1 | 查询调用进程的用户 ID |
| `wait01` | 1 | 没有子进程时返回 `ECHILD` |

上一版正式提交的 `getuid01` 在测试主体开始前就停了。新框架要在 `/dev/shm` 准备共享结果文件，当时设置权限的 `fchmodat` 返回 `ENOSYS`。补上这个调用后，串口又显示框架在设置子进程组时失败。本轮补齐权限、属主和进程组接口，并增加了 `/proc/<pid>/status` 和 `/proc/sys/kernel/pid_max`。`getpid01` 可以先读到真实的 PID 分配上限，再执行其 100 次检查并打印 `passed 100`。[初始化回归](https://github.com/Guesscode/Whu-os/blob/cdb129570f7758c31f7662607cd93d1614d6e1ba/docs/spec/official-test-status.md#ltp-新框架初始化回归) · [Linux 接口说明](https://github.com/Guesscode/Whu-os/blob/cdb129570f7758c31f7662607cd93d1614d6e1ba/docs/spec/syscall-abi.md)

## `make all` 把启动器编进辅助盘

官方测试盘已经带有 `ltp_testcode.sh` 和预编译的 LTP 程序。盘内原版脚本会遍历 `ltp/testcases/bin` 的所有普通文件，逐个执行。每个架构的盘内都有 2840 个 glibc 文件和 2820 个 musl 文件，其中包括需要父测试启动的辅助程序。早期提交沿用整目录遍历，本地复现过 `cpuctl_fj_cpu-hog` 被单独启动后一直等待父进程发信号的情况。[原版 LTP 入口](https://github.com/oscomp/testsuits-for-oskernel/blob/8b58dd16d26d30f7c74d48d5832d870d3051b703/scripts/ltp/ltp_testcode.sh) · [超时复现](https://github.com/Guesscode/Whu-os/blob/cdb129570f7758c31f7662607cd93d1614d6e1ba/docs/spec/official-test-status.md#2026-11-27-线上回执与-ltp-卡点复现)

在比赛 GitLab 的 LTP 候选中，`make all` 读取 `ltp-cases.json` 并生成头文件 `ltp_runtest.h`，编译自己的 `linux_ltp`，再和 `contest` 一起装进生成的辅助盘。QEMU 启动后，`init` 启动 `contest`，后者执行 `linux_ltp`。串口上的 `/musl/ltp_testcode.sh` 和 `/glibc/ltp_testcode.sh` 是组的日志标签。实际执行的启动器会读取官方盘的 `runtest/syscalls`，核对命令名和参数，再按盘上顺序启动已选中的用例。[构建规则](https://github.com/Guesscode/Whu-os/blob/cdb129570f7758c31f7662607cd93d1614d6e1ba/Makefile#L243) · [提交入口](https://github.com/Guesscode/Whu-os/blob/cdb129570f7758c31f7662607cd93d1614d6e1ba/user/contest.c#L210) · [启动器](https://github.com/Guesscode/Whu-os/blob/cdb129570f7758c31f7662607cd93d1614d6e1ba/user/linux_ltp.c#L90)

11 月 27 日的 `d1f51ef` 改用 29 条审核命令，并设置单项时限。11 月 28 日试提交前推送的 `cdb1295` 加入 `getpid01`、`getppid01` 和 `wait01`，清单增加到 32 条。比赛 Docker 中的正式入口复测，四组均记录了 32 个退出状态和 0 次 LTP 超时。每组 103 分由上表四项贡献。线上回执原文只有组分数，逐项归属来自本地正式入口的串口重放。[正式提交契约](https://github.com/Guesscode/Whu-os/blob/cdb129570f7758c31f7662607cd93d1614d6e1ba/docs/spec/platform-submission.md#ltp) · [32 条命令清单](https://github.com/Guesscode/Whu-os/blob/cdb129570f7758c31f7662607cd93d1614d6e1ba/scripts/boot/ltp-cases.json)

## 为什么本地还有 937 分

`docker-run-plus.sh` 的 `ltp-full` 模式可以用 `LTP_CASE_FILTER` 从盘内二进制中选一批诊断例。本轮选了 97 项。四组各有 87 项完成并参与公开评分器重放，各有 10 项超时。超时集中在准备测试块设备时，串口停在 `fallocate` 不可用之后。现有日志可以定位到这个准备阶段。[本地筛选代码](https://github.com/Guesscode/Whu-os/blob/cdb129570f7758c31f7662607cd93d1614d6e1ba/scripts/boot/run-plus.py#L214) · [97 项回归记录](https://github.com/Guesscode/Whu-os/blob/cdb129570f7758c31f7662607cd93d1614d6e1ba/docs/spec/official-test-status.md#ltp-新框架初始化回归)

| 组合 | 32 项正式入口重放 | 97 项诊断重放 | 仅诊断清单贡献 |
| --- | ---: | ---: | ---: |
| LoongArch glibc | 103 | 334 | 231 |
| LoongArch musl | 103 | 341 | 238 |
| RISC-V glibc | 103 | 339 | 236 |
| RISC-V musl | 103 | 335 | 232 |
| 合计 | 412 | 1349 | 937 |

两份清单只重合五项。前面列出的四个计分用例在两份串口中各贡献 412 分。第五项 `execve05` 在准备阶段复制辅助程序失败，两边均为 0 分。`confstr01` 和 `chmod01` 则只出现在这轮诊断的执行清单里。两个程序均存在于两张官方盘和盘内 `runtest/syscalls`。它们分别来自 LTP 源码树的 `testcases/kernel/syscalls/confstr/confstr01.c` 和 `testcases/kernel/syscalls/chmod/chmod01.c`。

`confstr01` 检查 libc 能否返回配置字符串，四组共通过 136 次检查。`chmod01` 对文件和目录各设置八种权限，每次检查调用返回值和 `stat` 读回的权限，一组通过 32 次，四组共 128 分。PR #18 曾把诊断清单的增益写进标题。线上回执出来后，已留言更正并关闭 PR。[PR #18 的结果更正](https://github.com/sevailen/Whu-os/pull/18#issuecomment-7231462388)

## 提交分数应来自正式入口的串口

在 32 项清单阶段，`score_ltp_runs()` 会给诊断串口补上评分器识别的逐项边界，并把诊断结果写入 `scores.json` 的 `ltp` 字段。此时 `all` 模式还会因诊断目录存在而跳过真实的正式串口。本地诊断的 1349 分来自 97 项清单，其中 937 分来自当时正式入口未调度的用例。

`cbbec0a` 把这条路径改成只从正式串口读取 LTP 参考分。重放前核对归档清单、盘上命令、执行顺序、退出状态和组结束标记。诊断模式保留原始输出、退出码和通过提示数。这个提交也把正式清单从 32 项扩大到 169 项，双架构本地完整重放得到 1604 明细分。[正式分数重放](https://gitlab.eduxiji.net/T2026104869912830/Whu-os/-/blob/cbbec0a1b2f5384ce6bdc8ff6a94ca616dc3cd1a/scripts/boot/plus_scores.py#L50) · [双架构复测](docs/spec/official-test-status.md#ltp-online-20261128)

## 平台按 libc 折算 LTP，再与其他套件相加

上游在 2026 年 6 月 5 日通过 `d0a208e` 加入折算。评测器先分别把 glibc 组和 musl 组的 LA、RV 原始分相加。每组用 `500 × log10(1 + 9 × raw / 10000)`，其中 `raw` 限定在 0 到 10000。每套 libc 折算后最多贡献 500 分。表格的套件行与架构小计保留原始分，右下角使用折算后的总分。[引入折算的提交](https://github.com/oscomp/autotest-for-oskernel/commit/d0a208e88634e03520f0a03a319733af6a71aad4) · [总分聚合代码](https://github.com/oscomp/autotest-for-oskernel/blob/d1bb3a3c4b27274e196a2648518525c1a304e339/kernel/postwork.py#L221-L256) · [表格模板](https://raw.githubusercontent.com/oscomp/autotest-for-oskernel/d1bb3a3c4b27274e196a2648518525c1a304e339/kernel/templates/general.html)

| 回执 | 非 LTP 合计 | LTP 原始分 | LTP 折算分 | 平台总分 |
| --- | ---: | ---: | ---: | ---: |
| 11 月 27 日 | 1331.0402 | 0 | 0 | 1331.0402 |
| 11 月 28 日 08:30 | 1331.5170 | 412 | 73.8649 | 1405.3819 |
| 11 月 28 日最新截图 | 1331.5558 | 1546 | 229.2741 | 1560.8299 |

最新截图中，glibc 原始分 `347 + 391 = 738` 折算为 110.6028，musl 原始分 `407 + 401 = 808` 折算为 118.6713。明细原始合计是 2877.5558，差额 1316.7259 正好来自这一环。把两次正分回执的四列数据交给上游 `postwork.py`，复算的总分均与平台显示逐位一致。[上游 LTP 评分说明](https://github.com/oscomp/autotest-for-oskernel/blob/d1bb3a3c4b27274e196a2648518525c1a304e339/kernel/LTP_SCORING.md)

## 169 项启动方式与官方指南

测试环境 README 写明“未被运行的测试点将不计分”，也要求替代启动方式沿用官方前后标记。原版 LTP 包装脚本逐个遍历 `testcases/bin`，WHU-OS 启动器逐条按盘内 `runtest/syscalls` 执行审核过的 169 项。它运行官方盘的 ELF 和原始参数，保留组起止、单项起止和真实退出状态。官方指南把顶层脚本称作测试点，现有资料未单独规定 LTP 组内最低覆盖量。明细原始合计和平台总分之间的差额可以用公开聚合公式完整解释，本轮脚本审查未发现会触发该差额的提交改动。[官方赛题评测指南](https://github.com/oscomp/testsuits-for-oskernel/blob/8b58dd16d26d30f7c74d48d5832d870d3051b703/README.md#L16-L26) · [原版 LTP 脚本](https://github.com/oscomp/testsuits-for-oskernel/blob/8b58dd16d26d30f7c74d48d5832d870d3051b703/scripts/ltp/ltp_testcode.sh) · [WHU-OS 启动器](https://gitlab.eduxiji.net/T2026104869912830/Whu-os/-/blob/cbbec0a1b2f5384ce6bdc8ff6a94ca616dc3cd1a/user/linux_ltp.c#L285)

## 为什么每组可以累积到六千多分

一个程序就能报告多条检查结果，几千分可以由大量用例的通过数累积而来。32 项清单的每组 103 分仅由 4 项贡献。榜首每组六千多分可以与总分折算同时成立，因为四列显示的是原始分。具体覆盖量需要逐项串口和命令清单才能核实。[比赛排行榜](https://course.educg.net/sv2/indexexp/contest/contest_rank.jsp?contestCID=0&contestID=z0ZUSt-KKQQ&my=true)

## 复算所用的本机记录

- 旧版与新版正式入口分别见 `logs/run/submission-docker-exWNf6VJ/` 和 `logs/run/submission-docker-gSACs9KG/`。各架构目录保存了 `ltp-musl.log`、`ltp-glibc.log` 以及同名 JSON 报告。
- 97 项诊断的选择保存在 `logs/run/ltp-compat-selection-4QRBQU8m/cases.txt`，串口和逐项分数在 `logs/run/docker-plus-DVbxOiDC/`。正式入口复测和诊断回归均使用 QEMU 9.2.1。
- 公开评分器固定在 `d1bb3a3c4b27274e196a2648518525c1a304e339`，本机副本在 `logs/run/ltp-public-judge-453eC9FN/`。两次完整线上回执保存在本机 `ONLINE-SCORES.local.md`。


## 2026-12-01 后续线上回执

iPerf 调优期间收到了新的线上回执，LTP 四组原始分从 1619 增至 2150。相同 173 项清单的两份本地记录分别为 2192 和 2193 原始分。线上总表缺少提交号和逐项串口，现有数据只确认了分数变化。完整表格、总分折算和对照版本已记入测试状态。[最新线上回执](docs/spec/official-test-status.md#gitlab-eleven-online-1801)
