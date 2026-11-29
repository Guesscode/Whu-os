# 第 23 讲　LTP 启动、文件资源与计分

线上截图里的 LTP（Linux Test Project）明细是 1546 分，计入平台总分的是 229.2741 分。明细来自测试程序自己报告的通过数，平台随后按 C 运行库（libc）分组折算。排查一次测试时，先看程序有没有开始检查，再看它报告了多少通过，最后核对平台怎样折算。

## 一条盘内命令怎样跑起来

以这条盘内 `runtest/syscalls` 记录为例。

```text
execve05 execve05 -i 5 -n 32
```

第一个 `execve05` 是日志里要用的标签。后面是原程序名和参数。`make all` 用 `ltp-cases.json` 生成选择清单，把 `linux_ltp` 装进辅助盘。网络测试结束后，`contest` 先启动 musl 组，再启动 glibc 组。启动器读官方盘的 `runtest/syscalls`，核对标签、程序和参数，再按盘上的先后次序串行执行。

正式清单每组有 169 项，其中保留了基线的 32 项。原版包装脚本会逐个启动目录里的普通文件。其中的 `cpuctl_fj_cpu-hog` 是辅助程序，单独运行时曾一直等父测试发信号。目录扫描仍可用于诊断，正式入口使用核对过的命令，并保存这一轮的清单和串口。[清单生成](../../scripts/boot/ltp_runtest.py) · [客体启动器](../../user/linux_ltp.c) · [正式入口契约](../spec/platform-submission.md#ltp)

## 看首个错误，判断测试进行到哪一步

一个新框架用例通常先建临时目录、设置权限、准备共享结果页，再起子进程。早期 `getuid01` 在查询用户 ID 之前，`fchmodat` 就返回了 `ENOSYS`。框架报 `TBROK`，意思是准备阶段遇到错误而中止。当前启动器会准备 `/dev/shm`，并把辅助盘第三分区 p3 的可写 ext4 挂到 `/tmp`。B 维护卷容量、inode、链接和同步等文件资源。A 维护系统调用入口、路径分发、映射和进程生命周期。[框架初始化记录](../spec/official-test-status.md#ltp-新框架初始化回归) · [第 21 讲的文件后端](21-libctest-futex-and-lwext4.md#从后端测试走到客体程序)

`linkat02` 要先建立 300 MiB 的测试设备映像，而 p3 全卷只有 128 MiB。当前 `fallocate` 可以判断这次申请超过卷容量。程序收到 `ENOSPC` 并以 6 退出，还没执行到硬链接断言。`gettimeofday02` 则确实需要持续检查 10 秒。给它 18 秒后，正式复测的四组各拿到 1 分。[逐项回执与超时记录](../spec/official-test-status.md#ltp-新框架初始化回归)

每个用例开始时有一条 `RUN LTP CASE`。结束时，启动器按官方格式写 `FAIL LTP CASE` 和真实退出码。这个标签也用于退出码为 0 的情况。遇到超时，启动器先记录超时，再终止本项新增的进程。确认后代关闭后才开始下一项。无法确认时，整组停止。

## 1546 明细分如何进入总分

公开判分脚本读程序原生 `Summary:` 里的 `passed`。一个程序可以检查很多次。比如 `getpid01` 自己打印 `passed 100`，就能为所在的一组贡献 100 分。诊断工具另外记录 `TPASS` 提示和零退出次数。有些旧框架会打印 `TPASS`，但没有 `Summary:`，当前公开评分脚本可能给该用例 0 分。[公开 LTP 判分脚本](https://github.com/oscomp/autotest-for-oskernel/blob/d1bb3a3c4b27274e196a2648518525c1a304e339/kernel/judge/judge_ltp-musl.py)

11 月 28 日，本地正式入口从 32 项的 412 分增至 169 项的 1604 分。随后收到的线上截图里，四列 LTP 合计 1546 分。平台的 `postwork.py` 先把同一 libc 的 LA、RV 原始分相加，然后对 glibc、musl 各算一次 `500 × log10(1 + 9 × raw / 10000)`。计算前把 `raw` 限定在 0 至 10000 分。

| 最新截图 | 明细 | 计入平台总分 |
| --- | ---: | ---: |
| LTP glibc | 347 + 391 = 738 | 110.6028 |
| LTP musl | 407 + 401 = 808 | 118.6713 |
| 其他套件 | 1331.5558 | 1331.5558 |
| 合计 | 2877.5558 | 1560.8299 |

左边四列继续显示原始分，右下角使用折算后的结果。用公开的聚合器复算，两次线上回执的总分都能对上。本地 1604 分和线上 1546 分之间，还有 58 分明细差异。要查具体落在哪些用例，需要线上逐项串口。[官方汇总规则](https://github.com/oscomp/autotest-for-oskernel/blob/d1bb3a3c4b27274e196a2648518525c1a304e339/kernel/LTP_SCORING.md) · [两次回执的核算过程](../../LTP%20%E8%B0%83%E6%9F%A5%E6%8A%A5%E5%91%8A.md#平台按-libc-折算-ltp再与其他套件相加)

## 复现时取哪份日志

定位单项，先用 `ltp-batch` 或 `ltp-full` 复现，找程序的第一条错误和真实退出码。核对提交分数，使用 `both platform` 和固定版本的官方判分脚本。把 `platform/guest.log`、构建用的 `ltp-cases.json` 和盘内的 `ltp-*-syscalls.txt` 放在一起。先核对用例和顺序，再重放明细。[命令和评分器目录](../spec/test-inventory.md#一次运行线上回执中的-11-组)
