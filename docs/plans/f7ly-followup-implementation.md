# 参照 F7LY 节奏的后续代码编写计划

状态：P3内核功能子阶段已批准收口，四个原glibc取消点FAIL及原身份验收未完成状态保留；2026-11-21 P4.0—P4.3约定范围已完成，默认libcbench接线及新整轮零回退也已完成，见合作计划14.14。P1、P2/G0—G6及剩余PR批次的既有交付不变。决策见[ADR 0007](../adr/0007-follow-f7ly-sequence.md)，
目标行为见[下一阶段规格](../spec/next-stage-functional-contract.md)。
本计划以已交付共享上下文源码为起点；每批开始先核对 HEAD、差异、官方盘与
固定 Docker/QEMU 画像。F7LY 提交只提示推进顺序，不作为可复用测试结果。

## 执行规则

每批先做最小可运行切片，再扩展错误与并发路径，最后回归受影响的原程序。
功能提交应能独立构建；公共接口的定义、声明、全部调用者和对应 spec 同批
更新。测试按故障严重程度分级，避免反复运行只能证明局部行为的低级专项：

1. **一级：会破坏数据或系统正确性。** 涉及磁盘写入、页表、并发锁、资源
   回收和 ABI 公共路径时，先用能触发风险的专项定位，再跑双架构原始负载
   与重启/故障场景；保存完整日志与输入身份。
2. **二级：会使主要程序无法运行。** 涉及 syscall、exec、目录、文件读写时，
   以受影响的 basic、BusyBox、Lua、libctest 或文件原程序为主要验收；专项
   仅用于定位失败，不把专项通过当成功能完成。
3. **三级：局部行为或诊断变化。** 编译、静态检查和一个直接消费者足以验证；
   不重复跑全套低级测试。若发现内存破坏、死锁或数据丢失，立即升为一级。

只有源码与输入相同的原程序实跑可计新成绩，结果统一更新
[状态表](../spec/official-test-status.md)。

### P0：锁定基线和调用需求

1. 冻结当前四组合的原 basic、BusyBox、Lua、libctest 身份与输入散列；核对
   现有 `clone` 拒绝参数、futex 缺号、`pread64`/`readv`/`writev` 已有行为。
2. 从原失败用例提取 pthread/futex 的实际 flags、operation、timeout、
   `set_tid_address`/robust 参数；从 iozone/lmbench/UnixBench 提取文件大小、
   路径、定位写/同步、进程间同步及执行链。形成支持/拒绝矩阵。
3. 将已有 `linux_fd`、`linux_vm`、`linux_pread`、`linux_filetest` 等专项映射到
   后续批次，不新增只检查内核返回常数的空测试。

交付：需求矩阵、基线收据与可复现命令；不改 syscall 行为。

### P1：fd 引用与共享资源接缝

主要文件：`kernel/proc.h`、`proc.c`、`file.h`、`file.c`、`sysfile.c`、
`linux_fs.c`、`linux_mmap.c`、`linux_poll.c`、`exec.c`、`defs.h`。

1. 定义 fdget/fdput、安装和摘槽接口：槽锁内取得 OFD 引用，解锁后读写，
   最后 put 可以睡眠；遍历并迁移所有裸 `ofile[]` 消费者。
2. 把可共享的 files、fs/cwd、sighand 上下文做成独立引用对象，先由普通
   fork/exec/exit 消费。保持当前不支持的 clone 组合拒绝不变。
3. 写明锁序与失败回收；同一个 OFD 的偏移、status flag 和不同 fd 的
   CLOEXEC 维持原语义。

通过门槛：受控 fdget/close/dup 交错，fork/exec 失败回收，原 fd/文件专项、
双架构 basic/BusyBox 无回退。共享 FS/FILES 的 clone 语义须由真实父子生命周期
验证；P1 是 P2/P3 与新后端公共接线的前置。

实施记录：`524627f` 已把 fd 槽和 NOFILE 限额移入独立 files 对象；普通
fork 拷贝，最后引用在 exit 关闭槽位。双架构 `usertests -q` 通过；RISC-V
官方盘的原 basic 清单 64/64、限定的 BusyBox 消费者 8/8 记录为通过。
这 8 项不是完整 BusyBox 套件；这些结果
记录的是 `524627f` 时的状态，不覆盖后续共享语义。

实施记录：`9c88215` 接通 `CLONE_FILES` 与 `CLONE_FS` 的引用共享，并把 cwd
状态访问移到 `fs_context` 锁下；`user/linux_task` 用子进程关闭父表 fd、子进程
切换 cwd 后由父进程观察的场景验证共享语义。RV 与 LoongArch 的 `linux_task`
和完整 `usertests -q` 记录为通过。当时未共享 sighand，且
该提交当时仍拒绝 `CLONE_VM`；这是 P1 共享文件上下文切片的历史状态，不代表当前行为。

### P2：共享 mm、独立 task 与 clone

主要文件：`kernel/proc.*`、`vm.c`、`linux_mmap.*`、`exec.c`、`trap.c`、
`kernel/arch/` 两侧现场与 `sysproc.c`。

1. 将页表、VMA、brk 和用户映射所有权集中到有引用的 mm；每 task 独立
   内核栈、trapframe、TLS、TID。先做双 task 共享读写和明确的最后引用回收。
2. 对 `CLONE_VM/FILES/FS/SIGHAND/THREAD` 建立合法组合与拒绝顺序，
   再开放实际组合。先保持普通 fork 的独立 mm 语义，再做共享线程组。
