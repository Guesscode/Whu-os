# 下一阶段功能规格（分批实施）

本文定义[ADR 0007](../adr/0007-follow-f7ly-sequence.md)选定路线的验收契约。
当前行为仍以[ABI](syscall-abi.md)、[映射](linux-memory-mapping.md)、
[挂载](mount-resources.md)和[状态表](official-test-status.md)为准。
目标以真实 libc/官方程序的调用参数核对。当前已有基础 `CLONE_VM`、共享
files/fs/sighand，以及独立 clone 子 task 的 `CLONE_SETTLS` 支持；G3已接通受限
`CLONE_THREAD` 的共享TGID、单task退出、组退出与末成员等待/回收。进程定向普通信号有独立组pending，
并在成员可接收时转入task队列；SIGKILL终止整个组，默认STOP/CONT按组更新状态；futex/robust仍未实现。
G4已接通非leader成功exec的de_thread，包括存活leader接管和leader已退出后的接管；双架构
`linux_task`覆盖身份、父wait结果、私有EIO回滚、QUIESCE/COMMIT中的SIGKILL，以及SIGUSR1/SIGTERM和STOP/CONT
成功提交交错，完整状态见[实现计划](../plans/f7ly-followup-implementation.md)。更广的exec/clone候选发布、同组退出
与多信号并发仍需验收。G1已接入普通进程的单成员组及稳定task身份，
已完成本片约定回归，结果见[状态表E68](official-test-status.md)；不支持的组合保持明确错误。

## 1. 共享资源、线程组与 clone

- `clone(220)` 逐步从独立 mm 的 fork 子集扩展。当前接受 SIGCHLD、
  PARENT_SETTID、CHILD_SETTID/CLEARTID、SETTLS、VM、FILES、FS、SIGHAND、
  SYSVSEM、DETACHED 的受限组合；SYSVSEM在当前没有sem-undo操作的模型中无额外状态，
  DETACHED为旧式无效果flag。PARENT_SETTID按4字节写父地址空间，写入失败不撤销创建；
  非THREAD clone的低8位exit_signal现分开解析，仅接受0或SIGCHLD；0不发送SIGCHLD，只能通过`__WCLONE`
  或`__WALL`等待。THREAD成员的0/17/10均不产生每线程父通知。其它非THREAD非SIGCHLD退出信号暂拒绝，
  避免与未实现的wait选择/通知语义不符；
  进程槽/ID耗尽返回EAGAIN，候选进程或mm分配失败返回ENOMEM；
  SIGHAND 要求 VM。`THREAD`现要求VM+SIGHAND，低8位0/17/10均不作为每线程父通知；成员共享TGID、
  独立TID/内核栈/trapframe/TLS，wait4不单独回收线程，外部父wait等线程组最后成员退出。
  多成员exec的de_thread基础路径已接入G4；私有EIO注入已验证写回失败回滚和一个受控exec/clone候选发布竞态，更广的时序/压力及复杂并发场景仍需验收；线程等待/同步还需P3 futex。
  SETTLS初始化子task的TP。共享 mm、files、fs、sighand
  分别持引用。
  G1中`getpid`读取组TGID、`gettid`读取task TID；当前单成员组两者数值相同，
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

`madvise(233)` 当前仅实现 `MADV_DONTNEED` 对匿名私有 VMA 的可观察零页语义；
由于现有 Linux 映射为 eager population，该操作暂不回收物理页。其他 advice 和文件映射
明确返回错误，不计为完整 `madvise` 支持。

### 1.1 G0 原调用矩阵与证据边界

G0 已完成取证和目标合同冻结；G1单成员身份已完成约定验收，G2首片已实现；
G2其余发布/回滚和flag矩阵，以及G3—G6尚未完成。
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

G0冻结时 WHU 的差距如下，除G1已迁移单成员组身份外仍保留：clone 仅允许旧 SIGCHLD 子集，拒绝 THREAD、
PARENT_SETTID、SYSVSEM、DETACHED；syscall 表没有98/99/100/130/131，getpid/gettid
当时共用 task pid（G1已分别读取TGID/TID），exit/exit_group仍共用单 task 退出。set_tid_address96 已登记地址，
但 exit 只重置内核字段，没有用户清零或 futex wake；CHILD_SETTID 已在首次子返回
执行4字节 copyout 并忽略坏指针，成功exec重置TID字段。信号32—64的新处置注册、
发送/入队及 timedwait 仍拒绝；仅查询处置与存储高位 mask 不等于内部信号已可用。
对应实现见 [clone 分派](../../kernel/sysproc.c)、[task 生命周期](../../kernel/proc.c)、
[syscall 表](../../kernel/syscall.c)和[信号路径](../../kernel/linux_signal.c)。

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
上述均是目标，G0不改变当前EINVAL/ENOSYS边界。

