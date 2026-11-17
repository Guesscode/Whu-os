# ADR 0007：模仿 F7LY 的后续开发顺序

状态：开发方向已采纳并分批实施；批次进度见[实施计划](../plans/f7ly-followup-implementation.md)。日期：2026-11-17。

## 背景

WHU-OS已接入双架构basic、BusyBox、Lua与完整libctest脚本；本路线开始时的
主要缺口是共享地址空间线程、futex和socket。P2已完成约定验收；可写文件容量与语义仍不足以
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

P1/P2早期生命周期收口采用以下实现约束：exec准备files副本，只有成功提交才脱离共享表；
pipe在用户结果复制完成前仅预留槽位，避免发布后按fd回滚与并发复用发生ABA。
调度预留持有mm引用，最后live task负责可睡眠的映射清理，最后引用仅做不可睡眠析构。
exec最后live判断与换mm在不可调度区衔接，OFD/旧files释放延后；等ticket时服务既有远端fence应答。
这些早期修复当时保留同mm串行模型，未开放线程组、futex或新文件后端；后续变化见下文。
当前验证结果以状态表为准。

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
  据此细化P3批次，不降低P2真正同mm并行门槛；PR #8只实现下述初始切片。

G0这份决策当时只增加必须验证的错误/生命周期路径，未改变ABI；后续P2和PR #8另行实现。
Linux-user工具限制与
原盘默认布局缺libgcc_s的资源问题单列，参考运行不计WHU成绩，也不借工具链库补官方盘。

G1当时采用最小单成员组：每个task持一页TGID/ref附件，失败构建及最终回收做纯内存put，
exec不换group；父关系仍由p.parent/wait_lock唯一维护。共享mm/files/fs/sighand不共享group。
用户TID保留在p.pid，64位cookie独立单调分配，供scheduler复核与sleep owner实际消费，
不新增成员索引、group自旋锁或task引用框架。代价是每个存活/待回收task增加一页；
当时将多成员计数、发布屏障及延后摘除留在G2/G3，不能把G1附件当作完整线程组。
Linux身份查询与proc/prlimit/信号来源迁移访问器，原self-only权限和clone拒绝组合不变。
组与cookie的生命周期由失败、exec、槽复用、原生及多核实际消费者共同验收；
host锁模型仅验证生产锁代码的拥有者和等待机制，不代替guest与平台回归。

P2后续采用每task独立supervisor trapframe槽，不再在固定TRAPFRAME上重绑不同task。
页表短锁只保护PTE、权限和逐页用户复制；可睡眠VM事务锁串行VMA/brk/快照及I/O，
事务期间临时暂停同mm用户执行。用户复制不等待VM事务或用户暂停门，避免与pipe、
OFD及inode锁形成环；可失败写回以复制序号复核后才提交撤映射，远端TLB确认后回收。
代价是保留有界trapframe虚拟地址区及显式双层锁序；真正并行的效果必须经双架构guest验证。

组exec先在安全返回边界可恢复地静止peer，再稳定整个旧mm，覆盖无THREAD的外组共享者。
当前native映射引用禁止截断，已存在文件块不会消失；因此提交前执行可失败flush与
lookup-only预检，提交后真实清TID，再对现有块做无分配覆盖写回。这保留失败exec的旧组，
也不遗漏清TID对文件SHARED页的晚写入。外组可在内核中继续退出，因此无分配写回仍须
复核copy_seq，并在同一PT临界区减少live、判定最后归属及撤映射；仅持VM锁和用户gate不够。
文件/缓存最后put继续放在PT锁外。稀疏扩展在可失败flush时为映射区分配块，再预检，
因此提交后仍仅覆盖已存在块。该证明限当前native后端及既有物理I/O错误模型，
不自动扩展到未来可写ext4。上述P2源码与约定验收均已完成，实际覆盖及限制分别见计划和状态表。

