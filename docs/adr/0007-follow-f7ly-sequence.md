# ADR 0007：模仿 F7LY 的后续开发顺序

状态：开发方向已采纳并分批实施；批次进度见[实施计划](../plans/f7ly-followup-implementation.md)。日期：2026-11-16。

## 背景

WHU-OS 已接入双架构 basic、BusyBox、Lua 与完整 libctest 脚本；当前 libctest
未全通过，主要缺少共享地址空间线程、futex 和 socket。可写文件容量与语义还不足以
承载 iozone、lmbench、UnixBench。实际通过数只见[状态表](../spec/official-test-status.md)。

查看本机 F7LY Git 历史，选择其**推进顺序**作为参考：2025-06-15 的
`8ff482c2` 等提交接入 libctest；06-23 的 `1b03e5a0` 开始 futex；06-29 的
`180f4c28`、`2974c51e`、`98b38dcc` 调整文件表、共享 VMA 与 clone；07-11/12
的 `c0355859`、`17881f52`、`7c39b6a5` 引入 lwext4/fs2 并逐步接通。
这些提交并非同日完成验收：`98b38dcc` 标为 untest，`7c39b6a5` 标为部分初始化。
F7LY 在 basic 阶段已有早期 ext4 代码；fs2 是后来的替换。提交作者日期和分支
合并顺序也不总一致，历史只能说明工作方向，不能证明功能通过。

## 决策

模仿 F7LY 的**先跑真实负载、用失败驱动接口，再补线程同步和大容量文件系统**的节奏。
WHU-OS 的具体顺序为：固定现有基线与原断言 → fd/进程引用接缝 → 共享 mm 与
线程组 → futex/robust → 已有文件接口补全与定位写/截断/同步 → 接入上游 C 版
lwext4 可写后端 → 真实文件负载 → 单独实现本机 socket。每批完成专项后回归
basic、BusyBox、Lua 和 libctest，不能把后续批次的成功倒填前批成绩。

现有 `pread64`、向量 I/O、原生 rename、只读 ext4 与 FAT16 不重新实现。
F7LY 的 C++/EASTL、内存分配、VFS、网络模型和可疑的早期 futex 代码不直接移植；
仅核对其调用关系与缺口，所有算法和锁顺序以 WHU-OS 当前 C 内核、双架构现场及
实际测例为准。磁盘格式由上游 lwext4 负责，WHU-OS 实现块设备和 Linux ABI 接线。

原有[两线合作草案](../plans/next-stage-linux-compatibility.md)保留为接口和资源细节，
实施优先级由[后续代码计划](../plans/f7ly-followup-implementation.md)确定；
功能目标见[下一阶段规格](../spec/next-stage-functional-contract.md)。

## 后果

- 线程/futex 可在当前原生/FAT/只读 ext4 上验收，不以新后端作为前置条件；
  lwext4 的独立后端研究也可提前进行，但公共接线等 fd 引用稳定后实施。
- 引入共享 mm 会影响 VM、trapframe、exec、信号、fd、cwd 和 TLB；必须先满足
  生命周期与并发验收，不能只让 `clone` 接受更多 flag。
- 可写 ext4 解决容量和名称问题，不自动解决 libctest 的线程/socket 失败。
  新文件负载要按原脚本与真实文件内容判断，不以可启动或返回 0 代替。
- 本决策不更改现有官方盘只读保护、两设备提交契约或已有测试状态。

## 被保留的边界

P1/P2生命周期收口采用以下实现约束：exec准备files副本，只有成功提交才脱离共享表；
pipe在用户结果复制完成前仅预留槽位，避免发布后按fd回滚与并发复用发生ABA。
调度预留持有mm引用，最后live task负责可睡眠的映射清理，最后引用仅做不可睡眠析构。
exec最后live判断与换mm在不可调度区衔接，OFD/旧files释放延后；等ticket时服务既有远端fence应答。
这些修复保留同mm串行模型，不提前开放线程组、futex或新文件后端。当前验证结果以状态表为准。

G0取证后冻结线程组路线的进一步约束，详见[目标规格§1](../spec/next-stage-functional-contract.md#1-共享资源线程组与-clone)：

- 先让单成员普通进程消费group身份与内部稳定cookie，再开放THREAD；用户TID可因
  de_thread变为原TGID，不能兼任sleeplock拥有者或scheduler槽复用身份。
- group只管理组身份、成员/父子关系与组状态，不替代各task持有的mm/files/fs/sighand引用。
  复用wait_lock→p.lock，保留可睡眠释放在锁外与无睡眠纯内存析构的既有边界；
  非leader的延后摘除/防槽复用在G3交付，不为G1引入无人消费的task引用框架。
- clone遵循原ELF和legacy Linux参考，不能套用clone3的退出信号限制，
  或照搬F7LY对坏parent-TID目标的EFAULT回滚。组exec保留可返回失败前不终止peer的合同，
  非leader身份移交单独验收；可恢复静止/写回协议在G4实施前必须闭合。
- 原消费者证明WAIT/WAKE不足：musl需要REQUEUE，glibc需要WAIT_BITSET；
  robust还需要查询100，取消需要定向调用与SI_TKILL/发送者TGID。
  据此细化P3批次，仍不提前开放P3或降低P2真正同mm并行门槛。

这份决策增加后续必须验证的错误/生命周期路径，没有改变当前ABI。Linux-user工具限制与
原盘默认布局缺libgcc_s的资源问题单列，参考运行不计WHU成绩，也不借工具链库补官方盘。

G1采用最小单成员组：每个task持一页TGID/ref附件，失败构建及最终回收做纯内存put，
exec不换group；父关系仍由p.parent/wait_lock唯一维护。共享mm/files/fs/sighand不共享group。
用户TID保留在p.pid，64位cookie独立单调分配，供scheduler复核与sleep owner实际消费，
不新增成员索引、group自旋锁或task引用框架。代价是每个存活/待回收task增加一页；
后续多成员计数、发布屏障及延后摘除仍在G2/G3，不能把此次附件当作完整线程组。
Linux身份查询与proc/prlimit/信号来源迁移访问器，原self-only权限和clone拒绝组合不变。
组与cookie的生命周期由失败、exec、槽复用、原生及多核实际消费者共同验收；
host锁模型仅验证生产锁代码的拥有者和等待机制，不代替guest与平台回归。

旧[ADR 0006](0006-linux-compatibility.md)描述阶段 0—10 的实际行为；本 ADR
记录后续路线、P1/P2生命周期与G0合同决策。未验收能力在spec中均标为目标，不写入当前ABI能力表。
