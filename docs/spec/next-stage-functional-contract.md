# 下一阶段功能规格（分批实施）

本文定义[ADR 0007](../adr/0007-follow-f7ly-sequence.md)选定路线的验收契约。
当前行为仍以[ABI](syscall-abi.md)、[映射](linux-memory-mapping.md)、
[挂载](mount-resources.md)和[状态表](official-test-status.md)为准。
目标以真实 libc/官方程序的调用参数核对。基础 `CLONE_VM`、共享files/fs/sighand、
TLS及G1单成员组与稳定身份的已验收基线见[状态表E68](official-test-status.md)。
G2—G6现已完成多成员线程组、组exec及共享mm并行的实现与约定回归，见[状态表E69](official-test-status.md)；
PR #8已交付初始futex及最小REQUEUE3/131切片；C250出现的条件变量回退已在D修复，
D完成专项与完整平台约定验收，结果/限制统一见[测试表E73](official-test-status.md)。
P3已实现非PI robust及libc内部定向32/33；E75扩展64项VMA并修复只读盘等待的调度延迟。
E76增加源码构建的用户态展开资源，完整平台792/868，较E75零旧PASS回退、4增益；
2026-11-19已批准分开交付，P3内核功能子阶段完成；每架构static/dynamic取消点仍FAIL，
原库符合性及P3原身份总门槛继续未满足。不能仅凭接口存在或子阶段完成推定完整pthread通过。
当前契约见[ABI](syscall-abi.md#futex-初始切片)，最终规定回归见[测试表E76](official-test-status.md)。

## 1. 共享资源、线程组与 clone

- `clone(220)` 接受CHILD_SETTID/CLEARTID、PARENT_SETTID、SETTLS、VM、FILES、FS、
  SIGHAND、THREAD及当前空sem-undo模型的SYSVSEM、旧DETACHED兼容位。
  THREAD要求SIGHAND，SIGHAND要求VM；非THREAD的退出信号限17，THREAD限0/10/17。
  每个 task 有独立内核栈、
  trapframe 和 TID；SETTLS 初始化子 task 的 TP。共享 mm、files、fs、sighand
  分别持引用。
  `getpid`读取组TGID、`gettid`读取task TID；多成员组中两者可以不同，
  普通fork及无THREAD的共享mm子task仍各建独立组。
  内部稳定task身份与用户可见ID的转换须分离，睡眠锁不能因TGID或de_thread改号而混淆拥有者。
- fd 表内获取 OFD 引用后才解锁；close 先摘槽再释放，最后 put 可睡眠。
  CLOEXEC 属于 fd 槽，偏移与状态属于 OFD。cwd、exe、VMA 和后端对象各持有
  必要引用；线程退出不能提前销毁同组共享资源。
- `clone` 的 parent/child TID、`set_tid_address`、clear child TID、
  单线程退出、`exit_group`、wait、fork 与 exec 的顺序要有真实语义。
  exec 成功时处理其他线程并切换 mm；失败保持旧对象与线程状态。
- 同一 mm 的页表、VMA、brk、ELF/栈状态受统一同步保护。
  任一 CPU 撤销映射后，相关 CPU 确认 TLB 失效才释放物理页。
  用户拷贝、权限变更、fork 与文件映射不能看到已释放对象。

验收：两个 task 共享内存与 fd，独立 TID/TLS 正确；并发 close/dup/read、
fork/exec/exit、坏指针、OOM 和失败回滚无悬挂引用；RV/LA 多核反复运行。

### 1.1 G0 原调用矩阵与证据边界

G0 已完成取证和目标合同冻结；G1单成员身份已完成约定验收，G2—G6已完成约定验收。
本节保留G0取证时的输入与观察，不把G1后续运行倒填为G0成绩。依据是四组合原盘的
8 份 static/dynamic ELF、所链接的原 libc/解释器指令，以及单独记录的 Linux
参考运行；完整输入 SHA、反汇编、命令和轨迹见[状态表 E67](official-test-status.md)。
原测试 C 源码仅用于定位断言，不能代替所链接 libc 的 raw ABI 证据。

| 架构 | libc / ELF | 原 pthread clone flags | syscall220 的 a0—a4 |
| --- | --- | --- | --- |
| RV | musl static | `0x7d0f00` | flags、stack、parent_tid、TLS、child_tid |
| RV | musl dynamic | `0x7d0f00` | 同上 |
| RV | glibc static | `0x3d0f00` | 同上 |
| RV | glibc dynamic | `0x3d0f00` | 同上 |
| LA | musl static | `0x7d0f00` | flags、stack、parent_tid、child_tid、TLS |
| LA | musl dynamic | `0x7d0f00` | 同上 |
| LA | glibc static | `0x3d0f00` | 同上 |
| LA | glibc dynamic | `0x3d0f00` | 同上 |

两类 flags 均含 VM、FS、FILES、SIGHAND、THREAD、SYSVSEM、SETTLS、
PARENT_SETTID 和 CHILD_CLEARTID；musl 另带旧式 DETACHED。原调用低八位为0，
均不含 CHILD_SETTID。TLS 是子 task 的 TP；架构 wrapper 在新栈保存函数/参数，
子返回0后从新栈继续。LA glibc 参考见到 clone3 未实现后回退220，不据此新增 clone3。

三种 TID 操作不可合并：PARENT_SETTID 在父地址空间写新 TID，CHILD_SETTID
在子首次返回用户态前写，CHILD_CLEARTID / set_tid_address 登记的是退出清零目标。
它们均操作4字节 pid_t，TLS/指针仍为64位。原 musl 的 parent_tid 是 TP−168，
clear-child 目标却是全局 `__thread_list_lock`，与初始化 set_tid_address 的目标一致；
原 glibc 两个指针相等，RV为TP−1808、LA为TP−1680。
不能要求两指针相等或必须指向 TLS 内部。

| 消费者 | futex98 原需求 | 证据等级与限制 |
| --- | --- | --- |
| musl static/dynamic | WAIT=0、WAKE=1、PRIVATE WAIT=128、WAKE=129、REQUEUE=131 | RV 轨迹实际到达；LA 轨迹到达 WAIT/WAKE，REQUEUE 由两份原指令确认 |
| musl 条件变量 | PRIVATE REQUEUE，wake=0、requeue=1，目标为关联 mutex 锁字 | RV 原 cond/cond_smasher 到达；ENOSYS 后非 PRIVATE REQUEUE=3 的 fallback 仅静态证据 |
| glibc static/dynamic | PRIVATE WAIT/WAKE、WAIT_BITSET 加 REALTIME=265及其 PRIVATE 形式393；另有WAKE=1 | 前三项有双架构轨迹，非PRIVATE WAKE本次仅RV观察；join 包括非 PRIVATE、NULL timeout 的 WAIT_BITSET |
| glibc WAIT_BITSET | 第六参 `0x00000000ffffffff`，即 MATCH_ANY | 双架构原指令确认；QEMU-user8.2 strace 错印为0，不能复制此显示值 |

WAIT 的相对期限、WAIT_BITSET 的绝对期限及 CLOCK_REALTIME 必须按操作解释；
NULL timeout 也是实调用，不把 WAIT_BITSET 限成定时等待。PRIVATE 与非 PRIVATE
不能一律拒绝或混同；同 mm 地址与跨 mm 共享映射的 key 分别定义。
选定参考未观察 PI、CMP_REQUEUE、WAKE_OP、WAKE_BITSET 的实际调用，不代表完整 libc
没有这些路径；本次不据库内静态存在自动扩大实现范围。

| 消费者 | robust / 内部信号原需求 | 本次已证实的边界 |
| --- | --- | --- |
| musl static/dynamic | get_robust_list100 探测、set_robust_list99 注册/注销；取消 tkill130(tid,33) | 100与取消发送实际到达；99为原指令证据，参考工具在100返回ENOSYS |
| glibc static/dynamic | 启动/线程 set_robust_list99；取消 tgkill131(tgid,tid,32)，安装32/33处置 | 99实际到达但工具ENOSYS；static取消发送实际到达，dynamic发送32为静态链证据 |

robust_head 在64位 ABI 为24字节，含链表头、**有符号** futex_offset 和 pending。
RV 原 musl 注册点为 TP−80、offset=−28，glibc为 TP−1792、offset=−32；不能把
某一 libc 的字段位置硬编码进内核。musl 有 set_robust_list(NULL,24) 的注销路径。
参考环境未成功验证 robust owner-death 恢复，不能凭程序继续执行计为正确。

原 glibc 的取消 handler 还检查 siginfo 的32位 `si_pid`（偏移16）等于 getpid，
`si_code`（偏移8）等于 SI_TKILL=−6；tgkill 必须记录**发送者 TGID**，
沿用 kill 的 code=0 或填目标 TID 会被忽略。musl 的33与glibc的32已是实际消费者；
musl定向34、glibc定向33另有静态路径，本次未触达，不自动承诺完整实时信号队列。

G0冻结时WHU的历史差距如下：clone仅允许旧SIGCHLD子集，拒绝THREAD、
PARENT_SETTID、SYSVSEM、DETACHED；syscall 表没有98/99/100/130/131，getpid/gettid
当时共用 task pid（G1已分别读取TGID/TID），exit/exit_group仍共用单 task 退出。set_tid_address96 已登记地址，
但 exit 只重置内核字段，没有用户清零或 futex wake；CHILD_SETTID 已在首次子返回
执行4字节 copyout 并忽略坏指针，成功exec重置TID字段。信号32—64的新处置注册、
发送/入队及 timedwait 仍拒绝；仅查询处置与存储高位 mask 不等于内部信号已可用。
对应实现见 [clone 分派](../../kernel/sysproc.c)、[task 生命周期](../../kernel/proc.c)、
[syscall 表](../../kernel/syscall.c)和[信号路径](../../kernel/linux_signal.c)。
G1后已有独立TGID/TID；P2进一步补齐THREAD组合、组退出/exec、清TID及普通130/131。
PR #8再接入98的WAIT/WAKE/BITSET及clear-TID唤醒，并经D候选补最小REQUEUE；
本批继续实现99/100及内部定向32/33，不能把G0历史缺口整表写成当前缺口。

资源与工具缺口单列：原盘已核对的 `/glibc`、`/glibc/lib` 和默认库搜索目录没有
提供 libgcc_s.so.1，glibc dynamic 的取消参考因此 abort，不能用其 SIGABRT(6)
冒充取消32，也不注入工具链库或修改官方盘。RV 的56次参考有48次exit0、5次exit1、
3次SIGABRT；LA 的12次参考包含6次超时、1次SIGSEGV和资源中止。
这些都是 QEMU-user8.2.2 的运行观察，既不是 WHU 通过数，也不是 WHU 失败数。
解释器别名仅在参考根目录创建；`-L`并非chroot，成功装入库按SHA核实。

### 1.2 Linux 参考与 clone 错误合同

G0 另以固定 Docker 中的 x86_64 raw legacy SYS_clone 探针核对通用生命周期，
不经 glibc clone/pthread/clone3；Linux6.6.87.2、43条记录和16项核验见E67。
架构参数槽仍以1.1节的RV/LA原指令为准，不能将x86参考寄存器顺序移植过去。

| 场景 | Linux 参考观察 | 后续实现约束 |
| --- | --- | --- |
| PARENT_SETTID / CHILD_SETTID 的有效目标 | 只写4字节，前后canary不变 | 不作8字节写入；两个地址独立处理 |
| NULL、地址1、只读页、跨PROT_NONE页的TID目标 | 普通子进程及THREAD均创建成功；未因写入失败撤销创建 | 不能照F7LY把坏parent目标当EFAULT回滚；不承诺跨页存储的架构原子性 |
| THREAD 加 VM、SIGHAND | 退出信号0/17/10均接受；成员不可单独wait，返回ECHILD | 解析低8位但不发每线程退出信号；不能套用clone3的exit_signal=0限制 |
| THREAD缺SIGHAND，或SIGHAND缺VM | EINVAL | G2验证相同依赖，未知功能flag仍拒绝 |
| VM、SIGHAND但无THREAD | 独立TGID、可wait；exit_signal0用__WALL也可等 | 同mm不等于同组；WHU非THREAD仍保留已支持SIGCHLD子集，暂不扩展__WALL |
| leader先raw exit，最后成员再raw exit | leader呈Z时外部WNOHANG仍返回0；21→47最终状态47，53→7最终7 | 普通raw-exit路径单独记录最后成员状态；不泛化为覆盖exit_group/致命信号的“最后状态获胜” |
| 非leader成功exec | getpid/gettid均变为原TGID，旧TID的tgkill0为ESRCH；父wait回原TGID结束状态 | 必须de_thread、保留原组身份/父子关系，撤销旧TID查找；组事件只发布一次 |
| 非leaderexec返回ENOENT、坏argv的EFAULT、ENOEXEC | 两成员、旧ID及CLOEXEC槽属性保留 | 可返回失败不得先终止peer、脱离旧files或重置旧处置 |

G2 首批目标接受1.1节的原 flags；DETACHED按旧式无效果flag处理。SYSVSEM仅在
当前没有SysV信号量/sem-undo操作的模型内共享空状态，不新增无人消费的IPC框架；
未来引入SEM_UNDO须重新交付其所有权。THREAD的0/17/10按上述legacy规则处理，
其他退出信号的支持范围随信号合同明确列出，不以本次有限参考宣称所有组合兼容。
创建资源失败/OOM须回收尚未发布的全部引用；TID写入失败与资源分配失败不是同一类错误。
上述为G0冻结的目标；G0自身没有改变当时EINVAL/ENOSYS边界，P2实现与验收另行记录。

### 1.3 task/group 所有权与锁序（G1 起实施）

本节保留G1历史并描述P2所有权合同；当前验收进度以计划和状态表为准。

| 对象 / 身份 | 所有权与存活合同 | 当前消费者 / 后续改动位置 |
| --- | --- | --- |
| task、用户TID、内部cookie | 每task独立栈/trapframe/TLS；TID可因de_thread改号，cookie在一次proc槽分配期保持稳定，复用须换cookie | `proc.*`的分配/调度ABA复核、`sleeplock.*`拥有者用内部身份；不能只改两个syscall分派 |
| group / TGID | 成员、USED创建候选及待回收锚点均有明确持有者；TGID保留到组回收，live数与创建中/待离场数分开 | 父组/子组/成员关系受wait_lock保护；关系不形成父子双向强引用环，父组销毁前先reparent |
| group等待/退出锚点 | leader先退仅保留有界ID/退出元数据；实际上下文按其引用释放；父组wait/autoreap只消费一次组事件 | `wait_common`、SIGCHLD、init保护与reparent迁到组关系；非leader离场后内部回收 |
| mm | 每task持引用与live归属，scheduler预留另pin；最后live清映射，最后ref只作无睡眠析构 | `mm.*`以VM事务/PT锁替代永久ticket；组结束不保证无THREAD共享者也结束 |
| files、fs、sighand | 每task分别持引用，按flag共享；组对象不替代这些引用 | fdget/close/CLOEXEC、cwd、处置、exec候选及错误回收沿用现有接缝 |
| exe、VMA、OFD和后端对象 | 按现有对象分别pin，不能由leader或group提前销毁 | `exec.c`、`linux_mmap.c`、`file.*`与各后端 |

G1曾让普通fork/clone进程使用单成员组，每task单独分配一页TGID/ref对象，
构建失败和最终freeproc做纯内存put，zombie期间保留附件；当时没有group_get共享消费者。
getpid→TGID、gettid→用户TID、
getppid→父组TGID；无THREAD的CLONE_VM仍新建组。同步审计 `/proc/self`/exe、
prlimit64的self检查、进程信息枚举、kill/wait、SIGCHLD发送者与init身份。
用户可见ID与内部cookie都应有真实调用者，不在G0增加空接口或task引用框架。
G1曾保留p.parent作为单成员阶段唯一关系真值；P2整体迁移到group.parent，
同组wait/reparent使用同一关系，不保留第二套可变parent。继续沿用proc槽扫描，
未引入成员位图或另一调度队列。组级进程pending与task定向pending分离，
blocked mask仍按task，处置仍由独立sighand持有；停止/继续及父通知按组去重。

锁序先复用现有 **wait_lock → p->lock**：group状态、父子关系与成员发布在同一
关系锁下串行化；独立组pending锁位于内层，顺序为wait_lock→p.lock→group.sig_lock→sighand.lock。
组遍历逐个锁task，不制造无序
双task锁；现有files→ftable仅用于pin OFD，不能在槽锁内执行最后fileclose。
可睡眠VM事务、I/O及进入FS或pipe的final put均在关系/任务自旋锁外。
用户复制只取PT短锁，不等待VM事务或用户gate；纯内存析构可保持锁内。
进程观察者先pin mm再锁外读取同mm已发布统计，不扫描他人的可变页表；wait的EFAULT不消费事件。

scheduler持p锁离场时不能反向直接取wait_lock。P2先标记不可回收的retire归属，
pin所需group/mm，释放p锁后按wait_lock→p锁重查cookie/state/group再摘成员；
仅pin group不能阻止静态proc槽复用。不引入proc_get/proc_put框架，
延后释放由scheduler离场路径实际消费。

### 1.4 创建、退出与exec状态转移（P2合同）

下表为逻辑状态，不要求新增同名枚举；每个阶段实施时以调用点与失败路径复核。

| 转移 | 发布 / 不可逆点与失败语义 | 负责阶段 |
| --- | --- | --- |
| 创建候选→LIVE成员 | USED候选先纳入创建中屏障；锁外准备引用/栈/TLS，发布前锁内复查group未EXITING/提交exec；失败撤销全部候选引用 | G2 |
| 单task退出→离场→内部回收/leader锚点 | robust后clear-TID，在mm尚可访问时处理；地址坏不阻断回收；off-CPU且预留释放后才能复用槽 | G3、G5及P3 |
| LIVE→EXITING→组ZOMBIE | exit_group/致命信号固定一次组原因并阻止新成员；唤醒SLEEPING/STOPPED，覆盖USED候选；候选已撤销且最后成员离场后才向父发布一次事件 | G3 |
| LIVE→普通最后成员退出→组ZOMBIE | 未有组致命/exit_group原因时按普通raw-exit合同保存退出码；leader自身Z不等于组可wait | G3 |
| 组ZOMBIE→REAPED | 父组wait或真实autoreap释放等待锚点；同组线程可wait普通子组，线程本身不由wait4充当join | G3 |
| LIVE→EXEC_PREP→可恢复QUIESCING | 先构建ELF及新mm候选，冻结创建并静止peer，再准备sighand/files及旧mm写回；所有可返回失败的工作完成后才提交；失败解除静止并保留原组 | G4 |
| QUIESCING→EXEC_COMMIT→单成员LIVE | 不可逆后终止peer并等离场，转移leader/TGID与父子关系，撤旧TID；成功exec重置TID/robust登记及相应信号状态 | G4、G5及P3 |

exec和组退出竞争由同一group状态/关系锁选定归属，退出原因一旦提交不被后来的
普通task状态覆盖。失败exec保留旧对象的范围包括共享files/CLOEXEC、sighand和成员；
最后SHARED VMA写回及peer退出时的robust/clear-TID写页都要纳入预提交设计。
在终止peer后仍可能失败的方案不得直接实施；G4需先给出可恢复静止与写回协议，
不能以F7LY尚未完成的非leaderexec路径替代本项目验收。
可恢复静止包括原阻塞调用：没有真实信号时不能向nanosleep、ppoll或同步信号等待泄漏EINTR，
不能重置原期限或重读临时mask；内部保存的缓冲在成功exec终止成员时也必须回收。
提交后的无分配写回须覆盖已在内核退出的外组CLONE_VM共享者：copy_seq稳定复核、
减少旧mm.live及last时撤映射共用PT临界区；缓存/file引用在锁外释放。

G0冻结上述身份/所有权及顺序约束；G1只交付单成员组和现有消费者迁移，
实际实现见[ABI身份契约](syscall-abi.md#线程组与内部身份)。
G2—G5各自需双架构专项及相应原程序回归，G6保留真正同mm并行门槛；
旧ticket多核轮流执行不能计为并行通过，也不自动满足P3入口。

## 2. futex、robust 与取消

当前PR #8初始切片已实现WAIT/WAKE/WAIT_BITSET/WAKE_BITSET及clear-TID唤醒，
含PRIVATE/普通匿名/原生SHARED key、定时及内部暂停续接。持久等待节点覆盖EQ513/STOP，
不会在暂停时摘队丢掉WAKE或原期限；正常返回与退出按统一清理回收节点和key引用。
QEMU9.2.1双架构1/4CPU公共探针及36场景/8启动生命周期矩阵已通过；仅计该快照专项，
C250完整平台已结束但有4个musl条件变量旧PASS回退，未通过整合门槛。
D250已按授权实现最小REQUEUE3/131，并通过双架构1/4CPU公共探针、扩展56场景/8启动
生命周期及原musl cond/cond_smasher共8身份窄测，并完成完整平台约定验收；
原5秒及官方盘SHA保持，正式结果和剩余失败见[测试表E73](official-test-status.md)。
REQUEUE按a3低32位整数、负count先EINVAL、0/0验证key、wake+move计总数及same-key合同，
仅转移当前key/pin，保留原WAIT节点/参数/期限；详细现状见ABI。
robust及内部取消已按审阅后的P3.2—P3.4方案实现：99/100、退出CAS/链与pending清理、
libc定向32/33已有专项和原消费者证据。E74/E75为历史；E76完整平台792/868，
原TLS及dynamic取消/退出取消双架构通过。glibc统一使用随launcher离线构建的真实C展开库，
安装及借用/清理合同见[提交契约](platform-submission.md)；不复制工具链二进制或修改官方盘。
每架构static/dynamic取消点仍在原非阻塞join断言FAIL，原ELF Linux参考同样复现；不能标完整P3验收完成。

- `futex(98)` 按1.1节原调用分片实现 WAIT/WAKE、WAIT_BITSET 和 REQUEUE，
  逐项处理 PRIVATE、REALTIME、NULL timeout 与 MATCH_ANY；不是只实现WAIT/WAKE即完成。
  WAIT 的用户值比较与入等待队列不能丢唤醒；同一地址在不同 mm 的 key
  必须隔离，共享映射跨进程 key 需有真实后端身份，未实现则明确拒绝。
  超时用规定时钟，信号中断和唤醒返回准确错误；无效地址返回 EFAULT。
- `clear_child_tid` 先清用户地址，再唤醒对应 futex；地址失效不能破坏退出清理。
  `get_robust_list(100)` 需有真实查询及访问检查；`set_robust_list(99)` 的链遍历有长度、用户指针与循环边界；owner 死亡
  设置 OWNER_DIED 并唤醒。取消、detach、once 与普通信号的交互按原用例验收。
- 队列节点与 task/mm 引用覆盖等待、超时、kill、unmap 和退出；不以周期轮询或
  固定成功返回替代等待/唤醒。REQUEUE 已有原消费者，PI等其余操作仍先列调用
  与原断言再分批扩展。tkill/tgkill、内部信号32/33与SI_TKILL契约由1.1节约束。

验收：原 libctest 的 create/join、mutex、cond、sem、robust、cancel 身份逐项
通过；受控交错覆盖“比较后、入队前”、超时与唤醒同时发生、地址重用和线程退出。

## 3. 文件接口补齐

现有 `pread64(67)`、`pwrite64(68)`、`ftruncate(46)`/`truncate(45)`、
`readv(65)`、`writev(66)` 和原生 rename 保留并回归。pwrite 与截断已接 native/FAT
可写后端；活跃映射时拒绝截断，native 扩展为稀疏零区。
`fsync(82)`/`fdatasync(83)` 已接入 native 与 FAT：native先写回同inode的可写SHARED缓存，
包括其他mm的映射，再等待日志提交并发送
virtio-blk FLUSH，FAT 在挂载 I/O 锁内发送 FLUSH；未协商设备 flush 特性时返回
EOPNOTSUPP。只读 ext4 没有可写脏数据，fsync 返回成功。后端范围与不支持对象见 ABI：

同步以inode锁固定有界缓存页及临时映射引用，防止最后munmap/退出回收和并发截断；
不持PT锁跨I/O，不暂停所有地址空间。缓存的`may_dirty`表示本生命周期曾开放可写映射，
不是精确硬件脏位，写回后不清零。纯只读稀疏页不因fsync分配块；并发写入不保证原子快照。
有效但未按写模式打开的fd及负截断长度返回EINVAL，正长度的无效fd返回EBADF。

- 定位写不改变共享 OFD 偏移；append 的 EOF 选择与写入在同一对象锁内完成。
  短写报告真实前缀，坏用户地址不能把未复制的数据写入文件。
- 截断更改真实文件大小，扩展形成零洞；映射期间的收缩若尚未实现 PTE
  撤销、跨核失效与 EOF 规则，则返回 EBUSY。只读后端返回 EROFS。
- 同步成功必须覆盖后端缓存与块设备 flush 所要求的范围；不能把普通 write
  完成当作 fsync。
- 目录 fd、cwd、打开后 unlink、rename 后旧 fd、软硬链接和跨后端 EXDEV
  使用真实对象身份。不同后端不静默回退到被覆盖目录。

验收：dup/fork 共享位置、定位写不变位置、短写/ENOSPC/EFAULT、重启读回、
并发追加、unlink/rename 旧 fd、跨挂载错误、同步故障传播。

## 4. 上游 lwext4 可写后端

固定上游 C 版提交、SHA、许可与本地改动；只从源码离线构建。
在同一辅助盘新增 p3，保留 p1 原生、p2 FAT 和官方盘只读身份。
块回调按真实 slice 边界和 512 字节 sector 验证，内核缓冲有界；
未知 ext4 特性、脏日志或不支持的恢复状态在挂载前拒绝。

挂载实例与 inode 组成对象身份。打开后删除保持对象到最后引用，路径名称可复用；
库若不提供该语义，适配层必须补齐并验收。卸载先阻止新引用，检查 fd、cwd、
exe、VMA 和进行中 I/O，完成真实同步后撤销路由；失败保留可诊断状态。
可写 mmap/exec 在文件锁、写入互斥、脏页与 EOF 规则验收前不开放。

P4公共适配已完成guest专项及本批完整平台回归；各源码快照、专项与平台状态分别记账：

- `ext4_rw.c`调用已交付B接口，不改后端或固定上游。普通文件IO只接受内核缓冲；
  native文件也改由公共层完成逐页用户复制，再调用readi/writei的内核缓冲分支。
- p3从LBA71680开始，262144个512B扇区，即128MiB；p1/p2范围及两设备角色保持。
  新内核仍可读取旧两分区盘，缺p3时返回无设备。格式化参数和特性由mkaux与B准入双重检查。
- 库运行时使用独立size_t符号与有界堆，递归睡眠锁由task cookie识别拥有者。
  正常打开、元数据临时引用和cwd阻止卸载；已覆盖路径的缺失/失败不得回退到native/lower。
- raw写与挂载租约在块层同一IO锁下互斥，挂载前打开的raw fd也不能写活跃p3。
  初批只开放rw挂载，readonly/remount不支持；当时exec/mmap明确EOPNOTSUPP；后续iozone已接exec pin/PRIVATE与EOF洞，验收见[iozone计划](../plans/iozone-public-integration.md)，SHARED仍拒绝。
  PR13文件整合已接真实symlink创建/删除、最终链接lstat和readlink，后端直接读取inode元数据；
  公共路径解析器处理相对/绝对目标及循环，unlink/rename操作最终链接自身，已有名字创建EEXIST。
  长目标创建失败回收目录项/inode并平衡写回状态，具体边界与验收见[挂载契约](mount-resources.md)
  和[文件整合计划](../plans/iozone-public-integration.md#9-pr13文件部分整合2026-11-23已批准)。
- close的最后释放错误返回给Linux close；sync和unmount保留真实后端/FLUSH错误。
  未完全卸载/注销时保留租约及故障路由，不把失败当成功后暴露下层名称。

验收：私有镜像 4 MiB 文件与两份 8000 KiB 文件并存且逐字节可核对；
长名称、目录、链接、rename、截断、空间耗尽、I/O 故障、卸载、重启与双架构
真实 virtio 适配。宿主后端测试不等于 guest 集成通过。

## 5. 原负载与 socket 后续

先保持 basic、BusyBox、Lua 及完整 libctest 原脚本、原输入、有效断言与时间上限。
libcbench 可在当前文件系统下先运行以定位非 FS 缺口；iozone/lmbench/UnixBench
需可写容量、脚本工作目录、执行文件/相对资源及必要进程间同步逐项满足后运行。
不因一个工具启动就计整组通过。glibc 的 locale/库资源差异单独分类。

本机 IPv4 回环 socket 在上述共享 fd/等待生命周期稳定后单列：UDP 传输与
TCP listen/connect/accept/收发/关闭、NONBLOCK、poll、信号和资源耗尽必须
真实工作。首批不承诺外部网络、路由或完整 socket API；具体调用按原
functional/socket 程序取证后写入其独立规格。

## B 的网络与文件后端待 A 接入项

2026-11-24补记：PR #15已重新打开，head仍为`7a15359`。本轮源码评审与后续候选见
[网络接线计划](../plans/loopback-network-public-integration.md)，尚未在当前候选构建/运行或合并该PR。
LM1-A整合候选已实现并验收正数fd的pselect6；待其依赖交付后，网络仅接真实filepoll后端，
不重做该等待循环。下表的socket文件路由、随机设备、会话与定时器仍缺，旧参考成绩不计为当前通过。

**交接基线（2026-11-23）**　`xv6-test` 的 `1c01d1d` 已包含 lwext4 符号链接后端修复和构建工具修复。B 的回环网络、设备端和专项测试保存在 `7a15359`。这个提交在 RV、LA 上均因公共 fd 接口缺失而编译失败。比赛快照 `1cff28b` 可供 A 对照已运行过的接线；下表最后一项的 netperf 信号与定时器缺口在该快照上仍存在。[B 的后端源码](https://github.com/Guesscode/Whu-os/tree/7a15359ba7c7433c272ae2329f13b9d527a7f027) · [比赛快照](https://github.com/Guesscode/Whu-os/tree/1cff28baaecf77830c14f69d32942d06519cbd15)

| A 待接入的公共接口 | B 的消费者与当前缺口 | 接入后的验收 |
| --- | --- | --- |
| **文件描述符类型与安装** · `kernel/file.h`、`defs.h`、`sysfile.c` | B 的 `linux_socket.c` 需要 `FD_SOCKET`、`struct file.socket` 和可跨文件调用的 `int fdalloc_from(struct file *, int first, int cloexec)`。基线中该函数是 `static`。成功安装才移交文件引用，失败由调用方回收。 | RV、LA 均能编译 socket 对象。建连和 accept 后获得有效 fd，fd 用尽时正确报错并释放端点。 |
| **文件操作与 syscall 分发** · `kernel/file.c`、`sysfile.c`、`syscall.[ch]` | 在文件层接入初始化、最后一次 close、标量及向量 I/O、poll 和 stat。保留零长度 UDP 报文。两架构分发 socket（198）、bind 至 shutdown（200–210）及 accept4（242）到 B 的处理函数。 | `linux_socktest` 验证 TCP/UDP 收发、关闭与重绑，重复建连 200 次后仍能释放端口。 |
| **随机设备公共读取与设备号** · `kernel/linux_system.[ch]`、`file.c`、`sysfile.c` | B 已提供随机设备节点和设备表回调。A 提供 `int linux_random_read(int user, uint64 address, int count)`，复用已有随机源；允许该设备的多段 readv。在 Linux stat 中报告 null 的主次设备号 1:3、urandom 的 1:9。 | 两架构设备对象通过编译，`linux_devtest`、`linux_randomtest` 通过；原版 daemon 能打开并使用这些设备。 |
| **描述符等待与会话** · `kernel/linux_poll.c`、`proc.[ch]`、`sysproc.c`、`linux_system.c` | 复用LM1-A已验收的pselect6位图、ppoll期限与信号掩码协议，补socket filepoll路由；不引入另一套等待循环。setsid（157）、fork继承PGID/SID及/proc字段5/6仍待实现。 | 同一 fd 同时可读可写时返回 2，选中已关闭 fd 返回 EBADF。glibc iperf3 能作为 daemon 启动，超时清理后端口可重绑。 |
| **原版 netperf 的信号与计时** · `kernel/linux_signal.c`、定时与 syscall 分发 | glibc 安装带 `SA_INTERRUPT`（0x20000000）的 SIGALRM handler 时收到 EINVAL；musl 调用 `setitimer(ITIMER_REAL)`（103）时收到 ENOSYS。A 需核对标志位的安装与读回，以及定时、取消、fork/exec 生命周期和阻塞 I/O 期间的 SIGALRM 交付。 | 分别用原 glibc、musl 脚本复跑五个场景，核对真实吞吐或事务数、退出状态和回收结果。比赛快照首轮为 10 失败、2 超时、8 未运行。 |

**构建与联调顺序。** A 在 Makefile 的 `TEST_PROGRAMS` 清单和 Linux 用户程序链接规则中接入 `linux_socktest`、`linux_netbench`。先运行双架构 socket、设备和随机源专项，再用两套原盘运行两个 libc 的网络脚本。以下为接线完成后的 RV 命令，LA 替换 profile、盘和日志目录。iperf3 的参考结果是比赛快照两轮各 24/24，集成后应在新提交上重新取证。

```sh
make -j4 build PROFILE=riscv-qemu TEST_PROGRAMS=linux_netbench
python3 scripts/boot/netbench.py --profile riscv-qemu --disk /evaluation/sdcard-rv.img \
  --suite iperf --repeat 2 --check-timeout-cleanup --logs logs/run/iperf-rv
python3 scripts/boot/netbench.py --profile riscv-qemu --disk /evaluation/sdcard-rv.img \
  --suite netperf --repeat 2 --guest-timeout 15 --logs logs/run/netperf-rv
```

**独立的文件系统接线已完成。** A 已在 `kernel/ext4_rw.[ch]`、`sysfile.c` 把可写 ext4 的 symlinkat 路由到 `whu_lwext4_symlink`，并接通不跟随最终链接的 stat、readlink、unlink 与 rename。双架构客体专项、重名/错误合同、跨启动持久化和完整平台回归，以及后续远程构建修复的产物绑定，见[文件整合计划第9节](../plans/iozone-public-integration.md)。表内网络接口仍待独立接入。[原公共接线来源](https://github.com/Guesscode/Whu-os/commit/2cc80cda112ef92af7dd102fd0eacb1c1a978aa4)
