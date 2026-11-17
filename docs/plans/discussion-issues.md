# 讨论问题与后续待办

创建日期：2026-11-14。用途：持续记录代码阅读、会议和开发讨论中发现的具体问题，作为后续阶段选题与验收的依据。
最近整合：2026-11-17。DISC-002—005保留为功能验收稳定后的性能方向，均未批准实施。

本文件用于问题收集与跟踪。登记问题不代表已经复现或修复；实施范围和验收须经过项目评审。

## 1. 维护方式

- 使用稳定编号 `DISC-001`、`DISC-002`……；同一问题补充原条目，不因再次讨论重复建项，也不重排已用编号。
- 每项记录问题、源码依据、适用分支、影响、优先级、建议负责人、下一步及验收标准。区分源码推导、运行证据和已完成结果。
- 状态按实际进展更新：已记录／待复现 → 已复现／待实施 → 实施中 → 待验收 → 已关闭；暂缓项说明原因。未复现不等于问题不存在。
- P0 表示阻塞当前阶段或造成严重正确性问题；P1 表示明确的功能正确性或兼容性待办；P2 表示需由负载与测量支持的后续改进。优先级不替代实际阶段排期。
- 并行实施前明确模块负责人、接口契约和依赖，避免重复或冲突修改。进入独立功能阶段后关联计划；行为与决策分别维护spec、ADR。
- 已关闭项保留最终提交、真实测试证据和残余限制，不只把状态改为“完成”。未执行的命令或测试不得写为已通过。

## 2. 待办索引

| 编号 | 问题 | 优先级 | 状态 | 建议负责人 | 下一步 |
| --- | --- | --- | --- | --- | --- |
| DISC-001 | 全局 tick 相位可能使 nanosleep 提前返回；需区分休眠正确性与计时性能优化 | P1，正确性优先 | 阶段6已修复，见第3节 | — | 不重复实施已交付的时间下界修复；后续精度优化另测 |
| DISC-002 | 通用channel候选索引，减少无关进程扫描 | P2，功能验收稳定后评估 | 已做源码对照，未实现/未测新收益 | 待认领；涉及proc/信号/等待协议 | 先量化阶段9修复后剩余扫描成本 |
| DISC-003 | Pipe读写等待计数、零等待省唤醒及可选定向唤醒 | P2，功能验收稳定后评估 | 已做源码对照，未实现/未做管道性能对照 | 待认领；涉及pipe/poll/信号 | 先测无等待者开销与真实读写竞争 |
| DISC-004 | 伙伴分配器、连续页与碎片/分配锁开销 | P2，需真实分配需求和测量 | 已核对F7LY实际PMM调用，未移植/未测收益 | 待认领；涉及内存/启动资源/驱动 | 区分连续块功能需求、单页/批量分配和锁热点 |
| DISC-005 | 线程功能前置与调度、CPU放置、时间片/上下文性能 | P2；线程正确性须另立功能阶段 | P2共享mm并行已验收；完整pthread同步未闭合 | 待认领；涉及proc/mm/futex/双架构 | 普通进程调度可先测；pthread性能须等功能契约完成 |

## 3. DISC-001：nanosleep下界正确性（已解决）

早期sleep按全局tick相位计数，请求可能在下个tick前到达而提前返回；这是正确性问题，
不能当成性能收益。阶段6先复现，再将linux_clock_sleep改为真实硬件单调时间已逝量比较，
保留tick等待及EINTR剩余时间。双架构15相位等专项证据属于阶段6历史，代码见
[sysproc.c](../../kernel/sysproc.c)，阶段演进见[总结](README.md)。

高精度定时器、周期调整或tickless仍须独立测量；不重复实施已经交付的下界修复。

## 4. 后续问题记录模板

新增问题时复制以下字段，使用新的稳定编号，并在索引中登记：

```text
编号与标题：DISC-xxx
发现日期／讨论背景：
状态与证据级别：源码推导／已复现／已修复待验收／已关闭
适用源码版本：
问题、最小例子与源码入口：
影响、优先级与当前阶段关系：
模块负责人：
下一步与明确不包含的范围：
验收方法与真实执行结果：
关联 plan／ADR／spec：
完成提交、日志及残余限制：
```

