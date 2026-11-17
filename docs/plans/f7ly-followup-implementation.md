# 参照 F7LY 节奏的后续代码编写计划

状态：实施中（P1 的 fd 引用与文件上下文共享已交付；P2 已接通受限共享 mm、sighand 与 TLS，生命周期收口及 G0/G1 已完成；G2—G6 和完整线程组仍未完成）。决策见[ADR 0007](../adr/0007-follow-f7ly-sequence.md)，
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

该切片仍缺 `CLONE_THREAD`及多成员组、`exec`/`exit_group` 对同组 task 的语义、并行执行
同一 mm（当前以 ticket 串行化）、坏指针与 OOM 交错的原始 pthread 负载门槛；
P2 尚未完成，P3 暂不开放。

后续集成复核定位到共享 mm ticket 等待与 wait4 的锁依赖：调度器原先持有排队 task
的 `p->lock` 等 ticket，正在运行的父 task 若检查该 child 会阻塞，无法离开当前 mm。
现已改为先释放 task 锁再等 ticket，获得轮次后重新检查 task 状态；取消失效预留时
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
这些是生命周期切片验收，P2线程组与原同mm并行门槛仍未完成。

#### P2线程组细化方案：G0/G1已完成，G2—G6待实施

本方案接在生命周期收口之后。当前G1已接入单成员组TGID/TID和稳定cookie，仍拒绝CLONE_THREAD，
不提供多成员组退出、组exec或futex；后续状态机均为目标。沿用C与双架构接口，
同mm串行模型的功能验证与真正并行验收分别记账。

| 小阶段 | 范围与依赖 | 验收及停止条件 |
| --- | --- | --- |
| G0：调用矩阵与状态机（已完成） | 四组合8份原ELF/库的clone/TID/TLS、futex/robust和内部信号矩阵；Linux参考与task/group所有权、状态/锁序合同已冻结，见目标规格§1.1—1.4 | E67仅为合同取证；产品源码未变，不计WHU成绩，不开放flag或信号号 |
| G1：组对象与身份（已完成） | 普通进程使用单成员组附件，TGID与mm引用分离；父关系仍由p.parent唯一维护，不预建成员表；独立TID及稳定task cookie | 身份、失败/成功exec及真实消费者验收完成；sleep owner/scheduler用cookie；无THREAD的CLONE_VM仍独立可wait，证据E68 |
| G2：clone准备与发布 | 分离flags与exit_signal，THREAD要求SIGHAND、SIGHAND要求VM；FILES/FS仍按各自flag共享。候选USED先参与组终止屏障，发布前重查组exec/exit状态 | 合法组合、TLS、4字节parent/child TID、坏地址及OOM逐项核验；失败无组/mm/files/fs/sighand引用遗留，不向父组发送每线程SIGCHLD |
| G3：退出、回收、wait与信号 | 区分task exit与exit_group；定义leader先退、最后成员、组状态/退出码、外部父事件、同组wait普通子进程及定向/进程信号 | 组结束只通知一次，leader退出不提前让外部wait返回；非leader在scheduler离场后内部回收；SLEEPING/STOPPED和USED成员均不会漏过组终止 |
| G4：leader/非leader exec | 候选镜像/files/sighand准备、可恢复的成员静止及失败回滚、不可逆提交点、de_thread与TGID/父子关系移交 | 成功只保留执行者且身份正确；可返回失败保留旧组/映射/fd/处置。不得先杀peer，再因最后写回失败返回普通exec错误 |
| G5：原功能回归与P3接缝 | 固定clear-child-tid登记/重置/退出顺序，列明futex唤醒和robust依赖；回归原ABI/文件/VM/信号与平台入口 | raw clone/TID探针不计pthread通过；无futex时join仍未支持；每次成绩绑定实际源码与输入 |
| G6：保留原并行门槛 | 独立解决同mm同时用户执行所需trapframe映射、页表同步、远端TLB与延后回收 | 双架构多CPU同mm真正同时执行与撤映射压力；多核上的ticket轮流执行不能替代此项 |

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

