# ADR 0007：模仿 F7LY 的后续开发顺序

状态：开发方向已采纳并分批实施；批次进度见[实施计划](https://github.com/sevailen/Whu-os/blob/5bd0604392247698a649c4f132ba6460e9f3b70d/docs/plans/f7ly-followup-implementation.md)。日期：2026-11-17。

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

原有[两线合作草案](https://github.com/sevailen/Whu-os/blob/5bd0604392247698a649c4f132ba6460e9f3b70d/docs/plans/next-stage-linux-compatibility.md)保留为接口和资源细节，
实施优先级由[后续代码计划](https://github.com/sevailen/Whu-os/blob/5bd0604392247698a649c4f132ba6460e9f3b70d/docs/plans/f7ly-followup-implementation.md)确定；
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
LM1-A沿用该协议补pselect6的三组LP64位图，和ppoll共享原期限/mask/暂停等待循环，
就绪映射、输出顺序、三集合计数及EBADF单独按select合同处理。当前固定fd表按NOFILE裁剪nfds，
不扩容量；每次probe以临时OFD引用保护后端，睡眠/exec暂停只保存私有位图页。
这样linux_wait_reset仍只释放私有页，不向其持spinlock调用者引入可睡眠的fileclose。
代价是并发close/复用按下一次probe观察当前槽对象，等待期间不保证原OFD身份；
真实EOF/错误就绪与PRI异常分开，不用“except有事件”代替普通管道就绪。
进程统计也迁移到组/mm真实归属：线程数来自组，VM/RSS从pin住的mm已发布值读取，
新exec根在公开前准备统计。它们是P2现有消费者的正确性收口；后续futex接缝见下文。

PR #4的DONTNEED采用受限匿名VMA恢复：初次mmap仍eager，显式discard后才允许合法缺页补零，
以原VM事务/PT短锁和TLB回收链实现真实RSS回收。不用原位清零冒充回收，也不开放任意Linux空洞。
fork、mprotect、用户复制与两架构取指按同一VMA权限处理；40字节VMA用内部bitfield记录资格，
保持记录大小，后续P3将整表快照移到分配页。代价是保留有限页表缓存及明确的匿名子集，不扩展文件/SHARED advice。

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
robust、内部取消信号与lwext4两线方案随后已审阅，本批P3.2—P3.4继续实施；
完整pthread及bench是否满足验收仍按实际结果判断。

本批P3.2沿用当前PT/VM分工：每task保存LP64 robust用户指针，退出在clear-TID前有界读取，
持futex→PT短锁用32位CAS处理owner-death，既稳定映射也避免覆盖其他CPU用户态新写入的主人。
清理不取VM事务，因为exec持旧mm事务等待peer退出；当前执行者在de_thread改号前保存原TID。
这不同于仅做copyin/copyout的非原子更新，也不要求新的HAL、线程对象或可写ext4。
本批P3.3复用现有信号帧、mask、重启与SI_TKILL路径，仅增加libc定向32/33，
进程定向实时发送、高位137等待和完整实时队列继续拒绝。两个内部信号只提供合并pending，
不因取消消费者需要它们就宣称实时信号模型完整；专项与原消费者结果分别记录。
原glibc线程入口的MAP_STACK提示原先被白名单拒绝，P3.4按Linux无操作提示接收，
不改变栈增长或资源模型。原musl取消点清单包含不应取消的shm_open，标准目录缺失会进入
可取消的诊断输出；运行器统一准备真实`/dev/shm`，按现有目录身份/拥有权清理合同回收。
这属于原调用链与环境闭合，不添加新的共享内存后端，不按测例名改变内核行为。
F3已完成当时的约定回归，具体逐身份结果见历史E74；该快照的786/868不代替本轮最终成绩。
原动态TLS取证确认mprotect分段准备先撞到RV32项/LA31项VMA容量，后续大malloc失败另记。
用户批准完整P3后，沿原合作计划第11节扩为每mm64项；每表2560字节，mm_context仍以静态断言
限制在4096字节页内。task内核栈实际为两页8KiB，两份扩容数组会占5120字节；因此将三项
映射syscall的候选/旧表各放一个有界分配页，为嵌套调用保留栈余量，不扩大内核栈。
两页在新引用及VMA/PTE变更前准备，第二次失败先归还第一页；其余返回路径统一释放两页。
代价是每个准备事务需要8KiB临时物理内存及新的ENOMEM路径，同mm仍由原VM事务串行。

最终退出、成功exec及失败fork回滚不分配整表快照，沿原表在PT下撤页并关闭匿名补页资格，
再逐项PT下摘记录、锁外释放引用。这样保留OOM下的最终回收，也不让copy路径在锁外释放期间
重建已撤页。32MiB brk/单次mmap上限、eager初始映射及现有文件边界均保留；没有引入lazy、
buddy或匿名SHARED。本轮原动态TLS双架构窄测已通过，完整清单及入口仍须绑定最终快照回归。

glibc动态取消在注册32号处置后、发出取消信号前会寻找libgcc_s。继续追踪发现只读块请求
首轮未完成就yield，在忙循环peer存在时会使每512字节等待放大至约100ms，私有同条件A/B
已测得此因果。采用请求开始后至多1ms短轮询、之后保留yield的最小修复；原2秒超时、真实
used completion、状态和长度校验以及只读合同不变，不以返回成功或改变runner期限绕开失败。
代价是短时间占用CPU轮询；慢请求仍协作等待，不借该修复声称调度或文件系统性能普遍提高。
修复后双架构动态取消A/B均到达明确缺libgcc_s输出，继续记FAIL；不补工具链库、不改官方盘。
static取消点的非阻塞join断言还有G0历史RV原同ELF Linux-user参考复现，已与当前盘提取SHA绑定；
该参考采用QEMU-user8.2.2直接entry，不计本轮WHU成绩，也不外推LA已有同ELF对照。
宿主Linux/glibc2.39同源重编译失败另作补充，均不能把原身份改计PASS。
库契约、缺库与未支持功能分别保留；本轮最终完整清单788/868、产品入口19/19及规定回归已完成；每架构4个glibc取消原身份仍FAIL，完整P3总门槛保持未完成，具体证据与后续闭合在E75和原计划第11节。

QEMU9.2.1公共探针及真实exec/STOP切点覆盖已单独记录于计划；私有观察overlay只在离线副本，
模拟EIO只证明可恢复ABORT，不证明物理故障注入。C250完整平台失败与增补后的新快照
验收分别记账。D的完整平台逐身份对照另有证据，不以窄测倒填；原5秒、官方盘与有效断言不变。

旧[ADR 0006](0006-linux-compatibility.md)描述阶段 0—10 的实际行为；本 ADR
记录后续路线、P1/P2生命周期、G0合同及初始futex决策。未实现能力在spec中标为目标，
专项已通过与完整平台已验收分别记录，不把目标写成当前能力。


## P3展开资源交付补充（2026-11-19）

原glibc动态取消需要`libgcc_s.so.1`，并在发送取消信号前请求真实强制展开支持；官方盘缺库
不是可以用内核返回成功代替的能力。本轮用户已批准把固定GCC13.2的C unwinder源码作为
launcher的用户态运行依赖交付：仅3个真实编译单元及其完整头文件/许可闭包，不复制工具链
二进制，不接C++内核或新的HAL。保留Linux信号帧处理、DWARF/FDE、强制展开与C personality，
采用原上游符号版本分配；算术helper与C++personality仍不在该资源合同内。

默认盘容量仍服务原生回归，只有安装linux_libctest时才安装依赖；源码和工具/ABI摘要进入
构建身份，编译、校验、补零完成后原子发布成功标记。缓存必须同时匹配来源、工具和产物，
失败/缺标记/损坏需重建；离线make all不下载依赖，不依赖隐藏文件。
为满足既有native mmap首次文件跨度，仅补共享ELF尾部零并核对PHT/ALLOC/CFI不变，
不扩大native EOF语义或文件系统容量。代价是启用launcher的辅助盘多占实际运行资源空间。

加载继续由原glibc完成，环境和原脚本不改；按真实默认搜索路径建立可清理的普通链接。
不在lower同名的/glibc/lib下隐式制造当前unlink合同无法删除的upper目录。
这保留通用文件接口、已有对象借用、失败清理与活后代defer，根库本身作为安装资源持久保留。

剩余非阻塞join取消断言不能靠调度或clear-TID延迟规避：原glibc在TID为零时跳过可取消futex
等待及主动取消检查，后续清理仍可能使用普通系统调用；POSIX要求pending取消在该取消点返回前处理。双架构原static ELF的QEMU9.2.1
Linux-user参考已复现同一断言，dynamic参考也观察到相同断言；参考不计WHU原runner通过。
F7LY实际参考快照没有展开库部署方案，glibc通过注释无对应成绩支撑，不作为豁免断言的理由。
本轮最终产品实测与原P3总门槛状态统一见测试表，不由资源接线单独推断阶段完成。


## P3分开交付决策（2026-11-19，已批准）

P3内核能力与规定回归已有E76/E77证据；E78又核对四份原代码及双架构1/4CPU三场景，
原glibc零TID join分支的表现与上游BZ33717一致。继续改调度或clear-TID不能替代用户态取消检查，
原static ELF也不会因单独升级共享库而改变已编入的分支。

据明确批准，将P3分为内核功能交付、原库符合性与原线程身份验收：内核功能子阶段收口完成；
后两项继续未完成，四个原取消点FAIL与792/868保持。这样能明确已交付能力及后续责任，
同时保留原断言、分母和未通过事实；不替换原库、修改官方盘或豁免测例。
本次为文档状态登记，没有新的产品源码或客体实跑。后续原库修复及其他阶段均需按各自范围推进。

## P4原入口诊断与保留原库缺陷（2026-11-19）

用户选择保留P3四项原glibc缺陷并转入P4；内核子阶段已收口，原线程身份验收仍未完成。
P4首批按合作计划只交付原libcbench失败基线，复用已有文件接口，不提前引入lwext4接线或性能机制。
原因是原程序可能忽略子项退出、线程创建和stdio短完成，脚本0不能证明原工作量完成。
工具在私有快照生成launcher与普通生命周期/资源记录，产品内核和原盘字节保持，观察窗未闭合项明确保留。
后果是新增8次诊断证据及108条逐项账目，不增加官方PASS；初始栈、RV clone ABI、VMA容量和文件资源
按真实调用分别提出后续修复，不能用扩大所有资源、缩减原负载或拼接诊断结果替代验收。
契约见[负载运行器](../spec/workload-probes.md#libcbench私有诊断)，状态与后续范围见
[合作计划第14.6—14.7节](https://github.com/sevailen/Whu-os/blob/5bd0604392247698a649c4f132ba6460e9f3b70d/docs/plans/next-stage-linux-compatibility.md#146-p40首轮诊断与续接2026-11-19)及[测试表](../spec/official-test-status.md)。


P4续接以原负载证据修正资源前提：Linux初始栈512KiB、legacy clone原SP，
VMA按需分段、最多8192项；匿名PRIVATE/NONE可保留128MiB以支持glibc裁出64MiB arena。
128项中间版本只满足50并发，原2500未join负载仍会忽略mmap失败，因此不能以27计时或退出0验收。
文件容量不足由B既有C后端的公共接线解决：辅助盘p3、可递归任务锁、真实引用及块层raw写租约；
不移动官方盘或修改原程序。扩容有显式上限与OOM，文件映射/exec暂不开放到新后端。
具体运行验收在P4计划与统一状态表，源码接入不代表通过。

任务表仍保留64槽。原2500次创建曾因可运行线程未能及时退出而出现真实EAGAIN，
因此在THREAD发布后、以及接近满表时的有效futex唤醒后于锁外交接CPU；不扩大任务表、
补join或强行回收活任务。该决策调整运行时序，需保留满表/OOM与原5秒回归，不据此宣称性能收益。
后端可重试的磁盘写失败若被库转为ENOSPC，由公共适配读取保留错误并返回EIO；
正数短写与同步错误保持，B后端和固定上游源码不改。

最终平台发现，默认512KiB使原libctest真实调用100KiB的setrlimit，旧只读策略因此造成setup回退。
补入有实际消费者的组内soft/hard栈限额：THREAD共享、其他clone复制、exec保留并按soft构造新栈；
不撤当前映射、不限制自行mmap的线程栈、不扩其他资源或跨组权限。拒绝硬上限回升，
坏old输出不提交，原runner/评分器不改。后续同源原身份及原评分对照已零回退完成，旧失败整轮不抹去；具体版本见统一测试表。


## libcbench默认入口与挂载所有权（2026-11-21）

用户批准P4.3建议后，新增单一`linux_libcbench`启动器，复用现有syscall、p3和libctest的
有界/proc闭合方法，不引入通用容器/进程组模型。选独占新建`/tmp`而非覆盖已有目录：
确保库的真实tmpfile使用足够的可写资源，又能按目录身份清理，不隐藏之前套件留下的资源。
所有权不明、活后代、卸载/清理失败均中止提交；牺牲异常情况下的后续覆盖以保持串行边界。
保持原脚本/ELF/27次调用和原libctest预算。计时输出合同与工作量诊断分开，
不以0退出、smaps零值或诊断计时宣称性能；线上总时限未有数值来源，另记本地整轮耗时。
实现契约见[提交入口](../spec/platform-submission.md)，验收随[统一测试表](../spec/official-test-status.md)更新。


## iozone的真实共享机制与装载依赖（2026-11-21）

原ELF导入和四组合原轨迹已证明：并行iozone消费SysV IPC_PRIVATE，而不是候选匿名MAP_SHARED。
用户已批准最小194—197段对象、fork/exec/退出生命周期；不顺带引入命名IPC、消息、信号量或网络。
段帧属于独立对象，PTE只引用；RMID与最后附接分离，避免别名/fork提前释放或未RMID的伪自动销毁。
未提供真实共享对象key前，SysV非PRIVATE futex明确拒绝，保留后续范围调整入口。

原动态iozone及原cwd的数据容量要求消费B的exec pin/PRIVATE页源与p3。公共exec让native事务只包围
native句柄，避免持日志预留再拿可写卷锁的倒序；执行引用交给既有exe_file生命周期。
初版EOF取整内限制已被原glibc的1257296字节映射请求证实不足。现接真实EOF洞/SIGBUS，
以含洞原pin期间禁止改变大小维持eager模型；append/越界write/truncate经卷锁检查所有别名，
不修改原库文件或把EOF页伪造为零页。SHARED及可变EOF页缓存仍不开放。sync81必须同步各真实可写缓存，不能把旧native-only sys_sync当全局实现。
原模式11/12的工具能力限制、候选源码与当前平台已验收成绩分开，不以原shell0降低完成门槛。


iozone产品入口选择独占空p3、逐字节复制必要原资源后挂到原libc工作目录，
以满足真实容量和动态装载依赖，保持原脚本/cwd/argv；不在内核添加按测试名称路由。
新增后代关闭后按身份清理，未知后代或卸载失败中止后续组，借用路径/非空卷保留。
默认提交把两组iozone排在libcbench后，沿用现有watchdog与无输入关机；
输出验证明确保留原ELF的向量模式unsupported和stonewall语义，不以shell0或聚合吞吐冒充全通过。

## PR13文件部分的独立整合（2026-11-23）

用户批准先合入已验收P4/iozone，再分项处理后续PR。本批消费PR13的后端与公共符号链接提交，
使用已合并#11的公共files/fs、p3挂载与路径解析，不引入该PR的回环socket或额外运行模型。

采用真实目录项与inode元数据：后端stat/unlink不再通过只能打开普通文件的接口推断类型；
公共解析器负责逐分量跟随链接，readlink/lstat及unlink/rename保留最终链接自身的身份。
已有名字创建返回EEXIST；长链接目标分配/写入失败时回收本次目录项/inode，并平衡上游writeback状态。

这关闭可写ext4的一个真实文件语义缺口，但不开放文件SHARED、可变EOF页缓存、懒缺页或网络。
普通链接不能改变exec对无shebang文本的ENOEXEC合同，也不能让multicall ELF在缺少子命令参数时成功。
两架构公共接口、冷启动持久化及后端错误合同须先验证，最终候选再对照原六组逐身份结果。

来源为GitHub PR #13的`ae6be141`、`2cc80cda`；本批保留其算法与来源，不把队友实现写为独立重写。
验证期间远程已用`4b3e88e`加入相同后端，并加入构建兼容修复与B的交接；本批保留这些依赖，
只差量交付尚缺的公共文件接线。#13/#14已由作者关闭，网络后端仍按交接单独核验，
不因参考PR包含两个功能就共同合入。

新基线与固定快照的执行代码、原生/FAT分区和展开库已逐项绑定；完整ELF的调试信息和
p3格式化时间/未使用hash seed差异单独记录。固定快照完整实跑与后续构建绑定分别保留，
不把绑定说成重新运行，也不豁免原FAIL。具体源码、命令、环境与证据见[整合计划第9节](../plans/iozone-public-integration.md)。

## LM2-R只读文件共享页（已采用）

LM1-A后的原消费者诊断证明：官方只读ext4文件的4KiB只读SHARED请求真实失败，
原程序忽略worker失败后仍可退出0。决定先扩该不可写源的共享页所有权，保留现有eager模型；
以稳定文件/页偏移身份和明确引用维护独立open/fork，而不是放开flag后走PRIVATE或原生inode路径。
理由是它能直接闭合已验证消费者，又不要求同时引入B后端写回、截断一致性或可睡眠文件缺页。
后果是新文件种类的填页、拆分、mprotect、TLB回收、exec和失败回滚必须全部接线并验证；
尚不能据此宣称lat_pagefault或完整lmbench通过。F7LY共享FileVmObject/页表引用只作机制对照，
其PRIVATE clean缓存与SHARED对象分开，不迁入C++对象体系或预读机制。
实现采用独立128页只读表和睡眠锁串行冷读，key为固定卷read/ctx/capacity/UUID、inode号及页偏移。
缓存项持file身份引用，各准备中/已安装PTE持页引用；TLB确认后摘项，锁外释放最后页和file。
原生共享表与B的可写后端保持原合同。代价是不同只读页的冷加载也串行，最多512KiB；
不以此宣称性能收益，扩大并行度须另有测量。Cached读取原子计数，避免统计路径等待睡眠锁。
当前源码与验收分别见[原计划](../plans/lmbench-original-workload.md#lm2-r-proposal)和[映射契约](../spec/linux-memory-mapping.md#文件映射)。

## LM2 可写工作区的路径选择（私有诊断）

原文件负载需要 `/var/tmp`，辅助程序路径使用 `/tmp`。p3 只允许一个活跃挂载，因此诊断将
p3 挂在 `/var/tmp`，用普通符号链接提供 `/tmp`。路径冲突时退出，清理依创建及挂载归属，
借用的目录在卸载后恢复原可见内容。该布局足以承载已核验的 1 MiB 文件读写及 eager PRIVATE；
当时实际可写 p3 的 SHARED 返回 `EOPNOTSUPP`。工作区证据见[工作区验收](../plans/lmbench-original-workload.md#lm2-workspace-check)。

## p3 共享文件映射实施顺序

按用户批准先建立只读 SHARED 和普通写的同页可见性，再引入可睡眠缺页、`msync` 及可写共享。
后端已有稳定挂载代际、inode、范围 pin 和页读写接口，可沿用其文件生命周期。
不可变官方盘缓存依赖数据不变，p3 则需把普通写与页装入按对象排序。
页内存由实际映射生命周期持有，复用现有 PT 短锁和 TLB 确认。可睡眠 I/O 移到 PT 及调用者持锁的复制之外。
可能脏的页留存范围 pin 以承接 exec 提交后的最后修改，并在同步或回收失败时保留待写数据。
该决定占用有界缓存和后端范围槽位，也使失败可在后续 fsync 或卸载重试。MS_SYNC 写回相交文件页，
后端以卷为单位确认同步。第 16 条验证文件缺页及同步，第 17 条验证共享写，专项以重挂载核对持久化内容。
[方案与证据](../plans/lmbench-original-workload.md#lm2-mapping-implementation)

## LM3 扩展 task 和文件表容量

原第 24 条 `lat_ctx` 最多建立 96 个环成员和 100 根数据及控制管道。将 task 槽扩至 128，
单进程描述符及全局打开文件对象各扩至 256，给启动器、标准描述符和控制端点留出余量。
延续固定表和原耗尽错误契约。预分配内核栈增加 64 个，每个两页；
文件表和每 task trapframe 的位置继续由现有常量推导。
exec 的 CLOEXEC 延迟关闭列表放在提交前取得的独立页中。扩容后留在栈上会压缩 ext4
装载和中断的可用栈空间。该做法让 exec 短暂多用一页，分配失败可在提交前回滚，
原镜像、描述符及 FD_CLOEXEC 状态在失败时仍保留。

`/proc` 根目录打开时保留单页 PID 列表，getdents 时还原变长目录项和原字节偏移。
这样十位 PID 集合即使序列化超过 4 KiB，也可用既有单页快照所有权完成枚举。
容量扩大带来的表扫描成本、真实峰值和旧入口回归随阶段验证记录。
[LM3 容量与验收](../plans/lmbench-original-workload.md#lm3-resource-budget)

## 有界回环网络复用公共文件与等待模型

NET1/NET2沿PR #15提供的C版UDP/TCP回环后端接入既有OFD、syscall、poll及线程组，
不整体迁入参考快照的文件系统变更或另一版pselect。理由是共享引用、等待期限和exec暂停已有消费者与验收，
新增网络应遵守同一套所有权，而不是引入独立fd安装器或等待框架。
首个真实阻塞保存有限/无限等待策略；内部暂停不能因另一个线程修改SO_*TIMEO而重置期限。
部分收发先返回已完成前缀，避免失败exec恢复后重复数据。代价是所有回环端点共用一把锁、队列容量有界，
不承诺外部网络或吞吐收益。随机设备只扩现有真实随机域的读取入口；会话仅新增真实PGID/SID身份，
不把它扩写为完整job control。定时器/netperf及默认入口按NET3/NET4另审。

## iperf诊断在用户态等待每次真实监听就绪

原daemon返回与服务端listen之间没有同步，服务端每场结束还会关闭并重建listener。
四组合原静态ELF的Linux/QEMU9.2.1参考确认监听前连接同样被拒绝，因此保留现有无监听者的错误语义，
不为追分改变通用调度或延迟ECONNREFUSED。

已批准的[NET2-R](../plans/loopback-network-public-integration.md#net2-r)使用原ELF前台运行，
从专用管道读取`--forceflush`发出的实际listen成功行，再经第二根管道逐次允许六个原客户端启动。
理由是一次启动屏障不覆盖后续五次重建；固定sleep、绑定探测和试探连接均不能提供同一就绪契约。
代价是私有脚本与服务端argv形成新的诊断身份，增加两个管道和有界输出保全，并需处理超时/退出回收。
全部等待仍在原整组预算内，客户端参数与断言保持；原47/48、完整平台成绩和默认入口均独立保留。
具体接口、失败语义及私有fixture入口见[负载专项](../spec/workload-probes.md#回环网络独立验证)。

## ITIMER_REAL 由线程组持有

netperf的alarm经103进入内核。使用线程组自带的一个真实间隔定时器，与fork、exec、组退出
和SIGALRM共享pending的所有权一致。活跃组按期限排序，公共硬件时钟选择最早时间，
无计时器时只读取原子期限。有到期工作时在ticks/futex锁外进入组关系锁。
周期在共享信号实际领取后重排，避免被屏蔽期间反复中断。信号使用既有等待和用户帧，
相关代价为计时器注册和到期时的有界遍历。SA_INTERRUPT接受后清除，沿用SA_RESTART控制重启。
接口与锁序见[系统调用契约](../spec/syscall-abi.md#itimer_real)，验收见[NET3计划](../plans/loopback-network-public-integration.md#net3-design)。

## netperf 由用户态等待控制监听就绪

原脚本后台启动前台 `netserver -D`，首个客户端可能先进入 connect。
独立诊断复用已有管道监督者，使用原服务端的监听就绪行放行客户端。netserver 在五场中保持同一个控制监听，
因此一次放行即可。原客户端参数、定时器、连接语义和测试断言继续适用。
监督者负责持有服务端并回收，私有启动副本使用独立测试身份。实现与复现见[负载专项](../spec/workload-probes.md#回环网络独立验证)。

## netperf 单组启动器直接持有服务端和客户端

单组提交候选等待原监听事件，再逐个启动原客户端。直接持有每场客户端可保留精确退出码，
也允许超时时只终止仍归启动器所有的子进程。副作用是启动器需要重现原脚本的命令序列，
本地验收从冻结脚本提取 argv 并逐条比对日志。服务端派生进程用已有私有客体 `/proc` 规则验证闭合。
原 UDP 定时余量纳入有界收尾等待，仍活跃时拒绝继续并保留解释器路径。
候选使用独立输出身份。运行与限制见[负载专项](../spec/workload-probes.md#netperf-单组提交候选)。

## iperf 单组启动器逐场等待监听

复用 netperf 单组启动器的进程与路径回收。iperf 在每场后重建监听，所以读取并保存跨次读的完整监听行，
只在相应编号已出现时启动该场客户端。直接持有原前台 iperf3 服务端，使用它的 `--forceflush` 输出。
原程序通过 `/tmp` 建流缓冲文件，按现有路径身份规则准备、借用和回收目录。
运行与限制见[负载专项](../spec/workload-probes.md#iperf-单组提交候选)。

## iperf 评分输出与监督记录

正式入口候选沿用原盘组名、客户端结果及场景边界，将监听、argv、退出码和清理证据放在组外。
原分组可直接供平台读取，本地仍能验证真实监听和资源闭合。若监督记录溢出或写入不完整，
候选返回失败。前台服务端与原 daemon 启动方式的差异随评测证据保留，发布依赖同一候选的线上回执。
[正式入口候选](../plans/loopback-network-public-integration.md#net4-iperf-platform)

## LLVM MO实验边界（2026-11-19）

2026-11-19 对 LLVM 的机器指令提取进行了 RISC-V 独立实验。[实验设计与结果](../plans/llvm-mo-feasibility.md)
采用容器现有Clang18与GCC对照，只在私有快照替换32个RISC-V C编译单元；保持产品默认GCC、
两架构ABI、汇编、入口和用户态展开库不变。先确认最终LOAD体积，再以同Clang的MO开关隔离其成本。
原因是机器码变短不自动带来速度收益，切换编译器的变化也不能归因于MO。
代价是维护独立实验脚本和测量证据；局部实验不等于双架构提交配置验收，不承接原glibc取消点缺陷。
实验结果和接入建议维护在该计划，复现边界见[验收说明](../spec/firmware-dual-entry-validation.md#llvm-mo可选实验)。
实测虽少一页LOAD，但组合文件负载中位耗时增加3.44%、Sstc出现回退信号，未满足性能准入，
因此只保留复现工具与负结果，不将该候选接入默认构建；getpid局部下降不替代其他负载的验收。

## LM4 用独立 Linux ELF 补齐 hello 资源

原盘的 `hello` 是一份无 shebang 的 51 字节包装脚本，调用的绝对路径缺失。
原 lmbench 先直接 exec `/tmp/hello`，之后才执行 `cp hello /tmp`，
再从 `/bin/sh` 运行 `/tmp/hello`。存在不做 ENOEXEC 回退的 BusyBox 组合，
所以单独提供包装脚本的目标路径也无法闭合原 exec 路径。

采用双架构离线构建的 freestanding Linux ELF，按上游 `hello_main` 的可观察行为
写入 `Hello world\n` 并退出，以两个独立普通文件满足初次 exec 和原脚本复制。
可选启动器从独占 p3 提供 cwd 与写入路径，复用原盘脚本及主程序字节，保留原 shell 和 cp 的调用。
宿主侧按辅助资源补全后的候选身份记录本地结果，原官方盘和默认组入口各自保留测试身份。
[运行契约](../spec/workload-probes.md#lm4-optional-runner) · [输入取证与验收](../plans/lmbench-original-workload.md#lm4-hello-and-suite)

## LM4 将 lmbench 接入可显式启用的提交候选

通过 `WHU_SUBMISSION_LMBENCH=1` 在现有提交监督器中追加两组 lmbench，复用 iozone
回收后的 p3 和原失败关机路径。这样可以观察整机耗时和真实的跨套件交接，同时保留普通构建的六套件。
宿主记录 4200 秒预算和额外有界观察时段，超预算作为独立失败保留。指标覆盖以原输出验证，
实际得分由同一候选的线上回执确认。默认启用需整机预算与评分证据。
[提交契约](../spec/platform-submission.md#lmbench-独立提交候选) · [实施计划](../plans/lmbench-original-workload.md#lm4-entry-candidate)

## 合并辅助盘 p3 的对齐块请求

固定原 iozone 首项及 lmdd 的 LoongArch 对照表明，p3 对相同底层读写量发出的 512 字节请求
中，有一部分可在单个完成周期传输。驱动用一页对齐缓冲合并 p3 连续完整扇区，最长 4 KiB。
沿用现有 I/O 锁、部分扇区读改写、完成长度检查和设备 FLUSH。额外常驻空间不足一页，
后端仍按原契约处理同步和失败。该路径服务 p3 文件负载及其辅助资源准备。
[挂载契约](../spec/mount-resources.md#p4可写ext4初批公共合同) · [预算复核](../plans/lmbench-original-workload.md#lm4-budget-closure)

## NET4 在默认入口串行运行两套网络测试

以现有 `linux_netbench` 运行原 iperf 和 netperf 程序。先等真实监听，再按原参数执行客户端，
计分区间保留原场景边界和负载输出。实际 argv、退出和资源回收记录由启动器在组外输出。
两套网络组排在原六套件之后，以保留曾线上试测的 iperf 前序。可选 lmbench 排在网络之后，
各组沿用失败中止和关机路径。历史独立证据绑定各自快照，新组合尚无实测结果。
[提交契约](../spec/platform-submission.md#网络测试) · [网络接线计划](../plans/loopback-network-public-integration.md#net4-default-network)
