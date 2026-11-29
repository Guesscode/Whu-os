# WHU-OS 内存与内核性能计划

2026-11-29 获批实施。冻结源码为 `xv6-test` 的 `102cbd1d37cd20ed2d2508025120ddb96f0ab308`，
构建与既有验收输入和 `4d59274` 一致。
以进程创建、地址空间和物理页的实际开销为第一批目标。实测后选择优化点，按双架构回归结果决定是否进入发布候选。
默认八套件和显式 lmbench 继续按现有验收契约运行，计分和耗时沿用各自源码绑定。
[当前内核验收](../spec/official-test-status.md#github-delivery-20261128) · [四阶段收口](team-validation-roadmap.md#validation-closeout-20261129)

## `102cbd1` 内核基线与参考实现

| 关注点 | WHU-OS 基线行为 | F7LY 中已核对的实现及对照价值 |
| --- | --- | --- |
| 物理页 | 全局锁保护单页空闲链表，`PAGE_DMA32` 会查找合格页。批量接口一次加锁取多张独立页。可用区域来自全部 FDT RAM 减去保留区。 | `buddysystem.cc` 用满二叉树管理按二次幂取整的块。PMM 在 `memlock` 下调用伙伴算法并维护页引用，ext4 的 `ph_bbuf` 实际消费连续页。F7LY 的内存区域选择和 DMA 约束与 WHU-OS 有差异。 |
| fork/exec 和 VM | `uvmcopy` 为每张已映射普通页调用 `kalloc()`，复制整页并建立子映射。匿名增长的 `PAGE_ZERO` 与 fork 的整页复制可分别测量。文件 PRIVATE/SHARED 有各自的继承规则，释放前已有批量 TLB 失效及跨核确认。 | F7LY 的 `virtual_memory_manager.cc` 将 fork 的可写私有页降级为 COW。父地址空间只有一个持有者且允许延后 TLB 失效时，每批最多增加 32 页的引用。多线程共享父地址空间时对应路径逐页处理。写缺页和失败回滚共同管理权限及页寿命。 |
| 调度与唤醒 | 普通调度和通用通道唤醒遍历任务表。发布入口已做管道分段批量复制，实时与压力改动在各自专项快照。 | `Scheduler` 用 `set_task_state`、`set_task_home_cpu` 维护每核 runnable 位图和负载计数。Linux 调度 ABI 的策略和优先级字段与实际派发路径分别核对。 |

WHU-OS 实现入口见 [物理页分配](../../kernel/kalloc.c) · [页表与普通页复制](../../kernel/vm.c) ·
[地址空间与 TLB](../../kernel/mm.c) · [进程调度](../../kernel/proc.c)。F7LY 对照使用本地 `os-companion` 源码快照，
伙伴树、PMM 及调度器的文件身份见[参考实现记录](discussion-issues.md)。本计划采用行为和测试作为参考。

同一份显式 lmbench 归档的四组原结果已经由公开评分器读出。下列耗时来自各自的原工作量，
作为选择测量入口的起点。第一阶段将测出各路径的页分配、复制、装载和调度占用。

| 组合 | fork+exit（ms） | fork+execve（ms） | fork+/bin/sh -c（ms） |
| --- | ---: | ---: | ---: |
| RV musl | 4.468 | 11.444 | 44.979 |
| RV glibc | 8.060 | 15.845 | 56.909 |
| LA musl | 4.333 | 10.736 | 72.580 |
| LA glibc | 17.994 | 10.911 | 60.322 |

[原归档与公开评分器重放](../spec/official-test-status.md#public-score-replay-20261129)

## 1．测量内存与进程启动路径

- A 从 `uvmcopy`、`linux_mmap_fork`、`exec` 和 `page_alloc/free` 记录分配次数、清零与复制字节、页表改动、
  TLB 等待、锁持有及等待。先复用 `PERF_DIAG` 的页统计，补足沿调用链缺少的耗时。
  保留已有单页与批量微基准，另以 64 KiB、4 MiB、16 MiB 已触页内存分别运行 fork 后立即 exec、
  子进程只读和逐页写。每轮同时记录实际映射页数、总时间和退出后空闲页数。
- B 从现有 virtio 读写缓冲、p3 I/O 和镜像资源确认连续物理页的实际请求大小、对齐、DMA32 和失败回退。
  在 UnixBench、libcbench、lmbench 与文件读写中选取能覆盖同一热点的原负载，复核微基准的结论。
- 同一冻结源码，QEMU 9.2.1 双架构各单核和四核，1 GiB 为提交对照。页容量边界另用契约已验收的小内存画像。
  性能采样独占宿主，至少三次独立运行。记录中位数、P95、P99、峰值占页、工作量、错误和回收，诊断开关默认关闭。

交付一份可复跑基线和热点排序。按实测占比选择下一阶段第一个候选，将可观察的收益阈值写进专项验收。
阶段 3 的私有候选在 RV 满员负载中还观察到较长的定时等待与串口写入。用原参数把八线程的创建、
开始采样、主线程重新派发和统计写出分别计时。常规 fork/exec 同样分开报告内核中实际执行的时间和等待时间。
期限唤醒、串口就绪和 25 毫秒调度期限的对照均未取得 RV 两组满员八线程通过，优先量化可运行队列的等待分布和切换次数。
[最接近的旧测量与约束](discussion-issues.md#8-disc-004伙伴分配器与物理页性能) ·
[线程创建调度取证](../spec/official-test-status.md#cyclictest-shm-startup-20261128) ·
[RISC-V 收尾取证](../spec/official-test-status.md#cyclictest-rv-return-20261129)

## 2．优化测得的单页或 VM 热点

| 测量结果 | 首个候选 | 通过条件 |
| --- | --- | --- |
| 物理页分配锁等待或 DMA32 查找占主导 | 先复用批量接口，测低地址页分组和每 CPU 小缓存，单次只改一种机制 | 多核吞吐或尾延迟可重复改善，小内存回收与 OOM 保持，DMA32 请求、并发回收及跨核归还通过 |
| fork 的页分配、清零或复制占主导 | 对照已分配栈按需提交和普通可写私有页 COW，先择一验证 | fork/exec 峰值与延迟下降，子父写隔离、内核 `copyout`、缺页后权限、TLB 确认、OOM 回滚和退出无泄漏 |
| 任务表扫描或唤醒到首次运行占主导 | 先量化现有定向唤醒，再单独验证可运行任务索引。计时到期、CPU 记账和轮转各守原语义 | 同优先级调度、公平性、信号中断和任务复用通过，满员压力下启动、采样和输出均可重复 |

A 维护页表、任务和 ABI。B 核对文件映射、p3、DMA 及销毁顺序。`MAP_SHARED` 延用现有文件身份、写回、卸载和回收合同。
分别检查性能样本与异常路径，便于定位跨模块回退。[映射边界](../spec/linux-memory-mapping.md)

## 3．按真实需求评审伙伴分配器

若第一阶段确认实际调用方需要高阶连续页，并且现有路径无法稳定满足容量、对齐或 DMA 约束，再比较两种实现。
一是沿用单页链表并为指定调用方提供可测的小型连续区域。二是为每个可用 RAM 区间维护分阶空闲块，使用伙伴拆分和合并。
F7LY 的单区域树和连续 I/O 缓冲可作为功能参照，WHU-OS 的候选要保留多 RAM 区间和保留洞，并验证物理自然对齐与 DMA32 边界。

验收覆盖混合阶数、受控碎片、最大连续块、分配失败回滚、非法块首与重复释放、零化、并发释放和元数据成本。
并排测原单页、批量和高阶请求，列出成功率、吞吐、延迟及归一后的可用页数变化。接口、调用方和测试资源准备齐全后再申请接入。
[现有物理内存契约](../spec/boot-firmware-contract.md#3-ram-与页分配)

## 4．进入发布候选

- 定向回归覆盖双架构 1/4 CPU、fork/exec、共享地址空间、文件映射、p3、相关 LTP 和阶段 3 压力场景。
  原 ELF、参数和客体组顺序保持，真实工作量及资源回收逐项复核。
- 同一源码运行默认八套件和显式 lmbench。保留 1436 个旧身份与参考断言差分、25 项宿主检查、4200 秒本地窗口、
  p3 和官方盘证据。网络优化使用同负载的 TCP 吞吐与 netperf 短事务一起判定。
- 复用固定公开评分器，核对网络原输出中的场景、单位和组边界，同时保存真实吞吐、短事务速率与尾延迟。
  评分差异与内核性能差异分别用对应的串口和同配置对照验证。
- 同一试测版本的串口和线上评分绑定提交与产物。开发分支、整机验证和线上发布的提交与授权在验收记录中注明。

## 执行记录

### 双架构基线

复用 `zhouzhouyi/os-contest:20260510` 验证容器，镜像 ID
`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`。
从 `102cbd1` 归档 `Makefile README kernel user mk mkfs scripts`，源码 tar SHA-256 为
`5cc3b0425c66311d43780cab47852e18cd0c624ea77efff6427ad0426509d915`。
复现归档命令为 `git -c tar.umask=0022 archive 102cbd1 Makefile README kernel user mk mkfs scripts`。
使用 QEMU 9.2.1、1 GiB、单核和四核，各三次冷启动。每轮按 64 KiB、4 MiB、16 MiB 顺序运行，
每规模分别执行 fork 后立即 exec、只读、逐页写，预热后每格采集 24 条。
探针使用 Linux ABI 且无 libc 依赖，父进程每次仅启动一个子进程。两架构合计 2592 条原始样本。
探针逐页核对初始零值、子进程读写与父进程隔离，确认 wait 状态和回收。每轮在写入独立快照后自然关机，
官方盘和辅助底图的散列前后一致。

将两个探针文件加入冻结源码目录，然后在该目录运行以下命令。

```sh
flock -w 900 /tmp/whu-validation.lock python3 -u scripts/boot/memory-fork.py \
  --source . --riscv-disk "$RV_OFFICIAL_DISK" --loongarch-disk "$LA_OFFICIAL_DISK" --out "$RESULTS"
```

探针及运行器见 [memory-fork.c](../../scripts/boot/memory-fork.c) 和
[memory-fork.py](../../scripts/boot/memory-fork.py)。探针使用私有辅助盘的 `/contest`，
采样跳过每格首轮预热。自然关机、CPU 上线掩码和回收校验来自每轮串口和宿主退出。

下表每格为 fork 开始到 exec 后的探针进入新 ELF 所报告的中位数、P95、P99，单位毫秒。
其余两种工作量、分段延迟、持有期间的页数与释放结果见逐轮 `samples.json` 和 `summary.json`。

| 配置 | 64 KiB | 4 MiB | 16 MiB |
| --- | ---: | ---: | ---: |
| RV 单核 | 3.177 / 3.617 / 6.553 | 8.777 / 12.764 / 14.690 | 25.348 / 26.452 / 29.109 |
| RV 四核 | 4.943 / 5.604 / 6.183 | 14.887 / 18.874 / 20.015 | 40.912 / 46.554 / 50.847 |
| LA 单核 | 2.086 / 2.568 / 3.227 | 5.399 / 6.131 / 6.309 | 16.519 / 30.891 / 34.799 |
| LA 四核 | 4.049 / 7.928 / 14.284 | 11.629 / 14.112 / 15.228 | 36.873 / 44.989 / 53.793 |

辅助测试对同一基础源码叠加 `diagnostic.patch`，每配置一轮，使用 `--repeats 1 --make-option PERF_DIAG=1`。
四组 64 KiB 父进程的普通页复制均为 146 页，其中 16 页为负载主动写入的堆页。新 ELF 装载过程中
分配并清零 130 页。16 MiB 时普通页复制数为 4226。该规模的 exec 负载里，纯复制占
`uvmcopy` 时间约 31.6%–44.5%，分配锁等待中位数为 0.79–1.58 毫秒，首次派发为 0.36–0.47 毫秒。
诊断耗时来自带计数器的内核。默认构建的时延对照沿用上表。
首个候选验证 Linux 栈按需提交，以减少每次 exec 清零和 fork 复制的固定页数。

小内存原生启动使用 `--bootargs 'boot.selftest=perf'` 保留原 4000 次单页和批量分配记录。
未改内核的单页/批量耗时在 RV 单核为 6.805/2.840 毫秒，RV 四核为 6.521/2.809 毫秒，
LA 单核为 4.324/2.535 毫秒，LA 四核为 4.433/2.609 毫秒。这是启动期微基准，
fork 诊断中的锁等待来自整条进程创建路径。

### 原负载交叉核对

同构建输入的显式 lmbench 归档包含四组合的原 `lat_proc` 三条，fork+exit、fork+execve 和
启动 shell 对应上表三列。libcbench 的原分配与线程工作量保持 27 次调用，覆盖分配和线程生命周期，
用于检查该类改动的回归。原 libcbench 结果没有单独测量大私有堆页的 fork 复制。
[lmbench 整机归档](../spec/official-test-status.md#integrated-lmbench-20261128) ·
[libcbench 原工作量](../spec/official-test-status.md#最新本地结果)

UnixBench 的原 `./looper 20 ./multi.sh 16` 在组合专项内核四组均为 COUNT 1。前一轮核对
346 个 shell worker 和 1384 份文件，也核验了 36 次原 `fstime` 的两个阶段及 172032000 字节回读。
这些归档提供实际 fork/shell 工作量和 p3 同步、回收边界，单项对齐复制对照不足以归因整个 shell/文件负载。
[UnixBench 原脚本复验](../spec/official-test-status.md#unixbench-integrated-shell-20261128) ·
[文件读回与 p3 复验](../spec/official-test-status.md#unixbench-align-full-20261128)

从 RV 阶段 3 的原满员八线程跟踪中，按原主进程 PID 和八次 `clone` 返回的 TID 重组时间线。
以各主进程首个可见调用为起点，musl 的八次创建返回在 11.798–15.457 秒，八个线程首次可见的
休眠返回在 15.459–15.928 秒。glibc 分别为 7.247–7.269 秒和 7.272–8.113 秒。
主线程最后一次 musl 等待用时 3.450 秒。glibc 在两次 2.017、3.883 秒等待后进入统计写出，
该次写调用用时 8.048 秒并返回 175 字节。两个满员 P8 均超时。首次休眠返回作为采样开始的近似。
原跟踪记录 syscall 进入和返回，独立的唤醒至重新派发时延和上下文切换次数仍待取证。
`pressure-trace-summary.json` 保留各 TID 的时间点和主线程原调用时间。
[阶段 3 原参数、只读跟踪和回收](../spec/official-test-status.md#cyclictest-rv-return-20261129)

VirtIO 的辅助盘和官方盘队列均为静态连续双页区间。辅助盘使用静态 4 KiB 缓冲，官方盘以 `kalloc()` 申请单页缓冲。
当前动态页申请的真实调用为 order 0，`PAGE_DMA32` 保留在分配接口中，现有 VirtIO 数据路径没有动态高阶调用。
F7LY 的 ext4 `ph_bbuf` 一次申请 32 张连续物理页。WHU-OS 按当前调用情况结束本轮伙伴分配器评审，
新增真实高阶需求时再启动实现比较。
[辅助盘队列与传输](../../kernel/virtio_disk.c) · [官方盘队列](../../kernel/virtio_ro.c)

本地证据目录为 `logs/run/memory-perf-20261129/`。各架构的 `build.json` 保存命令和内核、探针、
源盘及辅助底图散列，`diagnostic-summary.json` 保存分段统计。

### 按需栈候选

同一基础源码叠加 `stack-candidate.patch`，补丁 SHA-256 为
`728763319a33c899ecce7e9e40ff58dbb52c438bc792cebbf5951bb63e7780a5`。
候选使用普通匿名 VMA 按需填栈页。运行与基线同样的命令和矩阵，共 12 次冷启动、2592 条样本，
探针 ELF 与只读官方盘散列逐架构一致。12 个客体自然关机，两种底图前后散列一致。
基线和候选在各自批次串行运行。候选在四种配置、三种堆规模和三种工作量上均少占 128 个观测页，
每次 `brk` 规模内的各轮结束后恢复空闲页。下面为 fork+exec 中位数、P95、P99，单位毫秒。
其余两个工作量和分段时延见 `stack-comparison.json`。

| 配置 | 64 KiB 候选 | 4 MiB 候选 | 16 MiB 候选 |
| --- | ---: | ---: | ---: |
| RV 单核 | 3.345 / 4.737 / 19.927 | 10.052 / 11.140 / 17.422 | 29.026 / 32.010 / 34.026 |
| RV 四核 | 4.798 / 6.839 / 12.020 | 16.899 / 20.803 / 24.450 | 48.783 / 53.169 / 54.289 |
| LA 单核 | 2.084 / 2.804 / 2.882 | 6.054 / 7.470 / 8.152 | 18.593 / 28.814 / 33.560 |
| LA 四核 | 3.113 / 3.756 / 3.809 | 10.448 / 12.971 / 14.369 | 34.727 / 40.252 / 43.134 |

候选在 RV 单核、RV 四核及 LA 单核的 4 MiB 和 16 MiB 中位数均增加，LA 四核有改善。

### 小内存兼容性回归

RV 128 MiB、LA 256 MiB 各单核和四核。通过 `flock -w 900 /tmp/whu-validation.lock bash stack-regression.sh`
构建原生盘并运行 `linux_run /linux_rlimittest`。两种内核的原测试同在第 107 行退出 1，
其通用资源拒绝循环仍预期 `RLIMIT_DATA` 查询返回 `-95`，当前内核允许查询并返回无限额。
原批次在该处停止。

持同一验证锁运行 `bash stack-recheck.sh`。私有测试副本保留原栈和描述符断言，
改为单独检查 `RLIMIT_DATA` 查询的两个无限额值及拒绝写入。两种内核的四种配置均打印
`linux_rlimittest: PASS`，原生父进程均收到退出 0。宿主 `smoke.py` 将断言主动触发的 guard
故障日志整体判为失败，驱动退出 1 保留。这轮栈结论使用针对子进程 SIGSEGV 的原断言及最终真实退出。

同批另起独立客体执行原 `linux_vm` 包装器。未改内核的 LA 单核在原 60 秒观察窗通过，
其余三种配置在容量测例执行中超时。用 `flock -w 900 /tmp/whu-validation.lock bash vm-long-check.sh`
将三种配置的宿主观察窗设为 240 秒后复验，原 VM 测例与内核保持同一版本，三组均打印
`linux_vm: PASS`，包括 8192 项容量和 OOM 回滚。
按需栈候选四种配置均在
`linux_vmtest.c` 第 305 行出现实际退出 1，发生于组装满 8192 个普通映射的循环。
候选在普通 VMA 表先登记主栈，留给普通映射的槽位由 8192 降为 8191。
小内存的 VM 回归是独立的拒收依据。各批次均使用独立 `-snapshot`，并校验原生底图前后散列。
原生交互探针由驱动结束 QEMU。
[VMA 容量契约](../spec/linux-memory-mapping.md) · [原 VM 断言](../../user/linux_vmtest.c)

### 匿名私有 mmap 与 TLB 诊断

在冻结源码上应用 `diagnostic.patch` 和私有诊断生成器 `mmap-recheck.py`，
将探针的 `brk` 负载改为 `MAP_PRIVATE|MAP_ANONYMOUS`。首轮因缺少 `clock_frequency`
声明导致编译失败。补齐诊断文件的头文件后执行以下命令。

```sh
flock -w 900 /tmp/whu-validation.lock python3 -u mmap-src/scripts/boot/memory-fork.py \
  --source mmap-src --out mmap-recheck --riscv-disk "$RV_OFFICIAL_DISK" \
  --loongarch-disk "$LA_OFFICIAL_DISK" --cpus 4 --repeats 1 --make-option PERF_DIAG=1
```

RV 和 LA 四核、1 GiB 各一轮，每轮 216 个样本。两客体均自然关机，前后官方盘和辅助底图散列一致。
每种工作量下，`linux_mmap_fork` 都复制 16、1024 或 4096 张实际映射的私有页。
下表仅列 fork+exec，每格 24 个样本，耗时取中位数。TLB 计数是 exec 期间
`tlb_flush_mm_range` 和 `tlb_gather_finish` 路径内包裹的失效调用。
两条路径以外的架构 TLB 操作、切换与硬件 miss 继续留作独立测量。

| 内存规模 | RV mmap 继承（ms） | LA mmap 继承（ms） | exec 期间计数（两架构） | RV / LA TLB 耗时（ms） |
| --- | ---: | ---: | ---: | ---: |
| 64 KiB | 0.075 | 0.047 | 9 | 0.759 / 0.782 |
| 4 MiB | 4.360 | 2.700 | 40 | 3.645 / 3.405 |
| 16 MiB | 17.067 | 11.184 | 136 | 13.817 / 13.579 |

诊断耗时表明大私有映射的继承和回收各有实测成本。原始串口及构建散列在 `mmap-recheck/`，
配对后的统计在 `mmap-tlb-summary.json`。

### 收口决策

按需栈在四种配置上触发普通 VMA 容量回退，且大堆 fork+exec 未达到双架构收益门槛。
本轮候选留在私有快照，发布门槛停止于专项评估。默认八套件与显式 lmbench
的正式结果沿用其原源码与产物记录。伙伴分配器按实际高阶页需求决定实施时点。
从普通 Linux 私有堆页入手的写时复制进入下一轮审阅，大映射 TLB 回收按独立候选比较。
[下一步计划](linux-fork-memory-followup.md) · [本轮测试状态](../spec/official-test-status.md#memory-perf-20261129)