3. 更新 fork/exec/exit、信号、wait、getpid/gettid 和 clear-child-tid 生命周期；
   PTE 撤销与远端 TLB 确认后才能释放物理页。共享 mm 下的 mmap/munmap/
   mprotect 与用户拷贝用真实并发验证。

通过门槛：两架构单核及多核共享数据/TLS、坏地址、OOM、fork/exec/exit
交错、映射拆分与回收；既有内存和 ELF 回归不退。P2 稳定后开放 P3。

实施记录：`7f32391`、`d5099a4` 与 `e42f27f` 将 TLB 状态、页表根、`sz`、brk
和 VMA 集中到引用对象 `mm_context`。`11aa971` 开放独立 task 之间的
`CLONE_VM`，保留普通 fork 独立地址空间；共享 mm 的用户执行通过公平 ticket
入口串行化，并在切换时重绑固定地址 TRAPFRAME。`linux_task` 四轮父子共享写入
让父子同时 runnable 并显式 yield；随后 RV 与 LoongArch 的 `usertests -q`
均记录为通过。

实施记录：`13cae64` 为共享 mm 的 clone 增加引用计数 sighand，并在 exec 前准备
私有副本，只有 exec 成功才替换；`linux_task` 覆盖 handler 跨 task 可见，以及
共享 sighand 的子 task exec 不改父 task handler。随后接通 `CLONE_SETTLS`：按
RV/LA 各自 syscall 参数槽读取 TLS，并只为带 flag 的子 task 初始化 trapframe TP。
`linux_task` 检查子 task 看到指定 TP、父 task TP 保持不变。最终无诊断输出源码快照
双架构执行 `linux_task,usertests -q` 均记录为通过。调试迭代中曾出现等候
`linux_task: PASS` 的超时；移除阶段诊断输出后，两架构最终整合回归通过。

该早期切片当时仍缺 `CLONE_THREAD`及多成员组、`exec`/`exit_group` 对同组 task 的语义、
同mm并行及坏指针/OOM交错验证；当时以ticket串行化，不能据此标记P2完成。
后续线程组和真正并行由G2—G6收口，完整原pthread同步负载还依赖P3。

后续集成复核定位到共享 mm ticket 等待与 wait4 的锁依赖：调度器原先持有排队 task
的 `p->lock` 等 ticket，正在运行的父 task 若检查该 child 会阻塞，无法离开当前 mm。
该历史修复改为先释放 task 锁再等 ticket，获得轮次后重新检查 task 状态；取消失效预留时
推进队列。task 返回调度器时按当前 `p->mm` 释放轮次，兼容运行期间成功 exec 换 mm。
该提交文档记载两架构多核guest连续两次`linux_task`和完整`usertests -q`通过。
初次重构验证曾捕获 `panic: mm leave`，
修正 exec 换 mm 后离场对象后，最终双架构回归通过。

以上为各历史提交的记载，其原始收据未随当前交付提供，本批不将其当作新实测。
当前候选的源码绑定、实际命令与结果统一见状态表的生命周期回归证据。

#### P1/P2生命周期收口：修复候选已完成本批回归

本批先修复并验证当前共享上下文边界，再细化线程组实施方案，不开放新的clone组合或futex。

- exec准备私有files候选，失败保留原共享表；成功提交后解除共享并清理自身CLOEXEC，
  不关闭其他共享者的槽位。
- pipe创建保证两槽安装及错误回收的对象身份正确；覆盖另一共享者close/复用槽位、
  fd不足和用户输出地址错误，避免空指针释放、错误关闭与引用泄漏。
- 调度器取得mm预留引用后才能释放task锁；无效预留、exec换mm和最后task退出
  均有明确释放路径，避免等待对象或关联页表提前回收。保留同mm ticket串行执行边界。

先用实际guest断言验证以上语义及失败路径，再完成双架构多核task/原生回归、
入口验收与平台原basic/BusyBox/Lua/完整libctest。测试使用同一最终源码快照、
固定Docker、只读官方盘及独立可写snapshot；收据绑定源码清单、未提交补丁校验值、
镜像ID、QEMU/CPU/RAM、原始输出与逐身份结果，正式成绩只更新状态表。
源码修复、专项通过和完整验收分别记录，不以历史日志或专项代替当前快照全量结果。

本批已完成上述修复，当前产品源码归档SHA-256为
`d536a2d720ab1fc30b43a96ca9c4070eb1367c6451f161bd966e04ef30e4cffe`。
双架构单/多核生命周期及原生回归、完整入口19/19、QEMU10.0.2/9.2.1无输入平台均已实跑；
两版各692/868个libctest PASS，旧PASS逐身份零退化，剩余真实FAIL保留。
源码、实际命令、资源及日志见[测试表E66](../spec/official-test-status.md)。
这些是当时的生命周期切片验收，尚未覆盖P2线程组与原同mm并行门槛；后续G2—G6结果见下节。

#### P2线程组细化方案：G0—G6已完成

本批已按G2—G6完成clone准备/发布、组退出/回收、组exec与真正同mm并行，
并以最终241项产品源码完成专项、双架构原生、完整入口与两版平台回归。
创建切片不单独等于pthread可用；futex/robust、内部取消信号仍归P3。
本批停止于P2，不自动开始P3、文件系统或网络新目标。最终证据见[测试表E69](../spec/official-test-status.md)。

