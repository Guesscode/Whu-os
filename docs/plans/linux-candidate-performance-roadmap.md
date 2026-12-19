# WHU-OS Linux 候选性能路线图

## 2026-12-19 线上结果与开发入口

GroveS 线上 2685.356334，较 Guard 低 2.390796。后续 Ridge `9bb1d437` 仅通过本地专项，尚无整机和线上结果。先读[性能交接](performance-handoff-20261219.md)和[本轮复盘与优化计划](performance-20261219/README.md)。下文历史状态按记录日期理解。

2026-11-29 获批执行。交付目标是可发布的 WHU-OS Linux ABI 候选。在同架构 Linux 整机上测得的性能作为追赶目标，
超过固定版本的 F7LY 是发布底线。实施从 `xv6-test` 的 `102cbd1` 和本地已验的 `cow-batched.patch` 起步。
补丁 SHA-256 为 `e4190eee62eccff75fec4ea12d48b0a4e977d3f06e940563116a93c2e578797a`。
正式回归继承已验收的默认八套件和显式 lmbench 基线。
[COW 源码与三方实测](linux-fork-memory-followup.md#2026-11-29-执行记录) ·
[已验收的发布基线](../spec/official-test-status.md#github-delivery-20261128)

## 起点与验收门槛

| 当前差距 | 用于推进的证据 |
| --- | --- |
| 中等堆的 fork 后只读 | LA 4 MiB 的 WHU/F7LY 中位数为单核 1.405/1.209 ms、四核 1.449/1.424 ms。4/16 MiB fork+exec 和只读的 16 格已领先 14 格。 |
| 真实进程负载 | 四个架构/libc 组合的原 lmbench `lat_proc` 共 12 项，WHU 用时为 F7LY 的 1.12–3.17 倍。LA musl 的 shell 启动是最大差距，40.546/12.780 ms。 |
| 密集写 | 16 MiB 逐页写在四种配置均快于 F7LY，仍是 WHU 原版的 7.2–7.9 倍耗时。 |
| Linux 参照 | 已有双架构 Linux 整机兼容性证据。RV 为 4 KiB 页，LA 为 16 KiB 页，后者曾需调整展开库链接页对齐。可比较的 Linux 性能数据待建立。 |

[三方性能对照](linux-fork-memory-followup.md#三方交替冷启动) ·
[原 lmbench 对照](linux-fork-memory-followup.md#候选的原-lmbench-对照) ·
[Linux 整机语义取证](../spec/official-test-status.md#libctest-docker-contract)

1. **F7LY 发布底线。** RV/LA 各 1/4 CPU 下，4/16 MiB 的 fork+exec 与只读共 16 格，逐格要求
   WHU 的汇总中位数和 P95 均低于 F7LY，两个指标分别至少在三轮中的两轮配对领先。原 `lat_proc` 在
   四个架构/libc 组合下各三项，共 12 格。每项按独立冷启动的原计时比较中位数，至少两对领先。
   原调用每轮只输出一条计时，保留逐轮值。任何一格持平、落后或缺少有效参照，发布门槛保持待验收。
2. **Linux 性能目标。** 同一有效矩阵逐格报告 WHU/Linux 的中位数比率，并对有足够原始样本的探针报告 P95 比率。
   延迟目标为比率不高于 1.00。每阶段记录 Linux 目标完成度、上一轮差距及 F7LY 发布底线的判定。
3. **WHU 回归门槛。** 保住 16 MiB fork+exec 相对原版至少 10% 的中位数改进和已有的堆页共享收益。
   拟将 64 KiB 和逐页写的中位数及 P95 相对原版的持续回退限在 5% 以内。
   原 ELF、参数、数据隔离、错误码、回收与通过身份逐项核对。P99 保留作长尾定位。

## 0．冻结三方输入并取得 Linux 性能基线

- 固定 WHU 原版、当前 COW、F7LY 的双架构内核和探针散列。Linux 固定内核镜像、配置、页尺寸、根盘、
  ELF、解释器和辅助文件散列。复用规定 Docker 镜像与 QEMU-system 9.2.1，同宿主、同架构、
  同机型、1 GiB、同 CPU 数串行测量。每配置至少三次配对冷启动，轮换顺序，统一预热，并记录各系统的根盘布局。
- 原 `lat_proc` 使用同一原 ELF、参数、BusyBox 和 `/tmp/hello`，按原工作量核验直接父进程等待、后代闭合和盘面。
  另用诊断轮抽查内部 helper 的 exec 和退出。保留超时原记录，后续独立冷启动的补测单列。
  只有工作量、退出和资源校验具备证据的结果才进入配对。
- 优先准备 4 KiB 的 LA Linux 整机参照，先验证原 ELF、解释器和原负载。16 KiB、
  QEMU-user 和宿主 Linux 结果分别用于兼容性取证。同等性能参照缺失时，该格保留待验。
  原盘只读，各系统使用独立写盘快照，记录命令、耗时、关机与前后散列。
- 可复用历史 `logs/run/libctest-docker-contract-X5157Q8v/linux-reference.py` 的输入校验、起机和关机方法。
  重新核对它的 initramfs、LA 固件和设备参数。若 Linux 的空闲页统计需要调整探针校验，
  先冻结新的共用 ELF 并在各内核重新取样，WHU 的专项回收断言继续验收。

阶段交付为基线清单、有效配对表，以及已有样本和缺失项。采样顺序在首轮优化前固定。
[探针](../../scripts/boot/memory-fork.py) · [双架构运行约定](../spec/platform-submission.md#双架构并行验证)

## 1．归因固定开销

- 先测 LA 4 MiB 只读、64 KiB 对照和四组合原 `lat_proc`，按 fork+exit、fork+execve、fork+/bin/sh 的链路拆开。
  分别统计 task/mm 准备、普通非堆页复制、页引用及页表操作、旧 mm 回收、首派发、
  exec 栈清零、ELF 读取与装载，再检查 shell 多一层执行和文件查找的成本。
- 同一源码分别运行计数器构建和普通构建，归档中位数、P95、实际页数、I/O 请求、错误与等待。
  对照 F7LY 专用栈区按需驻留和 Linux 实测。先重现耗时占比，再选本轮首个改动。

阶段交付为按实际占比排序的瓶颈和第一个单变量候选所针对的指标。
[fork 页表路径](../../kernel/vm.c) · [exec 装载与栈](../../kernel/exec.c)

## 2．逐项修复 F7LY 差距

2026-11-29 调整实施顺序。先在 WHU 复现已核对的 F7LY 栈按需提交及文件映像装载路径，
用同轮原负载达到 F7LY 逐格底线，再继续缩小与 Linux 的差距。现有单项结果按原快照保留。

- 开发迭代固定 F7LY 的三轮实测。探针对比中位数和 P95，原 `lat_proc` 对比中位数。
  每次只启动 WHU 的受影响配置，沿用同架构原工作量、只读盘、辅助底盘、Docker 和 QEMU 9.2.1。
  发布候选定稿后再统一复验三轮配对领先次数和相对 Linux 的差距。变更参照内核、测试输入或计时环境时重取对应基线。
- 第一个候选优先处理步骤 1 证实的共同瓶颈。若固定栈成本主导，分别试验现有栈页 COW、
  独立栈区的按需提交，保留 8192 个普通 VMA、guard、100 KiB 限额、`mprotect` 和失败 exec 回滚。
  若装载、任务准备或派发占主导，优先改对应路径并以同一对照复测。
- 先逐格收口 LA 4 MiB 只读和 `fork+exit`，再复测 `fork+execve` 与 shell 的剩余差距。
  每次冻结同一源码快照，只比较一项机制，先跑受影响的原负载和别名、内核 `copyout`、futex、跨核 TLB 回归，
  再补齐受影响的双架构性能矩阵。已有大堆收益参与逐轮门控。
- 单独处理密集写。先分出每页异常、复制、分配与失效确认成本，再评审减少缺页次数的候选。
  同时测稀疏写、逐页写、低内存和分配失败，核对申请量、错误返回与页引用回收。

阶段交付为超过 F7LY 的逐格证据以及向 Linux 收敛的量化结果。仍落后的格继续保留原数据。
[映射与权限契约](../spec/linux-memory-mapping.md) · [已有写缺页及 OOM 证据](linux-fork-memory-followup.md#后续候选)

## 3．验证同一 Linux ABI 发布候选

- 冻结候选源码及双架构产物，核对最终版本的配对证据。验证 RV 128 MiB、LA 256 MiB 的 1/4 CPU 专项和原生 `usertests -q`，
  复验共享映射、文件读回与 p3 恢复、UnixBench、libcbench、选定 LTP 及阶段 3 压力场景。
  对照原结果、计量单位、退出、工作量、后代与文件清理。按已确认口径评估线上两组 musl libctest，
  glibc 数据继续作为本地兼容性和原负载对照。
- 步骤 0–2 的性能和功能门槛通过后，用同一候选分别运行默认八套件和
  `WHU_SUBMISSION_LMBENCH=1`。每架构在 4200 秒本地窗口内保留原组顺序与自然关机，
  核对 1436 个既有身份、1544 条参考评分断言、25 项宿主检查、p3 恢复和盘散列。
  核对同版本的公开评分重放、产物和实际试测回执，再按授权提交。

A 维护页表、任务与装载，B 负责参照客体、原负载与盘面核验。工作可并行准备，性能样本串行采集。
每过一阶段将快照、命令、产物、通过项和仍落后的格写回本计划及测试状态表。
[提交契约](../spec/platform-submission.md) · [官方测试状态](../spec/official-test-status.md)

## 2026-11-29 实施记录

实施开始时，主工作区及 GitHub `xv6-test` 均为 `102cbd1d37cd20ed2d2508025120ddb96f0ab308`。
当时的内核差分逐字节匹配先前已验的 `cow-batched.patch`。
复用 `zhouzhouyi/os-contest:20260510` 的验证容器，镜像 ID 为
`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`。
实施证据在 `logs/run/linux-candidate-20261129/`，`frozen-artifacts.json` 固定 WHU 原版、COW 与 F7LY
的双架构内核、同架构探针与官方源盘散列。构建和客体运行按同一验证锁串行安排。

### 冻结参照与探针校验

| 输入 | 冻结及验证记录 |
| --- | --- |
| WHU 原版、堆页 COW、F7LY | `frozen-artifacts.json`。源码归档 `base.tar` 的 SHA-256 为 `5cc3b0425c66311d43780cab47852e18cd0c624ea77efff6427ad0426509d915`。 |
| RV Linux | Debian `6.12.117-1`，4 KiB。归档原探针各完成 120/216 和 24/216 个样本后，分别在全局空闲页与启动值相等的断言处退出 1。PID 1 确认已回收后代，串口已记录两次实际关机。部分计时作废。 |
| LA Linux | Linux `7.0.13` 单核、四核整机均启动并报告 4 KiB，musl、glibc BusyBox 均退出 0，两轮自然关机。原探针漏报 Linux LA syscall 会破坏的临时寄存器，`brk` 校验处提前退出，两轮均无计时。EFI SHA-256 为 `84a68ca9eaa6eaac0a66a1c29b8108b7f15ba667bbd75c0e8a498aa846919853`。 |
| 同架构共用 ELF | 保留原堆初始化、子进程动作、等待与写入隔离。全局空闲页按批记录，WHU 和 F7LY 仍逐批校验相等。Linux 单独核对资源闭合与完整输出。RV SHA-256 为 `e362462e09abda8eefe8cb49626e0fad982ed848311b508995db3b3426141cb1`，LA 补齐 syscall clobber 后为 `8c2f311076de5861d21f4db10609ae722f639bee71d52dbbaeb0fc998fdbde9b`。 |

原探针的 RV 与 LA 首轮记录分别在 `rv-reference/archived-elf-first/` 和 `la-reference/archived-elf/`。
LA 同目录的反汇编与 Linux syscall 入口保留寄存器问题的证据。共用探针源码、构建记录与
各输入散列在 `rv-reference/common-probe-v3/`。RV 修订前后 ELF 字节一致。后续按每架构 1/4 CPU 各三轮启动四个内核，
同一轮共享 ELF 字节和工作量，依次轮换起机顺序。Linux 固定禁用透明大页，各系统使用独立写盘
快照或 initramfs。命令和盘面差异写入逐轮收据。原 `lat_proc` 的独立配对与辅助资源在 `lat-proc/`。

修订 ELF 在 LA Linux 单核和四核分别完成 216 个样本。两次实际退出均为 0，
PID 1 确认后代闭合，QEMU 自然关机，原盘和输入散列一致。这两轮属于兼容性检查，
原工作量的计时比较使用另起的四方配对。`rv-reference/la-probe-smoke/` 保留两份 QEMU 命令和逐样本记录。

双架构四方配对完成 48 次冷启动和 10368 条完整记录。所有客体自然关机且冻结输入前后散列一致。
原堆页 COW 在 16 个优先格中有 11 格达到 F7LY 的中位数、P95 和逐轮领先门槛。
双架构八个 fork+exec 格均通过。LA 四个只读格和 RV 单核 4 MiB 只读格未过门槛。
RV 该格的中位数领先 3/3，但 P95 仅领先 1/3。RV 八个优先格的中位数是 Linux 的 1.522–3.678 倍。
RV 逐格数据及排除的首个解析器失败轮分别在 `rv-reference/rv-paired-retry/` 和 `rv-reference/rv-paired/`。

以下为只读负载的汇总中位数和 P95，单位为毫秒。每轮样本和判定在 `rv-reference/la-paired/summary.json`。

| LA 配置 | 堆页 COW | F7LY | 4 KiB Linux | COW 对 F7LY 中位数／P95 领先轮数 |
| --- | ---: | ---: | ---: | ---: |
| 1 CPU，4 MiB | 1.603 / 2.200 | 1.420 / 2.050 | 1.031 / 1.444 | 0/3、0/3 |
| 4 CPU，4 MiB | 1.559 / 1.938 | 1.209 / 1.623 | 1.260 / 1.849 | 0/3、0/3 |
| 1 CPU，16 MiB | 3.585 / 4.402 | 3.509 / 5.021 | 3.454 / 4.061 | 1/3、1/3 |
| 4 CPU，16 MiB | 3.339 / 3.741 | 3.393 / 4.080 | 3.763 / 5.166 | 1/3、3/3 |

LA 4 CPU 16 MiB 只读的中位数和 P95 已低于 Linux，其余七个优先格的中位数为 Linux
的 1.038–2.630 倍。16 MiB 逐页写的原堆页 COW 仍比 WHU 原版慢 7.8 倍左右，
保留在密集写阶段单独处理。

RV 首个普通 `lat_proc` 客体以堆页 COW 运行，274.671 秒自然关机，六项均有原计时、实际等待和
后代闭合，p3 离线检查通过。F7LY 同轮六项已完成，离线发现参考内核启动路径创建的
`/dev`、`/dev/misc`、`/dev/shm`、`/usr`、`/usr/lib` 尚未列入输入盘基线。
从已保留的失败轮核对到实际工作目录回收。后续在私有派生盘预建这五个启动目录，重新冻结输入并整对补测。

修订盘的 RV 首轮执行顺序为 WHU、F7LY、Linux，三台均自然关机。六项原程序的直接父进程等待、
后代闭合和资源检查均通过，F7LY 工作盘的空闲块与 inode 数前后一致。下表为首轮原计时（毫秒）。
Linux 使用 4 KiB 的独立 initramfs，三方保留实际盘面布局。其余冷启动完成后再按三轮判定门槛。

| RV 原负载 | WHU 堆页 COW | F7LY | Linux |
| --- | ---: | ---: | ---: |
| musl fork+exit | 4.146 | 3.474 | 0.797 |
| musl fork+execve | 9.787 | 6.793 | 1.376 |
| musl shell | 31.795 | 13.771 | 2.471 |
| glibc fork+exit | 5.383 | 3.929 | 0.980 |
| glibc fork+execve | 10.005 | 7.082 | 1.469 |
| glibc shell | 40.841 | 17.000 | 3.058 |

原首轮命令和逐子进程结果在 `lat-proc/runs/riscv-qemu/round-1/`。
恢复后的 LA 首轮也按原顺序完成三方自然关机，均核对六项实际等待、后代和资源闭合。
LA musl shell 的 WHU、F7LY、Linux 分别为 33.049、13.975、2.594 ms，
glibc shell 分别为 47.777、15.451、3.452 ms。六项原值、Linux 4 KiB 页证据与盘面收据在
`lat-proc/runs/loongarch-qemu/round-1/`，两架构首轮统一汇总在 `lat-proc/paired-results.json`。
LA 第二轮按 F7LY、Linux、WHU 的顺序有效完成。musl shell 的 WHU、F7LY、Linux 分别为
30.609、12.774、2.808 ms，glibc shell 分别为 43.819、15.433、3.454 ms。
该轮六项原输出及资源收据在 `lat-proc/runs/loongarch-qemu/round-2/`。
RV 第二轮也按该顺序完成，musl shell 分别为 27.594、13.718、2.370 ms，
glibc shell 分别为 37.214、16.881、2.761 ms。
旧堆页 COW 在双架构 12 格均已观测两轮慢于 F7LY。各系统的三轮中位数继续取证。
RV 三轮已齐，共九次冷启动自然关机，六格均未达到 F7LY 底线。
musl 的 fork、exec、shell 三方中位数分别为 3.801/3.474/0.721、
9.045/7.860/1.235、28.566/13.771/2.370 ms（WHU/F7LY/Linux）。
glibc 分别为 5.136/3.955/0.905、9.801/7.288/1.348、39.536/17.000/2.950 ms。
LA 第三轮按 Linux、WHU、F7LY 顺序自然关机，耗时分别为 266.788、275.177、265.344 秒。
双架构原负载三方比较共 18 次冷启动，所有轮次均通过实际等待、后代闭合和盘面核验。
旧堆页 COW 在 12 格均低于发布底线，只有 RV musl fork+exit 在一轮中快于 F7LY。
LA 三轮中位数如下，单位为毫秒。原值、退出与输入在 `lat-proc/paired-results.json` 和
`lat-proc/runs/loongarch-qemu/round-3/`。

| LA 原负载 | WHU 堆页 COW | F7LY | Linux |
| --- | ---: | ---: | ---: |
| musl fork+exit | 3.603 | 2.529 | 0.602 |
| musl fork+execve | 8.008 | 5.107 | 1.009 |
| musl shell | 33.049 | 13.975 | 2.808 |
| glibc fork+exit | 7.701 | 3.469 | 0.950 |
| glibc fork+execve | 8.577 | 4.819 | 1.029 |
| glibc shell | 47.777 | 15.451 | 3.454 |

双架构 Linux musl 的内部退出诊断另行通过。RV/LA 的原 `exec` 分别核对 5500／7984 次 `/tmp/hello`，
原 `shell` 分别核对 2690／2493 次 `/bin/sh -c /tmp/hello` 及各自对应的同数 helper。
所有实际子进程退出均为 0，父进程等待和后代闭合通过，两台在 95.282／101.447 秒自然关机。
原计时对照独立于诊断，串口及输入在 `lat-proc/diagnostic-runs/`。

### 固定开销初测与栈页候选

在堆页 COW 上叠加私有 `diagnostic.patch`，双架构 1/4 CPU 各一次冷启动，共 864 个完整样本。
所有客体自然关机，两类底盘散列一致。LA 4 MiB 只读每次复制 130 张非堆页、共享 1024 张堆页。
单核和四核的 `uvmcopy` 中位数为 0.486 和 0.539 ms，其中拷贝本身为 0.217 和 0.254 ms，
堆页 COW 批处理为 0.044 和 0.051 ms。小 ELF exec 仍一次分配 129 张栈和 guard 页，
单核栈分配与映射分别为 RV 约 0.275 ms、LA 约 0.157 ms。16 MiB 逐页写触发 4096 次分裂，
四种配置内的分裂分配、复制和 TLB 确认中位数分别为 4.1–8.9、5.1–6.2 和 14.1–17.9 ms。
计数器影响运行时间，绝对延迟继续用普通构建配对。采样范围、命令和 PID 对应表见
`diagnostic/` 与 `profile-summary.py`。

RV、LA 单核的原 `lat_proc -P 1 fork/exec/shell` 分段轮各完成六项，直接父进程等待、后代、
p3 空闲块和 inode 数及关机均通过。按 PID 核对 RV 6287、LA 8580 个后代的派发、退出和释放。
原源码的 `do_fork` 用 `exit(1)` 完成每次子进程负载。RV 两组 shell 的真实 BusyBox 和
`hello` 各执行 334 和 276 次，同一 PID 装载两个映像。LA 两组各为 285 和 255 次，
由不同 PID 执行两层映像。两架构均核对真实子进程退出。

| 单核原负载 | fork+exit 热路径复制页数及内核复制路径中位数 | shell 装载 BusyBox 的中位数 | shell 装载 `hello` 的中位数 |
| --- | --- | --- | --- |
| RV musl | 317 页，2.250 ms | 12.176 ms，其中读调用 4.286 ms | 6.707 ms，其中读调用 3.594 ms |
| RV glibc | 420 页，2.616 ms | 14.808 ms，其中读调用 5.143 ms | 6.604 ms，其中读调用 3.567 ms |
| LA musl | 335 页，1.949 ms | 9.333 ms，其中读调用 5.031 ms | 4.694 ms，其中读调用 2.642 ms |
| LA glibc | 611 页，2.891 ms | 11.791 ms，其中读调用 7.180 ms | 4.115 ms，其中读调用 2.201 ms |

LA 两组 shell 的 BusyBox 装载分别读取约 2.06 MB 和 3.30 MB，栈分配与映射均约 0.24 ms，
其中清零约 0.09 和 0.12 ms。大部分复制页来自进程映像。该轮支持优先收口固定 fork 复制，
并分别排查普通 ELF 页和读路径对原负载的剩余影响。串口、命令与汇总在
`lat-diag-input/<profile>/diagnostic-1cpu/`，`summarize-lat-diag.py` 按原用例与 PID 对齐数据。

首个私有候选 `stack-cow.patch` 在单持有者 Linux mm 的私有 fork 中共享原有可写栈页。
地址由 exec 成功时记录的栈页下界与 brk 区间决定，guard 留在共享范围外。
候选沿用现有写缺页、内核回填、权限更新、失败恢复和 TLB 同步路径。
该候选的独立栈专项覆盖无堆 fork、两进程写入隔离、共享 mm、跨页回填、`PROT_NONE`、
guard 和 exec 失败回滚。该补丁 SHA-256 为
`f3c49357dd90143fa02806efa8c51daf8ddaed107f64fceaaafd6dab9f747403`。
`bash logs/run/linux-candidate-20261129/run-stack-native.sh` 使用私有辅助盘快照，
RV 128 MiB 和 LA 256 MiB 的单核与四核共 12 次启动、34 条专项命令通过，包含 8192 个普通 VMA、
100 KiB 栈限制、内存耗尽和线程复验。原生 smoke 由宿主结束进程，普通配对另验自然关机与底盘散列。
产物、实际 QEMU 命令及串口在 `stack-native/`，输入清单在 `stack-cow-inputs.sha256`。

双架构普通构建以同架构同一修订探针和同一辅助底盘交替比较堆页 COW 与栈加堆页 COW。
24 次冷启动取得 5184 条样本，关机、逐批页回收和输入散列均通过。
4/16 MiB 的 16 个 fork+exec 和只读优先格，比堆页 COW 的汇总中位数和 P95 均下降。
八个只读格均减少 127 个观测附加页。中位数与 P95 如下，单位为毫秒。

| 只读格 | 堆页 COW | 栈加堆页 COW | 中位数／P95 领先轮数 |
| --- | ---: | ---: | ---: |
| RV 1 CPU，4 MiB | 2.248 / 2.933 | 1.601 / 2.014 | 3/3、3/3 |
| RV 4 CPU，4 MiB | 2.343 / 2.951 | 1.714 / 2.340 | 3/3、3/3 |
| RV 1 CPU，16 MiB | 3.081 / 3.940 | 2.531 / 3.181 | 3/3、3/3 |
| RV 4 CPU，16 MiB | 3.240 / 4.049 | 2.689 / 3.291 | 3/3、3/3 |
| LA 1 CPU，4 MiB | 1.720 / 2.205 | 1.471 / 1.763 | 3/3、3/3 |
| LA 4 CPU，4 MiB | 1.723 / 2.081 | 1.353 / 1.663 | 3/3、2/3 |
| LA 1 CPU，16 MiB | 3.513 / 3.934 | 3.216 / 3.564 | 3/3、3/3 |
| LA 4 CPU，16 MiB | 3.616 / 4.319 | 3.317 / 3.895 | 3/3、3/3 |

这批比较绑定两个 WHU 内核。后续候选仍须与 F7LY、Linux 完成同轮配对。
LA 单核 64 KiB exec 的 P95 从 2.779 上升到 2.957 ms，RV 单核 16 MiB 逐页写的
P95 从 167.998 上升到 177.491 ms。两个对照均需与最终候选及 WHU 原版复验。
实际命令为 `bash logs/run/linux-candidate-20261129/run-stack-micro.sh <profile>`，
逐轮命令和汇总在 `stack-micro/<profile>/`。
下一个单变量私有候选扩展至标准 Linux ELF 的常驻私有 LOAD 页。独立验证只读、执行与
`PROT_NONE` 叶共享后再加写权限、写缺页、内核回填、退出和失败回滚。

LA 4 MiB 只读的分段记录显示，栈候选从子进程进入到开始读页的区间中位数为
0.123/0.112 ms（1/4 CPU），F7LY 基线两组均约 0.024 ms。该区间覆盖真实 `sysinfo`
调用和取时。WHU 的 `sysinfo` 对每次调用获取 128 个任务槽的锁计算进程数量，
可进一步用生命周期计数复验这一耗时，保留已发布任务、僵尸与失败构造的统计语义。
两批数据只用于定位，分段明细在 `la-4m-read-phases.json`。

LA 原 `lat_proc` 的首个栈页 COW 对照使用同一辅助底盘和原 ELF。两个客体分别在
274.401 和 271.341 秒自然关机，六项的直接父进程等待、后代闭合及 p3 回收均通过。
两内核的原计时如下，单位为毫秒。该对照只有一轮，三轮发布判定仍待采集。

| LA 原负载 | 堆页 COW | 栈加堆页 COW |
| --- | ---: | ---: |
| musl fork+exit | 4.319 | 4.083 |
| musl fork+execve | 9.192 | 8.507 |
| musl shell | 52.645 | 47.727 |
| glibc fork+exit | 8.380 | 8.375 |
| glibc fork+execve | 9.527 | 9.399 |
| glibc shell | 64.129 | 61.516 |

命令为 `bash logs/run/linux-candidate-20261129/run-stack-lat-pilot.sh loongarch-qemu`，
逐进程证据在 `stack-lat-pilot/loongarch-qemu/round-1/`。

常驻 ELF 页共享候选 `elf-fork-review/elf-fork-cow.patch` 在 RV 128 MiB、LA 256 MiB 单核及四核
通过 20 次原生启动、42 条专项命令。只读和 `PROT_NONE` ELF 专项的观测附加页，RV 均从 86
降到 14，LA 均从 89 降到 16。均核对真写缺页、`copyout`、页保护、空洞、可执行页及 exec 回收。
Docker Desktop 停止后恢复原容器，按既有源码、镜像与 QEMU 9.2.1 继续。已完成的
LA 结果从容器原位置归档。双架构专项命令、结果和产物散列在 `elf-fork-review/native/`，
两个普通 LA 构建以栈页共享、栈加 ELF 页共享的顺序各启动一次。分别在 268.265
和 256.433 秒自然关机，六项的实际等待、后代闭合、p3 回收和盘散列均通过。
命令为 `bash logs/run/linux-candidate-20261129/elf-fork-review/run-elf-lat-pilot.sh loongarch-qemu`，
收据在 `elf-fork-review/lat-pilot/loongarch-qemu/round-1/`。单轮原计时如下，单位为毫秒。

| LA 原负载 | 栈页共享 | 栈加 ELF 页共享 |
| --- | ---: | ---: |
| musl fork+exit | 3.656 | 1.574 |
| musl fork+execve | 8.072 | 5.782 |
| musl shell | 42.040 | 28.867 |
| glibc fork+exit | 6.609 | 1.411 |
| glibc fork+execve | 7.855 | 5.198 |
| glibc shell | 44.218 | 48.309 |

逆序复测固定同一对内核。两台均自然关机并通过 p3 和实际等待检查。musl 的
fork、exec、shell 耗时分别由 2.795、6.590、28.717 ms 变为 1.475、5.148、32.141 ms，
glibc 分别由 5.889、7.164、35.877 ms 变为 1.268、4.660、38.122 ms。
glibc shell 连续两轮上升（9.3%、6.3%），musl shell 两轮方向不同。
逆序收据在 `elf-fork-review/lat-pilot/loongarch-qemu/round-2/`。
RV 首对依同样资源校验自然关机。musl 的 fork、exec、shell 从 3.173、8.430、27.289 ms
变为 1.552、7.016、26.169 ms，glibc 从 3.841、8.687、34.903 ms
变为 1.518、7.093、35.463 ms。收据在 `elf-fork-review/lat-pilot/riscv-qemu/round-1/`。
单独测量只共享普通 ELF 只读页时的 shell 变化，检验可写页分裂对原负载的影响。
仅共享只读页的候选通过 LA 单核、四核 19 条专项命令，只读和 `PROT_NONE` 用例均为
19 个观测附加页。和全 ELF 页共享相比，普通 LA shell 两轮均变慢。musl 由 32.346／39.957 升至
39.235／42.562 ms，glibc 由 42.265／50.153 升至 52.193／55.127 ms，两臂的后代和 p3 回收均通过。
当前组合保留普通 ELF 私有页共享，专项和普通收据在 `elf-fork-review/readonly-only/`。
六项的 F7LY 与 Linux 发布判定继续按同轮配对。

LA 原 shell 的设备计数轮用原 BusyBox、`hello` 和 `lat_proc -P 1 shell`，89.918 秒自然关机，
双组后代及 p3 回收通过。musl、glibc 分别核对 342、274 对真实映像装载。BusyBox 读阶段每次
中位数命中 511、814 个只读缓存块，实际设备读取中位数均为 0。glibc 峰值为 800 次，
保留冷、热输入差异。两组的 `hello` 读阶段每个映像提交八次 p3 读，各读八个扇区，
通知到完成中断的累计中位数为 1.136、1.140 ms。原串口和分阶段统计在
`exec-read-review/shell-device-diag/`。

只读文件路径使用现有字宽复制和清零函数替换成功读取后的逐字节循环。候选保留 scratch 暂存，
保持短读、空洞与设备错误的边界，按单变量验证。补丁和命令在 `exec-read-review/ro-copy/`。
宿主稀疏文件内容及目录枚举通过。LA 原 shell 两个构建均自然关机并通过 p3 回收，候选的
musl/glibc 计时为 44.238／50.510 ms，基线为 31.217／40.436 ms。该轮两个客体在不同锁批次启动，
辅助底盘独立构建。该证据保留，字宽复制单项暂不纳入性能候选，最终验证使用同一辅助底盘交替采样。

p3 定位读候选用已打开 inode 的实际尺寸替代首字节读取。基线与候选均通过
`scripts/test-lwext4-host-image.sh`、同句柄位置保存、并发截断和增长、零读、短读和
`e2fsck -fn`。在实际文件扇区 10312/10320 注错时，请求扇区仍返回 `EIO`，
跨块失败仍保留成功的八字节前缀。非请求的首扇区故障时，基线第二扇区读取失败，
候选读取正确。两组输出在 `exec-read-review/host-test/`，客体设备计数另取证。

LA 设备计数复测的两个构建及盘清理均通过。每个 `hello` 实际进程的四次定位读仍共读
472 字节，设备请求由八次减为四次，`execopen` 保持两次。基线 2567 个、候选 1499 个
真实 helper 均退出 0。定位读中位数从 musl 2.361 ms、glibc 2.367 ms 降至
1.204、1.194 ms。glibc 该轮校准的 helper 数相差较大，普通构建需单独对照其原计时。
配对输入、串口及逐映像统计在 `exec-read-review/device-diag/`。

LA 的首组普通定位读配对使用同一 `aux.img`、嵌入用户 ELF 和 `lat_proc -P 1 exec`。
musl 从 6.547 降至 5.279 ms，glibc 从 6.145 降至 4.708 ms，分别下降 19.4% 和 23.4%。
两个客体分别在 96.148 和 96.084 秒自然关机，等待状态、后代闭合、p3 回收和输入散列均通过。
`bash logs/run/linux-candidate-20261129/exec-read-review/ordinary-exec/run.sh 1`
使用 `PERF_DIAG=0`。同产物逆序复测的 musl 从 6.210 降至 5.067 ms，glibc 从 5.655 降至 4.312 ms，
下降 18.4% 和 23.8%。四次启动均自然关机、真退出和 p3 回收通过。实际输入和两轮结果在
`exec-read-review/ordinary-exec/summary.json`。

独立的 p3 首扇区复用候选保持四次定位读和 472 字节输出，LA 诊断每个 helper 的实际数据请求
由四次降为一次，打开阶段仍两次。双架构私有故障树保持真实设备 EIO，分别核对 ELF 首扇区和
后续 LOAD 读错、旧映像、执行 pin 释放、两层脚本和动态解释器。故障树两臂共用纯 inode stat，
将数据故障留给 ELF 读取。四个客体自然关机、盘面恢复，收据在 `exec-read-review/p3-exec-prefix/`。
当前 F7LY 对照组合采用已完成普通配对的定位读，首扇区复用的普通计时尚待取证。

`sysinfo` 的公开任务槽计数候选在 LA 单核、四核通过原生审计。原选装测试遇到
`/proc/sys` 被当作 PID 的既有解析问题，私有测试加上目录类型、唯一性和 inode 检查。
修订后，基线与候选每配置均核对 27 条记录，包括构造中排除、回滚恢复、僵尸保留和回收。
两份四核日志均覆盖 CPU 0–3。中断、失败首轮与通过证据在 `sysinfo-review/native/`。
RV 基线和候选也都通过单核、四核审计，每轮 27 条，两个四核客体均覆盖 CPU 0–3。

LA 普通构建的计数对照完成 12 次冷启动、2592 条有效样本。逐批页数恢复，输入散列一致。
4 MiB 只读负载从子进程进入到开读的中位数由 0.128／0.133 ms 降至 0.088／0.093 ms（1／4 CPU）。
总延迟中位数在单核由 1.611 升至 1.672 ms，四核由 1.752 降至 1.655 ms；P95 分别由 2.152、2.237
升至 2.219、2.252 ms。八个优先格仅四核 4 MiB exec 同时满足汇总中位数、P95 下降和至少两轮领先，
本次组合候选先保留原统计路径。逐格样本和命令在 `sysinfo-review/timing-ggpysIwV/`。

密集写单独比较仅在用户 CPU 掩码为零时省去本地 TLB 失效的候选。
在 ELF 页共享基线上，LA 256 MiB 单核、四核 8 次原生启动的 19 条专项命令通过，
涉及页保护、真实写缺页、`copyout`、OOM、VM 与线程。源码依据和回归收据在
`cow-tlb-review/`，普通构建使用既有共用探针做交替对照。
RV 128 MiB 同样的 8 次启动和 19 条专项命令均通过，一核和四核分别使用独立原生盘快照。
实际运行命令为 `bash logs/run/linux-candidate-20261129/cow-tlb-review/run.sh riscv-qemu`，
RV 专项的日志及散列在 `cow-tlb-review/native/riscv-qemu/`，普通配对单独记录。
LA 普通对照 12 次冷启动均有效，16 MiB 逐页写的中位数／P95（ms）由单核
97.106／108.913 降至 90.861／97.490，四核由 98.002／109.737 降至 91.429／97.699。
两指标均逐轮领先。64 KiB exec 的 P95 单核由 1.401 上升至 1.848 ms，
四核由 2.016 上升至 2.158 ms。候选的同源原版回归和非零目标确认仍需核对。
配对结果见 `cow-tlb-review/micro/loongarch-qemu/`。
LA 四核的独立计数版在 `linux_cowtest` 通过后记录了 71 次零用户目标、1 次远端目标。
远端掩码为 `0x1`，计数在返回同步失效调用后更新。RV 四核专项通过，记录了 72 次零用户目标，
尚缺实际非零目标证据。对应日志在 `cow-tlb-review/witness/`。
RV 普通对照 12 次冷启动均有效。16 MiB 逐页写的中位数／P95 从 158.881／177.010 降至
134.300／150.675 ms（单核），从 166.146／193.609 降至 137.384／150.596 ms（四核），
两指标各三轮领先。RV 四核 64 KiB exec 的中位数和 P95 上升。
完整结果在 `cow-tlb-review/micro/riscv-qemu/`。
连续写批量分裂补丁已重基到这份私有源码，只有真实堆写缺页可触发邻页准备。
LA 256 MiB 单核和四核的 19 条原生专项通过。随后以 1 GiB 和同一共用探针、辅助底盘对照，
12 次冷启动共 2592 个有效样本，均自然关机并通过逐批回收及散列检查。16 MiB 逐页写的
中位数／P95 在单核由 102.975／130.862 降至 26.798／30.214 ms，四核由 100.314／114.605
降至 27.447／34.399 ms。中位数和 P95 均三轮领先，两臂观测峰值均为 4120 页。参考原版的
中位数分别是 14.096 和 13.731 ms，仍需同轮确认回归门槛。命令与收据在
`dense-cow-review/run-layered.sh`、`dense-cow-review/micro/loongarch-qemu/`。
`dense-cow-review/run-sparse.sh loongarch-qemu` 的每 16 页写一页对照完成 12 次有效冷启动。
16 MiB 两臂的观测峰值同为 280 页，候选中位数／P95 分别为 9.689／10.950 ms（单核）、
9.633／11.791 ms（四核），两指标各至少两轮领先。单核 64 KiB 的 P95 从 0.916 升至
1.058 ms。逐轮页回收、串口和耗时见 `dense-cow-review/sparse/loongarch-qemu/`。
`dense-cow-review/batch-size/run.sh loongarch-qemu` 隔离验证批次上限从 8 到 32 页，先跑原生保护、
OOM、线程和 VM 的 19 条 LA 专项均通过。同一 ELF 的 12 次冷启动全部有效。
16 MiB 逐页写的中位数／P95 由 25.909／34.566 降至 14.266／17.011 ms（单核），
由 26.002／34.131 降至 14.195／15.998 ms（四核），两指标各三轮领先，峰值仍为 4120 页。
32 页候选待稀疏写、RV 和同轮原版长尾验证，先保留独立收据。

F7LY 的 `proc_manager.cc` 在 `execve` 中将 ELF LOAD 注册给缺页处理。当前 WHU 在主程序和解释器提交前
同步装载完整 LOAD。基于 LA shell 的设备计数，增加独立对照 `exec-ro-map/readonly-file-pages.patch`。
它将标准 Linux ELF 的完整、对齐、不可写文件页直接映射到已有只读设备缓存页，保留部分页、稀疏页的原字节内容。
驱逐已有映射的缓存项时释放缓存引用，映射由独立引用持有。`mprotect` 加写时沿用普通 ELF 页的写时复制，
旧映像提交顺序和读错回滚仍待客体验证。补丁基于已通过原生验证的栈、ELF 页 COW，并在两臂保留字宽复制补丁。
`bash logs/run/linux-candidate-20261129/exec-ro-map/run.sh 1` 的 LA 首配对使用同一辅助盘和原 shell 调用。
musl/glibc 由 37.913／52.323 ms 降至 14.340／14.615 ms，两个客体在 91.185 和 86.364 秒自然关机。
原退出、后代闭合、p3 回收及官方盘和辅助底盘散列通过。逐项证据在 `exec-ro-map/round-1/`，
同产物逆序的 musl/glibc 由 40.992／46.525 ms 降至 13.920／13.982 ms。四个客体均通过资源检查并自然关机。
双架构各单核和四核的原样整机及四核见证共十次有效启动。分开 exec 的观测页增量由 138 降至 130。
四核见证逐页确认六个物理页在仍有至少两处映射时被实际换出，进程读回及新 exec 均保持原字节。
普通双架构验证还覆盖 `PROT_NONE`、真写与 `copyout` 隔离、32 次后段失败和回收。输出在
`exec-ro-map/test-receipts/paired-results.json`。首轮未进入测例，私有 launcher 缺少原生 ELF ABI 标记，
见证构建另有打印参数类型错误。测试修复与原失败收据分别保存在 `exec-ro-map/` 和 `exec-ro-map/test-first-fixture/`。

### F7LY 初始栈按需驻留

重新核对两架构 F7LY ELF 散列与冻结清单一致。其调试行表对应 `proc_manager.cc` 中 LOAD
登记和预建页表层级的实现，两个 ELF 均有匿名、文件缺页的实现符号。对应本地源码文件与
`logs/run/fork-cow-20261129/f7ly/source.tar` 相同，当时独立重建因让出共享锁而中止，
三方性能实测绑定到冻结 ELF。

F7LY 先预留初始栈范围与 guard，再由启动参数写入和后续缺页提交匿名页。对应的 WHU 私有补丁
`f7ly-stack/demand-stack.patch`（SHA-256 `42affebf78d9aff184943750eecd9f344d3c4b1416020a38bb0a9e68fa88bb53`）
保持当前 512 KiB 默认栈与 `RLIMIT_STACK` 字节界限。页表层级保存未驻留栈页权限，exec 只提交初始参数和
辅助向量实际使用的页，fork 继承保留与已驻留页，`mprotect` 可修改尚未触碰的页。栈不占普通 mmap 的 8192 个槽。
`VmSize` 计入栈保留范围，RSS 随实际驻留更新。映射失败回滚保留仅含未驻留栈页的页表。
双架构 guard、100 KiB 限额、惰性权限、写时复制、
并发回填和 exec 回滚先取证，再跑原 `lat_proc` 的普通对照。
`bash logs/run/linux-candidate-20261129/f7ly-stack/run-lat.sh <profile> 1` 用已冻结的同一原程序和辅助盘比较两版栈。
首个栈专项构建在私有的 `TEST_PROGRAMS` 检查处退出，补齐已验证的测试支持和限额断言收据后接续。
该修订只影响夹具，首个构建收据留在 `f7ly-stack/test-first-build/`。
修订夹具后 RV 128 MiB、LA 256 MiB 的基线和候选各以单核和四核运行，8 次自然关机，
64 条原生命令取得独立子进程实际等待。测试覆盖权限、跨核同页首写、100 KiB、guard、OOM 及映射失败回滚。
fork 子进程轮询 111 个页中，按需版首次读、首次写和 `copyout` 各提交 37 页；常驻版读为 0、
共享页首次写和 `copyout` 各分裂 37 页。首判将常驻版的两类写入预期误设为零，保留原退出
与串口，以 `python3 logs/run/linux-candidate-20261129/f7ly-stack/test-recheck.py` 按原断言与实际计数复核。
文件为 `f7ly-stack/test-results/`、`test-original-exit` 与 `test-rechecked.json`。

同一辅助盘与原 `lat_proc` 的 LA 普通栈对照首轮有效。常驻版和按需版分别在 284.320 与
227.287 秒自然关机，六项原程序等待、后代和 p3 离线恢复均通过。下表单位为毫秒。

| LA 原负载 | 常驻栈 | 按需栈 |
| --- | ---: | ---: |
| musl fork+exit | 1.700 | 1.604 |
| musl fork+execve | 5.988 | 5.113 |
| musl shell | 47.993 | 24.534 |
| glibc fork+exit | 1.536 | 1.345 |
| glibc fork+execve | 5.354 | 4.662 |
| glibc shell | 44.942 | 33.723 |

此次两臂都使用普通 ELF 页 COW。命令及盘面见 `f7ly-stack/lat-pilot/loongarch-qemu/round-1/`。

已将栈按需、普通 ELF COW、只读缓存页映射与 p3 定位读冻结为同轮测量快照，来源散列在
`release-comparison/gate-FqqeateM/source.json`。首轮用 `release-comparison/run.sh` 比较 F7LY 和 Linux，
普通 `lat_proc` 与 1/4 CPU 探针均继续按各自的输入和原命令复核。

LA 首轮依次启动 WHU、F7LY、Linux，分别在 159.093、104.762、197.529 秒自然关机。
三臂都通过实际等待、后代闭合、资源及散列检查。组合在本轮六格均领先 F7LY，以下原计时单位为毫秒。

| LA 原负载 | WHU 组合 | F7LY | Linux |
| --- | ---: | ---: | ---: |
| musl fork+exit | 1.774 | 2.404 | 0.633 |
| musl fork+execve | 4.298 | 4.881 | 0.952 |
| musl shell | 9.400 | 13.498 | 2.788 |
| glibc fork+exit | 1.428 | 2.708 | 0.997 |
| glibc fork+execve | 3.887 | 5.029 | 1.048 |
| glibc shell | 9.427 | 16.467 | 3.806 |

RV 首轮使用相同轮转顺序，三个客体分别在 17.580、178.054、69.856 秒自然关机。
musl 的 fork、exec、shell 分别为 1.671／3.311／0.793、6.396／6.789／1.364、
9.631／14.027／2.530 ms（WHU／F7LY／Linux）。glibc 分别为 1.749／3.769／1.002、
6.002／7.361／1.510、10.977／17.628／3.800 ms。实际退出与资源核验通过。
双架构首轮 12 格均领先 F7LY，后两轮继续检验。证据在 `release-comparison/gate-FqqeateM/runs/`。
同一组合的 LA 探针完成 24 次冷启动和 5184 条有效样本。8 个优先格有 6 格达到 F7LY 底线，
四核 4 MiB 和 16 MiB 只读还同时达到 Linux 中位数与 P95。单核两个只读格的中位数均三轮领先，
4 MiB 汇总 P95 为 1.814／1.362 ms、16 MiB 为 4.264／3.807 ms（WHU／F7LY），继续收口长尾。
观测到个别高延迟出现在子进程已进入后的原只读区间，也有样本在 clone 阶段增加。
原样本保留。候选 `f7ly-stack/inherit/clone-stack-reservations.patch` 将同页表内的栈权限保留叶合并复制，
复用已验的锁下有界批次，单变量取证检查是否降低 fork 阶段开销。
单变量 LA 12 次冷启动、2592 条样本全部有效。单核只读的 clone 汇总中位数在 4 MiB 由 0.445
降至 0.341 ms，在 16 MiB 由 0.715 降至 0.623 ms。两个格的总 P95 分别从 1.214／3.141 降至
1.201／2.996 ms，四核 16 MiB 只读 P95 从 3.911 升至 4.114 ms。普通对照在
`f7ly-stack/inherit/micro/loongarch-qemu/`，新快照 `release-comparison/gate-7ynMqi4F` 另跑 LA 同轮门槛。
LA 单核及四核 16 MiB fork+exec 的中位数相对原版均下降超过 10%，密集写的单项进展待纳入最终组合复验。
本批输出在 `release-comparison/gate-FqqeateM/micro/loongarch-qemu/`。
RV 24 次冷启动及 5184 条样本全部有效，8 个优先格均达到 F7LY 门槛，中位数和 P95 各 3/3 领先。
当前双架构统一判定为 F7LY 14/16，Linux 2/16。RV 数据在 `release-comparison/gate-FqqeateM/micro/riscv-qemu/`。
LA 单核 4 MiB 的七个最高样本同属第二轮，16 MiB 各轮 clone/进入阶段 P95 均领先 F7LY，
前两轮读和结束取钟区间更长。单独诊断同一客体 ELF 和内核，记录读循环及取钟前后的宿主墙钟、
vCPU 线程 CPU 时钟、切换和真实内核入口计数。诊断入口为 `release-comparison/p95-observe.sh`。
阶段 3 的复验入口已核对，见 `release-comparison/stage3-preflight.md`。冻结候选的 `NPROC=128`，
原压力满员场景的 400 个 worker 还需同源容量取证。

文件 LOAD 迁移需衔接现有私有页所有权和持锁用户复制路径。先以只读设备缓存的实测切片定位剩余装载耗时，
继续核对 F7LY 文件缺页模型与 WHU 提交前读错回滚、映像页保护和 ELF 尾页填零的边界。

### 开发轮复用 F7LY 实测

`release-comparison/f7ly-development-reference.json` 固定 36 个探针格和 12 个原 `lat_proc` 格。
数值由有效原收据复算，并保留逐轮数据与 F7LY 内核、测试盘和负载散列。源数据生成命令为
`python3 logs/run/linux-candidate-20261129/release-comparison/freeze-f7ly-development.py`。
`release-comparison/screen.sh <冻结候选目录> <profile> micro --cpu 1` 默认只启动一次 WHU，
可重复 `--cpu` 选择 1/4 CPU，`lat` 比较当前架构两种 libc 的六项原用例，可用 `--rounds` 追加冷启动。
录入源码绑定、自然关机、资源回收和盘散列后，对照历史 F7LY 数值记录每格结果。

LA 首次执行新入口使用批量继承快照，1 次客体启动、216 条样本、9 个探针格均有效且低于固定 F7LY 门槛。
16 MiB 只读 P95 为 3.801 ms，固定 F7LY 为 3.807 ms。收据在
`release-comparison/screen-loongarch-qemu-micro-mdgda7Ua/`。
RV 原 `lat_proc` 新入口启动一次 WHU，六项真退出、p3 回收及自然关机通过，六项用时均低于固定 F7LY 中位数。
收据在 `release-comparison/screen-riscv-qemu-lat-iver2AuC/`，绑定栈保留叶逐页继承的冻结组合。
RV 批量继承快照的单核和四核只启动两次 WHU，取得 432 条有效样本，8 个优先格均低于固定 F7LY 数值。
18 格中有 16 格低于固定参照，两个单核 64 KiB 的只读和写格仍有 P95 或中位数差距。
收据在 `release-comparison/screen-riscv-qemu-micro-nWbBlHUd/`。
切换时已运行的 LA 批量继承三轮对照自然完成，8 个优先格均达到 F7LY 门槛，3 格达到 Linux 目标。
该证据绑定 `release-comparison/gate-7ynMqi4F/micro/loongarch-qemu/`。较早快照排队的 RV 第三轮在启动客体前退队，
已完成的两轮收据保留。

### 堆页 COW 审阅与双架构原负载筛查

[GitHub PR #20](https://github.com/sevailen/Whu-os/pull/20) 提交堆页 COW、专项和性能路线图，基准分支为 `xv6-test`。
从 `0e7585a` 归档构建输入，在规定 Docker 和 QEMU 9.2.1 中重新构建。RV 128 MiB、LA 256 MiB
各单核和四核的 services 与 30 条堆页、栈限额、OOM 回填、fork 回滚、VM、futex 和线程命令通过。
提交与 lmbench 的 25 项宿主检查通过，命令、源码及日志在 `logs/run/mm-heap-cow-pr-6hJTorWc/`。
交互专项由宿主结束 QEMU，正式整机回归由阶段 3 验收。

本轮开发入口改为每次从已校验的 `source.tar` 重新展开构建源。

```sh
release=logs/run/linux-candidate-20261129/release-comparison
bash "$release/screen.sh" "$release/gate-7ynMqi4F" loongarch-qemu lat --rounds 1
bash "$release/screen.sh" "$release/gate-7ynMqi4F" riscv-qemu lat --rounds 1
```

两台客体分别在 LA 137.360 秒、RV 86.627 秒自然关机，原 12 项真实等待、后代闭合、p3 恢复与
底盘散列核验通过。LA 5/6 格领先固定 F7LY 中位数，musl `fork+execve` 为 5.199／5.107 ms
（WHU／F7LY）。RV 六格均领先。收据分别在 `release-comparison/screen-loongarch-qemu-lat-w9Jk2XAk/`
及 `release-comparison/screen-riscv-qemu-lat-FmqbfaWf/`。同源三轮正式配对继续待验。

在同一 `gate-7ynMqi4F` 用 `screen.sh` 运行 `riscv-qemu micro --cpu 1 --rounds 2`。
两次自然关机取得 432 条有效样本，9/9 格的汇总中位数与 P95 低于固定 F7LY。64 KiB 读和写的
P95 分别为 0.877／1.017 ms、1.516／1.888 ms（WHU／F7LY）。前一轮高值保留，
该轮写延迟最高的两个样本在写循环开始前已耗费 5.541 和 12.354 ms。
复测收据在 `release-comparison/screen-riscv-qemu-micro-J8lo5OpK/`。

### p3 首扇区复用的组合筛查

将已独立验证的 p3 前缀读取移到批量继承快照，冻结 `release-comparison/gate-zZkczW2F`。
逐文件比对只有 `kernel/exec.c` 变化，补丁 SHA-256 为
`ae76f11a76e49da8e65e8c43d41fd6c9ddb4b259c1fd655ecfb7baa2b1e3e6c2`。
使用上述 `screen.sh` 命令，将候选目录换为 `gate-zZkczW2F`，LA 在 23.027 秒自然关机，
实际退出、后代闭合和 p3 恢复通过。固定 F7LY 对照 6/6 格领先，musl `fork+execve`
为 3.572 ms，上一快照单轮 5.199 ms、固定 F7LY 5.107 ms。两个单轮的客体总运行时间不同，
后续仍需同轮复测及最终快照的错误注入。收据在 `release-comparison/screen-loongarch-qemu-lat-8hFk53eu/`。
RV 使用同一候选与原参数，在 37.762 秒自然关机，六项真实等待、资源回收及盘散列校验通过，
6/6 格领先固定 F7LY。musl/glibc `fork+execve` 分别为 4.539／4.454 ms，上一快照单轮为
6.060／6.029 ms。收据在 `release-comparison/screen-riscv-qemu-lat-FEf9brd9/`。

### 32 页批量分裂的组合复验

在 `gate-7ynMqi4F` 上重放零用户目标 TLB 路径、连续写分裂及 32 页上限三个补丁。
归档位置为 `logs/run/linux-candidate-20261129/dense-cow-current-mvvPqPjQ/`，基线、原版和候选各有源码散列。
`run.sh native riscv-qemu` 的单核、四核均通过 ELF 页隔离、栈保护和 OOM 专项。两个原 VM 测试在
容量回收断言处退出 1。未改内核的组合基线也复现，虚拟字节数固定为 548864，RSS 增 15 页，
空闲页减 15 页，来自取基线后首次写入的测试栈数组。将数组预触页放在取基线之前，保留原 8192 槽
和全部精确回收断言。RV 单核、四核两臂的 VM、futex、线程 VM 均通过，两次四核客体的并发
线程检查也通过。原失败和修订收据在 `native-riscv-qemu-4Kwtxobv/`、
`vm-riscv-qemu-1cpu-iwNKqApE/` 和 `vm-riscv-qemu-4cpu-CdLS4XCA/`。
`run.sh witness riscv-qemu` 的四核诊断构建完成 32 轮共享 mm 隔离检查，累积 196 次零目标和
27 次非零远端目标的确认，保留在 `witness-riscv-qemu-LISIqMBt/`。

使用 `run.sh dense riscv-qemu --cpus 1 --repeats 1` 和对应 LA 命令，按 WHU 原版、批量继承基线、
32 页候选顺序，同一架构共用探针和只读底盘。六台客体自然关机，各 216 条样本，逐批页回收和输入散列通过。
16 MiB 逐页写首轮结果如下，单位为毫秒。

| 架构 | WHU 原版中位数／P95 | 组合基线中位数／P95 | 32 页候选中位数／P95 |
| --- | ---: | ---: | ---: |
| RV | 19.156／21.798 | 134.538／140.433 | 14.227／14.467 |
| LA | 17.155／19.943 | 104.627／123.563 | 12.964／14.275 |

相对组合基线的 16 MiB 观测峰值，RV 均为 4118 页、LA 均为 4120 页。收据在
`dense-riscv-qemu-5gebmHYu/` 和 `dense-loongarch-qemu-loX4A7GB/`，正式回归按同源多轮核验。

`run.sh sparse riscv-qemu --cpus 1 --repeats 1` 的三臂各有 216 条样本，均自然关机并通过精确回收。
16 MiB 每 16 页写一页的中位数／P95 为 18.869／20.290、10.775／12.695、10.362／11.172 ms，
顺序同上。组合基线与候选峰值均为 278 页。候选相对组合基线的 64 KiB 稀疏写 P95 从
1.055 升至 1.249 ms，16 MiB 只读 P95 从 1.953 升至 9.141 ms。16 MiB 只读的三个最大样本
主要耗在开始读之后的工作区间，原因需同源重复与宿主调度观察。保留 `sparse-riscv-qemu-rXOU0oJt/`
的原样本。两项优化分别保持私有候选，下一轮复核短负载和长尾，再验证组合快照及三轮发布门槛。

### 稀疏复测与组合快照

同一稀疏探针以 `run.sh sparse riscv-qemu --cpus 1 --repeats 3` 轮换三臂顺序。
9 次冷启动均自然关机，共 1944 条有效样本，逐批页回收和盘散列通过。和同轮 WHU 原版相比，
短负载和写入均未触发持续 5% 回退标记。16 MiB 只读的候选 P95 为 3.152 ms，基线 2.394 ms，
此前单轮的 9.141 ms 未重现。候选在其中两轮的 P95 低于组合基线，第三轮为 3.941／2.036 ms
（候选／基线），保留长尾样本，暂未归因到内核或宿主调度。64 KiB 稀疏写的 P95 为
1.414 ms，组合基线和原版分别为 1.084、2.301 ms。归档为 `sparse-riscv-qemu-ysXxz4vZ/`。
LA 同一稀疏探针首轮三臂各 216 条有效样本，逐批回收和自然关机通过。16 MiB 稀疏写的中位数／P95
从组合基线的 12.788／13.828 ms 降至 8.287／9.139 ms，两臂峰值均为 280 页。
该轮的九格中位数和 P95 均比组合基线低。归档为 `sparse-loongarch-qemu-6JUfV9Uf/`。
同一个 32 页候选另用 `run-native-warm.sh loongarch-qemu` 在 LA 256 MiB 运行单核、四核共 8 次
原生启动，19 条命令全部通过。两种 CPU 数均保留 8192 VMA、页回收、保护、OOM 和回滚检查，
四核并行和共享 mm 回归通过。收据在 `native-warm-loongarch-qemu-GUCFq2Yq/`。

组合快照冻结在 `release-comparison/gate-xzBedXgd`。在 p3 前缀快照上增加重基的 32 页分裂补丁和
`linux_vmtest` 的预触页修正，只有四个内核文件与一个测试文件变化。源码归档 SHA-256 为
`b131109f0e8b7ce5261d7ed3b56ff05eebab848a96de4eea8b574d010785b731`。
使用 `stage3-run.sh <候选目录> pressure-capacity` 对该归档执行静态预检，128 个槽无法容纳
400 个压力 worker。单独的 `gate-ElOg5YMs` 加入 512 槽及 AF_UNIX `socketpair` 压力前置，
通过槽数静态预检。两份预检分别在 `stage3-pressure-capacity-44F6eSdz/` 和
`stage3-pressure-capacity-lrILityq/`，阶段 2 性能仍绑定原组合快照。

组合快照执行 `stage3-run.sh <候选目录> host`，提交和 lmbench 的 25 项宿主检查通过。
同源 `linux_execerrtest errno/script/oom` 与 `linux_ext4test interfaces` 在 RV、LA 四次独立启动的
八项实际退出均为 0，p3 原用例的两次预期 SIGBUS、执行引用释放和清理均核对。交互客体由宿主结束。
收据分别在 `release-comparison/stage3-host-l1i8W54O/` 及 `logs/run/private/p3-combined-smoke/run-etCa7COP/`。
组合源码的受控设备读错仍待专项取证。

原 `lat_proc` 用 `screen.sh <候选目录> loongarch-qemu lat --rounds 1` 筛查，LA 六格均领先固定
F7LY。musl/glibc 的 `fork+execve` 分别为 3.584／3.525 ms，实际等待、后代闭合及 p3 恢复通过，
在 252.965 秒自然关机。收据在 `release-comparison/screen-loongarch-qemu-lat-IPtLOUaS/`。
RV 同参数六格均领先固定 F7LY，musl/glibc `fork+execve` 为 5.335／4.289 ms。
真实等待、p3 恢复和散列核验通过，80.790 秒自然关机。收据在
`release-comparison/screen-riscv-qemu-lat-A6p2r0Ts/`。

同一组合用 `screen.sh` 分别运行两架构的 `micro --cpu 1 --cpu 4 --rounds 1`。
四台均自然关机，各取 216 条样本。LA 18/18 格领先固定 F7LY，八个优先格均领先。
RV 16/18 格领先，八个优先格中有七格领先。四核 64 KiB 只读中位数为 0.888／0.805 ms，
四核 4 MiB 只读 P95 为 3.931／2.804 ms（均为 WHU／F7LY）。后者两项最高样本的读工作区间
分别为 2.905、3.894 ms，其中一项还有 6.542 ms 的 clone 区间。
首轮收据在 `screen-loongarch-qemu-micro-vdFMeDeB/` 和 `screen-riscv-qemu-micro-utnn0Kbp/`。
追加 `screen.sh <候选目录> riscv-qemu micro --cpu 4 --rounds 2`，两个客体自然关机，432 条
有效样本的 9/9 格均领先固定 F7LY。4 MiB 只读的两轮 P95 为 1.035、1.380 ms，汇总 1.219 ms。
先前首轮也纳入汇总时，三次四核启动合计 P95 为 1.580 ms。64 KiB 只读复测中位数为
0.803 ms。收据在 `screen-riscv-qemu-micro-B2OvQbWQ/`。双架构开发数据已覆盖全部 16 个优先格，
同一发布候选的正式三轮配对仍待验收。

### 400-worker 压力前置验证

`gate-ElOg5YMs` 的源码归档 SHA-256 为
`68104af7bbd9462fe44e0f6232d778db25bb0134e93b5d61ff76fb5bd242cf59`。
在规定 Docker 和 QEMU 9.2.1 中，使用 `pressure-capacity-socketpair-EE8OI6Wt/run-hackbench.sh`
先执行 `riscv-qemu`，再执行 `loongarch-qemu`。每台单核 1 GiB 客体按 musl、glibc 顺序启动原盘
`hackbench -l 100000000`，等待 400 个真实 worker 后检查抽样任务的 CPU tick，再发送原 SIGINT。
四组均核对活跃 worker、正 tick 增量、原 `Time:`、父进程原始等待状态 0 及后代回收。

| 组合 | 达到 400 worker（秒） | 原 `Time:`（秒） | 25 个共同 PID 的 tick 增量 |
| --- | ---: | ---: | ---: |
| RV musl | 7.905 | 70.383 | 120 |
| RV glibc | 15.646 | 52.737 | 120 |
| LA musl | 1.165 | 16.238 | 30 |
| LA glibc | 11.025 | 18.190 | 10 |

两架构 p3 均回到 30711 空闲块、32757 空闲 inode 和原目录。同步、卸载、前后盘散列及
自然关机通过，客体耗时分别为 RV 158.639 秒、LA 63.691 秒。归档为
`pressure-capacity-socketpair-EE8OI6Wt/standalone-riscv-qemu-B8EioEK6/` 和
`pressure-capacity-socketpair-EE8OI6Wt/standalone-loongarch-qemu-tgXu6NU7/`。
正式 cyclictest 脚本的一秒间隔、实时策略、线程采样和评分输出仍须在同一发布候选复验。

在独立压力候选用 `screen.sh <候选目录> riscv-qemu micro --cpu 1 --rounds 1` 检查扩容影响。
四格大堆优先场景领先固定 F7LY，64 KiB 的 exec、读、写均落后。对应中位数为
5.503／1.861／1.841 ms，128 槽组合为 2.218／0.822／0.913 ms。64 KiB 只读的 clone
区间中位数由 0.428 增至 1.080 ms，读工作区间由 0.032 增至 0.040 ms，后续按创建和派发路径归因。
收据在 `screen-riscv-qemu-micro-IBYyFW8n/`。
LA 同一压力候选的单核首轮 7/9 格领先，64 KiB 和 4 MiB 只读暂落后。其中 4 MiB 只读
P95 为 1.678 ms，固定 F7LY 为 1.362 ms。收据在 `screen-loongarch-qemu-micro-OxEMi6Zr/`。
两台均自然关机、底盘散列和页回收通过。当前压力候选保留独立快照，后续定位短负载开销及
LA 4 MiB 只读差距，定稿后统一运行正式三轮配对。

### GitLab 开发候选快照

GitLab `whu-os` 的开发候选以 `fb39e52` 固定构建输入。内核文件逐字节匹配
`gate-xzBedXgd`，同时保留堆页 COW 专项构建及 GitLab 扩展评测入口。400-worker 压力改动
继续在独立快照验证。默认提交运行八套件，`WHU_SUBMISSION_LMBENCH=1` 在网络组之后追加 lmbench。

在 `zhouzhouyi/os-contest:20260510` 的既有容器中使用 QEMU 9.2.1。
通过 `WHU_SUBMISSION_JOBS=auto WHU_SUBMISSION_LMBENCH=<0或1> bash scripts/boot/docker-submission.sh "$RV_IMG" "$LA_IMG"`
依次验证两种入口。默认轮同时运行 RV、LA，每台单核 1 GiB，官方盘只读且使用独立写盘快照。
默认轮源码归档 SHA-256 为 `0c54137c2dd2533ee82fe2b26bf10fb8b7c6138e70eb5c98de54f6a77464c995`。

上传时双架构的四份提交产物已导出，初次和增量构建的产物散列一致。
`python3 -B scripts/test-submission.py` 及 `python3 -B scripts/test-lmbench.py` 共 25 项通过。
默认轮已完成 basic、BusyBox、Lua 和 libctest，两架构 1252 个结果身份及状态均与既有验收一致。
其余组、自然关机、末尾盘校验及显式 lmbench 的联合结果继续验收，原始收据在
`logs/run/gitlab-publication-K2uSvEkC/` 和 `logs/run/submission-docker-uun_74p6/`。
同候选 F7LY 三轮发布判定、受控设备 EIO、正式 cyclictest 及线上回执仍待取证。

### 2026-11-30 十一套件试测与调度扫描

GitLab `whu-os` 已发布 `1ff97b2`。默认 `make all` 保留前八套件顺序并追加 LTP、lmbench
及 cyclictest。两架构新建和增量构建的四产物散列一致。p1 容量修复后四组 BusyBox 均为 55/55。
同提交的联合轮在两架构都完成前八套件和两组 LTP，p3 交接后进入 lmbench。Docker Desktop 停止打断该轮。
[回执与已知限制](../spec/official-test-status.md#gitlab-十一套件试测候选2026-11-30)

第二次本地联合轮两架构均走到 cyclictest，LA 完成 22 组并在 3981.165 秒关机，RV 在 5668.001 秒
因 musl cyclictest 的外层看门狗结束。11 月 30 日线上回执在两架构的 musl LTP 提前结束，
重放为 395 原始分。RV 已定位到 `umask01` 的超时后回收，LA 从 `execve01` 起连续出现
127，待补原始错误码及 p3 清理分段记录。两组 glibc LTP、lmbench 和 cyclictest 未启动。
[线上逐组对照](../spec/official-test-status.md#gitlab-eleven-online-20261130)

独立工作区以 `1ff97b2` 为基线，仅变更 `kernel/proc.c`。普通调度扫描沿用任务分配的单调槽位上界，
到达已读上界时再次读取，任务锁内的状态复核及 FIFO 选择顺序不变。复用原 fork 探针 ELF、官方只读盘、
独立写盘快照和固定 F7LY 数据。QEMU 9.2.1 下双架构各单核、四核三轮交替对照，24 次启动和
5184 个样本有效，输入及产物散列校验通过。

LA 单核 4 MiB 只读 P95 从 1.402 降至 1.213 ms，RV 单核 64 KiB exec P95 从 2.771 降至
2.230 ms。RV 四核 64 KiB exec P95 从 3.113 升至 3.473 ms，9 个四核场景中有 7 个 P95 上升。
固定 F7LY 对照的中位数和 P95 领先格由 35/36 增至 36/36，同时领先同源基线的只有 11/36 格。
候选保留在独立工作区，发布判断仍取同源三轮与原生回归。命令、源码散列和逐轮数据在
`whu-os-scheduler-scan/logs/run/scheduler-slot-pair-8ewEJOQ6/run-4cfftozu/`。

### 十一套件恢复候选

在 `fix/online-suite-recovery` 从 GitLab `whu-os` 的 `1ff97b2` 冻结。
先恢复 LTP 到 lmbench、cyclictest 的完整接力，补齐网络单路 TCP 的真实计分单位。
再以同一候选核对运行预算。单核调度扫描缩小到已发布的任务槽位上界，磁盘和串口
完成通知定向到已登记的等待方，管道仅在对端登记等待时唤醒。双架构四核优先格
仍按发布门槛单独取证。

网络 A/B 的公开重放由 20 升至 24，四组合 LTP 专项各记录 169 个退出状态并回收 p3。
LTP 公开重放 1395 原始分，RV `umask01` 和 LA musl `execve01` 均退出 0。
两项专项的命令、源码、环境和输出绑定见[恢复候选](../spec/official-test-status.md#gitlab-eleven-recovery-20261130)。

首轮十一套件全部走到自然关机，RV 从上次本地联合轮的 5668.001 秒缩至
2809.266 秒，LA 从 3981.165 秒缩至 3249.424 秒。旧八套件 1436 个身份及
1544 条参考断言保持，LTP 公开重放 1407 原始分，四组 lmbench 都有 36 个公开计分字段。
此快照的日志静默试验省去了四组原保护故障计时，已撤回并单独复核原 ELF。
继续用同一最新修复候选复验联合预算、p3、原生、UnixBench 及固定 F7LY 的发布门槛。

LTP 进一步恢复 p3 inode 时间戳、进程 status 及进程组／会话查询。双架构专项四组
各执行原 169 条命令，公开重放合计 1615。相同环境复跑历史 `cbbec0a` 的独立候选
同为 1615。以最终产物运行默认十一套件，两架构各闭合 22 组并自然关机，RV 用时
4067.725 秒，LA 为 3620.472 秒，均通过 4200 秒本地窗口。最终四组 LTP 共 676 个实际退出，
公开重放合计 1603 原始分。四组 lmbench 均有原 24 条输出和 36 个计分字段，p3 回收通过。
cyclictest 三组有正分，严格判定保留压力采样、hackbench 和 LA musl 原库缺口。
[最终十一套件结果](../spec/official-test-status.md#最终十一套件本地结果)

同源补验的双架构 1/4 CPU 原生回归通过 26/26，覆盖 VM、futex、线程 VM、共享内存、
p3 接口、RV 完整保护和 `usertests -q`。独立收据还确认 `linux_filetest` 四格、LA 保护映射两格、
整机内核的设备读错回滚及 UnixBench 12 条原 shell 调用。[功能与资源取证](../spec/official-test-status.md#gitlab-eleven-recovery-20261130)

### 固定 F7LY 和 Linux 三轮对照

冻结 `dff9f529…` 后，在整机和设备 EIO 复验通过后串行采集 18 次 WHU 冷启动。
用 `screen.sh` 对每架构执行 `micro --cpu 1 --cpu 4 --rounds 3` 和 `lat --rounds 3`。
微测共 2592 条有效样本，原 `lat_proc` 共 36 条原计时及相应退出。复用归档的 F7LY
与 4 KiB Linux 样本，按原轮号比较。四份独立构建的入口、ABI 及装载段与对应整机内核一致。

| 工作量 | 达到 F7LY 底线 | 达到 Linux 延迟目标 |
| --- | ---: | ---: |
| 4／16 MiB fork+exec 和只读 | 15/16 | 3/16 |
| 原 `lat_proc` | 12/12 | 0/12 |

RV 单核 4 MiB 只读的汇总中位数为 1.534／2.041 ms，P95 为 2.399／2.169 ms
（WHU／F7LY），三轮分别有 3 次和 1 次领先，发布底线因此仍未通过。该格三轮的
子进程进入后至开始读的区间包含原 `sysinfo` 调用，复核发现它仍遍历 512 个任务槽。
已准备只缩小单核扫描范围的独立同源对照，最终十一套件快照继续保留。

16 MiB fork+exec 的四格中位数为归档 WHU 原版的 12.1%–15.4%，均超过 10% 改进要求。
对归档原版的 20 个短负载及逐页写回归格中，16 格在 5% 持续回退线内。RV 单核 4／16 MiB
逐页写及 RV 四核 16 MiB 逐页写的 P95 仍高出 26.7%／29.8%／38.5%。LA 四核 16 MiB
逐页写中位数仍高出 6.6%。这些差距保留原样本，逐页写剩余成本集中在子进程写入区间。
`logs/run/f7ly-release-preflight-fcn7j3ag/` 内保存实际命令、`report.json`、`whu-regression.json`
及四份装载段核验。RV 原 `lat_proc` 第 2 轮在宿主墙钟跳变之前已自然关机，跳变发生在
离线回收核验期间，最终三轮客体均有自己的 QEMU 计时及退出凭证。

### 单核 `sysinfo` 扫描范围复验

相邻冷启动的独立 A/B 只改变 `linux_system_processes` 单核时的遍历上界。它沿用任务发布的槽位
边界、逐任务锁和原状态过滤。每架构各六次单核冷启动、1296 个原探针样本，独立写盘快照和
底盘散列检查均通过。基线与候选的单核 4 MiB 只读如下，单位为毫秒。

| 架构 | 中位数，基线／候选 | P95，基线／候选 | 进入后至开读 P95，基线／候选 |
| --- | ---: | ---: | ---: |
| RV | 1.090／0.845 | 1.219／1.155 | 0.405／0.104 |
| LA | 1.056／0.898 | 1.252／1.094 | 0.230／0.056 |

RV、LA 的目标 P95 分别在 2/3、3/3 个相邻对照中下降。每架构九格均无持续超过 5% 的
配对回退。原 `linux_systemtest` 在双架构 1/4 CPU 四次实际退出均为 0，活跃子进程使实际任务数
加一，wait 回收恢复基线。两架构的隔离样本及原生回执在 `logs/run/sysinfo-rv-slot-ab-2FFCrZTP/`。
已纳入恢复分支，合并源码 SHA-256 为 `a922a21452f0573b8666b7006006d17fade09cf37d792d82ce8c6dae4f2921ff`，
与 `dff9f529…` 的 443 个构建文件只有 `kernel/proc.c` 一处差分。同源整机复验在
`logs/run/submission-sysinfo-final-idk7D0Tn/`。

同一 `a922a214…` 快照的双架构十一套件分别在 2393.011、2669.505 秒自然关机，
旧项核验、p3 恢复和同产物受控 EIO 均通过。LTP 公开重放 1615 原始分，四组 lmbench
各有 24 条原输出及 36 个评分字段。[联合复验](../spec/official-test-status.md#单核-sysinfo-纳入后的联合复验)

复用原命令和固定 F7LY、Linux 参照再采集 18 次 WHU 冷启动。四次独立构建的 ELF 入口、ABI 及
装载段均匹配最终提交产物。16 个优先探针格和 12 个原 `lat_proc` 格全部达到 F7LY 底线。
此前落后的 RV 单核 4 MiB 只读，本轮汇总中位数／P95 为 0.797／1.240 ms，固定 F7LY 为
2.041／2.169 ms，两个指标均三轮领先。LA 的四个 4／16 MiB 只读格达到 Linux 延迟目标，
Linux 总计为 4/28。相对归档 WHU 原版的 24 个保护格全部通过，16 MiB fork+exec 的四个
中位数比率为 9.4%–12.9%。RV 四核 64 KiB 只读的中位数和 P95 仍高于固定 F7LY，
该格属于短负载监测。最终逐轮结果、原版回归对照和内核绑定在
`logs/run/f7ly-release-preflight-re1k2pqn/`。

### 2026-11-30 线上联合入口待验收

22:00 回执按公开规则重算为 1478.618342 分，iperf 24 场均计分。RV 在 musl LTP 的私有
目录回收超时，LA 在 glibc LTP 出现连续 ELF 启动 EIO，两个客体均提前关机。
本地联合轮仍为性能与 LTP 扩容的开发对照。线上整机的发布门槛仍需闭合全部分组，
并用平台构建标识绑定回执。[串口与本地逐项对照](../spec/official-test-status.md#gitlab-eleven-online-20261130-2200)

发布阻塞优先分架构短测。RV 记录 `link05` 运行后 p3 的目录项、空闲容量和删除耗时。
LA 记录官方盘 x0 的首个失败读请求、完成项和后续可用状态，同时复核原生
`/tmp` 删除所需的下层查询。专项通过后再以冻结候选执行双架构十一套件联合验收。

### 2026-12-01 GitHub 联合快照

GitHub `xv6-test` 的 `2fcd7c4064b4caef5d30ebad1f05156053d27c14` 纳入 SMP
`sysinfo`、exec PREPARE 与 COMMIT 的进程槽位扫描上界。累计差分和专项证据在
`logs/run/exec-commit-scan-H8nmuwUq/`。联合快照的双架构 4 核系统信息和多线程 exec
回归通过。RV 十一套件闭合 22 组，用时超过本地 4200 秒预算。联合快照的 F7LY 完整发布矩阵待复验。
[整机与推送收据](../spec/official-test-status.md#github-integration-20261201)

### 2026-12-01 174 项 LTP 与进程收养联合验证

联合快照纳入 `kernel/proc.c` 的 `reparent` 扫描上界。独立 A/B 中，RV 4 核
4／16 MiB exec 与只读的回收末段中位数两组均降低 9.6%–19.2%，LA 两组的变化方向混合。
交接见 `logs/run/exit-reap-scan-EL7541Rc/handoff.json`。同一联合源码完成双架构 4 核
生命周期、收养回归和十一套件串行复验。[整机结果](../spec/official-test-status.md#ltp-174-reparent-integration-20261201)

双架构各跑三轮 1／4 核 fork 探针和原版 `lat_proc`。四套跑分镜像的 kernel LOAD 段与
联合十一套件产物一致。16 个优先探针格与 12 个 `lat_proc` 格共 28 格达到固定 F7LY 目标，
6 格达到 Linux 延迟目标。相对归档 WHU 原版，24 个保护格中 23 个通过。LA 4 核 16 MiB
写入的 P95 为 17.738 ms，归档基准为 15.105 ms，三轮有两轮高于 5% 阈值。四个 16 MiB
fork+exec 格符合至少 10% 的中位数改进要求。逐格结果、比较命令和产物绑定见
`logs/run/ltp-174-reparent-f7ly-20261201-z4zkE6tt/`。

同一联合内核独立复跑 LA 4 核三轮，16 MiB 写入的 P95 为 16.485 ms，三轮均高于
归档基准对应轮的 5% 阈值。该保护格在两次测量中均失守，当前发布回归判定保持 23/24。
复测使用相同探针和源盘，结果见同目录 `la-write-recheck/result.json`。
按探针的阶段计时，联合轮与复测的 `done` 前写入阶段 P95 分别为 16.878、15.587 ms。
两轮 `done` 后到回收的 P95 分别为 4.410、4.156 ms，归档基准为 4.557 ms。
逐阶段数据见 `la-write-recheck/phase-comparison.json`。
