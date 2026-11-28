# LTP 调查报告

WHU-OS 的线上 LTP 从 0 分提高到 **412 分**。两种架构、两套 libc 各得 103 分。用公开评分器重放本地的正式提交串口，四组分数与线上回执一致。本地诊断的 1349 分来自另一份 97 项清单，其中 937 分来自正式提交没有运行的用例。

## 正式提交的每组 103 分从哪里来

LTP（Linux Test Project）用测试程序检查 Linux 接口的行为。公开评分器读取每个程序原生 `Summary:` 里的 `passed`。同一个程序可以检查很多次，所以程序运行数和得分是两个不同的数字。旧框架的 `connect01` 输出了 7 条 `TPASS` 并退出 0，但它没有 `Summary:`，重放得分为 0。[公开评分器](https://github.com/oscomp/autotest-for-oskernel/blob/d1bb3a3c4b27274e196a2648518525c1a304e339/kernel/judge/judge_ltp-musl.py)

| 用例 | 每组得分 | 实际检查 |
| --- | ---: | --- |
| `getpid01` | 100 | 检查 100 个子进程的 PID |
| `getppid01` | 1 | 父进程号在允许范围内 |
| `getuid01` | 1 | 查询调用进程的用户 ID |
| `wait01` | 1 | 没有子进程时返回 `ECHILD` |

上一版正式提交的 `getuid01` 在测试主体开始前就停了。新框架要在 `/dev/shm` 准备共享结果文件，当时设置权限的 `fchmodat` 返回 `ENOSYS`。补上这个调用后，串口又显示框架在设置子进程组时失败。本轮补齐权限、属主和进程组接口，并增加了 `/proc/<pid>/status` 和 `/proc/sys/kernel/pid_max`。`getpid01` 可以先读到真实的 PID 分配上限，再执行其 100 次检查并打印 `passed 100`。[初始化回归](docs/spec/official-test-status.md#ltp-新框架初始化回归) · [Linux 接口说明](docs/spec/syscall-abi.md)

## `make all` 把启动器编进辅助盘

官方测试盘已经带有 `ltp_testcode.sh` 和预编译的 LTP 程序。盘内原版脚本会遍历 `ltp/testcases/bin` 的所有普通文件，逐个执行。每个架构的盘内都有 2840 个 glibc 文件和 2820 个 musl 文件，其中包括需要父测试启动的辅助程序。早期提交沿用整目录遍历，本地复现过 `cpuctl_fj_cpu-hog` 被单独启动后一直等待父进程发信号的情况。[原版 LTP 入口](https://github.com/oscomp/testsuits-for-oskernel/blob/8b58dd16d26d30f7c74d48d5832d870d3051b703/scripts/ltp/ltp_testcode.sh) · [超时复现](docs/spec/official-test-status.md#2026-11-27-线上回执与-ltp-卡点复现)

WHU-OS 的 `make all` 用 `ltp-cases.json` 生成头文件 `ltp_runtest.h`，编译自己的 `linux_ltp`，再和 `contest` 一起装进生成的辅助盘。QEMU 启动后，`init` 启动 `contest`，后者执行 `linux_ltp`。串口上的 `/musl/ltp_testcode.sh` 和 `/glibc/ltp_testcode.sh` 是组的日志标签。实际执行的启动器会读取官方盘的 `runtest/syscalls`，核对命令名和参数，再按盘上顺序启动已选中的用例。[构建规则](Makefile#L243) · [提交入口](user/contest.c#L210) · [启动器](user/linux_ltp.c#L90)

11 月 27 日的 `d1f51ef` 改用 29 条审核命令，并设置单项时限。11 月 28 日试提交前推送的 `cdb1295` 加入 `getpid01`、`getppid01` 和 `wait01`，清单增加到 32 条。比赛 Docker 中的正式入口复测，四组均记录了 32 个退出状态和 0 次 LTP 超时。每组 103 分由上表四项贡献。线上回执原文只有组分数，逐项归属来自本地正式入口的串口重放。[正式提交契约](docs/spec/platform-submission.md#ltp) · [32 条命令清单](scripts/boot/ltp-cases.json)

## 为什么本地还有 937 分

`docker-run-plus.sh` 的 `ltp-full` 模式可以用 `LTP_CASE_FILTER` 从盘内二进制中选一批诊断例。本轮选了 97 项。四组各有 87 项完成并参与公开评分器重放，各有 10 项超时。超时集中在准备测试块设备时，串口停在 `fallocate` 不可用之后。现有日志可以定位到这个准备阶段。[本地筛选代码](scripts/boot/run-plus.py#L214) · [97 项回归记录](docs/spec/official-test-status.md#ltp-新框架初始化回归)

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

现在 `score_ltp_runs()` 会给诊断串口补上评分器识别的逐项边界，并生成 `ltp-reference-scores.json`。LTP 专项模式还把该结果写入 `scores.json` 的 `ltp` 字段。另一个问题出现在 `all` 模式。有正式串口时，`plus_scores.py` 仍会因诊断目录 `ltp/<libc>` 存在而跳过正式 LTP 计分。用同一份完整正式串口复现了这条路径。[诊断计分代码](scripts/boot/run-plus.py#L312) · [正式结果被跳过的条件](scripts/boot/plus_scores.py#L48)

本地提交参考分应只读取正式入口的串口。要做到这一点，需要移除诊断模式对评分器的调用、分数文件和终端分数输出，修正 `all` 模式的跳过逻辑。正式计分前，用同一版提交清单和官方盘核对每条命令、执行顺序、退出状态与组结束标记。诊断模式仍可保留原始输出、退出码和超时记录。这些计分改动尚未落地。[现有提交串口校验](scripts/boot/submission.py#L334)

## 平台显示的总分少了 338.1351 分

| 项目 | 11 月 27 日 | 11 月 28 日 | 增量 |
| --- | ---: | ---: | ---: |
| LTP 四组合计 | 0 | 412 | 412 |
| 各套件明细相加 | 1331.0402 | 1743.5170 | 412.4768 |
| 平台显示的总分 | 1331.0402 | 1405.3819 | 74.3417 |

两次回执之间，`libcbench` 和 Netperf 共增加约 0.4768 分，其余非 LTP 套件分数相同。新回执的四列小计相加也得到 1743.5170。显示总分与明细之间的差额是 338.1351 分。目前缺少此次提交的后台总分计算记录，无法区分额外折算与汇总或显示异常。

## 为什么每组可以累积到六千多分

一个程序就能报告多条检查结果，几千分可以由大量用例的通过数累积而来。我们当前每组调度 32 项，其中只有 4 项产生正分。榜首每组六千多分，最合理的解释是其正式入口覆盖更多用例，内核也能让更多用例完成断言。我们没有拿到榜首的逐项串口和命令清单，具体覆盖量仍待核实。[比赛排行榜](https://course.educg.net/sv2/indexexp/contest/contest_rank.jsp?contestCID=0&contestID=z0ZUSt-KKQQ&my=true)

## 复算所用的本机记录

- 旧版与新版正式入口分别见 `logs/run/submission-docker-exWNf6VJ/` 和 `logs/run/submission-docker-gSACs9KG/`。各架构目录保存了 `ltp-musl.log`、`ltp-glibc.log` 以及同名 JSON 报告。
- 97 项诊断的选择保存在 `logs/run/ltp-compat-selection-4QRBQU8m/cases.txt`，串口和逐项分数在 `logs/run/docker-plus-DVbxOiDC/`。正式入口复测和诊断回归均使用 QEMU 9.2.1。
- 公开评分器固定在 `d1bb3a3c4b27274e196a2648518525c1a304e339`，本机副本在 `logs/run/ltp-public-judge-453eC9FN/`。两次完整线上回执保存在本机 `ONLINE-SCORES.local.md`。