### 1.3 task/group 所有权与锁序（G1 起实施）

G1当前实现见本节正文；表中的USED候选屏障、父组竞态与延后回收仍有G2—G4未验收部分。

| 对象 / 身份 | 所有权与存活合同 | 当前消费者 / 后续改动位置 |
| --- | --- | --- |
| task、用户TID、内部cookie | 每task独立栈/trapframe/TLS；TID可因de_thread改号，cookie在一次proc槽分配期保持稳定，复用须换cookie | `proc.*`的分配/调度ABA复核、`sleeplock.*`拥有者用内部身份；不能只改两个syscall分派 |
| group / TGID | 成员、USED创建候选及待回收锚点均有明确持有者；TGID保留到组回收，live数与创建中/待离场数分开 | 父组/子组/成员关系受wait_lock保护；关系不形成父子双向强引用环，父组销毁前先reparent |
| group等待/退出锚点 | leader先退仅保留有界ID/退出元数据；实际上下文按其引用释放；父组wait/autoreap只消费一次组事件 | `wait_common`、SIGCHLD、init保护与reparent迁到组关系；非leader离场后内部回收 |
| mm | 每task持引用与live归属，scheduler预留另pin；最后live清映射，最后ref只作无睡眠析构 | 沿用`mm.*`和当前ticket；组结束不保证无THREAD共享者也结束 |
| files、fs、sighand | 每task分别持引用，按flag共享；组对象不替代这些引用 | fdget/close/CLOEXEC、cwd、处置、exec候选及错误回收沿用现有接缝 |
| exe、VMA、OFD和后端对象 | 按现有对象分别pin，不能由leader或group提前销毁 | `exec.c`、`linux_mmap.c`、`file.*`与各后端 |

G1已让普通fork/clone进程使用单成员组，每task单独分配一页TGID/ref对象，
构建失败和最终freeproc做纯内存put，zombie期间保留附件。没有group_get的共享消费者，
不预建该接口。getpid→TGID、gettid→用户TID、
getppid→父组TGID；无THREAD的CLONE_VM仍新建组。同步审计 `/proc/self`/exe、
prlimit64的self检查、进程信息枚举、kill/wait、SIGCHLD发送者与init身份。
用户可见ID与内部cookie都应有真实调用者，不在G0增加空接口或task引用框架。
G1保留p.parent作为单成员阶段唯一关系真值，在wait_lock下导出父TGID；
G3接通同组wait/reparent时整体迁移父组关系，不长期维护两套可独立改变的parent字段。
G1先沿用proc槽扫描与group附件，只加入真实消费者所需TGID/ref/单成员状态，
不预建成员位图或第二套调度队列。G3再交付组级进程pending与task定向pending的分离，
blocked mask仍按task，处置仍由独立sighand持有；停止/继续及父通知按组去重。

锁序先复用现有 **wait_lock → p->lock**：group状态、父子关系与成员发布在同一
关系锁下串行化，不新增与其互相嵌套的group自旋锁。组遍历逐个锁task，不制造无序
双task锁；现有files→ftable仅用于pin OFD，不能在槽锁内执行最后fileclose。
等待mm ticket、可能睡眠的用户拷贝、I/O及可能睡眠/进入FS或pipe的final put均在
关系/任务自旋锁外；已证明无睡眠的mm/sighand/group纯内存析构及用户拷贝可保持锁内，
不为这份目标合同重写已验收的freeproc/wait链。将来引入可睡眠缺页或mm锁时，
须设计pin、锁外复制及事件复核，保留wait的EFAULT不消费事件语义。

scheduler持p锁离场时不能反向直接取wait_lock。G3须先标记不可回收的retire归属，
pin所需group/mm，释放p锁后按wait_lock→p锁重查cookie/state/group再摘成员；
仅pin group不能阻止静态proc槽复用。G1单成员切片先使用既有锁和cookie快照；
不假定当前已有proc_get/proc_put，延后释放由G3的真实消费者交付。

### 1.4 创建、退出与exec状态转移（目标）