G1—G5可以先在当前串行mm上分片验证身份、共享可见性及生命周期；G6保留为未完成项。
本规划不降低原P2总验收，也不自动开放P3。若建议先交付串行线程组再推进futex，
必须明确提出入口门槛拆分，保留并行验收并经阶段决定后执行。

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
本片源码及约定验收均完成，P2整体仍未完成。下一步完成G2剩余clone合法组合、候选创建/发布屏障与OOM回滚，
不自动推进多成员退出/exec、futex或真正同mm并行。

#### G2首片：parent TID 与旧式兼容flag

当前首片已接入`CLONE_PARENT_SETTID`：父地址空间按4字节写入新TID，坏目标不撤销子进程；
`CLONE_SYSVSEM`在当前无sem-undo模型中作为空状态共享，`CLONE_DETACHED`按旧式无效果flag接受。
`CLONE_THREAD`仍拒绝，且G2剩余的flag/exit_signal矩阵、候选创建/发布屏障与OOM回滚仍待完成，
本片不计作G2完成。parent TID错误地址覆盖NULL、地址1、未映射、只读页和跨`PROT_NONE`；
RISC-V与LoongArch的`linux_task,usertests -q`通过，见E70与E71。
两轮RISC-V失败均为新增测试把父进程断言误用于clone子进程，已修正测试分支后重跑通过；
不属于产品故障。

#### G2第三片：进程槽高水位与回收

`linux_task`以不同用户栈创建至少48个共享mm、独立组的live子task（NPROC=64），直到clone
因进程槽耗尽返回EAGAIN；释放共享门闩后逐个wait并核对共享完成标记，随后确认普通fork型clone可重新创建。
RISC-V与LoongArch的`linux_task,usertests -q`通过，见E73。首次迭代的测试恢复步骤曾误用
CLONE_VM且不提供独立栈，产生用户指令页故障；改为独立mm恢复clone后通过。这是测试缺陷，
没有据此认定内核回归。此证据覆盖并发进程槽高水位及回收，不等同于分配器故障注入，
也未覆盖候选已部分取得VMA/文件/sighand引用后的OOM回滚；这些仍是G2待办。

#### G2第四片：区分 EAGAIN/ENOMEM 与匿名 VMA clone 回滚

`allocproc`将无可用进程槽/ID报告为EAGAIN，将候选task/mm分配失败报告为ENOMEM；Linux clone
保留这两个错误，native fork仍映射为既有的-1。`linux_task`在RV/LA各自RAM配置下填充大量
匿名映射，释放一个chunk保留候选task准备空间，再要求复制源mm时返回ENOMEM；源映射仍可读写，
解除压力后fork型clone可创建。双架构`linux_task,usertests -q`通过，见E74。该回归实际覆盖
匿名VMA的clone内存失败与恢复；文件VMA引用在更晚候选阶段的失败回滚仍需单独证据，G2发布屏障
也尚未实施。

#### G2第五片：文件 VMA 引用的 OOM 回滚

在同一压力用例中先建立native文件的私有VMA，再建立大匿名VMA。候选复制先持有并复制文件VMA，
随后在匿名VMA页复制中遇到ENOMEM；确认父文件映射仍可读，移除父VMA后`ftruncate`成功，证明失败
候选的inode `mmap_refs` 已释放。RISC-V与LoongArch的`linux_task,usertests -q`通过，见E75。
这补上native inode映射引用的回滚证据；ext4只读VMA的对象引用及G2候选组发布屏障仍未验收。

#### G2第二片：拆分 exit_signal 与 `__WCLONE` 等待

`clone` 低8位现独立解析；当前接受`exit_signal=0`和`SIGCHLD`，其他信号继续返回EINVAL。
零信号子进程不排队SIGCHLD，仍可由父进程使用`__WCLONE`或`__WALL` wait4回收；普通wait4
不匹配此类子进程。父进程设置SIGCHLD忽略时也不会因此自动回收零信号子进程。双架构
`linux_task,usertests -q`通过，见E72。该片只实现无信号与SIGCHLD两种等待类别，不开放
THREAD，也不声称支持其他clone退出信号。