G4写回方案：Linux源码及raw-clone参考确认，exec终止peer会清其clear-child-TID，
文件SHARED页也不例外。当前可写SHARED仅native inode；VMA引用与禁止映射中截断
保证已存在块不被删除。实施lookup-only块预检和内核缓冲的无分配覆盖写回，先完成
可失败flush与全部预检，再提交组终止、真实清TID及覆盖写回。保留前置EIO时旧组不变
的合同；提交后复核copy_seq，并在同一PT临界区减少live及last时撤映射，覆盖已经在内核
退出的外组CLONE_VM晚清零。不新增此组合的EOPNOTSUPP限制，不引入新缓存队列。该证明不自动适用于未来
可写ext4后端；实现、锁序、故障注入和实际落盘验收现均已完成，见E69。

本方案接在生命周期收口之后。G1交付时只有单成员组TGID/TID和稳定cookie；
本轮G2—G6已开放约定THREAD组合、组退出/exec与共享mm并行，约定回归已完成。
沿用C与双架构接口，创建/生命周期、真正并行及原功能回归分别记账；futex仍归P3。

| 小阶段 | 范围与依赖 | 验收及停止条件 |
| --- | --- | --- |
| G0：调用矩阵与状态机（已完成） | 四组合8份原ELF/库的clone/TID/TLS、futex/robust和内部信号矩阵；Linux参考与task/group所有权、状态/锁序合同已冻结，见目标规格§1.1—1.4 | E67仅为合同取证；产品源码未变，不计WHU成绩，不开放flag或信号号 |
| G1：组对象与身份（已完成） | 普通进程使用单成员组附件，TGID与mm引用分离；父关系仍由p.parent唯一维护，不预建成员表；独立TID及稳定task cookie | 身份、失败/成功exec及真实消费者验收完成；sleep owner/scheduler用cookie；无THREAD的CLONE_VM仍独立可wait，证据E68 |
| G2：clone准备与发布（已完成） | 分离flags与exit_signal，THREAD要求SIGHAND、SIGHAND要求VM；FILES/FS仍按各自flag共享。候选USED先参与组终止屏障，发布前重查组exec/exit状态 | 合法组合、TLS、4字节parent/child TID、坏地址、OOM及真实USED取消已核验；失败回收与空闲页/槽容量稳定 |
| G3：退出、回收、wait与信号（已完成） | task exit与exit_group分开；leader早退保留锚点、offCPU回收、同组wait普通子组；组/定向pending与真实组/mm统计 | 单/四核组事件、SLEEPING/STOPPED/USED终止、IGN/STOP丢弃、原信号/统计消费者通过；G5已完成整体回归 |
| G4：leader/非leader exec（已完成） | 可恢复安全点、新候选与预备写回、不可逆提交、de_thread/init锚点移交；阻塞调用保留期限与mask | SHARED晚清落盘、前置EIO、六类等待续接、真实EINTR、COMMIT资源回收通过；不先杀peer再返回普通exec错误 |
| G5：原功能回归与P3接缝（已完成） | 固定clear-child-tid登记/重置/退出顺序，列明futex唤醒和robust依赖；回归原ABI/文件/VM/信号与平台入口 | raw探针不计完整pthread通过；无futex时join仍不支持；最终源码的入口/原功能/两版平台已归档，P2结束 |
| G6：原并行门槛（已完成） | 每task trapframe槽、VM/PT同步、远端TLB与延后回收 | 最终同一测试ELF双架构64轮/50ms正对照及CPU/TF见证通过；历史同ELF旧ticket内核约11秒真实失败，撤映射/复制竞态通过 |