## 5. 后续性能研究的共同准入条件

DISC-002—005是功能验收稳定后的性能研究候选。当前只完成源码分析和待办登记，尚未实施。
实施前须明确目标、接口、模块负责人及相应计划/契约/决策，并建立可复现的测量基线。

- WHU当前睡眠锁已有prepared-waiter计数；这不代表通用channel索引或Pipe优化已实现。
- F7LY/os-companion作为参考源码。已审阅定义、调用者和架构路径，但未构建或运行参考内核，
  不借用其成绩。代表源码的内容SHA见第10节，不能由源码存在推导其完整正确性。
- 先测热点，再一次改变一个机制。使用相同Docker镜像ID、QEMU/固件、CPU/RAM、输入盘及
  负载；绑定含未提交修改的源码快照，记录命令、计数、分布、原始日志与真实退出。
  微基准仅作诊断，不替代原脚本/原断言；不以提前返回、跳清理或按测例名分支换取速度。
- 同时看吞吐和尾延迟、公平性、内存/锁开销及原功能回归；没有收益或代价不合适时保留
  负结果，不将候选框架留入产品。不得以改变测试资源或验收阈值冒充性能收益。
- 当前已有原生/平台性能采样仅是既定回归，不是这些新候选的A/B证据。未来基准缺少所需
  功能时，先单独完成其功能契约；不能用恒定成功的stub建立性能基线。

## 6. DISC-002：通用channel候选索引

### 6.1 现状与参考调用链

channel是等待原因对应的地址。WHU的[proc.c](../../kernel/proc.c)中，`sleep_prepare`
在proc锁内登记chan，`sleep`复查是否已被唤醒；`wakeup`每次扫描全部NPROC=64并逐个取锁。
阶段9只在[sleeplock](../../kernel/sleeplock.c)中省去零等待登记时的这次扫描。

F7LY的`kernel/proc/proc_manager.hh:32—51`使用64个channel哈希bucket，每个保存PCB槽位
位图；`.cc:1226—1294`负责登记/撤销，`:4188—4279`的sleep/wakeup实际消费该索引。
wakeup先读对应bucket筛候选，再持PCB锁复核准确channel和状态。哈希冲突仍可能扫描多个
候选，不能将它描述为任何负载下均为O(1)或自动消除全部锁开销。

### 6.2 何时值得做、必须保留什么

状态：已记录源码机制，暂缓实施，建议负责人待认领。阶段9同条件find的wakeup已从
42.642秒降到0.544秒，占修改后总10.746秒约5%；这些是既有局部修复证据，不能证明
再加全局索引有相同比例收益。后续若更多活动/空闲槽、睡眠任务或其他channel负载使扫描
重新成为主成本，再优先比较候选索引和现有全表扫描。

需维护所有等待登记、重登记/requeue、信号/kill、超时、STOP/CONT、exit/free与槽位复用；
锁内复查不能由位图的原子读替代。索引成员、proc生命周期及跨CPU可见性必须有一致契约，
候选PCB指针不能在解锁后失去有效身份。不为模仿F7LY更换调度器或引入其C++对象模型。

### 6.3 拟议测量与验收

分别记录每次唤醒候选数/实际唤醒数、扫描与proc锁等待时间、空唤醒成本、
runnable到running的p50/p95/p99延迟；覆盖不同活跃/睡眠/空闲槽比例、哈希冲突、单核/多核。
定点覆盖prepare后尚未sleep即wakeup、反复重登记、signal/kill/exit竞争、同槽重用，
要求无丢唤醒、无陈旧成员、无UAF及无新增反向锁序，再回归文件/信号/原生与完整平台。
关联：[睡眠锁spec](../spec/sleep-locks.md)、[兼容性决策](../adr/0006-linux-compatibility.md)、
[阶段9](README.md)。尚无本项实现、交付提交或新收益实测。

## 7. DISC-003：Pipe等待者门槛与定向唤醒

### 7.1 现状与参考调用链

WHU的[pipe.c](../../kernel/pipe.c)在读写/关闭时唤醒nread/nwrite channel，当前没有读端/
写端等待计数，也没有通用`wakeup_one`接口。`pipevector`已实现小写原子性、部分完成、
NONBLOCK及可中断等待，不能为省唤醒破坏这些实际语义。
[ppoll](../../kernel/linux_poll.c)当前等待ticks后重新检查ready，并非已经登记到Pipe等待队列。