`CLONE_CHILD_CLEARTID`/`set_tid_address` 的退出清零已接通：task 在释放 mm 前尝试向
登记地址写入4字节零，坏地址写入失败被忽略；尚不唤醒 futex，成功 exec 仍只重置登记。
`linux_task` 的共享 mm 父子退出场景验证父 task 能观察 TID 写入及退出清零。RISC-V 和
LoongArch 多核 guest 均通过 `linux_task,usertests -q`，日志分别为
`logs/run/smoke-docker-riscv-qemu-FXqbEkXQ/` 与
`logs/run/smoke-docker-loongarch-qemu-sznnH8cX/`。

#### G3首片：分开 `exit` 与 `exit_group` 入口

syscall 93 `exit` 保持当前task退出，94 `exit_group` 进入组退出路径：在 `wait_lock` 下首次请求固定组退出标记/状态，
并请求、唤醒同组非僵尸task；后续退出请求不能覆盖先固定的状态，task最终退出时采用已固定的组状态。当前 `CLONE_THREAD` 仍被拒绝，
所以同组只有一个成员；本片只验证两个 syscall 的独立分派和各自低8位退出状态可由父进程 wait 回收，
不构成多成员组退出、leader先退或组级wait通知的验收。双架构 `linux_task,usertests -q` 通过，见E76。

G3后续状态机检查修正了组退出状态的覆盖问题：并发 `exit_group` 请求现在由第一个持有 `wait_lock`
的请求固定退出码，避免退出结果随最后离场task变化。该不变量在当前单成员模型下不可由运行时竞态触发；
本次双架构四核回归只作为兼容性证据，未验收多成员竞态，见E77。

Linux 默认致命信号和 trap 中的 killed task 现也经 `kexit_group` 收口，并记录首个退出请求携带的致命信号，
使当前单成员进程的 wait 仍报告 signal termination。RISC-V/LoongArch 四核 `linux_task,linux_signaltest,usertests -q`
通过，见E78。该证据只覆盖当时的单成员组行为，不覆盖后续线程组证据E79。

G3线程退出/等待首片已开放满足 VM+SIGHAND 的 `CLONE_THREAD`（线程 `exit_signal` 0/17/10均作为不发每线程通知处理）。
task共享TGID但有独立TID；wait只识别组leader，leader先退时保留zombie锚点，最后成员状态触发唯一父事件，
非leader在scheduler确认离开CPU后自动回收。`exit_group` 会清除并唤醒同组 SLEEPING/STOPPED task，
并阻止EXITING组发布新成员。多成员exec暂返回EAGAIN，避免破坏尚未实现的de_thread事务；
进程级信号广播/组pending、同组wait普通子组的完整竞态及futex join仍待完成。RISC-V与LoongArch四核
`linux_task,linux_signaltest,usertests -q`通过，见E79。

G3信号首片补上`kill(tgid, sig)`查找线程组、向一个未屏蔽该信号的成员排队普通信号，
并唤醒组内睡眠成员；SIGKILL设置固定的组退出原因并唤醒所有成员，见E80。

这一片把全组屏蔽的进程信号保存在组pending中，并接通解除屏蔽后的提升、`rt_sigpending`/
`rt_sigtimedwait`查询消费，以及task退出时进程来源pending迁回组队列。默认停止信号广播到组成员，
父进程在所有live task停止后收到一个停止事件；SIGCONT恢复全组并发布一个继续事件。
RISC-V与LoongArch四核集成覆盖SIGUSR1全组屏蔽/查询/解除屏蔽投递、SIGSTOP/SIGCONT与SIGKILL，
结果见E81。退出迁移和clone/stop交叉等窄竞态仍缺直接压力覆盖；futex join和robust仍待P3。

