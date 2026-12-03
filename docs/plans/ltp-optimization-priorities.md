# LTP 全局优化优先级

## 2026-12-03 当前基准

`xv6-test` 基准为 `71b5d40740e28562b4eb35a5325e3aa91aedbfef`，采用 337 项正式清单。
既有十一套件归档逐项重放为 5119 分，四组各记录 337 个原用例，两组 glibc `write01` 超时。
本轮选择普通文件写入中的 EOF 预读与设备请求作为优化目标。
[337 项归档状态](../spec/official-test-status.md#ltp-batch-337) · [基准与源码绑定](../../logs/run/ltp-337-writeback-publication/binding.json)

最终候选 `44023e27…` 的原窄测四组合均正常退出并恢复 p3 空闲计数。glibc 原用例
从两个超时恢复为各 1 分。表内区间采用宿主串口原用例起止标记，候选和对照使用同一底盘。
本机 WSL 重启后复用已完成的 RV 客体并补盘面检查，LA 候选在恢复后的同一容器内运行。

| `write01` | GitHub 基准（秒） | 候选（秒） | 固定 Linux（秒） | 候选／Linux |
| --- | ---: | ---: | ---: | ---: |
| RV musl | 1.288–1.328 | 0.303–0.343 | 0.081–0.121 | 2.50–4.26× |
| RV glibc | 12 秒时限超时 | 2.113–2.154 | 1.007–1.047 | 2.02–2.14× |
| LA musl | 1.288–1.329 | 0.283–0.323 | 0.181–0.222 | 1.28–1.78× |
| LA glibc | 12 秒时限超时 | 2.177–2.218 | 1.439–1.483 | 1.47–1.54× |

固定 F7LY 四格均退出 7，Summary 和盘面检查失败，缺少有效耗时。
[候选原命令、源包和盘面](../../logs/run/ltp-337-writeback-publication/README.md) · [固定 Linux 同输入对照](../../logs/run/ltp-337-writeback-publication/compare-write01.json) · [F7LY 原收据](../../logs/run/ltp-write01-f7ly-rv-floor/README.md)

最终源码的十一套件整机在 RV/LA 各闭合 22 组并自然关机，用时 4092.163／3733.569 秒，
官方原盘与 p3 校验通过。1348 条原 LTP 运行记录的公开评分由 5119 增至 5121。基准已合入的
共享映射和等待接口另恢复 12 分，RV musl `times03` 的 12 条原断言已输出，Summary 前截断少计
12 分。两架构 musl cyclictest 发生 hackbench SIGINT 回收，严格驱动退出 1。
[十一套件逐项与原始退出](../../logs/run/ltp-337-writeback-integration/platform/run-jfpusz3i/comparison.json)

同一候选的 RV musl `times03` 串行单例恢复 12 分，完成于 7.413–7.453 秒。用原顺序复验 RV
两组各 337 项，两组 `times03` 都完整退出，674 项无超时并分别得 1281／1283 分。
[单例 A/B](../../logs/run/ltp-337-writeback-publication/times03-rv-serial/pair/verdict.json) · [原组序串行回执](../../logs/run/ltp-337-writeback-publication/times03-rv-full-337/verdict.json)

双架构 musl cyclictest 的独占串行 A/B 均完成原 18 条线程采样，hackbench 登记并回收
400 个 worker，组退出 0，盘面检查通过。并行运行的回收结果保留在原回执。
[原脚本串行对照](../../logs/run/ltp-337-writeback-cyclic-musl/verdict.json)

旧 334 项产品上的单变量客体 A/B 使用同一底盘，仅增加有界 p3 块写回。glibc `write01` 在
RV 由 8.712–8.753 秒降至 2.195–2.235 秒，在 LA 由 7.903–7.944 秒降至 1.569–1.610 秒。
两个 libc 在双架构均退出 0，原断言及盘面回收通过。固定 Linux 为 RV 1.007–1.047 秒、LA
1.439–1.483 秒。后续优先根据 RV 插桩判定剩余时间属于设备等待、用户拷贝或 ext4 分配。
[单变量原串口与评分](../../logs/run/ltp-write01-p3-buffered/focused/pair/verify.log) · [Linux 对照](../../logs/run/ltp-write01-linux-replay-VxYtYJwt/verdict.json)

## 历史基准

更新于 2026-12-02。分支基准为 `xv6-test` 的
`976b3d4945033068f5974c032bed98b68d3e0cb7`，包含 236 项。265 项候选的 SHA-256 为
`9ef11174229ee1cefbcfb436ba09477eb977580ff62649bea17ca178c2630620`，已完成
四组合独立轮和正式双架构整机。正式 LTP 原始分由 3365 增至 4089，其中新增项贡献 712 分，
RV musl 的 `times03` 恢复 12 分。旧项与独立轮逐项一致。严格整机门槛仍待闭合。
[全量账本](../../logs/run/ltp-f7ly-linux-checklist-BAbl5iRm/README.md) · [扩容方案](ltp-batch-expansion.md) · [265 项整机收据](../../logs/run/ltp-expand265-MKrNrsm1/audit/verdict.json)

联合性能候选 `5ede9fcc…` 纳入 EOF 尾扇区和 `/proc` 枚举优化。首轮 RV musl 的 `times03`
超时，同内核和辅助盘的 RV 复测恢复全部断言。RV 复测与 LA 首轮合计 4091 分，比独立基线多
两组 glibc 的 `write01`，其余逐项一致。联合正式整机仍待复验。
[联合前后数据与时限](../../logs/run/ltp-265-combined-performance/README.md)

并行扩容线的 334 项候选新增 69 项，独立四组合合计 5049 分。正式整机四组合为
1254／1267／1261／1255 分（RV musl／glibc、LA musl／glibc），合计 5037 分，和独立轮的差异均来自
`times03`。两架构的 glibc `write01` 均触发原时限。联合候选 `9e68693a…` 的独立四组合计 5051 分，
四组合 `write01`、`link05` 均退出 0。两组 glibc 的 `times03` 退出 137，严格检查仍待闭合。
[334 项独立回执](../../logs/run/ltp-supported-release-EwNLLlce/formal-334/compare265.json) · [正式四组合汇总](../../logs/run/ltp-supported-release-EwNLLlce/formal-334/summary.json) · [联合复验结果与命令](../../logs/run/ltp-334-combined-performance/results.md)

## 当前队列

| 优先级 | 工作项 | 当前证据与影响 | 下一项动作 | 验收判据 |
| --- | --- | --- | --- | --- |
| P0 | 337 项整机与组间交接 | 归档十一套件本地重放 5119 分，基准两组 glibc `write01` 超时。最终候选四组合窄测和双架构原生 p3 通过。[原始基准与回执](../../logs/run/ltp-337-writeback-publication/README.md) | 完整 1348 项、十一套件和盘面已归档。串行复核覆盖 RV `times03` 组序和双架构原 musl cyclictest。 | 每架构 22 组闭合、4200 秒本地窗内自然关机，原断言、源盘散列和 p3 回收均通过。 |
| P1 归档 | glibc `write01` 对齐与早期 I/O 对照 | 对齐候选 `45ef88e3…` 的 A→B 和 B→A 两轮均通过四组合原结果和盘面。LA glibc 两轮节省 1.380–1.462／0.069–0.151 秒。RV glibc 首轮回退、反序重合。固定 Linux glibc 为 RV 1.007–1.047、LA 1.439–1.483 秒。[双顺序实测](../../logs/run/ltp-write01-aligned-replay-restart/README.md) · [固定 Linux](../../logs/run/ltp-write01-linux-replay-VxYtYJwt/verdict.json) · [EIO 复验](../../logs/run/ltp-write01-aligned-kernel/host-eio/README.md) | 有界写回已完成最终同盘四组合。继续以对齐、GDT、Virtio 和直接 DMA 的历史结果区分单项机制。[分段诊断](../../logs/run/ltp-write01-joint-attribution/README.md) | 保留原 ELF、argv、12 秒外层时限、四组合退出 0、原断言、邻近用例与盘面。固定 F7LY 单 x0 四组均有原 TPASS，Summary 损坏、原用例退出 7 且盘面检查退出 4，缺有效耗时参照。[F7LY 参照](../../logs/run/ltp-write01-f7ly-rv-floor/README.md) |
| P1 取证 | `write01` 分配元数据 | 334 联合 RV glibc 的设备等待为 7.433 秒，占写调用时间 84.3%。数据、位图和 GDT 分别占 4.437、1.514、1.480 秒。单次写入内合并 GDT 的内核候选 `2e0d8361…` 实测宿主描述符写从 8193 降至 6146，保留原数据和位图。已复验首次 inode 读取故障、短写、追加和映射回退。[真实阶段计数](../../logs/run/ltp-write01-joint-attribution/arm/trace-replay.json) · [候选与回归](../../logs/run/ltp-write01-gdt-production/README.md) | 双架构原生与四组合原 LTP 均通过。glibc RV 8.911–8.951 → 10.532–10.572 秒，LA 8.901–8.941 → 8.416–8.457 秒。RV 三臂窄测已入队，复用原 A/C 和共同底盘，单独量化两页准备。[三臂命令](../../logs/run/ltp-write01-gdt-rv-three-arm/README.md) · [原 LTP 结果](../../logs/run/ltp-write01-gdt-production/focused/pair/verify.log) | 同盘实测请求数与客体耗时，保留正常写、短写、盘面、同步及 EIO 传播。 |
| P0 性能 | `write01` 有界块写回 | 337 项 GitHub 基准的 glibc `write01` 在 RV/LA 均超时。最终候选为 RV 2.113–2.154 秒、LA 2.177–2.218 秒，两个原用例均正常退出并得分。宿主私有镜像 glibc 写循环的读／写请求由 36,306／68,837 降至 1／660。[客体原始对照](../../logs/run/ltp-337-writeback-publication/compare-write01.json) · [宿主四臂](../../logs/run/ltp-337-writeback-host-isolation/README.md) | RV glibc 诊断的 660 次 Virtio 写累计 0.736 秒，桥接内其余处理 0.304 秒，写调用中桥接外处理 1.383 秒。下一轮优先在同一窗口对照单次提交上限，随后拆分 CPU 路径。[实测分段](../../logs/run/ltp-337-writeback-attribution-rv/arm/trace-replay.json) | 保留四组合原退出、断言、时限，核对原相邻用例、短写、别名、EIO 和盘面。 |
| P1 性能 | p3 写回窗口的缓存槽对齐 | 将新窗口缓存槽的数据对齐到机器字，槽大小保持 4112 B。当前最终候选的写回窗口和对齐实现共同通过四组合窄测和原生 p3。宿主原物理请求、读回、别名和 EIO 一致。[源差分和字节计数](../../logs/run/ltp-write01-p3-buffered-page-align/README.md) | 单独耗时收益待同盘 A/B 验明。结合最终 RV 归因再决定是否调整缓存写入方式。 | 保持缓存容量、实际提交、原时限、盘面和同步错误。 |
| P1 性能 | Virtio 完成项等待 | `bac9ca27…` 在辅助盘 notify 后回收已完成项。宿主的即时完成场景省一次休眠和唤醒，延后完成、读回状态、错误和 IRQ 确认保持。四组合原用例、原评分和盘面通过，glibc 的 RV 8.589–8.629 → 8.408–8.449 秒，LA 7.790–7.831 → 7.582–7.623 秒。[源码参考与实测](../../logs/run/ltp-write01-virtio-ready/README.md) | 保留 `45ef88e3…` 控制差分，按其他 I/O 入选臂在共同底盘复验组合。 | 原结果和清理通过，在受影响架构复现有效下降。 |
| P1 性能 | p3 静态缓冲直接 DMA | RV glibc 原归因共提交 102 MiB。单文件候选 `fe3fde7f…` 允许 Virtio 直接读取 ext4 卷锁保护的内核静态缓冲。按原宿主请求逐项回放，36,864 次写中 36,831 次符合条件。两臂宿主 12 项的请求、数据和故障结果一致，且排除了共享用户页。[源码和宿主证据](../../logs/run/ltp-write01-virtio-dma/README.md) · [原请求覆盖率](../../logs/run/ltp-write01-virtio-dma/coverage/results.json) | 四组合原用例通过。glibc RV 8.929–8.970 → 8.505–8.546 秒，LA 8.107–8.147 → 8.311–8.351 秒。已用同产物排入反序验证。[反序命令](../../logs/run/ltp-write01-virtio-dma-reverse/container-command.sh) · [客体原结果](../../logs/run/ltp-write01-virtio-dma/focused/pair/verify.log) | 原输入、退出和盘面一致，降低客体耗时或获得可复现的复制成本归因。 |
| P0 观察 | `times03` 与 `link05` | 334 正式 RV musl 和 LA glibc 在第 8 条断言后退出 137，LA musl 打印 12 条断言和 Summary 后退出 137。334 联合独立轮两组 glibc 退出 137，四组 `link05` 均通过。原时间窄测另捕获 RV musl 控制的 `tms_utime=10` 初值失败，槽位扫描候选四组均 12 条并退出 0。[正式检查点](../../logs/run/ltp-supported-release-EwNLLlce/formal-334/checkpoint) · [阶段区间和实际退出](../../logs/run/ltp-times03-phase-observer/README.md) | 最终候选的 RV 串行单例及 674 项整组均恢复 `times03`，并行整机保留原 Summary 截断。[RV 串行组序](../../logs/run/ltp-337-writeback-publication/times03-rv-full-337/verdict.json) 后续继续用 8／30 秒原时限归因整秒相位和退出开销。[各阶段区间](../../logs/run/ltp-times-cputime-precision-final/observer/results.json) | 保留所有原断言、正常退出与 p3 空闲计数，在同样单项时限内完成。 |
| P1 性能 | LTP 进程枚举固定开销 | 双架构单核 `/proc` 三种负载的中位数下降 77.1%–87.8%，候选四核 `linux_systemtest` 通过。已核对原生盘分区、探针 ELF 和 QEMU 参数。[原样本](../../logs/run/ltp-proc-root-experiment/results.md) | 在 334 项联合候选复验原断言、子进程回收及组间清理。[联合候选](../../logs/run/ltp-334-combined-performance/validation.md) | 保持进程身份、目录偏移和回收，所有已通过 LTP 项保持原结果，按整机次序复验预算。 |
| P1 性能 | `times(2)` 与进程记账的槽位扫描 | `f16fdf5c…` 双架构客体调用中位耗时下降 78.5%–89.2%，双架构原生与四组合原用例通过。后续 `dc703e80…` 直接读取单活锚点所在任务组，宿主 17 项通过，稀疏任务锁从 7 次降到 1 次。[双架构客体回执](../../logs/run/ltp-times-accounting-scan/guest/results.md) · [原用例实际结果](../../logs/run/ltp-times-accounting-official/pair/verdict.json) · [直接读取候选](../../logs/run/ltp-times-current-group/README.md) | `dc703e80…` 在原生六格中五格下降 16.1%–42.5%，LA 稀疏单轮回退 5.5%。`99430bf8…` 已移植至精确记账基线，宿主 17 项通过，双架构原性能与原 LTP 待复验。[重基候选](../../logs/run/ltp-times-current-group-precision/README.md) · [逐样本](../../logs/run/ltp-times-current-group/native/run-pZMjuzWx/verdict.json) | 等价输出、有效错误返回、子进程回收以及相同盘面下的客体耗时。 |
| P1 兼容 | CPU 记账精度 | `1f4e9e6a…` 累计实际用户态及系统态区间，聚合后换算 USER_HZ。宿主原函数模型中，跨周期点的 0.9 ms 用户时间从旧值 10 校正为 0，退役、迁移和回收通过。[实现、原始命令和冻结源码](../../logs/run/ltp-times-cputime-precision-final/README.md) | 控制和候选的双架构单核及候选四核原生 ABI 六次退出 0，1 秒睡眠系统计账均为 0。原 LTP 候选 12 次均退出 0，控制 RV musl 在 Summary 后退出 137。原 lmbench 空系统调用对照已入队。[原 LTP 结果](../../logs/run/ltp-times-cputime-precision-final/focused/pair/verify.log) · [原生结果](../../logs/run/ltp-times-cputime-precision/native-probe/run-ZreZNbr6/verdict.json) · [lmbench 输入](../../logs/run/ltp-times-cputime-precision-final/syscall-overhead/README.md) | 保持调度周期、原 8 秒时限、`times` 和 `/proc` 单位，核对退出和子进程累计。 |
| P1 性能 | 原生共享映射日志写回 | `7e7d46c1…` 将 4 KiB 映射页写回从四次日志事务合并为两次。原函数宿主夹具中，单页经四次继承映射写回的模拟设备块写由 104 降到 68。保持 ENOSPC 已写前缀、共享别名和 p3 分派。[冻结源码与原命令](../../logs/run/ltp-times-native-mmap-batch/README.md) | 双架构原生 fork/wait 与最后解除映射对照已入队，随后按精确记账原用例结果核对退出区间。 | 保持共享页、空间不足和日志回收语义，实测子进程退出与原 LTP 8 秒边界。 |
| P1 性能 | 用户态返回开放入口 | `e99212ac…` 按原页表锁检查和发布活动 CPU，入口开放时省去必不使用的等待登记。提取原函数的宿主试验中，每 10 万次开放入口的任务锁由 20 万次降到 0，八类关闭与 IPI 交错通过。[源码与锁计数](../../logs/run/ltp-mm-user-enter-open/README.md) | 同底盘原 lmbench 空系统调用四格已入队。随后按实测补双架构四核服务、线程、同步和 exec 回归。 | 保持 VM 暂停、TLB 同步、原子活跃位及原用例，量化任务锁精简的客体收益。 |
| P1 兼容 | 账户与凭据、FIFO | 236 项原观测中 `nobody` 查找涉及 11 项，其他账户和凭据准备涉及 3 项，FIFO 或节点创建涉及 7 项。两类都在四组合重现。[共因账本](../../logs/run/ltp-f7ly-linux-checklist-BAbl5iRm/observations/summary.txt) | 按首个真实失败推进账户解析、凭据语义和 FIFO 端点生命周期。兼容性线负责接口与原测试准入。 | 四组合进入原主体，核对权限、errno、阻塞、释放及 p3 恢复，保留旧通过位置。 |
| P2 | VFS、socket、内存映射、等待与定时器 | 旧项已有文件标志或路径 7 项、socket 6 项等共因。265 项候选记录了 `accept01`、`fcntl13` 和 `mmap06` 的四组 errno 差异。[旧项观测](../../logs/run/ltp-f7ly-linux-checklist-BAbl5iRm/observations/summary.txt) · [新项证据](ltp-batch-expansion.md#第三轮已完成四组合首扫) | 优先修复能恢复最多真实断言的同类语义。按盘内前提继续筛查尚未运行的原命令。 | 同一变更四组合对照原参数、退出和断言，覆盖相关成功与错误路径。 |
| 发布 | 同一冻结候选的功能与性能 | 已盘点 1411 个 `syscalls` tag，另有 66 份清单中的 2641 个不同 tag／命令对。历史三方 28 格由 `memory-fork` 和 `lat_proc` 组成。[账本范围](../../logs/run/ltp-f7ly-linux-checklist-BAbl5iRm/README.md) · [性能门槛](linux-candidate-performance-roadmap.md#起点与验收门槛) | 在同一候选上完成正式十一套件、适用三方性能矩阵与线上回执绑定。 | 对可比场景达到 F7LY 发布底线，报告与 Linux 的差距。保留官方原评分、组序、盘面以及缺失参照。 |

## 更新方式

- 每次新的独立轮、整机回执或定因结果落地，更新对应行的源码 SHA、架构/libc、首个失败和证据链接。新证据影响排序时，将上一次结论保留在原收据。
- 先处理会中断整组或让已通过用例回退的问题。其余按可能恢复的原断言、影响用例数、实测整机耗时和额外回归成本排序。单项有升有降时，核对受影响原负载、长尾和整机余量。
- 将准备、装载、主体、回收的耗时和退出分别记录。宿主请求计数与客体墙钟均保留各自的口径。可比输入复用固定 F7LY/Linux 数据，缺参照的格保留待测。
- 性能工作使用私有快照和独占采样。启动器、正式清单和线上恢复由并行线维护。涉及共同代码时按文件和依赖交接。[并行开发约定](ai-parallel-development.md)