F7LY的`kernel/proc/pipe.cc:65—119`在pipe锁下note/forget等待读/写的数量及可确定的唯一PCB；
`:149—152,478—484`覆盖sleep前登记、返回并重取锁后撤销。0等待者直接跳过唤醒，
确定的单等待者调用`wakeup_one`，多等待者回退通用wakeup。不能只复制零判断而不补全登记。

### 7.2 排期与风险

状态：P2暂缓，实际负责人待认领；尚无WHU管道吞吐/延迟的对照数据。
先比较无等待者读回、单读单写ping-pong、多读多写和大小消息负载。零等待门槛与定向唤醒
分为两个独立候选；后者需要PCB生命周期/身份复查，不能直接长期保存可能复用的裸PCB指针。
F7LY另有小消息handoff策略，是否让出CPU必须按吞吐与公平性测量，不照抄消息长度阈值或
为某个lmbench测例改变调度策略。

若新增计数，成功prepare、实际sleep窗口及撤销必须由同一pipe锁协调；signal/kill、
提前唤醒和错误返回不可漏撤销。关闭最后一端所需的EOF/EPIPE唤醒必须保留，释放pipe前
不能留下等待引用。未来若调整poll等待模型，必须统一登记，不能因读写计数为0漏掉poll者。

### 7.3 拟议测量与验收

记录零等待/真实等待的wakeup次数、扫描/锁等待、字节吞吐、往返延迟和上下文切换次数；
覆盖单核/多核、消息尺寸、并发读写数。验证小写原子性、readv/writev前缀返回、NONBLOCK、
关闭/EOF/EPIPE、SIGPIPE及EINTR/重启、ppoll/POLLHUP/POLLERR、fork/dup/close和异常回收。
关联[ABI/管道契约](../spec/syscall-abi.md)及[阶段9取舍](README.md)。
本项尚未实现或运行新微基准，实施负责人待定。

## 8. DISC-004：伙伴分配器与物理页性能

### 8.1 F7LY实际实现及消费者

伙伴算法将连续页组织成2的幂大小的块，按需分裂、释放后合并空闲伙伴。
F7LY的`kernel/mem/buddysystem.cc:29—89,156—306`是动态容量满二叉树：容量为页数向上取
2幂，`2*capacity-1`个单字节节点，非2幂末尾叶标FULL；请求取整后左优先递归搜索、更新
父节点摘要。实际最大容量不能从旧`PAGE_ORDER=10`常量推定，碎片负载的搜索也不保证
总是只走一条O(logN)路径。

`physical_memory_manager.cc:641—747,790—1009`的真实分配/释放/引用计数在全局memlock
下调用buddy，含连续页接口与批量retain/release。所读路径没有每CPU物理页缓存。
`vfs_ext4_blockdev_ext.cc:63—73`的bounce buffer确实消费连续页；VMM/fork COW消费页引用
及批量引用操作，不能只因声明存在就认为本项目已有这些能力。

### 8.2 WHU已有能力与移植前提

[kalloc.c](../../kernel/kalloc.c)目前只支持order0，普通free list取单页近似常数操作，
已有`page_batch_alloc/free`一次取全局锁的接口及[实际自检/采样调用](../../kernel/boot/selftest.c)。
批量接口返回若干独立页，不保证物理连续；不能重复列为待实现，也不能声称换buddy必然
加速单页分配、自动消除锁争用。高阶连续块需求与性能优化应分别立项。