G3补充了同组 wait 的基本路径：由线程创建普通子进程，另一个同组线程通过`wait4`等待并回收，
依赖共享父组关系而不是把线程TID当成可wait子项。双架构四核完整回归通过，见E82；
多个同组waiter竞争同一子组、leader退出/reparent交错及autoreap组合还需单独验证。

G4前置片把多成员exec的拒绝点移到路径/argv/ELF及files/sighand候选准备之后：准备失败保留原有ENOENT、
EFAULT、ENOEXEC等错误；有效镜像候选仍返回EAGAIN并走统一回滚，避免改动旧组。此改动同时明确拒绝
“leader已退、非leader成为唯一live成员”直接exec，因为它仍需de_thread身份移交。双架构四核集成证据见E83；
可恢复QUIESCING、peer离场与成功提交尚未实现，不能据此宣称G4完成。

G4第二片准备将旧映射写回与销毁拆成两个操作：`linux_mmap_writeback`只执行所有共享VMA的写回，
`linux_mmap_clear(p, 0)`单独撤销映射。现有单线程exec仍在写回成功后立即清理，故本片不改变
用户可见行为；事务实现可在QUIESCING阶段先写回，保留失败回滚所需的旧映射。双架构四核
`linux_task,linux_signaltest,usertests -q`集成回归通过，见E84。de_thread状态机仍未接入。

G4第三片接入PREP发布门闩：exec候选镜像、sighand和files准备完成后，在`wait_lock`下占有组事务，
`CLONE_THREAD`候选即使早已开始资源准备，也必须在最终发布处重新检查并回滚。有效多成员exec
仍返回EAGAIN；失败路径释放门闩，成功单成员exec在切换镜像后结束事务；`exit_group`会解除门闩并
唤醒相关task，避免终止路径遗留事务状态。RISC-V/LoongArch四核`linux_task,linux_signaltest,usertests -q`
通过，见E85。该兼容性回归未构造exec与clone发布的定向并发竞态；QUIESCING、peer安全停放/退休、
leader/TGID移交与定向竞态验收仍未实现。

G4第四片加入QUIESCE/等待原语和用户陷阱返回检查点；可中断睡眠在组请求静止时会先退出当前
syscall，peer在返回用户态前报告静止并停放。若exec回滚，因静止而退出的syscall在恢复时重启，
避免把内部协调直接暴露为EINTR。该提交当时尚未接入`kexec`，兼容性证据见E86。

G4第五片把QUIESCE接入`kexec`：候选ELF与参数先准备，阻止新task发布后请求peer静止；在静止
状态下快照sighand/files并写回旧共享映射，随后进入不可回滚的COMMIT，退休同组peer、迁移
leader/父子关系并把exec调用者的TID改为TGID，再安装新镜像。`linux_task`新增非leader线程成功
exec验收，检查exec后`pid==tid==原TGID`且`ppid`不变，并用`linux_run`检查退出码；另覆盖leader
先退出、余下线程exec后由原父进程wait并取得成功状态。RISC-V与LoongArch四核的
`linux_task,linux_signaltest,usertests -q`通过，见E87；新增leader退出场景的双架构`linux_task`
证据见E88。该批成功路径证据未覆盖写回失败回滚、并发clone/exec定向竞态及更复杂的信号/停止交错；写回失败回滚随后由第六片单独验收。

