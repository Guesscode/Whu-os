# IPv4回环网络公共接线与原负载验收

状态：**NET0—NET2已批准；NET0/NET1已交付并完成规定验收；NET2源码已交付，原iperf稳定验收未完成**。核对日期：2026-11-24（Asia/Shanghai）。

本轮批准先做NET0—NET2：统一已验收基线，接通socket，再验证原iperf。
NET3进程定时器/netperf与NET4默认入口作为后续范围，分别审阅，不因本计划存在而自动启动。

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
| NET3：netperf，另审 | 按实际调用补SA_INTERRUPT兼容语义与setitimer(ITIMER_REAL)，不顺带开放所有timer/实时调度 | 定时、重设、取消、周期、fork不继承/exec保留、组信号交付及阻塞IO中断；原5场景×四组合共20项重新取证，不借用iperf成绩 |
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

### 交付与续接

NET1源码及规定验收完成，NET2的会话实现与原运行器完成，原iperf稳定验收未完成。
实现提交6c3ba79、b50098a、f505b2c，切点工具2d09375；目标分支为xv6-test。
最终发布输入400项，归档`f971ab255da40440a0c676566b50089e9bb854ce56ff6f52af66d8afc7e8aaa1`；
入口19/19、完整六组及1252原身份/1544原断言零回退、8项socket增益，最新总表800/868。
libcbench与iozone保持原边界；严格平台CLI仍退出1，具体结果及命令见`formal-results.json`和`platform-compare/`。
每轮证据、独立提交树检查与源码绑定均在本阶段证据目录，不以文档提交当作新一次客体实跑。
下一步先按上节闭合daemon就绪的原身份验收与可审阅同步方案，不自动转入定时器/netperf或默认入口。
原glibc四个取消点、其余库差异、lmbench资源/映射/容量路线继续保留，不把NET1解释为全部libctest通过。