| 边界 | 后续必须明确的契约 |
| --- | --- |
| RAM与保留洞 | WHU已把全部FDT RAM减reserved后分区纳入；F7LY PMM选最大的单个连续剩余区。移植不得丢弃其他可用区、跨保留洞合并或覆盖内核/DTB/固件；多区可采用独立arena/forest，但此处未选型 |
| 元数据与容量 | 树、页引用和对齐开销须先从可用区扣除，检查页数取整、大小乘法、阶数及地址溢出，纳入实际内存统计 |
| DMA与对齐 | 保留`PAGE_DMA32`及RV/LA正确KVA/PA转换。F7LY所读PMM无该选择flag；其base仅按4KiB取整，相对base的buddy对齐不保证物理高阶自然对齐 |
| 清零与取整尾部 | F7LY连续请求只清请求count页而非整个取整块；未来WHU须明确可见长度，避免把未清零尾页暴露给用户。未清零页仅能用于随后完整覆盖的真实调用者 |
| 所有权/释放 | WHU现owns_page检查范围/页对齐，并非完整重复释放检测；新机制需验证块首、阶数、错误归还、双重释放，以及高阶块与单页引用/COW的拆分关系 |

### 8.3 后续测量与验收

状态：P2仅源码研究，未选型/未实现/未测WHU收益，负责人待认领。
先统计真实调用的阶数需求，分别测allocator本身、清零/复制、全局锁持有与等待；保留现有
order0和batch作为基线，每CPU缓存是另一个候选，不能归因于“buddy天然更快”。

功能阶段稳定后，以双架构单核/多核、不同内存配置和受控碎片测吞吐及p50/p95/p99，记录
空闲页、最大连续块、高阶成功率、内部取整浪费和树/refcount内存。正确性覆盖混合阶数
分配/合并、OOM回滚、保留洞、DMA32边界、非法块首/阶数/重复释放、零化与并发释放。
新增高阶接口必须有实际消费者和独立plan/spec/ADR，不改变现有页表/驱动/物理内存模型
来迁就参考实现。关联[启动与内存契约](../spec/boot-firmware-contract.md)；无交付提交或测试成绩。

## 9. DISC-005：线程功能前置与调度/上下文性能

### 9.1 先分清功能前提

WHU的[sys_linux_clone](../../kernel/sysproc.c)已经接通受限的 `CLONE_VM/FILES/FS/SIGHAND/THREAD`
与TLS，P2提供TGID/TID、组生命周期、独立trapframe及真正同mm多核并行；早期ticket串行模型已被替代。
PR #8候选接入初始WAIT/WAKE/BITSET与clear-TID唤醒，C250完整双架构平台已结束，
两架构musl static/dynamic条件变量共4个旧PASS回退，C候选未通过零回退门槛。
D250已补最小REQUEUE3/131，并通过双架构1/4CPU公共probe、56场景/8启动生命周期
和原musl条件变量8身份窄测，随后完成完整入口/exec/平台约定验收；
真实结果和剩余失败统一见[测试表E73](../spec/official-test-status.md)。
robust、取消及完整bench/lwext4合作方案仍待审阅。当前没有完整pthread同步功能基线，不能因线程可创建就转入调度优化。
后续分工与待审阅范围见[合作方案](next-stage-linux-compatibility.md)。

F7LY的`proc_manager.cc:2560`中clone经fork（`:2690`起）共享mm、fd/sighand等资源，
在`:2599—2601`设置TLS；
`process_memory_manager.cc:1400`管理线程共享mm，`futex.cc:143,352,750`处理key身份、
等待发布和wake/requeue，退出路径先robust清理、clear_tid，再延后回收线程资源。
这些属于功能与生命周期基础，不是可直接开启的“线程性能优化”。WHU已有clone/TLS/引用、
线程组及双架构TLB合同，后续应复用并补齐原同步消费者，先完成创建/join等功能，
再单独验收其性能；不重复建立已交付模型。

### 9.2 可独立测量的调度候选

普通进程和已具共享mm的线程都可能受益于下面的机制；是否采用仍取决于同负载实测。

| F7LY实际入口 | 机制 | WHU对照与后续问题 |
| --- | --- | --- |
| `scheduler.hh`、`scheduler.cc:150,248,490` | 每CPU runnable位图、轮转游标，候选PCB锁内重查；状态/home CPU通过统一入口更新 | WHU每CPU扫64个proc槽。先测扫描/锁成本与实际runnable比例；必须覆盖创建/唤醒/运行/睡眠/STOP/exit和槽位复用，不能只改scheduler读端 |
| `scheduler.cc:313`及pressure计数 | 依RUNNABLE/RUNNING压力初始放置，遵守affinity的粘性home CPU，计数按缓存行隔离 | 不等于通用work stealing；测迁移和局部性，同时检查本核空闲、远端积压、公平性及负载变化 |
| `scheduler.cc:436` | 默认优先级路径避开全局调度锁，非默认可调度任务另计 | WHU没有同样的调度优先级模型，不能为复制快路先加无人使用的优先级框架 |
| RV/LA `trap.cc`的`advance_time_slice` | 当前参考值4 tick后yield | WHU两架构每次timer中断yield；先核对两侧tick实长/计时源/抢占点，再测吞吐与交互尾延迟，不照抄常数4 |