G4第六片增加仅用于私有回归构建的`XV6_MMAP_FAULT=once`编译期开关：第一个共享文件映射写回
返回EIO；`exec-race`模式由测试专用的parent-TID标记选择切点，在THREAD候选完成准备后停在发布前，
直到exec peer取得PREP门闩，再让候选走真实拒绝/回收路径。没有guest syscall，默认产品构建不含注入或调度逻辑。
`linux_task exec-rollback`令非leader在peer阻塞于pipe read时exec；断言返回`-EIO`、组身份和旧映射
保留、被协调中断的peer恢复后完成read、线程正常退出，随后第二次写回成功且文件读回更新字节。
RISC-V/LoongArch私有注入构建通过，见E89。`linux_task exec-race`再断言候选返回`EAGAIN`且
未写child TID/未运行，exec写回失败后组和peer恢复，证据见E91。关闭注入后的当前源码双架构
`linux_task,linux_signaltest,usertests -q`通过，见E92。随机时序/压力下的更多exec-clone交错与
信号/停止交错仍需验收。随后以当前源码重新执行该定向`exec-race`专项，双架构均通过，见E93；
本次仅重验既有受控切点，不替代随机压力或信号/停止交错覆盖。

为增加回滚后资源/组状态复用覆盖，私有回归模式扩为`XV6_MMAP_FAULT=four`：写回失败与下一次成功清理
交替，`linux_task exec-race-repeat`连续执行四轮完整候选clone/exec门闩/EIO回滚/munmap文件读回。
首次四次失败预算方案在两架构均于清理时触发EIO，已修正为交替注入；最终四轮专项及默认构建的
`linux_task,linux_signaltest,usertests -q`均在双架构通过，见E94/E95。此为重复受控时序，不代表随机压力
或信号/停止交错已覆盖。

后续G4压力片增加16轮`exec-race-stress`：每轮使用固定seed生成0—15次yield延迟，并要求至少覆盖8种
延迟档位；候选发布仍经私有parent-TID切点与真实PREP门闩，exec继续注入EIO，逐轮验证旧组/peer恢复、
TID未发布、映射写回和清理。测试控制区映射在每轮末显式释放。RISC-V/LoongArch的16轮压力专项和默认
`linux_task,linux_signaltest,usertests -q`集成回归通过，见E96/E97。该扰动可复现但仍是用户态yield时序，
不能代替真正随机调度或信号/停止交错验收。

新增`exec-race-stop`集成场景：exec worker已在多成员子组中等待时，由外部父组发SIGSTOP，等待整个子组
的WUNTRACED事件，再发SIGCONT并等待WCONTINUED；随后放行worker与候选clone执行写回失败回滚竞态。
双架构专项及默认`linux_task,linux_signaltest,usertests -q`回归通过，见E98/E99。此证据覆盖
“多成员组停止/继续后进入exec事务”，不声称STOP/CONT在QUIESCE内部与提交/回滚并发交错；该竞态仍待验收。

随后补齐私有精确屏障：候选clone只在fault构建中把共享控制页地址登记给线程组；exec等待所有peer
QUIESCE后写入通知并等外部父进程确认。父进程观察到通知才发送SIGSTOP并确认，exec随后继续到写回EIO，
回滚并唤醒peer；父进程等待组停止事件、SIGCONT/继续事件及子组正常退出。由此覆盖STOP发生在全部peer
已静止、exec仍处于QUIESCE且尚未写回/提交时的失败回滚。双架构定向场景通过，默认无注入的双架构
`linux_task,linux_signaltest,usertests -q`也通过，见E100/E101。该测试屏障只存在于私有fault构建。
同一源码随后重跑16轮伪随机yield的exec/clone回滚压力，双架构通过，见E102。
再增加`exec-race-cont-quiesce`：父进程在屏障确认QUIESCE后先发SIGSTOP，立即SIGCONT，再确认并放行exec；
子组应在写回失败回滚后正常退出，不产生WUNTRACED停止事件。双架构场景及默认四核集成回归通过，见E103/E104。
随后用仅启用屏障、关闭写回故障注入的`XV6_MMAP_FAULT=barrier`构建覆盖SIGKILL：在所有peer静止后杀死
线程组，再放行exec；原父进程取得一次signal-9终止状态，第二次wait返回ECHILD。双架构场景与默认四核集成
回归通过，见E105/E106。
另在QUIESCE屏障打开时发SIGUSR1，再放行exec并触发共享映射写回EIO；失败返回后旧handler须仍有效且恰好
执行一次，peer的阻塞read继续完成，子组正常退出。双架构定向场景与默认集成回归通过，见E107/E108。

