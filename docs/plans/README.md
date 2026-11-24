# 阶段成果与后续路线

> 2026-11-24：[NET1](loopback-network-public-integration.md)公共接线与规定验收完成；完整平台800/868、八个socket身份增益且零回退。NET2会话源码已交付，原iperf普通47/48，启动竞态仍待收口。

> [NET2-R](loopback-network-public-integration.md#net2-r)独立同步诊断已完成：新身份48/48、44项私有故障检查通过；不回填原iperf。NET3/netperf与NET4默认入口仍待审阅。

更新：2026-11-24。本文汇总阶段0—10、P1—P4及iozone接续进度，并链接当前契约、测试状态和后续规划。
实现说明、实测结论与待实施能力分别记录。

## 已完成的阶段

| 阶段 | 实际修改 | 交付时边界（后续可扩展） |
| --- | --- | --- |
| 0：判定与ABI | 按原正文验证mmap/munmap/mount/umount，补双架构连续运行，核对真实调用链 | exit0、存在分派或打印success都不能单独证明通过 |
| 1：长名 | 原生目录项支持62字节名称，升级文件系统格式，协调mkfs/查找/getdents | 不静默读取旧格式，不声称完整Linux文件名模型 |
| 2A：映射区间 | 独立VMA、匿名PRIVATE、munmap拆分/空洞复用和回滚 | 当时每进程32项；P3扩为每mm64项，保留ELF/堆/栈边界 |
| 2B：文件映射 | 原生PRIVATE/SHARED、共享物理页、read/write可见性与写回引用 | 全局128个共享页；无msync、后台写回或共享mm线程 |
| 3：挂载调查 | 核对官方设备、分区和FAT资源，当时暂缓实施 | 后来由阶段6交付真实FAT16，不再把调查状态写成现状 |
| 4：实际负载 | 用真实BusyBox发现LA高地址连续分配及glibc页保护/入口问题 | 小探针成绩属于历史，不代替完整脚本 |
| 5：ELF与保护 | 稀疏LOAD、真实DTB种子/ChaCha20的AT_RANDOM、页保护与拷贝权限 | 保持原虚拟地址、真实guard、失败回滚与架构同步；LA完整NX仍有环境限制 |
| 6：basic/BusyBox | 修复标准ELF入口寄存器、共享OFD/CLOEXEC、进程/信号/等待、时间、文件/设备/真实FAT16挂载；原脚本与补充语义接通 | basic四组合各32程序/102原断言；BusyBox55记录完整，参考评分54/55 |
| 7：Lua/exec | 细分exec错误、有界shebang、真实运行库路径、时钟与嵌套脚本 | Lua各9/9；shell回退由实际BusyBox决定 |
| 8：原libctest入口 | 137同步信号等待、固定64KiB栈查询、资源生命周期、有界真实getrandom278 | AT_RANDOM与278独立随机域；无熵池/重播种；不是完整资源限制模型 |
| 9：线上热点 | 实测inode/buffer锁释放后的空wakeup扫描；增加prepared-waiter计数 | 私有匹配find54.483→10.746秒；不是新线上成绩，不迁入全局channel/Pipe优化 |
| 10：完整libctest | ext4 PRIVATE、NONE/受限FIXED/EOF SIGBUS、真实proc exe、NOFILE/身份查询、pread64/64位OFD、zero、完整脚本及提交接线 | 原868次全部执行；独立691通过，平台两版692/691；线程/futex/socket仍未支持 |

阶段3完成挂载资源调查，阶段6交付真实FAT16挂载；阶段10已补glibc装载所需映射。
阶段完成指约定范围已交付，不等于全部官方测试通过。
VMA从阶段2A的32项，经P3的64项扩为P4按需分段的8192项；页分配准备缓冲以[当前内存契约](../spec/linux-memory-mapping.md)为准；
这项源码调整不改变阶段2A当时的交付记录，也不代替P3运行验收。

## 必要文档各负责什么

- [最新测试表](../spec/official-test-status.md)：唯一的当前官方套件成绩、线上/本地差别、源码和证据绑定。
- [ABI](../spec/syscall-abi.md)、[ELF](../spec/linux-dynamic-elf.md)、[内存映射](../spec/linux-memory-mapping.md)：真实接口、错误、生命周期与限制。
- [设备与挂载](../spec/mount-resources.md)、[原生名称](../spec/native-filenames.md)、[睡眠锁](../spec/sleep-locks.md)：各主题必须维持的不变量。
- [提交契约](../spec/platform-submission.md)、[测试资源](../spec/test-inventory.md)、[运行入口](../spec/workload-probes.md)：如何复现；官方外部要求另外保留来源。
- [Linux兼容性决策](../adr/0006-linux-compatibility.md)：合并后的决策、理由和后果，不再复制每轮通过数。
- [讲义](../lecture/README.md)：面向新手的解释，16—20讲覆盖阶段0—10。
- [ADR 0007](../adr/0007-follow-f7ly-sequence.md)、[下一阶段目标规格](../spec/next-stage-functional-contract.md)与[代码编写计划](f7ly-followup-implementation.md)：参照F7LY历史确定后续顺序、目标行为和逐批验收。[原两线合作草案](next-stage-linux-compatibility.md)保留接口/资源细节，[讨论簿](discussion-issues.md)保留性能研究方向。

## 测试与后续工作

P1及P2（G0—G6）已完成约定实现与验收：多成员线程组、组退出/exec、清TID、
真正同mm并行和失败回滚均有最终快照S的专项、原生、入口与两版平台证据。
S的libctest两版均718/868是整合前证据；`c24bbac`与P2整合后的I最新串行完整复核也各718/868。
首轮并发I的716/717、LA137一次未复现断言失败及LA usertests首轮超时分别保留，详见测试表E70。
其后PR #3补齐原生共享缓存同步并完成E71验收；剩余PR批次现已合并，适配#4的匿名PRIVATE
DONTNEED、#7的exec/信号矩阵及#8的初始futex与最小REQUEUE，#5/#6因当前P2已替代而关闭、未合并。
C250曾有4个musl条件变量旧PASS回退，失败记录保留。D250已完成约定实现和验收，以`5021055`合入`xv6-test`：
完整平台libctest736/868、132个真实FAIL，1252原身份0回退/18增益；basic、BusyBox和Lua保持。
原评分重放1396/1544不是新线上分数；严格driver因保留真实FAIL仍退出1。
D的完整入口19/19、公共probe四组、56场景/8启动生命周期、原条件变量8身份窄测、
exec/信号32场景/8启动均完成；GitHub原PR #4/#7/#8已确认Merged，真实源码/环境及结果统一见[测试表E73](../spec/official-test-status.md)。

完整libctest已执行四组合共868次原调用，仍有原库取消点符合性、其他库契约及资源等差异；NET1已闭合原8个socket身份。
具体架构/libc、源码版本、环境、通过数和已知限制统一维护在测试状态表，不能将不同轮次
拼成一次最好成绩，也不能将产物重建绑定写成新一次客体实跑。

最小REQUEUE之后的[两线合作方案](next-stage-linux-compatibility.md)已进入实施：
线程线已有robust和内部32/33，E74完整原清单786/868；E75完成64项VMA与真实动态取消阻塞修复，
完整原清单788/868、公开入口19/19。最新E76接入离线源码展开资源，完整平台792/868，
较E75的1252原身份及评分断言零回退、4增益；每架构static/dynamic取消点仍FAIL，完整P3总验收未完成。
P3该批同源回归与入口19/19已完成，具体证据见测试表；四项原库缺陷仍单列保留。

P4已接队友的C版lwext4到辅助p3，补内核缓冲IO、open-unlink及错误/租约合同，
并根据原负载调整默认栈、legacy clone SP、VMA容量和有界NONE保留。
原四组合各27项工作量完成后，完整平台又揭示原runner的100KiB栈设置依赖；
现已补真实组内RLIMIT_STACK，完成32专项、40个原身份、同源八轮原负载、入口19/19及完整平台零回退；
libctest维持792/868，真实FAIL保留。P4约定的原负载与修复验收完成。
默认libcbench接线及新整轮零回退已完成，见[合作计划14.14](next-stage-linux-compatibility.md#1414-默认libcbench提交接线2026-11-21已批准实施)，
当前成绩始终以[测试表](../spec/official-test-status.md)的具体快照为准。

默认提交现为basic、BusyBox、Lua、libctest、libcbench、iozone六组，双架构完整回归完成；
原27项libcbench工作量另经私有诊断核验，iozone四组合各7项输出完成、1项原向量模式不支持。
新后端exec/PRIVATE已接；PR13文件部分另补真实符号链接，阶段验收见[iozone计划第9节](iozone-public-integration.md#9-pr13文件部分整合2026-11-23已批准)。文件SHARED与文件按需缺页仍有限制。
P4与iozone代码已按已验收阶段形成项目提交，统一见[iozone交接](iozone-public-integration.md#8-续接与交付边界)。

当前[lmbench原负载路线](lmbench-original-workload.md)的LM0取证已完成，LM1-A已补pselect fd集合并完成规定专项/入口/六组回归；
四组合原首条均产生有效测量，完整原脚本仍未验收。后续先定位剩余原调用，再按证据审阅计时、任务/文件资源和共享/缺页扩展。
后续取证定位到prot共享映射、hello资源、原生容量和ctx全局文件表缺口；其中第11节LM2-R只读文件共享页已独立完成规定验收，原第10条四组合负载核验及六组零回退完成；hello、可写共享及容量仍待分项审阅。
[IPv4回环网络接线方案](loopback-network-public-integration.md)的NET0—NET2已批准：NET0基点和NET1公共socket已交付；NET2真实setsid与会话元数据已接通，原iperf普通47/48，稳定验收继续未完成。
另行批准的NET2-R以原前台ELF的逐次监听事件同步六种客户端，规定两轮新身份48/48、私有故障44/44；原身份及默认入口保持独立。
lmbench资源/映射/容量保持独立路线，不以网络为前置；netperf定时器和默认入口分别后审，默认入口扩展仍须另审。
性能候选仅在功能基线稳定并有热点测量后选取；登记候选不代表实施或取得收益。
团队计划只维护项目目标、依赖、验收和状态，不记录个人开发环境或操作流水。