调度索引与DISC-002的等待channel索引不是同一数据结构；若后续都采用，状态/等待
成员的更新须有清晰负责方和锁序，不能分别添加相互矛盾的位图。

### 9.3 浮点上下文的独立候选

F7LY RV `kernel/mem/riscv/trampoline.S:80,172`只在FS=Dirty时保存，未使用FPU时跳过恢复；
已使用过的任务仍会在返回时恢复并设Clean，不能描述为完整FPU owner/lazy-switch模型。
LA `kernel/trap/loongarch/uservec.S:60,260`按FPE/SXE处理扩展现场，首次使用由FPD/SXD
异常标记。WHU的[RV trampoline](../../kernel/trampoline.S)和
[LA trapvec](../../kernel/arch/loongarch/trapvec.S)当前无条件保存/恢复标量浮点。

先测整数syscall/切换中FP保存成本，再测整数/浮点混合负载。必须保证FPR/FCSR、LA FCC、
fork/exec/信号帧及sigreturn、异常重试和跨核迁移正确，不泄露旧任务寄存器、不掩盖非法指令；
不为模仿参考代码引入WHU尚未支持的LSX等新ISA目标。

### 9.4 性能阶段门槛与身份

状态：源码研究/待功能阶段稳定后测量；无本项实现、pthread通过声明或新性能结果，
实施负责人待定。调度基准先记录扫描/锁占比、切换次数、runnable→running
p50/p95/p99、CPU迁移/空闲、公平性与吞吐；线程功能完成后再加入创建/join、futex往返、
共享mm TLB/IPI成本，并覆盖压力、OOM/中途失败和最后线程退出回收。
关联[固件/mm边界](../spec/boot-firmware-contract.md)、[当前ABI](../spec/syscall-abi.md)。

## 10. 参考源码版本

以下SHA标识已审阅的参考源码内容，不代表参考仓库Git提交或正确性证明。
源码路径均相对F7LY/os-companion参考源码树根目录。

| 代表文件 | SHA-256 |
| --- | --- |
| `kernel/proc/proc_manager.cc` | `fe46a7a6812383b589ae6f3f19b5728d8b0e706ca59a5f974787f0c07e92d966` |
| `kernel/proc/pipe.cc` | `cc984e8deafa5139b019780be7071d563c7c11376527cf2228bc9777b2642e2a` |
| `kernel/mem/buddysystem.cc` | `30655199f01d78e65fee63de8202a18229d5c3f55eaaa49216e5a9626e8b81df` |
| `kernel/mem/physical_memory_manager.cc` | `3f52ca5d2f4d4ca928bc2c72ec2eb042150021ffd24191042fdbe69e0da4ed63` |
| `kernel/proc/scheduler.cc` | `a40ca8ca961e3d9fdd2bfa72017853020915c764c571929254cbbb7e5523c1bd` |
| `kernel/proc/process_memory_manager.cc` | `713ea7a643a207cc69caf4242becccfaf440a659b10136b479b797c9566d3230` |
| `kernel/proc/futex.cc` | `bd5ef8c1efc3bb8d80447b0d5fc83702757ef416cbf6ad9241d3495b5e4d7d4c` |
| `kernel/mem/riscv/trampoline.S` | `83656609835a33828eb8b16a41b160539ca623b95a2ace06b6b8ef5f3167f22a` |
| `kernel/trap/loongarch/uservec.S` | `8f6863d8c2d5d8ae7301b8c664b95f62a209acd9d3530a9a434fa2a04ab99eb2` |

下一步在功能目标验收后按热点选择单项，不把四项同时列成已批准实施计划；排期时先复核
源码/接口是否已改变，填写真实负责人和依赖，再为选中项建立独立阶段。