G0的首轮交付是参数/错误矩阵、状态转移和引用/锁序表，不先新增无调用者框架。
G0交付已写入[目标规格§1](../spec/next-stage-functional-contract.md#1-共享资源线程组与-clone)，
证据见[测试表E67](../spec/official-test-status.md)：原musl/glibc分别使用
`0x7d0f00`/`0x3d0f00`，两架构TLS/child_tid槽不同，musl的parent/clear目标不同；
原消费者已要求REQUEUE、WAIT_BITSET、get/set_robust_list及tkill/tgkill与内部信号32/33。
Linux参考确认坏parent/child TID目标不阻止创建，legacy THREAD退出信号低位非0不必然非法，
并核对leader先退、非leaderexec和早期失败回滚。SYSVSEM目标限当前空sem-undo模型，
不新增SysV IPC框架；未触达路径与glibc动态取消的libgcc_s资源缺口保留。
本批只补取证和目标合同，产品240项与生命周期验收候选一致，没有重跑WHU全量验收。

组对象不能代替mm/files/fs/sighand的引用。leader可保留有界身份/退出锚点，
但退出时释放实际上下文；非leader回收不依赖普通wait4，也不把wait4当作pthread join。
组结束不代表共享mm最后使用者退出，其他无THREAD的共享者仍可持有同一mm。
普通组退出码、组致命状态和leader自身状态先对照Linux及真实父进程消费者，
不自行规定“最后退出者获胜”。进程pending与task定向pending分开，停止/继续与父通知按组去重。

组exec的难点是现有“可返回失败保持旧状态”合同。终止peer前必须完成可失败准备；
若最后VMA写回依赖成员停止，需设计可恢复的quiesce/预提交，包含退出清TID/robust可能写页的影响。
如果无法保留该合同，应先提出明确的契约调整方案再实施，不默默改成杀peer后返回错误。
非leader的de_thread必须独立验收；F7LY的发布前终止复核和延后回收可参考，
其尚未完整实现的非leader exec路径不能作为本项目完成标准。

P2固定TID注册、exec重置及退出清理次序；实际clear-TID须在mm映射回收前完成，
robust先于clear-TID，地址错误不能打断资源回收。正确futex key上的唤醒、join、超时/
信号竞争归P3闭环，不能因只登记或清零一个地址就标为完成。

G1—G5曾允许先在串行mm上分片验证生命周期；本轮保留并已实际执行G6真正并行门槛，
不把历史ticket轮流执行当作当前并行证据。最终评审又补组/proc统计、普通pending丢弃、
内部quiesce与真实EINTR区分；这些修复和最终回归现均已收口。
本规划保留原P2总验收门槛；P3当时已具前置条件，完整P3尚未启动；后续初始切片见剩余PR批次。

G1已完成：在`proc.*`建立有实际消费者的单成员组与稳定cookie，
迁移getpid/gettid/getppid及现有/proc、prlimit、kill/wait、SIGCHLD/init、
sleeplock和scheduler身份消费者；锁序与所有权采用目标规格§1.3，不新增task引用框架。
普通fork与无THREAD的共享mm子进程仍各有可wait组。专项覆盖ID/父子关系、
槽复用、共享上下文和fork/exec/exit失败路径，再按公共机制要求运行双架构回归。
G1不开放CLONE_THREAD，不实现组退出/组exec/futex，不把单成员组验收计为P2全部完成。
依赖为已整合的共享files/fs/sighand/mm及生命周期修复；普通进程先消费组附件，
失败构建与最终回收均释放纯内存组对象，exec保持附件与cookie。
已完成真实身份/父子关系与失败exec、proc/prlimit/SIGCHLD消费者、稳定锁拥有者、
槽复用与资源耗尽回归，双架构单/多核及干净源码入口19/19通过。
QEMU10.0.2/9.2.1平台各692/868、旧PASS逐项零退化，完整libctest仍有176项真实FAIL；
源码A/B、原评分和失败专项的基线复现分别绑定，见[测试表E68](../spec/official-test-status.md)。
G1本片源码及约定验收均完成；本轮已继续G2—G6，不将G1历史成绩计入新候选。
最终快照S的241项产品源码完成70项功能机制、110项映射/故障、24个外组晚清TID场景，
另有PID1非leaderexec/孤儿回收双架构专项；旧R的4个因果负例保留真实FAIL。
双架构原生与完整入口19/19通过，同mm纯用户并行/TF见证满足原64轮/50ms门槛。
两版平台各718/868个libctest通过，旧1252个原身份零回退、26增益；150个真实FAIL保留。
原评分重放、源码/权限/磁盘绑定、历史同ELF负例与固定QEMU的LA NX限制均见E69。
P2源码与约定验收分别完成；P3的futex/robust/取消仍待实施，不能把raw线程当作完整pthread。

本次整合以`c24bbac`的远程提交为基础，保留P2的线程组/并行合同，将远程清TID helper统一为
旧mm还有其他live使用者时的4字节清零；退出及成功exec提交后共同调用，失败exec保留登记。
远程新增共享mm清TID断言保留，子task使用独立入口/新栈，避免raw clone回到旧C栈帧。
P2最终S的E69是整合前证据；整合后I的242项源码/权限、全部专项及新完整平台另行绑定于E70。
I最新两版串行完整均718/868、旧S原身份零回退；未改内核/原5秒预算，也未以窄测拼接成绩。
首轮716/717、LA137一次未复现失败及LA usertests240秒超时保留，原预算隔离复核通过但首因未证实。

### P3：futex、robust 与 pthread 原用例

当前PR #8初始切片已有WAIT/WAKE/BITSET及clear-TID唤醒，专项结果见本页剩余PR批次；
C250完整平台存在旧PASS回退；用户批准的最小REQUEUE3/131现已在D250实现，
双架构专项、原条件变量窄测及完整平台约定验收已完成；交付`5021055`已合入`xv6-test`。
robust、内部取消信号、libcbench诊断与lwext4合作方案已审阅确认，按[两线分工与检查点](next-stage-linux-compatibility.md)推进。
P3.2/P3.3约定实现与专项已完成，P3.4原四组合回归已完成并保留glibc动态TLS/取消等缺口；
本批完整libctest786/868、相对E73零旧PASS回退50增益，产品入口19/19，见测试表E74。
E75时PR #9独立lwext4后端已合并但未接入产品，libcbench尚未运行；最新P4已完成公共接线和原负载验收。64项VMA及只读盘等待修复与规定回归已在E75完成：788/868、公开入口19/19。
用户批准的源码展开资源已按合作计划第12节接线，E76完整平台792/868，较E75的1252原身份及评分断言零回退、4增益。
每架构static/dynamic取消点仍在原非阻塞join断言FAIL，双架构原ELF Linux-user9.2.1参考亦复现；E78因果对照及上游BZ33717支持原库缺陷分类，原身份门槛未满足。
不改官方盘/库/断言或延迟clear-TID迫使通过；内核子阶段已获准收口，原身份门槛继续未满足。
2026-11-19已选择保留这四项库缺陷并进入P4规划；私有glibc修复与性能实施暂缓；当时仅完成P4.0，最新P4结果见下节。最终同源规定回归见测试表E76。
以下完整P3总门槛不因本次小范围增补而降低。

主要文件：新增有实际调用者的 futex 模块，`kernel/syscall.*`、`sysproc.c`、
`proc.*`、信号与等待路径。

1. 先实现 WAIT/WAKE 的 key、原子比较和等待登记，处理唤醒/超时/信号/退出
   竞争；再按G0原调用补WAIT_BITSET的绝对时钟/NULL timeout/MATCH_ANY及
   musl条件变量REQUEUE。PRIVATE与非PRIVATE均有真实消费者；同mm及跨mm
   共享key按实际映射身份分别验收，只有WAIT/WAKE不能计本批完成。
2. `clear_child_tid` 清值并唤醒；实现get_robust_list100的真实查询、99注册/
   注销及robust链与OWNER_DIED，再处理原cancel/detach/once的信号和退出顺序。
   P2已接通普通信号的tkill/tgkill与SI_TKILL来源，P3在该路径扩展内部32/33及
   相应处置/等待，不重复另造定向接口；库资源缺口单独记录。
3. 原 libctest 四组合逐身份重跑，记录仍缺的 socket、glibc 契约、locale
   与超时；不能用单个 pthread 探针代替完整原断言。

通过门槛：create/join、mutex、cond、sem、robust/cancel 原身份及丢唤醒
压力测试；无 task/mm/等待节点泄漏。F7LY 的 `1b03e5a0` 是历史起点，
不作为本批实现模板或验收门槛。

### P4：文件接口与 libcbench

2026-11-21 P4.0—P4.3约定范围完成：四组合原27项负载、文件与资源修复、真实栈限额、
同源入口19/19及完整平台零回退。默认libcbench接线及新整轮/原工作量核验已完成，见合作计划14.14。旧失败实验保留。分批范围和团队交接见
[合作计划第14节](next-stage-linux-compatibility.md#14-p4规划先诊断libcbench再补真实缺口)。
最初从P4.0原入口诊断推进；P3四项库FAIL保留，不构成该阶段的前置阻塞。以下保留原总目标，不代表新增重复实现。

角色 B 的后端实现、专用验证与交接见
[文件系统调用后端开发计划（仅 B）](filesystem-syscall-development.md)（2026-11-17）。
该计划只细化 B0—B5；公共 syscall、盘布局与 exec/mmap 接线仍按原分工整合。

主要文件：`kernel/file.*`、`sysfile.c`、`syscall.*`、`fs.c`、`fat16.c`，
必要时 `linux_mmap.c`；用户专项在 `user/`，运行入口在 `scripts/boot/`。

1. 保留并回归现有 `pread64`、`readv/writev`、原生 rename；实现需求矩阵中
   确有消费者的 `pwrite64`、truncate/ftruncate 和同步接口。只对具备真实
   后端语义的组合开放；FAT16/只读 ext4 仍按各自能力返回错误。
2. 将位置 I/O 改成内核缓冲与有界分段，保证坏用户指针、短写、追加、
   OFD 偏移与 mmap 一致性；截断与现有映射冲突先按规格拒绝。
3. 运行 libcbench 原入口，定位非文件瓶颈；不因后端容量不足而删除原负载。

通过门槛：位置与链接/重命名专项、重启读回、故障注入、双架构原 ABI 回归。
同步能力须核实设备 flush 才能计为实现。

以下为原PR分支的历史记录，尚不代表与当前P2整合后的新验收：

实施记录：`c24bbac` 接通 `pwrite64(68)`，在 OFD 位置锁内暂存/恢复位置，写路径复用
既有 backend 并保留 `O_APPEND` 与拒绝 native 稀疏洞行为。原 `linux_pread` 用例新增位置写、
坏指针、非法/越EOF位置、只写fd和共享偏移断言；RISC-V 与 LoongArch 均通过该原程序、
`linux_task` 和完整 `usertests -q`。`linux_mounttest` 另验证 FAT 文件定位写后内容可见且
共享位置不变。最终日志：`logs/run/smoke-docker-riscv-qemu-GHZhsWgs/`、
`logs/run/smoke-docker-loongarch-qemu-mSb30DHi/`；两轮均挂载固定官方 ext4 盘只读。

`ad06d4b` 接通 `truncate(45)`/`ftruncate(46)`：native 支持零填充稀疏扩展、缩短回收尾块并清除EOF
之后的残留字节；FAT 使用真实簇分配/释放，路径和fd形式均覆盖。活跃 inode 映射使两种接口返回
EBUSY；只读 ext4 仍拒绝路径写入。选装原程序及FAT mount 专项在双架构通过，连同 `linux_task`
与完整 `usertests -q` 的日志分别为 `logs/run/smoke-docker-riscv-qemu-2WMkcrVm/` 和
`logs/run/smoke-docker-loongarch-qemu-WXudCE94/`。

`67f2b06` 接入 virtio-blk FLUSH 特性协商及请求；`fsync(82)`/`fdatasync(83)` 对
native 文件先等日志事务提交，再 flush 设备；对 FAT 文件在挂载 I/O 锁内 flush；
无设备 flush 能力返回 EOPNOTSUPP。只读 ext4 文件无可写脏数据时成功。`77ed934`
在 `linux_pread` 所调用的 `linux_preadtest` 中覆盖 native 同步调用、非法 fd、只读
ext4，并在 FAT `linux_mounttest` 中覆盖两个同步入口；`519e4a3` 补充管道的 EINVAL
断言。RISC-V、LoongArch 均通过
`linux_mounttest,linux_pread,linux_task,usertests -q`；最终日志为
`logs/run/smoke-docker-riscv-qemu-EDeqLYUK/` 与
`logs/run/smoke-docker-loongarch-qemu-Ph0yjyhJ/`。当时P4的libcbench、重启读回和
故障注入尚未验收；本轮重启与错误路径已在下节收口，libcbench仍待后续。

#### PR #3：在当前 P2 基线上修复文件同步（已完成并合并）

本轮按用户批准的评审建议推进：先交付P2，再修复原PR #3；#8保留为后续P3候选，
不整包接入#4—#7的旧线程模型。P2共同基线为`485ac67`，产品与E70快照一致，
既有QEMU9.2.1完整串行718/868证据复用，不重复运行未改变的P2。

- 保留原PR提交历史，将P2合入原源分支`stage/p1-fs-write`，本轮不强推或删除分支。
- native fsync/fdatasync必须覆盖同inode、包括其他mm的可写SHARED缓存：同步期间
  固定缓存页与inode映射引用，真实writei后提交日志并FLUSH；失败返回真实错误。
  不持PT锁跨I/O，不遍历/暂停所有task；并发写入不提供原子文件快照。
- 合并只读块查询接口，保留P2的exec nofail预检/覆盖写回合同；稀疏扩展先正常flush
  分配块，再进入不可逆提交。修正只读fd与负length的ftruncate错误分支。
- **按用户本轮决定，所有新增验证只使用线上对应QEMU9.2.1，不再跑QEMU10。**
  固定Docker工具链，双架构文件/VM/线程专项、独立可写盘重启读回、FLUSH错误路径，
  最后完成QEMU9无输入平台原清单；官方盘只读、保留原断言和5秒预算。
- 原PR验证和当前整合验证分别记录；新结果绑定新源码快照，不借用E70成绩。
  用户本轮明确免除队友review并授权直接合并。验证完成后更新原PR并整合目标分支；
  保留串联分支历史与指定提交身份，不强推或删除下游依赖分支。
  原PR #3现已合并到`xv6-test`，交付`aa26609`；P4 libcbench与完整P3不在本批范围。

专项已完成：243项产品快照`3990322d24be92fe130580e94e775b96440f289d42c0a7e86156870dfd60c5e4`，
QEMU9.2.1双架构四核各16/16，完整入口19/19；独立可写盘SIGKILL后冷启动读回两架构均通过。
同测试ELF、仅移除inode缓存同步的两项因果负例均在真实字节断言失败并exit1。
真实QEMU blkdebug FLUSH-EIO与真实ENOSPC后的失败/重试/页pin及租约回收均通过。
完整QEMU9平台已结束：718/868，1252个原身份及原评分断言零退化、零增益；150个真实FAIL保留。
PR #3源码与约定验收均完成，正式结果和限制统一见测试表E71。
当时交付时的后续建议为：#8先适配当前P2的映射生命周期、futex key、内部暂停与原期限；
#4/#7仅提取错误码/运行器/额外测试等独立增量，#5/#6旧模型不整包合并；
PR #3当批没有启动P3，后续用户授权的剩余PR批次见下文。
交付复核时，远端`stage/p1-fs-write`已不存在，#4实际目标已为`xv6-test`；本轮未执行删除
或修改#4目标，变更归属未知。后续按实时PR状态重审，不按旧链重建分支或直接合并#4。

#### 剩余PR #4—#8整合批次（已收口）

用户本轮授权一起处理剩余PR，并沿用免队友review、验证完成后直接整合到`xv6-test`的决定。
基线`ac3fb5e`（E71）已含P2与PR #3；保护用户原有未跟踪文件，不改写远端历史，不删除分支。

- #4：保留当前P2生命周期，采用allocproc的ENOMEM/EAGAIN区分、真实子状态检查及匿名
  PRIVATE MADV_DONTNEED。匿名内容丢弃须释放页/RSS，VMA保留并在合法后续访问补零；
  同步覆盖fork、mprotect、用户复制、权限与回收，不能把原位清零宣传为资源回收。
  非THREAD的exit_signal0及__WCLONE/__WALL继续按当前合同暂缓，不搬入旧proc字段。
- #5/#6：用当前P2的真实组/exec合同和既有证据核对后关闭为已替代，明确并非Merged；
  不将旧串行mm、旧init锚点或提交后可失败路径覆盖当前实现。
- #7：只迁移当前缺少的exec/信号交错测试，旧runtime由P2替代。确定性插桩只在私有源码
  快照中运行、记录补丁及身份，不在生产内核保留诊断syscall或按测例名分支。
- #8：适配当前P2后接入WAIT/WAKE/WAIT_BITSET/WAKE_BITSET、原期限与clear-child-TID唤醒；
  修正地址/页生命周期、shared key复用、内部EQ513续接与参数错误。仅为P3初始切片，
  初始范围原排除REQUEUE；C250发现回退后用户批准仅补最小3/131，D已实现并完成专项与完整平台约定验收，已合入`xv6-test`。
  robust、取消信号或socket未获本轮扩展批准，不提前宣布完整pthread/P3完成。

各原PR更新采用/舍弃范围和真实验收，保留源提交归属；有效增量分别形成可构建提交，
批次最后冻结同一候选源码，统一运行QEMU9.2.1双架构窄回归、完整入口及完整平台原清单。
不再测试QEMU10；固定Docker镜像、原5秒用例预算、只读官方盘及独立可写snapshot。
按1252个原身份及原评分逐项对比E71，新增FAIL不以总分增益掩盖；更新测试表、规格、ADR及讲义。
本批D已完成约定实现与验收；原PR #4/#7/#8已由GitHub确认Merged，#5/#6已关闭为被P2替代、未Merged。
保留原源提交：#4为`3f06838`、#7为`429e370`、#8及最终整合为`5021055`；目标`xv6-test`已更新。

#4候选已完成双架构QEMU9窄验：B各7/7含pressure/OOM，C各3/3覆盖VM及64轮同页首次缺页。
C的243项产品归档为`78396dece4f8c0574fd4abee1eb63801ec779f74ffacebbb7cd7debb1ecd6023`；
首轮A因233包装未接线而链接失败，已补齐并保留失败收据。#5/#6已关闭为已替代、未Merged；
#7测试已迁移并完成窄验，#8初始futex已实现且专项通过，见下文。
源码/窄验完成不表示本批完整平台已验收。

#7候选保留当前P2 runtime，以选装`linux_execmat`及`exec-signal-matrix.py`迁移有效测试。
公开模式验证pending/STOP-CONT后exec；私有快照在PREPARE/COMMIT真实切点分别验证
STOP→CONT、默认USR1/TERM、模拟预提交EIO回滚及COMMIT后KILL。私有模拟EIO不作设备故障证据，
不在产品内核添加诊断syscall；每个场景检查真实子退出、身份与内存/缓存恢复。QEMU9双架构1/4CPU的32模式和8次启动均已实跑通过；
245项产品快照`b7272b87a204c2ecb55ed8ef2e6b38d8a63c33820f0ba6d7e3bbbc8145fb8f09`，公开/私有用户ELF相同。
生产kernel相对#4候选未变，私有kernel只增exec.c切点；正式平台留批次最终快照统一验收。

#8候选使用持久等待节点及mm/OFD引用，key不依赖PA；EQ513/STOP期间保持队列和原期限，
清TID在futex→PT下写零并选择普通key，醒后/终止时统一锁外释放引用和节点。
B的248项产品快照`3260a6a6c54f2628c4a9c8c916119e0a43d8e76e8fb7d35a78e1c32d1e9521fa`
在QEMU9.2.1双架构1/4CPU均通过公共`linux_futextest`，含ABI、clock/mask、PRIVATE隔离、
跨mm原生SHARED alias、discard、真实EINTR和已观察睡眠后的clear-TID WAIT返回0。
初轮A仅探针格式触发-Werror，修正格式后通过，未放宽编译条件。
C的250项产品快照`26c77dc4ef63a8196f92eac5f7b85709fe48ec001f4f13a721ad5cc2de418ac9`
补入`linux_futexex`及矩阵，QEMU9.2.1双架构1/4CPU共36场景与8启动全部实跑通过；
公开WAKE/100/200ms期限、私有PREPARE内未改锁字WAKE与原期限、COMMIT清理及STOP
WAKE/到期均核验实际入队/切点/结果和资源恢复。私有副本仅增exec.c/futex.c观察overlay，
不提交诊断接口；模拟预提交EIO不作设备故障证据。原始结果保存在
`logs/run/pr4-pr8-integration-u9HKu2GH/futex-exec-run/verification.json`。
C250完整平台及1252原身份对照已结束，但存在回退，结果见下节。
最小REQUEUE增补现已冻结D250，专项结果见后文；C250专项或平台结果不能作为增补后的实测。

##### C候选完整平台阻塞与最小REQUEUE批准记录

C250完整QEMU9.2.1平台已结束：RV/LA各musl204/217、glibc160/217，共728/868。
相对E71有14项增益，但两架构musl的static/dynamic `pthread_cond`共4个旧PASS变为
原5秒timeout，不能相抵；原评分重放为1388/1544，不是新线上分数。候选因此未通过
零回退门槛，当时未放行PR #8；公开futex与exec专项不能替代完整平台放行。
G0已有原musl条件变量实际REQUEUE=131及普通形式3 fallback证据；初始WAIT可真正
睡眠后，缺少迁队的调用链不再闭合。

用户现已批准本轮补**最小FUTEX_REQUEUE=3及PRIVATE形式131**并继续#8整合。
该批准已形成下述D候选，专项和完整验收分别记账；本次批准不等于完整P3或后续bench/lwext4方案已批准。
不扩展CMP_REQUEUE、WAKE_OP、PI、robust或取消。先核对实际原ELF及Linux的计数/错误
优先级；在当前VM/futex/PT合同下原子唤醒前缀和迁移后缀，正确转移目标key引用，
保留节点、bitset和原期限，覆盖相同/不同地址、跨mm原生SHARED、坏地址、超时、
信号、EQ/STOP及退出回收。新增机制须完成双架构1/4CPU专项，并用最终同源完整平台
证明旧PASS不退后才合并；不改原runner、5秒预算、有效断言或官方盘。

##### D最终交付：最小REQUEUE与约定验收完成，已合并

D的250项产品归档SHA-256为
`1cef80a46a912b82c956d19da8e7bf634f2116d75857337af82521ec3c973607`，
相对C只改`kernel/futex.c`、公共探针、生命周期探针及其Python运行器4个文件。
REQUEUE3/131按低32位整数count、负count先EINVAL、0/0验证两个key、wake+move总数、
same-key允许实现；保留原WAIT参数/节点/bitset/原期限，只转移当前key/pin。
目标引用预取及旧pin锁外释放，迁移不完成/重新登记WAIT；CLOCK_REALTIME对本REQUEUE返回ENOSYS。

本轮QEMU9.2.1实测：双架构1/4CPU公共probe四组全部通过；扩展生命周期共56场景与
8启动全部通过，包含exec PREPARE暂停中迁移后WAKE/原期到达、COMMIT回收及STOP迁移。
原musl `pthread_cond`与`pthread_cond_smasher`在双架构static/dynamic共8个身份窄测全部通过，
保留原ELF、runtest及5秒预算，官方源盘前后SHA一致。窄测只在私有副本扩充launcher白名单与
Python CASES，不修改验证断言或产品launcher；不是完整原217项清单成绩。
证据分别为本批日志目录的`pr8D-public-verification.json`、
`pr8D-futex-exec-run/verification.json`、`pr8D-cond-narrow/verification.json`。
D已完成完整入口19/19、exec/信号32场景及8启动、公共probe四组、futex生命周期56场景及
8启动、原条件变量8身份窄测与完整平台验收。逐1252原身份对照E71为0退化、18增益；
libctest736/868，两架构各musl208/217、glibc160/217，132个真实FAIL保留。
basic四组合各102/102、BusyBox各55条完整wrapper及原评分54/55、Lua各9/9保持；
原评分重放1396/1544，不是新线上分数。严格platform driver因132个已知FAIL仍退出1，
没有改成假成功。完整对照证据为本批日志的`pr8D-platform-comparison/verification.json`，
正式记录见[测试表E73](../spec/official-test-status.md)。D已完成本批约定验收并以`5021055`合入`xv6-test`；
C的728/868、14增益/4回退及1388/1544保留，不删除失败记录或借窄测覆盖。

### P5：lwext4 后端与真实辅助盘

主要文件：新增上游 C 源码及专用配置/许可清单、适配模块；
`kernel/disk.h`、`virtio_disk.c`、`linux_mount.*`、`linux_fs.c`、`file.*`、
`sysfile.c`、`scripts/mkaux.py`、`Makefile`。

1. 固定上游版本、SHA、许可与特性矩阵；先用独立内存/文件块设备验收
   长名、目录、读写、链接、rename、截断、ENOSPC 和 open-unlink。
2. 在辅助盘新增 p3：镜像生成、MBR 解析、slice/minor、raw 写忙保护与
   `/dev/vda3` 一起交付；保留 p1/p2 字节和官方盘只读性。
3. 后端对象以挂载实例+inode 标识；公共层接入 mount/open/stat/getdents/
   cwd/dirfd、定位 I/O 与卸载引用。先接基本文件接口，再分别接 exec/mmap
   的写互斥、映射可见性与 EOF 规则。

通过门槛：双架构 guest 真实块 I/O、重启读回、4 MiB 与两份 8000 KiB 文件、
open-unlink、忙卸载、故障/回滚和默认 FAT/native 回归。宿主 lwext4 测试
不算 guest 接线通过。

### P6：原文件负载与本机 socket

2026-11-22更新：P4资源与默认libcbench、iozone最小共享/装载接线及六组入口均已交付，
累计代码提交见[iozone交接](iozone-public-integration.md#8-续接与交付边界)。
四组合iozone各7项输出完成、1项原向量模式不支持；不计32/32，也不代表网络或完整libctest通过。
用户选择继续暂缓网络；lmbench的LM0取证已完成，LM1-A已补pselect fd集合，四组合原首条均有有效测量，
最终平台验收与完整脚本边界见[lmbench计划](lmbench-original-workload.md)。其他公共接口和新映射模型仍按具体方案审阅。
后续原调用取证已完成；该计划第11节的只读文件共享页LM2-R已完成源码和规定验收；可写SHARED及其他资源扩展仍须按证据审阅。
以下为总体目标，不将待审阅的新文件SHARED/资源扩展当成已获批准。

1. 按原路径与资源运行 iozone、lmbench、UnixBench；每个脚本核对真实内容、
   子进程状态、容量、耗时和未运行项。写入目录与官方只读执行文件分离。
2. socket 另立独立规格与代码批次，先按原 functional/socket 调用表实现
   本机 IPv4 回环 UDP/TCP，再处理 NONBLOCK、poll、信号、关闭及耗尽。
3. 固定最终源码与输入，运行双架构平台无输入提交链、basic、BusyBox、Lua、
   完整 libctest、原生/SMP/文件故障回归；逐身份对照原基线。

P6 不把 iozone 的完成等同于网络或 libctest 完成；不同套件分别记账。

## 接口与批次依赖

```text
P0 需求/基线 → P1 fd/上下文引用 → P2 共享 mm/clone → P3 futex/robust
                           └────────→ P4 文件接口 ─────→ P5 lwext4 → P6 文件负载
P2/P3 的稳定等待与生命周期 ───────────────────────────────→ P6 socket
```

P5 的上游源码调研与独立后端测试可与 P3 剩余同步同时准备；公共文件接线遵守
P1/P4 的所有权合同。[合作方案](next-stage-linux-compatibility.md)提供角色与接口细节，
已交付C0及P2不重复建设；冲突时以本计划的批次顺序和
[目标规格](../spec/next-stage-functional-contract.md)为准。教学背景见
[第21讲](../lecture/21-libctest-futex-and-lwext4.md)。


2026-11-24网络接续：按[独立网络计划](loopback-network-public-integration.md)，NET1公共接线与规定验收已完成，
完整平台800/868，八个socket原身份新增通过且零回退；NET2会话源码已交付，原iperf普通47/48，
启动竞态及稳定原身份验收仍待收口。NET3定时器/netperf与NET4默认入口继续待审，原库取消点缺陷不变。