再覆盖成功提交语义：QUIESCE屏障确认所有peer静止后，向旧组leader发送SIGUSR1，再放行非leader exec
成功提交并退休旧leader；父进程必须观察到新组以signal 10终止，证明进程pending信号在leader退休时迁移且
不会因exec重置处置而丢失。私有屏障专项与默认无注入的双架构`linux_task,linux_signaltest,usertests -q`
均通过，见E109/E110。该项覆盖一类普通进程信号；实时信号排队、成功exec时停止/继续及多个同时pending信号
仍需单独核验，不代表G4已完成。

随后增加成功exec中的停止/继续交错：在同一精确QUIESCE屏障发送SIGSTOP，exec提交后父进程观察WUNTRACED，
发送SIGCONT并观察WCONTINUED，最终检查新镜像的TGID/TID/父关系并正常退出。线程父PID由组leader预先记录，
避免把线程自身`getppid()`返回的线程组ID误当进程父ID。与SIGUSR1成功提交场景一起双架构通过，默认四核
`linux_task,linux_signaltest,usertests -q`也通过，见E111/E112。SIGTERM/致命信号和多路pending组合仍需验收。

再覆盖QUIESCE中SIGSTOP后立即SIGCONT、随后exec成功的交错。父进程以WUNTRACED等待到子组结束，断言没有
停止事件且新镜像正常退出；若出现意外停止，测试先继续并回收子组再报告失败。与SIGUSR1迁移及成功exec后
停止/继续事件场景同批双架构通过，默认四核集成回归也通过，见E113/E114。组终止信号与exec的提交竞争仍需
分别核对优先级/返回合同，G4仍未完成。

另覆盖QUIESCE中排队SIGTERM后成功exec：两架构父进程均观察到signal-15终止状态，和SIGUSR1迁移、停止/继续
成功路径一起在同一源码快照通过；默认无注入四核`linux_task,linux_signaltest,usertests -q`回归通过，见E115/E116。
SIGKILL与PREP/QUIESCE/COMMIT竞争的胜出边界及进程级多信号同时pending仍需继续核验。

增加仅供私有回归构建的第二阶段屏障，可在`proc_group_exec_commit`之后、等待peer离场之前暂停exec。
该点向线程组发SIGKILL并放行后，父进程只收到一次signal-9退出，第二次wait为ECHILD；同批重跑
QUIESCE SIGKILL、普通信号/停止信号成功迁移及默认双架构四核集成通过，见E117/E119。该结果确认不可逆提交后
组终止仍优先成为外部可见退出原因，候选新镜像不会被错误地报告为成功exec。对QUIESCE与COMMIT边界、同组task退出
同时发生以及进程级多信号pending的更广交错仍需压力验收。新增屏障仅在`XV6_MMAP_FAULT`私有构建编译，
默认产品构建无该停顿逻辑。原EIO `exec-race` 与 `exec-rollback`分别以独立一次性注入guest复验，见E118。

最后旧mm写回前还需处理将被exec退休的peer的clear-child-TID。若只在peer退出时清零，
该写入可能发生在最后一次共享VMA写回之后，随后旧mm撤销映射，文件仍保留非零TID。
当前实现先在可恢复QUIESCE中快照并清零这些地址，再执行最后写回；写回失败时恢复快照，
成功提交后peer退出仍执行常规清零。独立文件映射回读与一次性EIO回滚均已在双架构验证，见E120/E121；
默认`linux_task,linux_signaltest,usertests -q`集成回归见E122。此处覆盖的是clear值持久化和回滚，
clear-child-TID对应的futex唤醒尚未实现，仍属于P3；G4及G5整体仍未完成。


### P3：futex、robust 与 pthread 原用例

主要文件：新增有实际调用者的 futex 模块，`kernel/syscall.*`、`sysproc.c`、
`proc.*`、信号与等待路径。