可恢复静止还须区分内部生命周期请求和真实信号。等待调用释放栈帧资源后用内部重入续接，
保留原期限、临时mask及必要的私有poll输入；正常返回或task退出统一回收保存状态。
因此失败exec不会把内部暂停变成用户EINTR，真实信号原有SA_RESTART与remaining规则保持。
进程统计也迁移到组/mm真实归属：线程数来自组，VM/RSS从pin住的mm已发布值读取，
新exec根在公开前准备统计。它们是P2现有消费者的正确性收口；后续futex接缝见下文。

PR #4的DONTNEED采用受限匿名VMA恢复：初次mmap仍eager，显式discard后才允许合法缺页补零，
以原VM事务/PT短锁和TLB回收链实现真实RSS回收。不用原位清零冒充回收，也不开放任意Linux空洞。
fork、mprotect、用户复制与两架构取指按同一VMA权限处理；40字节VMA用内部bitfield记录资格，
保持既有内核栈快照大小。代价是保留有限页表缓存及明确的匿名子集，不扩展文件/SHARED advice。

PR #7保留测试目标、替换旧runtime测试钩子：公开测试与私有PREPARE/COMMIT切点分开，
切点仅由runner在离线源码副本注入，不在产品内核保留syscall或测例分支。
跨独立mm的SHARED控制页与有界ack保证确实命中生命周期；模拟预提交EIO不当成设备故障。

PR #8初始futex切片保留当前P2模型，仅接入WAIT/WAKE及BITSET、原期限和clear-TID唤醒。
长期key使用mm/VA或原生SHARED的inode/字节偏移；等待期间pin mm或OFD，避免用可回收PA
标识长期队列。初次比较/入队由短VM事务与futex→PT锁关闭竞态，WAKE/清TID不取VM事务，
以免exec持旧mm事务等peer时互锁。清TID的4字节release写与普通key唤醒选择同处临界区，
PT解锁后才进入task唤醒链。

内部暂停不能像真实信号一样销毁等待：为每task分配至多一页持久节点，EQ513/STOP保留
队列和期限；暂停中的WAKE或到期结果留在节点，ABORT/CONT后消费。统一wait reset先摘队，
在task/关系/PT锁外释放key pin，再由公共路径释放页；COMMIT终止peer也走该清理。
代价是一页/实际等待task及有界线性队列扫描，当前不作性能收益声明。
定时真实信号返回EINTR，避免用SA_RESTART延长相对期限；不定时沿用ERESTARTSYS。
C250初始切片未包括REQUEUE；其完整平台有4个musl条件变量旧PASS回退，
14项增益不能代替零回退门槛，该C候选未获放行。用户据此批准仅补最小3/131，D250现已实现：
短VM事务稳定源/目标key，锁外预取目标引用，futex→PT下完成wake/迁移，锁外归还旧pin。
same-key允许且仅计数，不重复迁移；a3解释为低32位整数，计数分别比较避免相加溢出。
保持原WAIT参数、channel/bitset和deadline，只更新当前key/pin，避免内部恢复回到旧队列。
公共、扩展生命周期、原条件变量窄测及完整平台约定验收已完成；
实际源码、逐身份结果与限制统一见[测试表E73](../spec/official-test-status.md)。
robust、内部取消信号、完整pthread及bench/lwext4方案仍待审阅，不因本次小范围批准自动实施。

QEMU9.2.1公共探针及真实exec/STOP切点覆盖已单独记录于计划；私有观察overlay只在离线副本，
模拟EIO只证明可恢复ABORT，不证明物理故障注入。C250完整平台失败与增补后的新快照
验收分别记账。D的完整平台逐身份对照另有证据，不以窄测倒填；原5秒、官方盘与有效断言不变。

旧[ADR 0006](0006-linux-compatibility.md)描述阶段 0—10 的实际行为；本 ADR
记录后续路线、P1/P2生命周期、G0合同及初始futex决策。未实现能力在spec中标为目标，
专项已通过与完整平台已验收分别记录，不把目标写成当前能力。