下表为逻辑状态，不要求新增同名枚举；每个阶段实施时以调用点与失败路径复核。

| 转移 | 发布 / 不可逆点与失败语义 | 负责阶段 |
| --- | --- | --- |
| 创建候选→LIVE成员 | USED候选先纳入创建中屏障；锁外准备引用/栈/TLS，发布前锁内复查group未EXITING/提交exec；失败撤销全部候选引用 | G2 |
| 单task退出→离场→内部回收/leader锚点 | robust后clear-TID，在mm尚可访问时处理；地址坏不阻断回收；off-CPU且预留释放后才能复用槽 | G3、G5及P3 |
| LIVE→EXITING→组ZOMBIE | exit_group/致命信号固定一次组原因并阻止新成员；唤醒SLEEPING/STOPPED，覆盖USED候选；候选已撤销且最后成员离场后才向父发布一次事件 | G3 |
| LIVE→普通最后成员退出→组ZOMBIE | 未有组致命/exit_group原因时按普通raw-exit合同保存退出码；leader自身Z不等于组可wait | G3 |
| 组ZOMBIE→REAPED | 父组wait或真实autoreap释放等待锚点；同组线程可wait普通子组，线程本身不由wait4充当join | G3 |
| LIVE→EXEC_PREP→可恢复QUIESCING | 先准备ELF/mm/files/sighand，冻结创建并静止peer；所有可返回失败的工作完成后才提交；失败解除静止并保留原组 | G4 |
| QUIESCING→EXEC_COMMIT→单成员LIVE | 不可逆后终止peer并等离场，转移leader/TGID与父子关系，撤旧TID；成功exec重置TID/robust登记及相应信号状态 | G4、G5及P3 |

exec和组退出竞争由同一group状态/关系锁选定归属，退出原因一旦提交不被后来的
普通task状态覆盖。失败exec保留旧对象的范围包括共享files/CLOEXEC、sighand和成员；
最后SHARED VMA写回及peer退出时的robust/clear-TID写页都要纳入预提交设计。
在终止peer后仍可能失败的方案不得直接实施；G4需先给出可恢复静止与写回协议，
不能以F7LY尚未完成的非leaderexec路径替代本项目验收。

当前在最后旧mm写回前快照并暂时清除peer的clear-child-TID，写回失败则恢复；成功exec退休peer
仍按常规路径清零。共享文件映射持久化与EIO回滚已双架构覆盖（E120/E121），对应futex唤醒仍属P3。

G0冻结上述身份/所有权及顺序约束；G1只交付单成员组和现有消费者迁移，
实际实现见[ABI身份契约](syscall-abi.md#单成员组与内部身份)。
G2—G5各自需双架构专项及相应原程序回归，G6保留真正同mm并行门槛；
当前ticket多核轮流执行不能计为并行通过，也不自动满足P3入口。

## 2. futex、robust 与取消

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

当前已实现WAIT/WAKE及WAIT_BITSET/WAKE_BITSET掩码匹配，包含PRIVATE key与按映射页物理身份构造的共享key；
WAIT接受相对monotonic timeout，WAIT_BITSET接受绝对monotonic/realtime timeout及NULL timeout，timer对最近futex期限
编程并在到期时唤醒。clear-child-TID清零后会用共享key唤醒一个等待者。无期限等待和clear-child-TID见E123，默认回归
见E124；bitset见E125；有限期限专项和默认集成回归见E126/E127。REQUEUE、撤映射/物理页复用下的等待节点生命周期及
信号交错尚未验收，不代表本节目标已满足。

验收：原 libctest 的 create/join、mutex、cond、sem、robust、cancel 身份逐项
通过；受控交错覆盖“比较后、入队前”、超时与唤醒同时发生、地址重用和线程退出。


## 3. 文件接口补齐

现有 `pread64(67)`、`pwrite64(68)`、`ftruncate(46)`/`truncate(45)`、
`readv(65)`、`writev(66)` 和原生 rename 保留并回归。pwrite 与截断已接 native/FAT
可写后端；活跃映射时拒绝截断，native 扩展为稀疏零区。
`fsync(82)`/`fdatasync(83)` 已接入 native 与 FAT：native 等待日志提交后发送
virtio-blk FLUSH，FAT 在挂载 I/O 锁内发送 FLUSH；未协商设备 flush 特性时返回
EOPNOTSUPP。只读 ext4 没有可写脏数据，fsync 返回成功。后端范围与不支持对象见 ABI：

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
