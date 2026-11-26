# IPv4回环网络公共接线与原负载验收

状态：**NET0—NET2已批准；NET0/NET1已交付并完成规定验收；NET2源码已交付，原iperf稳定验收未完成**。核对日期：2026-11-24（Asia/Shanghai）。

2026-11-24已另行批准并完成下文NET2-R独立同步验证；新身份48/48，原iperf成绩和门槛保持。
2026-11-24已批准NET3。定时器、信号兼容及规定回归已完成，原netperf的首场启动稳定性仍待闭合。
[NET3-R](#net3-r) 已通过新身份 40/40，验证监听就绪后原客户端可完成首场。
NET4 两项单组候选已有独立证据。默认入口的源码接线已完成，联合快照待验。[默认网络入口](#net4-default-network)

最初批准 NET0—NET2 统一基线、接通 socket 并验证原 iperf。NET3 的定时器和 netperf 随后单独审阅。

## 1. 为什么现在值得接入

实施前NET0基线已完成共享fd、线程组、信号/futex与正数fd的pselect6规定回归，能够承接网络后端。
当时完整libctest为792/868；四个架构/libc组合的static、dynamic共**8个socket身份**均失败。
最新原始日志的首个错误为`socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP)`返回ENOSYS，
后续UDP收发、TCP监听/连接/accept、CLOEXEC与NONBLOCK也缺公共入口。

固定官方源码`8b58dd16d26d30f7c74d48d5832d870d3051b703`的
[functional/socket.c](https://github.com/oscomp/testsuits-for-oskernel/blob/8b58dd16d26d30f7c74d48d5832d870d3051b703/libc-test/src/functional/socket.c)
与这些原诊断的调用和行号相符。PR提供的正是这类IPv4本机通信，而非外部网卡驱动。
它既可能闭合上述8项，也为原iperf/netperf提供真实消费者，适合作为下一功能候选。
这是实施前的失败基线；本轮8项增益及当前验收状态见第7节。

网络不解决lmbench的hello执行格式、单p3资源布局、可写文件SHARED/文件缺页或lat_ctx容量。
这些仍沿[lmbench计划](lmbench-original-workload.md)独立推进；两条路线不互为前置，当前也未进入全面性能优化。

## 2. 本次核对的版本与证据

| 对象 | 实际状态及证据边界 |
| --- | --- |
| 远程基线 | `ea5e8be`；默认六组仍为basic、BusyBox、Lua、libctest、libcbench、iozone |
| LM整合候选 | 393项源归档`447bc286bf7ebf6221bc89d99cb6998f4a13eb4b19a9373f19725a8b55d5516b`；入口19/19、六组零回退；实现提交43770d4、6a5162b；取证工具5c768bb；发布前逐项确认393输入等价 |
| [PR #15](https://github.com/sevailen/Whu-os/pull/15) | OPEN，目标`xv6-test`；2026-11-23重新打开，head仍为`7a15359ba7c7433c272ae2329f13b9d527a7f027`，11个文件、一个提交；未提供CI检查结果 |
| PR的角色 | 网络后端交接，尚缺公共接口。GitHub的MERGEABLE只说明文本可合并，不证明能够构建或运行 |
| [参考集成快照](https://github.com/sevailen/Whu-os/tree/1cff28baaecf77830c14f69d32942d06519cbd15) | 作者报告iperf两轮各24/24；netperf首轮10失败、2超时、8未运行。它还包含文件/构建和另一版pselect变化，只作接口对照，不能整体覆盖当前实现 |
| 本轮证据 | `logs/run/worktree-pr-review-20261123/`保存PR/API状态、原8个socket身份、源码与参考差异；该次评审未运行网络用例，不将作者成绩计入[唯一测试表](../spec/official-test-status.md) |

## 3. PR实际交付了什么

`kernel/linux_socket.[ch]`提供有界IPv4回环端点：UDP数据报队列、同端口多流按已连接对端优先分发，
TCP监听队列、connect/accept、双向字节流、半关闭、错误及端点回收。
每方向字节环上限64KiB；UDP队列上限32包且受256KiB接收字节上限约束，队满可丢包。
就绪、超时、PEEK/TRUNC/WAITALL、部分非阻塞收发及受限socket选项已有实现，仍需接线后实测。

其余文件包括urandom设备节点/回调、设备专项、socket专项及原网络脚本的独立运行器。
不包含公共fd类型、文件读写/stat/close路由、syscall分发、setsid或setitimer的完整接线。
不承诺外网、路由、物理TCP拥塞/重传、AF_UNIX或完整socket API；不得把回环吞吐当外部网络能力。

## 4. 接口差距与模块边界

| 模块 | 当前缺口与实施合同 |
| --- | --- |
| fd/OFD | `file.h`增加FD_SOCKET及端点指针；`fdalloc_from`当前仍为static。成功安装才移交file引用，失败由调用方释放；dup/fork共享OFD，最后close才回收端点 |
| 文件路径 | `file.c`接初始化、最后close、标量/向量IO和filepoll；`sysfile.c`接socket stat及空路径元数据。逐一核对fcntl、seek、fd复制、CLOEXEC和错误路径；零长度UDP发送不能被通用快速返回吞掉 |
| ABI/构建 | 分发198、200—210、242共13个socket入口；接入Makefile和`linux_socktest`/`linux_netbench`独立ELF链接规则。当前TEST_PROGRAMS尚不接受这两个程序 |
| 随机设备 | 提供真实`linux_random_read(int user, uint64 address, int count)`，复用现有DTB种子/用户随机域及有界短读；保持278的flags、错误和清零合同。设备readv、Linux stat中的null 1:3及urandom 1:9一并接通，保留内部设备号 |
| 等待 | 采用已验收LM1-A的pselect6和现有ppoll。网络后端提供socket真实就绪钩子，不重新引入参考快照的另一套pselect；保持期限、mask、EBADF及exec暂停协议 |
| 会话，NET2 | 当前task_group无PGID/SID，157未分发。为daemon设计真实setsid、fork继承、exec保留及/proc字段5/6；明确组锁/生命周期边界，不以固定成功代替会话身份，不据此宣称完整job control |
| 网络后端 | 维护socket端点/队列、UDP多流分发、TCP阻塞/唤醒/半关闭与回收；交付错误、内存不足、关闭和端口重绑复现，修正后端问题 |
| 原负载 | B整理固定原盘/ELF/脚本/argv及失败收据；A负责统一运行器、公共接口和候选验收。公共头文件、syscall、Makefile由A统一接线 |

既有交接入口为[功能合同](../spec/next-stage-functional-contract.md#loopback-network-contract)。
不为绕过尚缺的公共接口另外造一套fd安装器、随机源或等待模型。

## 5. 分阶段实施与门槛

| 阶段 | 目标与范围 | 验收与交付 |
| --- | --- | --- |
| NET0：共同基点 | 先把已验收LM候选形成可共享依赖，复核PR head/远程变动及文件归属。保留当前只读共享页、pselect和已交付lwext4能力 | 记录依赖提交与实际源码清单；目录/快照存在不能代替交付。明确公共集成与网络后端修复边界 |
| NET1：公共socket与设备 | 接入网络后端及完整fd/文件/ABI/随机设备依赖，保持候选可构建；先解决8个原socket身份，不要求daemon或定时器 | 双架构构建；socket/设备/随机专项；1/4CPU的close/dup/fork、非阻塞、超时、信号、exec ABORT/COMMIT、内存/描述符耗尽和回收；原8项按原runner与5秒预算验证 |
| NET2：原iperf | 补setsid及会话元数据；完善网络独立运行器，保留原脚本、ELF和argv。使用当前pselect就绪机制 | 四组合各6场景，两轮分别核对24/24目标；真实双端字节/速率、UDP报文/丢包、5路并行和反向流；强制外层超时后清理、同guest重跑及TCP/UDP端口重绑；最终候选完整六组及原身份/断言零回退 |
| NET3：netperf，已批准 | 兼容SA_INTERRUPT并实现setitimer(ITIMER_REAL) | 定时、重设、取消、周期、fork不继承/exec保留、组信号交付及阻塞IO中断。原5场景×四组合共20项重新取证 |
| NET4：默认入口，另审 | 独立原负载通过后再确定网络与lmbench的接入顺序、整组预算、资源所有权和自然关机 | 扩展现有提交契约/解析器并在新快照完整验收；现有六组保持，不能把诊断入口当成默认提交完成 |

NET1若8项均新增通过且旧项无回退，libctest目标可达800/868，其中两musl组合各217/217。
这只是有条件的验收目标；glibc取消点、locale/库差异不会因增加网络而全部消失。
若NET1单独发布，也须完成对应完整平台；若与NET2合为一个交付候选，完整平台绑定最后快照，
不为无新疑点的同源文档修改重复运行。

## 6. 实施前须闭合的风险

1. **OFD与端点生命周期。** 检查pending/connecting/peer链接、fd安装失败和accept坏地址回滚；
   file引用必须覆盖阻塞IO，file表锁不能跨最终close。验证监听关闭、对端关闭、超时及真实资源恢复。
2. **锁和等待。** 核对loopback锁与files/ftable、ticks、task/signal、PT的顺序；copy路径遵守现有PT短锁合同。
   对exec暂停后的原SO_*TIMEO期限、已提交IO前缀和真实EINTR分别验证，不能只运行200次正常建连。
3. **运行器隔离。** PR运行器用单调PID和私有guest清理`pid > owner`的后代；这依赖客体无其他并发负载。
   musl目录/解释器准备尚未采用现有运行器的完整拥有权清理。独立验证先限制在私有guest，NET4须改接既有身份/清理合同。
4. **资源画像。** PR脚本当前默认2CPU，且未向`smoke.command`传memory，默认RV128MiB/LA256MiB。
   NET2须提供明确1CPU/1GiB画像并记录实际command.json；压力专项另用1/4CPU，不能混用成绩。
5. **定时器新模型。** NET3需明确timer所属线程组、硬件期限、周期重排、退出回收及锁序；
   不持ticks/task锁调用会反向取锁的信号路径。SA_INTERRUPT安装与读回先按Linux参考核对。
6. **文档与集成来源。** 参考`1cff28b`的公共接线也包含FS/构建变更，不整体复制；
   保持当前已验收实现。

## 7. 验证与进度记录

新增运行仅用规定Docker镜像及QEMU9.2.1，复用兼容空闲容器并串行；源码/构建/日志独立，
官方源盘只读、可写盘snapshot。记录实际镜像ID、源码内容/模式、CPU/RAM、libc、原输入SHA、
命令、预算、原始输出、退出和前后磁盘散列。原失败、超时、未运行和不支持分别报告。

优先使用现有`firmware-entry-test.sh`、`docker-submission.sh`、完整libctest及生命周期矩阵，
再接PR的`netbench.py`；新参数与调用以实际脚本实现和help为准。NET1/NET2的原输入校验、
吞吐/字节量和清理断言均保留，原盘和程序不改，原5秒libctest预算不变。

实现时维护本计划、现有功能合同/ABI/spec和既有ADR；唯一滚动成绩仍在官方测试表。
NET0已完成分段源码交付，393输入内容及模式与已验收候选一致。NET1已完成双架构规定验收，NET2保留原iperf启动竞态；未直接合并PR #15。
已批准发布已验收成果并继续NET1/NET2；NET3/NET4仍待另审。

### NET1/NET2实施进度

公共fd/文件/ABI与随机设备、setsid及会话元数据已接通；pselect保持NET0实现。
已完成双架构1/4CPU的28项专项及40个socket/exec私有切点，结果分别绑定候选4源码和明确overlay。
候选2新增设备检查漏接调用的编译失败、候选3的OOM清理分配失败均保留；未降低耗尽和回收断言。
候选5补真实EINTR与/proc继承回归，双架构1/4CPU共32项通过；分段提交树另完成4/4/32项独立专项及构建、盘散列检查。两轮原iperf及最终完整入口/六组平台均已执行，原失败如实保留。
NET1完整平台已确认为800/868，八项socket新增通过、旧身份/断言零回退；未直接接受PR合并，NET3/NET4未启动。
证据目录为`logs/run/net-integration-20261124/`，包含每轮实际源码清单、构建、命令及原始输出。

### 原iperf启动竞态与续接边界

候选5普通运行保留完整两轮：第一轮四组合24/24，第二轮23/24，合47/48；
RV第二轮musl BASIC_UDP报告Connection refused，其余47项均完成真实流量。
每架构的强制外层超时、后代回收、两种端口重绑与后续同guest运行均完成。
独立RV诊断轮两次各12项均通过，不能回填普通轮的失败。

原脚本先执行`iperf3 -s -p 5001 -D`，随后立即运行客户端，没有daemon就绪等待。
私有无返回值改写的syscall时间线观察到：daemon父进程退出、第一次setsid后，
客户端203返回-111；之后daemon第二次fork、IPv4 bind与listen201才完成。
这是已观察到的启动次序竞态，不把正确的ECONNREFUSED改为延迟成功，也不按程序名改变调度。
观察补丁、原输入散列、原始日志与普通失败均保存在本阶段证据目录；诊断会影响调度，不能用于性能结论。

NET1的内核接线与原socket身份验收独立收口。NET2保留真实setsid实现和原运行器，
原脚本稳定验收尚未完成；不因为诊断轮通过而将NET2标为全完成。
后续建议先固定Linux参考上的daemon启动顺序，再单列可审阅的用户态启动同步方案；
任何修改原脚本/原ELF或引入额外服务端的方案，都只能另记新身份诊断，不能回填上述原失败。
通用调度改动须有独立正确性/成本证据，不作为本轮追分手段。NET3/NET4继续待审。

### Linux参考已完成：daemon退出不保证监听就绪

2026-11-24在规定镜像中复用空闲容器，使用已核验的QEMU Linux-user **9.2.1**，
运行两张固定官方盘中的四份原`iperf3`。实际宿主为Linux 6.6.87.2；
这是Linux系统调用参考，不是WHU客体，也不是1CPU/1GiB平台性能测量。
四份iperf均为静态ELF；daemon反汇编核对的是程序内的实现，不能用盘上共享libc代替它。

| 参考检查 | RV musl | RV glibc | LA musl | LA glibc |
| --- | --- | --- | --- | --- |
| 普通daemon启动后，直接运行原首条UDP客户端 | 完成 | 完成 | 完成 | 完成 |
| 受控暂停在Linux真正执行listen之前，daemon父进程已退出0 | 客户端退出1/ECONNREFUSED | 同左 | 同左 | 同左 |
| 恢复并确认真实listen返回0后，再运行相同客户端 | 完成 | 完成 | 完成 | 完成 |
| 前台原ELF使用`--forceflush`，从管道收到监听就绪行 | 真实listen已返回0 | 同左 | 同左 | 同左 |

前两类客户端保留原`-c 127.0.0.1 -p 5001 -t 2 -i 0 -u -b 1000G`选项；
四个普通与四个恢复运行均经现有`iperf_evidence`核验双端正字节/速率及UDP报文计数。
受控检查只在该服务端自身的Linux进程树使用ptrace暂停，不修改寄存器、返回值或输入字节；
四次均先观察父进程退出0，再让客户端得到111，最后恢复真实listen并完成传输。
每次只清理该检查拥有的后代，验证TCP/UDP端口重绑；两张源盘前后SHA相同。

原程序的musl daemon有两次fork，glibc有一次fork，均不等待服务端监听。
原iperf源码在daemon之后才进入`iperf_run_server`/`iperf_server_listen`；
这与WHU已经观察到的失败次序一致。Linux普通运行4/4不证明原脚本无竞态；
受控参考证明同一次序也会被Linux拒绝，不能据此新增WHU通过项或判断竞态发生概率。
当前没有需要将“无监听者”改成等待成功的内核修复证据。

本轮源码基点为`9feaa06`，未改产品源码。证据在`logs/run/net2-startup-20261124/`：
`command.json`、`linux-reference.py`、`reference/verification.json`、原syscall输出及
`ptrace-events.json`，独立核验为`independent-checks.json`；静态ELF与daemon反汇编、
官方输入SHA、固定测试源`8b58dd16d26d30f7c74d48d5832d870d3051b703`及上游参考分别归档。
前台参数预核验见`ready-preflight/`，不是同步运行器已实现的证明。
原WHU普通成绩继续**47/48**，完整平台继续800/868；本轮未重跑完整平台。

<a id="net2-r"></a>

### NET2-R：用户态监听就绪同步

2026-11-24已批准并完成本节源码与规定验收；以下合同仅适用于新的同步诊断身份。

目标是独立验证“服务端已经开始监听后，原六种客户端能否稳定完成”。
它改变服务端argv和运行脚本身份，超出原NET2的原脚本/argv验收合同，已经单独审阅批准；
不能将它当作原47/48的补考或默认入口接入。

1. **保留原入口。** `netbench.py --suite iperf`和官方盘脚本不变；候选使用单独的
   `iperf-ready-{musl,glibc}`标识、结果文件及明确的新身份字段，原成绩仍独立维护。
2. **只改私有启动副本。** 核验原ELF与脚本SHA后，将原脚本复制到自有可写路径，
   替换daemon启动行及组标识，在原客户端调用前增加有序就绪令牌读取。
   六个客户端及其argv、顺序和2秒时长保持。
   原ELF以前台`-s -p 5001 --forceflush`运行，stdout接专用管道；不新增代理或第二个服务端。
3. **等待真实事件。** 监督者在单调时钟3秒上限内，等待完整的
   `Server listening on 5001 (test #1)`行。原源码在真实listen成功后输出该行，
   `--forceflush`已在四份原ELF上验证能及时写入管道；不以固定sleep、端口被占用或试探连接代替就绪。
   就绪前EOF、错误、超长输出、服务端退出或超时分别保留失败并清理，不继续伪报客户端通过。
   原服务端每场结束还会关闭并重建监听，因此后续五次调用同样等待对应`test #2`至`#6`行。
   监督者经第二根管道逐次发送1—6令牌；乱序就绪为错误，不重试已经失败的客户端。
4. **保持生命周期和预算。** 准备阶段纳入现有整组45秒预算；就绪后仍监测服务端退出，
   stdout继续排空或转入自有日志，避免管道反压。结束/超时只回收本运行拥有的进程、fd和私有文件，
   检查TCP/UDP重绑及同guest重跑；继续限制在无其他负载的私有guest，不能直接搬入NET4。
   保留至多16KiB服务端输出前缀、完整读取字节数和截断标志，放在客户端分组之外；超限继续排空。
   初始监听期限与整组期限分别报告真实超时阶段，覆盖就绪后但首个客户端尚未开始的超时。
5. **单独验收。** 双架构构建；四组合六场景各两轮，保留现有双端字节、UDP、五路并行和反向断言。
   另测服务端就绪前退出、永不就绪、部分行/EOF、外层超时及回收；原入口身份和结果不变。
   如需触及公共内核或默认提交链路，先重新说明原因和回归范围，不借候选扩大NET3/NET4。

范围内调整：首个仅等待一次监听的RV候选为23/24，musl第二轮五路TCP报告连接重置。
增加服务端输出保全后RV与LA场景均24/24，但LA强制超时发生在首个场景标记前，旧验证器没有接受该阶段。
固定原源码确认每场`cleanup_server`都会关闭listener，下一次`iperf_run_server`重新listen；
因此将相同的就绪事件同步应用到六次启动，并补真实超时阶段取证，不改变客户端或验收条件。
首次重置没有当次内核逐syscall时间线，不能将这个候选解释成已证明并修复了某个内核RST缺陷。

该候选能验证同步后的真实网络能力，不能使未经修改的竞态脚本得到确定性保证。
若仍要求原脚本两轮稳定24/24，门槛继续未完成；需要另行确定上游脚本同步或正式接受的输入版本，
不得通过更换用例身份、延迟ECONNREFUSED或按程序名调整调度来宣布达标。

### NET2-R验收与证据（2026-11-24）

最终候选4为401项构建/运行器输入，源码归档SHA256
`d299bb7a3062be7b8e4f6a8fc87d44105db8047815bc7e752c4d41f4e25960ce`。
使用同一规定镜像ID、QEMU9.2.1及复用容器；双架构各1CPU/1GiB的两个libc各两轮，
`netbench.py --suite iperf-ready --repeat 2 --check-timeout-cleanup`两架构CLI均退出0，
共48/48，双端正字节/速率、UDP报文、五路并行及反向断言全部保留。
两架构强制1秒期限均观察到真实运行阶段超时，完成后代回收、临时脚本删除、TCP/UDP重绑及同guest重跑。
双架构1/4CPU、256MiB的私有用户态矩阵44/44；原exec模式8次回归及10份旧原iperf日志解析一致性检查通过。
新身份的8份完整日志在原身份解析下均被拒绝，不能计入原组成绩。

候选1的23/24重置、候选2的LA强制超时验证器未接受，以及候选3的freestanding聚合初始化
产生memset链接错误均保留；未用最终成功轮回填。候选4改为只初始化实际状态字段，
以真实timeout_phase验证超时，未扩大预算、忽略错误或调整内核。
当前401项输入逐项内容/模式与候选4相同；两架构内核LOAD字节及布局、私有fixture的内核均与NET1正式候选一致。
本次仅更改可选运行器及专项工具，不触及默认提交链路；完整六组未重跑，800/868仍为上次正式成绩。

所有命令、镜像/QEMU信息、源码及盘SHA、普通失败与原始输出在`logs/run/net2-startup-20261124/`。
主要入口为`verification.json`、`candidate4-source.json`、`candidate4-results/`、`candidate4-matrix/`、
`network-formal-checks.json`、`source-and-entry-checks.json`与`kernel-load-bindings.json`。
NET2-R规定验证已完成，NET2原脚本稳定门槛仍未完成。

<a id="net3-design"></a>

### NET3实施细化：最小进程定时器与原netperf

本节把第5节的NET3范围细化为已批准的实施合同。
不启动NET4，不改默认六组、官方脚本/ELF/argv，不将NET2-R成绩借给原netperf。

**当前版本与失败基线。** 基点`5bd0604`，重新归档401项实际输入并在独立目录双架构构建，
归档SHA256仍为`d299bb7a3062be7b8e4f6a8fc87d44105db8047815bc7e752c4d41f4e25960ce`。
规定镜像ID及QEMU9.2.1不变，复用空闲服务容器；原netperf四组合各5场景、1CPU/1GiB、45秒整组观察：

| 组合 | 通过 | 失败 | 超时 | 未运行 | 首个实际缺口 |
| --- | ---: | ---: | ---: | ---: | --- |
| RV musl | 0 | 0 | 1 | 4 | UDP_STREAM中的103未实现，alarm未能结束负载 |
| RV glibc | 0 | 5 | 0 | 0 | 安装alarm handler返回EINVAL |
| LA musl | 0 | 1 | 1 | 3 | 首条控制连接早于后台netserver就绪；后续TCP_STREAM中的103未实现 |
| LA glibc | 0 | 5 | 0 | 0 | 安装alarm handler返回EINVAL |

原源码`netlib.c:start_timer`安装SA_INTERRUPT的handler后调用alarm，停止时调用alarm(0)。
原程序真实日志确认103缺口及glibc的EINVAL；UDP的socket选项/协议数据库警告另记，尚不能断言是后续致命缺口。
LA首条控制连接竞态属于原后台脚本的已观察失败，不通过改connect、固定sleep或重试掩盖。
证据在`logs/run/net3-netperf-20261124/`：`baseline-source.json`、`baseline-commands.json`、
`baseline-results/`及`baseline-summary.json`；两架构CLI均1，回收成功，官方源盘前后SHA相同。

**Linux语义参考。** 同一镜像内的原生Linux syscall与两架构QEMU Linux-user9.2.1探针分别记录。
原生Linux接受SA_INTERRUPT后读回清除此位；与SA_RESTART组合时只保留SA_RESTART。
QEMU-user自身的信号模拟会保留SA_INTERRUPT，不能据此把它当成真实Linux内核的读回规则。
三个参考均观察到：周期SIGALRM被屏蔽且尚未领取时，remaining为0而interval保留；领取后才重新挂周期。
SIGALRM为SI_KERNEL(128)、sender0；it_value为0或new_value为NULL均取消并清零interval。
取消不应丢弃已有pending信号，作为源码核对及后续专项要求单列，不把它写成上述探针已运行的观察。
new_value合法而old_value为坏地址时，返回EFAULT但新定时器已经生效；非法微秒不改变旧定时器。
大时长按Linux的ktime上限饱和，不执行乘法溢出。探针源码、命令与输出见`linux-timer-reference.c`、
`reference-v2-commands.json`、`reference-*.log`；Linux源码参考单列在`linux-source/`，不冒充原测例通过。

**公共合同。**

1. 仅新增asm-generic `setitimer(103)`的ITIMER_REAL；接受LP64的两个timeval64、真实old_value及取消。
   不新增getitimer(102)、CPU计时器、POSIX timer、timerfd或新的设备；参考探针的102仅用作Linux查询。
   秒非负、微秒在0—999999；复制新输入并验证后才改变状态，old输出错误按上述Linux提交次序处理。
2. 定时器归线程组所有，THREAD共享；普通fork及不带THREAD的clone不继承，成功/失败exec均保留原期限。
   leader先退出不取消其他活成员的计时器；exit_group及最后成员退出撤销注册，组释放前不得留下借用指针。
3. 用现有硬件单调计数表示期限，接入公共`boot_clock_rearm/tick`，两架构复用；不按100ms调度tick伪造精确到期。
   维护有界活跃组注册及最近期限，无活跃计时器时不新增全proc扫描；到期仅排一个真实组SIGALRM，唤醒可处理的成员。
4. 周期到期后保留interval与原相位，等待SIGALRM被handler/同步等待真实领取，再跳过错过的周期重新挂期；
   不在blocked/pending期间排出多个普通信号。取消/重设与领取串行，保留原pending信号。
5. 沿用wait_lock→task→group-signal→sighand顺序。时钟必须在ticks/futex锁外进入组计时器；
   同步信号领取需与计时器变更串行，任何wait_lock/ticks/task锁都不得跨sleep或硬件重排。
   远端成员唤醒后在锁外发送必要kick，保持exec暂停、STOP/CONT与既有等待期限合同。
6. SA_INTERRUPT作为接受后清除的历史兼容位，不覆盖SA_RESTART；其余未支持flags仍按现有合同拒绝。
   真实SIGALRM进入既有信号帧与ERESTARTSYS/EINTR路径，保留已有IO字节前缀，不实现独立信号模型。

**实施顺序及验收。** 先接SA_INTERRUPT与103的参数/状态，再接时钟、组生命周期与信号领取，最后跑原消费者。
新增独立定时器专项，双架构各1/4CPU覆盖单次、重设、取消、NULL、别名/坏指针、周期与屏蔽领取、
SI_KERNEL、fork/THREAD、leader退出、exec成功/失败、STOP/CONT、组退出与注册复用；
覆盖pipe/socket/poll/sleep的中断及SA_RESTART、部分IO，不把不可中断磁盘IO承诺为即时取消。
必要的私有exec阶段切点沿既有overlay机制，产品不增加故障ABI。

再跑四组合原netperf五场景，核验真实双端字节/消息、正吞吐/事务数、实际退出和清理/端口复用。
原后台启动竞态及新增资源/后端缺口分别记账；若原20项不能闭合，保留真实失败并形成具体后续方案，不改身份回填。
公共信号/时钟改动完成后执行规定入口19项及完整六组回归，按原身份/断言核对800/868基线，
保留原glibc取消点、其余库差异和iozone不支持；原5秒及平台参数不变。
维护现有plan/spec/ADR和唯一测试表；提交按单一目的划分，不混入讲义、会议材料或原有本地实验。
NET4默认入口及扩大timer/socket模型仍需另审，不因本节实施而自动推进。

**候选3结果。** 404项实际构建及运行器输入归档SHA256为
`1f414d50308a775c20055485758fb1521e669d15e729c61a130fbd1f6437af30`。
两架构1/4CPU、256MiB共20项专项通过，包括四次定时器专项及相邻的信号等待、futex、socket回归。
候选2的STOP测例未处理已有的EINTR返回，现按原绝对期限重试，仍要求恢复后实际领取到期的SIGALRM。
候选3原netperf四组合各4/5，合16/20。首个控制连接错误发生在UDP_STREAM且早于服务端就绪行；
其余四场景完成，后代及端口均回收。前两轮候选17/20和19/20保留各自统计。

**完整回归。** 候选3同一组404项输入的正式入口和提交源码归档SHA-256为
`0f1a84e27c8d8ba2631253273edf4a89b92b9e72eb3b60d3a9ab4b2dd55043a8`。
复用规定镜像与QEMU9.2.1，完整入口19/19；默认六组双架构均执行至关机，libctest 800/868。
和NET1逐项比较，1252个原身份及1544个评分断言零回退、零新增。严格平台退出1，保留原glibc
68个FAIL及iozone四个原向量模式unsupported。正式命令、日志位置及比较见本阶段证据目录的
`formal-results.json`、`platform-comparison.json`。[状态表](../spec/official-test-status.md)记录各套件结果。

完整平台原串行轮约80分钟。本轮新增[双架构并行验证入口](../spec/platform-submission.md#双架构并行验证)，
在同一QEMU9.2.1容器用同一批新构建产物作15秒/客体的启动对照，串行136.774秒，并行74.526秒，
包含输入提取和盘散列。两架构均完成basic-musl，源盘及辅助盘散列前后一致，强制超时保留非零退出。
证据见`logs/run/submission-parallel-pilot-e8gle_6q/comparison.json`，完整六组并行耗时仍待实测。

<a id="net3-r"></a>

### NET3-R：netperf 监听就绪验证

接续范围是对首场控制连接做独立诊断。依赖 NET3 的定时器和原盘中已核验的两套 libc 程序。
原 `netserver -D` 在前台运行，原脚本使用 `&` 启动它，随后立即运行首个客户端。
原源码 `setup_listens` 成功建立监听后打印并 flush 就绪行。本阶段沿用私有 `linux_netbench`
监督者，保留服务端和五条客户端的 ELF、argv、顺序及每场 1 秒负载。

- `netperf-ready` 仅修改独占的可写脚本副本。监督者拥有前台服务端，在 3 秒及整组 45 秒期限内，
  等待 `Starting netserver with host '127.0.0.1' port '12865' and family AF_UNSPEC` 的完整行，
  随后通过管道放行客户端脚本一次。控制监听持续存在，后四场沿用该监听。
- 就绪前退出、半行 EOF、超长输出及超时按失败记录。放行后监测服务端存活、排空输出并收集脚本实际退出，
  结束后检查后代回收、私有脚本删除及 TCP/UDP 端口重绑。原盘及默认提交入口保持原状。
- QEMU 9.2.1 双架构、两套 libc 各连续跑两轮，目标新身份 40/40，保留原场景退出和业务量断言。
  用私有故障覆盖就绪与运行期限，再核对原解析日志与 NET2-R 复用路径。原 netperf 16/20 独立记账。

同一 404 项源码快照使用 Docker 和 QEMU 9.2.1 构建两架构。真实测试各 1 CPU、1 GiB，
netperf-ready 四组合各 10/10，合 40/40。首场 UDP_STREAM 均有双端消息数及正吞吐。
共享监督路径的 iperf-ready 再次通过 48/48。两套诊断每架构均通过强制 1 秒整组期限的回收检查，
同一 guest 随后连续完成正式专项。原 netperf 继续为 16/20，线上及默认六组的成绩沿用正式记录。

两架构各 1/4 CPU、256 MiB 的私有故障矩阵通过 36 项 netperf-ready 和 44 项 iperf-ready 检查。
29 份归档日志的原解析结果一致，40 项解析拒绝检查通过。官方盘散列不变，内核加载段与 NET3 候选 3 一致。
源码归档 SHA-256 为 `dc2ffb1698998449a9b9e6119f691c9b28db9cd95b169decc979633dded0a16f`。
命令、镜像 ID、源码与逐项结果见 `logs/run/net3-ready-p6lggdg9/` 中的 `command.json`、`source.json`、
`verification.json` 和 `evidence/`。本轮验证范围为网络专项，完整平台证据沿用前节。

<a id="net4-entry"></a>

### NET4：默认提交入口前置核验与实施方案

**当前证据。** 在主线 `xv6-test` 基点 `5bd0604` 上只读检查了两张原盘的 12 份脚本。8 份网络脚本散列与
`scripts/boot/netbench-inputs.json` 一致。原 iperf 启动 daemon 后立即运行客户端，原 netperf 在后台启动
前台服务端后立即运行客户端。两套脚本都缺少监听就绪同步，原成绩分别为 47/48 和 16/20。
原 `lmbench` 四组合均有 24 条调用，整套仍待验收。详细记录见[测试状态表](../spec/official-test-status.md)。

上游 `pre-2025` 仍指向 `8b58dd16d26d30f7c74d48d5832d870d3051b703`。其公开指南第 24—28 行允许系统
按脚本格式输出组边界并执行测例，也要求客体内各测试点串行运行。现有归档的评分器可以重放 basic、BusyBox、
Lua 和 libctest。已核对的资料中缺少可验证网络组和 lmbench 的线上评分器版本及总时限。
[官方要求与来源](../spec/official-platform-submission-requirements.md#2-官方-readme-原文赛题评测指南)

本地 `scripts/boot/submission.py` 的组序、输出归属和完成摘要均写明现有六组。
将 NET3 双架构正式日志分别送入现有组序校验，原日志通过，加入 iperf、netperf 或 lmbench 的额外组标记都会被拒绝。
两种同步诊断的 16 份正常运行日志再次通过各自的本地解析，原脚本解析均因身份不符拒绝。
这些是脚本、输出和本地验收契约的核对，NET4 尚无有效默认入口运行证据。

**建议先做 netperf。** 一次真实监听就绪即可放行五个客户端，服务端与客户端都可沿用原 ELF 和 argv。
先用独立快照实现单组候选，保留五场顺序、每场 1 秒以及现有 45 秒诊断预算。候选须证明正常退出、
监听前失败、运行超时、端口重绑和同一客体接续。iperf 在 netperf 闭合后单独验证，沿用已测的逐场监听事件，
并明确记录服务端前台参数差异。lmbench 按[资源方案](lmbench-original-workload.md#12-lm2资源合同核验与下一切片实施前取证)
独立处理 `hello`、可写工作区、映射与容量，整套原负载有证据后再接默认入口。

**进入默认入口的条件。** 原负载有稳定验收证据，或已明确批准直接运行原 ELF 的接入方式、输出与验收口径。
后一种需以可核验的评分规则或经授权的线上回执确认可计分，诊断日志仍保留自己的身份。
确认后，新增组排在现有六组之后。先把 `linux_netbench` 中按 `pid > owner` 批量清理改为监督者回收自己启动的进程，
复用 `user/linux_runner_lifecycle.h` 检查其余新进程是否已关闭资源，并核对自建目录、解释器链接和脚本的归属再清理。
遇到遗留进程、路径冲突或资源闭合无法确认时中止后续组，由 `init` 收尾关机。

默认接线需同步 `Makefile`、`user/contest.c`、`user/init.c` 和 `scripts/boot/submission.py` 的构建、
组序、日志归属与完成摘要。整组和关机预算从实测确定，`submission.py` 的 4200 秒是本地外层窗口。
先跑 QEMU 9.2.1 双架构专项和输出反例，最终同一快照跑完整提交，核对现有 1252 个原用例身份和 1544 条
参考评分断言零回退、磁盘散列一致、无人工输入并自然关机。宿主可按 `agent.md` 并行两架构，单台客体串行执行各组。

本次完成上述静态和离线前置核验。默认接线、线上试评和原脚本成绩仍待各自的实施条件满足。

<a id="net4-netperf"></a>

#### NET4 单组 netperf 候选

已批准在独立快照实施单组候选。通过 `TEST_PROGRAMS=linux_netbench` 选装，使用 `netperf-submit`
独立身份。监督者直接启动原服务端和五条原客户端命令，保持 cwd、ELF、argv 和顺序，
按实际退出状态输出场景结果。原盘脚本作为参数清单的核对来源。就绪等待、输出排空及端口重绑沿用 NET3-R。

使用已知子进程 PID 和 `wait4` 收割服务端及当前客户端。超时只向这些仍归本进程所有的子进程发信号。
结束后用已有的有界 `/proc` 快照证明服务端派生进程资源已关闭，身份有疑问时失败并保留现场。
musl 解释器别名和父目录区分自建与借用对象，关闭进程资源后按身份检查逆序清理。
候选由单调时钟控制 45 秒执行预算。原 UDP 服务端在客户端中断后可能等到测试 1 秒加 `PAD_TIME=4` 秒的期限。
首轮 2 秒回收窗实测不足，最终候选给进程资源闭合 6 秒有界观察时间。默认六组与原计分保持原状态。

验证用 QEMU 9.2.1 覆盖双架构和两套 libc。核对原 argv、正业务量、真实退出、监听前失败和超时，
在同一客体重跑确认端口和资源恢复。在独立提交构建中核对 `init`/`contest` 自动运行并关机。

真负载四组合各跑两轮，候选 40/40。双架构均通过 1 秒强制超时、退出码 124、端口重绑及同客体续跑。
私有提交副本复用 `contest` 看门狗和 `init` 关机路径，使用 55 秒本地外层观察窗。两架构各单核、1 GiB，
无输入运行到关机，各 10/10，官方盘与辅助盘散列前后一致。普通与提交画像的内核 LOAD 均与各自 NET3 基线一致。
404 项输入的源码归档 SHA-256 为 `43e1dc53cc77776fbbc1c2077886a8161362cf001cf1ab2c7d7d5247554ac6ce`。
私有入口改动、命令、镜像 ID、argv 清单及串口日志在 `logs/run/netperf-submit-kisx9065/` 的
`unattended-overlay.patch`、`command.json` 和 `evidence/` 中。

双架构各 1/4 CPU 共 52 项故障检查通过，包括监听前失败、背压、客户端非零退出、借用和冲突别名、
未知派生进程迟迟未关闭时停止。40 项解析反例均被拒绝，20 份旧就绪日志解析结果一致。
验收摘要为同目录的 `verification.json`，故障证据在 `fixture-r3/`。本轮完成单组候选及规定专项，
原 netperf 成绩仍为 16/20，线上回执及完整六组成绩沿用已有记录。

<a id="net4-iperf"></a>

#### NET4 单组 iperf 候选

接续单组 netperf 候选，复用其直接子进程回收、派生进程闭合检查、解释器路径归属及端口重绑。
选装入口为 `iperf-submit`。六个客户端保留原 ELF、目录、argv、顺序和每场 2 秒，等待第 1—6 次真实监听。
服务端使用同一原 ELF 和 NET2-R 已验证的前台 `-s -p 5001 --forceflush`。这组参数与原脚本的 `-D` 分开记录。
首轮两架构已进入实际连接，创建数据流时报 `ENOENT`。原 `iperf_new_stream` 用 `mkstemp` 建缓冲文件，
缺少 `TMPDIR` 时使用 `/tmp`。候选按默认路径准备真实目录，自建目录在进程闭合后按身份移除，已有目录借用。

真实用户负载按双架构、两套 libc、各两轮验证，另验 1 秒强制超时后的同客体续跑和私有无人值守关机。
专项验证后续监听分段、缺失、乱序、提前出现、运行中服务端退出和资源未闭合。共享启动器变更回归 netperf。
整组沿用 45 秒执行预算，保留双端字节、UDP 报文、五路并发和反向断言。默认提交入口仍按现有六组执行。

同一 404 项源码快照使用规定 Docker 与 QEMU 9.2.1，双架构各单核、1 GiB。四组合各两轮共 48/48，
双架构各通过一次真实运行超时、端口重绑及同客体续跑。共用启动器的 netperf-submit 回归 20/20。
私有镜像复用 `contest` 看门狗和 `init`，无输入各完成两套 libc，合 24/24 并自然关机。
官方盘、辅助盘的散列一致，普通和提交画像的内核 LOAD 与上一步双架构单组候选相同。
宿主调度记录可用约 9.0 GiB、32 个有效 CPU，两架构同时验证，客体内仍串行。源码归档 SHA-256 为
`a6edf70e49da57c4f5ab038b4c5aaa2c0763ff4189a96afd32a8fb4de64e0357`。
命令、镜像、参数清单、串口日志及独立入口的覆盖补丁见 `logs/run/iperf-submit-xl5hpesc/`。

2026-11-25 完成双架构 1/4 CPU 的 68 项私有故障检查。后续监听分段、缺失、乱序和提前出现均按预期处理，
借用目录内容和冲突路径保留，派生进程未闭合时中止。56 项解析反例均被拒绝，30 份旧日志的解析结果一致。
验收摘要见同目录 `verification.json`。原 iperf 47/48、原 netperf 16/20 与线上成绩继续独立记录。

<a id="net4-iperf-platform"></a>

#### NET4 iperf 正式入口候选（2026-11-25，本地及线上结果已核对）

公开指南允许直接执行原测试程序并按原脚本输出组边界。两张原盘和已有线上回执均使用
`iperf-musl`、`iperf-glibc`。回执列出每组六项吞吐量，当前可取得的材料没有线上计算公式和前台启动候选的实际计分。

本批先在私有提交快照演练。沿用已验收的 `iperf-submit` 监督逻辑、原 ELF 和六个原客户端 argv，
每次监听就绪后才开下一场，按真实退出打印原脚本的场景边界。评分组内仅保留原格式边界及客户端原始输出，
监督者的监听、参数、退出和清理证据在组外保存。六个既有套件按原顺序执行，随后依序执行两组 iperf；
遇到资源闭合失败停止后续组并关机。原脚本和两张官方盘均作为只读输入。

验收使用双架构 QEMU 9.2.1，从源码运行 `make all`，验证官方盘散列、完整七组顺序、旧六组逐项零回退、
原参数和真实流量、本地两架构自然关机。成功的候选可用于线上试测，正式计分以绑定该源码快照的线上回执为准。

已在 `xv6-test` 的 `5bd0604` 及现有源码差异上冻结候选。构建输入共 405 项，归档 SHA-256 为
`604b58c2d4b5124e94353823f773743518bf73b6f455acca80253f8b75a1f493`。使用镜像
`zhouzhouyi/os-contest:20260510`，ID `sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`。
两架构各 1 CPU、1 GiB，在同一批次并行运行。两台客体无输入完成七套件并自然关机，原盘及辅助盘散列一致。

- iperf 四组合各 6/6，共 24/24。曾失败的 RV musl `BASIC_UDP` 完成原参数的真实双端流量，并通过退出、
  子进程、临时路径和端口重绑检查。24 项故意损坏的解析输入均被识别。
- 旧四套件 1,252 个原身份、1,544 个原断言逐项零回退，参考评分重放保持 1,460/1,544。
  libcbench 四组完整输出和 iozone 四组原支持边界均通过核对。严格平台脚本因已有的 68 个 glibc libctest
  失败及 4 个 iozone 向量模式不支持退出 1，证据导出及独立验收退出 0。

候选补丁、冻结源码、命令与证据见 `logs/run/iperf-platform-A39iWrZz/` 的 `iperf-platform.patch`、
`command.txt` 和 `verification.json`。团队默认入口为六组，七套件候选使用独立试测分支
`fix/iperf-platform-acceptance`。原脚本成绩保留 47/48。

2026-11-25 已收到 GitLab `whu-os` 试测结果。两架构串口复核 24/24 功能通过，能对应线上四组合的场景记录。
平台每组合计 4 分，总计 16 分，零分均为 `BASIC_TCP` 与 `REVERSE_TCP`。两类场景有真实 TCP 传输，
接收端速率以 Kbits/sec 报告，计分细则待核对。同一参考评分器重放旧四套件后，记录一项 RV glibc
的动态 `setvbuf_unget` 超时。回执未列 glibc libctest 分数，详细对照见[测试表](../spec/official-test-status.md#最新线上回执)。
默认入口调整按协作计划另审。

<a id="net4-default-network"></a>

#### NET4 默认网络入口

本轮按用户要求把 iperf 和 netperf 接入普通 `make all`，沿用六套件原顺序，
随后依次运行 iperf musl、glibc 和 netperf musl、glibc。可选 lmbench 在网络组之后。
iperf 复用 `ddf8622` 的正式输出方式，netperf 复用已验的监听同步启动器并输出原组名。
两者保留原客户端、参数和场景时长。每组沿用 45 秒执行预算、6 秒进程回收观察和
55 秒外层看门狗。启动、客户端或资源清理失败时中止后续组，由 init 关机。
宿主侧同时接入两套原输入清单及各自的流量、退出和清理判定。

本轮授权范围为默认入口接线和进度整理。依用户要求沿用分版本的既有证据，不重跑验证。
新组合的同客体回归、预算和线上计分待取证。
默认网络接线随 `xv6-test` 交付，lmbench 继续显式启用。后续按[路线图](team-validation-roadmap.md)收口联合验收。

### 交付与续接

NET1源码及规定验收完成，NET2的会话实现与原运行器完成，原iperf稳定验收未完成。
实现提交6c3ba79、b50098a、f505b2c，切点工具2d09375；目标分支为xv6-test。
最终发布输入400项，归档`f971ab255da40440a0c676566b50089e9bb854ce56ff6f52af66d8afc7e8aaa1`；
入口19/19、完整六组及1252原身份/1544原断言零回退、8项socket增益，最新总表800/868。
libcbench与iozone保持原边界；严格平台CLI仍退出1，具体结果及命令见`formal-results.json`和`platform-compare/`。
每轮证据、独立提交树检查与源码绑定均在本阶段证据目录，不以文档提交当作新一次客体实跑。
Linux原ELF参考、NET2-R独立同步运行器与规定验证完成；原脚本稳定验收仍未完成。
NET2-R实现与专项工具提交为`0f468ab`，目标分支仍为`xv6-test`；新身份不代替原身份验收。
NET3 的定时器和信号实现由 `dd76e19` 交付。NET3-R 和 NET4 的独立运行器由 `8b57cac` 交付。
后续优先级见 [A/B 验收计划](team-validation-roadmap.md)，候选身份的线上计分仍待核对。
原脚本的稳定验收仍需可核验的监听同步输入。NET4 的接入方式与验收口径见[前置核验与实施方案](#net4-entry)。
原glibc四个取消点、其余库差异、lmbench资源/映射/容量路线继续保留，不把NET1解释为全部libctest通过。