1. 先实现 WAIT/WAKE 的 key、原子比较和等待登记，处理唤醒/超时/信号/退出
   竞争；再按G0原调用补WAIT_BITSET的绝对时钟/NULL timeout/MATCH_ANY及
   musl条件变量REQUEUE。PRIVATE与非PRIVATE均有真实消费者；同mm及跨mm
   共享key按实际映射身份分别验收，只有WAIT/WAKE不能计本批完成。
2. `clear_child_tid` 清值并唤醒；实现get_robust_list100的真实查询、99注册/
   注销及robust链与OWNER_DIED，再处理原cancel/detach/once的信号和退出顺序。
   tkill/tgkill和内部信号32/33需满足原siginfo来源；库资源缺口单独记录。
3. 原 libctest 四组合逐身份重跑，记录仍缺的 socket、glibc 契约、locale
   与超时；不能用单个 pthread 探针代替完整原断言。

通过门槛：create/join、mutex、cond、sem、robust/cancel 原身份及丢唤醒
压力测试；无 task/mm/等待节点泄漏。F7LY 的 `1b03e5a0` 是历史起点，
不作为本批实现模板或验收门槛。

P3首片新增`futex(98)`的无期限WAIT/WAKE：WAIT在比较用户32位值后于同一队列锁内登记睡眠，
WAKE按操作数唤醒匹配key；PRIVATE key为(mm, virtual word)，共享key使用当前映射页的物理身份与
页内偏移。task退出成功清零child-TID后用共享key唤醒一个等待者。双架构`linux_task`专项覆盖
线程内私有WAIT/WAKE、EAGAIN/EFAULT和clear-child-TID唤醒，见E123；随后双架构
`linux_task,linux_signaltest,usertests -q`通过，见E124。随后增加无期限WAIT_BITSET、
WAKE_BITSET与位掩码筛选，允许WAIT_BITSET的CLOCK_REALTIME flag和NULL timeout；双架构
`linux_task`覆盖不匹配掩码不唤醒、匹配掩码唤醒、非空timeout返回ENOSYS及零bitset返回EINVAL，见E125。
随后为WAIT接入相对monotonic期限、为WAIT_BITSET接入绝对monotonic/realtime期限；clock timer选择最近futex期限，
到期扫描并直接唤醒对应waiter，不用等待循环轮询。双架构限时专项及完整`linux_task,linux_signaltest,usertests -q`
回归通过，见E126/E127。REQUEUE、映射撤销时的等待节点生命周期处理仍缺，robust链和完整libctest验收尚未开始，不能计P3完成。

### P4：文件接口与 libcbench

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
`logs/run/smoke-docker-loongarch-qemu-Ph0yjyhJ/`。P4 的 libcbench、重启读回和
故障注入验收仍未完成。

libcbench E69首轮运行把阻塞分离为：RV musl 调用 `madvise(233)`，四组合的多项线程/
robust/内存场景出现子进程页故障。现已接通 `MADV_DONTNEED` 对匿名私有VMA的零页
语义；`linux_vm` 原程序验证建议页读回为零，双架构 `linux_vm,linux_task,usertests -q`
通过。该实现因仍保留已分配物理页而不声称回收能力；文件映射和其他 advice 明确拒绝。
libcbench 仍为真实失败，详见[状态表E69](../spec/official-test-status.md#e69-libcbench-首轮诊断与-madvise233)。
P4 的重启读回、故障注入与 libcbench 全项通过仍未完成。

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

P5 的上游源码调研与独立后端测试可与 P2/P3 同时准备；公共文件接线遵守
P1/P4 的所有权合同。原[两线合作草案](next-stage-linux-compatibility.md)中的
C0、11A—11E、B0—B5 提供细节；冲突时以本计划的批次顺序和
[目标规格](../spec/next-stage-functional-contract.md)为准。教学背景见
[第21讲](../lecture/21-libctest-futex-and-lwext4.md)。
