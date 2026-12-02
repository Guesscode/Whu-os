# LoongArch musl 的 cyclictest 调度兼容

初赛 `pre-20250615` 盘上的 LoongArch musl 组曾在四场都打印
`unable to get scheduler parameters`，随后在创建采样线程前退出。
本次修复接通盘内 libc 的调度函数和现有内核调度接口。在同一初赛盘的专项复测中，
四场均产生原始采样，hackbench 在收到 SIGINT 后打印计时并正常退出。

## 故障定位

1. 在同一客体直接调用 Linux 调度查询系统调用，探针能取得正常的调度策略。
   通过原盘 libc 调用 `sched_getscheduler()` 和 `sched_getparam()` 则返回
   `-1`，`errno=ENOSYS`。原 libc 的这两个导出函数在库内结束，cyclictest
   初始化阶段因此拿不到调度参数。无论是否启动 hackbench，四场都在同一处退出。
2. 第一版已构建并设置预载库，但相同 libc 探针仍得到 `ENOSYS`。对照 musl
   动态加载器发现，初始栈的辅助向量缺少 `AT_UID`、`AT_EUID`、`AT_GID` 和
   `AT_EGID` 时，加载器将进程视为处于安全模式。这条分支会忽略环境中的
   `LD_PRELOAD`。补齐辅助向量后，探针可观测到预载库的函数已进入内核，
   并能区分成功、参数错误和目标线程不存在等返回。
   [musl v1.2.5 动态加载器](https://git.musl-libc.org/cgit/musl/tree/ldso/dynlink.c?h=v1.2.5)

## 修复实现

- 参照 BoaROS 初赛启动器的预载做法，LoongArch 提交构建从源码生成 LP64D 的
  `/linux-sched.so`，装入辅助盘 p1。cyclictest 和 LTP 启动器仅在 LA musl
  子进程环境传入 `LD_PRELOAD=/linux-sched.so`。预载库通过原 libc 的
  `syscall()` 发起真实调用，由原 libc 将内核错误转换成线程局部的 `errno`。
  [BoaROS 的固定版本实现](https://gitlab.eduxiji.net/T2026104879913135/boaros/-/blob/3b7d665eb683a9421f1b77556c1b12c5760e73ff/tests/oscomp/sched_compat.c) ·
  [WHU-OS 兼容库](../../user/linux_sched.c) · [构建入口](../../Makefile)

| Linux 调用号 | 函数 |
| ---: | --- |
| 118 | `sched_setparam` |
| 119 | `sched_setscheduler` |
| 120 | `sched_getscheduler` |
| 121 | `sched_getparam` |

- 新增的 `sched_setparam` 在持锁查找目标线程后校验优先级，沿用目标线程的调度策略
  和实时优先级限额。原提交画像使用单核，沿用现有普通策略与 FIFO 语义。
  [调度入口](../../kernel/sysproc.c) · [任务级调度实现](../../kernel/proc.c)
- Linux `exec` 提供四个身份字段及 `AT_SECURE`。当前实现以固定 root 身份运行，
  实际和有效的 UID、GID 均为 0，且 exec 不产生 set-id 或 capability 身份转换，
  因此该模型下 `AT_SECURE=0`。若将来实现凭据转换，这些字段需来自实际凭据和转换结果。
  [初始栈构建](../../kernel/exec.c) · [系统调用与进程 ABI](syscall-abi.md)

## 原盘复测

本地专项使用 QEMU 9.2.1、单核和 1 GiB 内存。原 ELF、脚本、参数、libc 和
hackbench 来自同一初赛盘。公开评分器重放如下，分数按原输出顺序记录。

| LA musl 原场景 | 修复前采样行 | 修复后采样行 | 修复后本地重放分 |
| --- | ---: | ---: | ---: |
| 无压力，1 线程 | 0 | 1 | 1.670784 |
| 无压力，8 线程 | 0 | 8 | 1.326835 |
| hackbench 压力，1 线程 | 0 | 1 | 1.400000 |
| hackbench 压力，8 线程 | 0 | 8 | 1.861895 |

LA musl 启动器退出 0。hackbench 收到 SIGINT 后输出 `Time: 98.101`，原脚本及
后代自然结束。官方盘 x0 的覆盖写为 0 字节，辅助盘 p3 前后均有 30711 个空闲块
和 32757 个空闲 inode。同一轮 LA glibc 四场也有采样，其 hackbench 缺最终计时，
启动器回收后退出 1。双架构的单核、四核裸 ABI 专项合计通过 162 个调度检查。
[整机状态表](official-test-status.md#ltp-batch-337)

正式入口从新构建的提交产物启动。以下命令从仓库根目录执行，两个参数均为初赛原盘，
QEMU 版本和复用容器配置见提交契约。

```bash
WHU_SUBMISSION_JOBS=1 WHU_SUBMISSION_LMBENCH=1 \
  bash scripts/boot/docker-submission.sh \
  images/oscomp-preliminary-riscv64.img images/oscomp-preliminary-loongarch64.img
```

专项产品的源码归档 SHA-256 为
`eb168c2b8135eb041dc62f063f45d94610d6b63a3ff1486cf38267ac321bec01`。
本地收据 `logs/run/cyclic-la-musl-sched-kRKW7wSd/` 包含首版和修复后的串口、
每份原盘和程序散列、实际命令及评分器重放。修复版记录可从仓库根目录用
`python3 -B logs/run/cyclic-la-musl-sched-kRKW7wSd/verify.py auxv` 重新核对。
裸调用收据位于 `logs/run/sched-setparam-raw-oXFtjZQe/`。
[提交构建与运行契约](platform-submission.md#cyclictest-提交入口)
