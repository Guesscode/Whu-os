# 下一步合作方案：补齐线程同步，并行建设可写 ext4

状态：**路线已审阅；2026-11-19源码展开资源接线及规定回归完成、完整平台792/868，完整P3原身份验收仍未完成，见第12节**。
本页续写原两线合作方案，[代码计划](f7ly-followup-implementation.md)维护总阶段，最新成绩统一见[测试表E76](../spec/official-test-status.md)。
共享基线为`5021055`（说明收口`bd2137a`），原PR #4/#7/#8已合并，#5/#6因P2替代而关闭。
前批已完成初始futex与最小REQUEUE：E73完整libctest736/868，旧1252身份零退化、18增益，132个真实FAIL保留。
原F3结果保留于第10节/E74，第11节/E75为788/868；最新第12节/E76为792/868，较E75零旧PASS回退、4增益。
C250曾发生条件变量回退，D250修复后重新验收；失败与修复证据分别保留在测试表，不重复展开。
本方案按实际依赖分批推进，不承诺尚未测得的分数、性能收益或工期。

## 1. 已有基线与本次目标

P1及P2/G0—G6已完成约定代码和验收：共享files/fs/sighand/mm、独立task与TLS、
TGID/TID、组退出与exec、真正同mm并行、页表/TLB及引用生命周期。已交付的P3初始切片已有
WAIT/WAKE、WAIT_BITSET/WAKE_BITSET、原期限、clear-TID唤醒和暂停续接。C候选缺少
REQUEUE造成原条件变量调用未闭环并出现完整平台回退；D现已补最小REQUEUE及必要引用
转移/暂停协议，双架构1/4CPU公共probe、56场景/8启动生命周期及原musl cond/cond_smasher
共8身份窄测通过，并完成完整入口、exec/信号和平台约定验收，见E73。
这些直接复用，不重新建立C0、线程组或ticket串行模型。

本批已完成原条件变量调用必需的最小REQUEUE及必要生命周期/验证路径，不重复实施。
路线从robust和内部取消信号继续，复核TLS/四组合收口，同时由队友独立建设
lwext4后端。新增套件首先取证libcbench原入口作为功能诊断；
性能机制另按实测热点决定。
当前原生容量、FAT能力及官方ext4只读边界不因本方案而改变；lwext4尚未接入。

完整P3仍未完成，初始futex探针不等于完整pthread。文件接口已有定位读写、截断和同步，
但P4的libcbench验收及统一内核缓冲后端合同尚未全部收口。新网络、实时调度和全量LTP不在首批。

## 2. 两线角色与文件归属

| 角色 | 主要工作 | 文件与边界 |
| --- | --- | --- |
| A：线程与公共接口负责人 | P3收口、原调用取证、libcbench入口诊断、公共接线及最终整合 | `proc.*`、`mm.*`、`vm.c`、`linux_mmap.*`、`exec.c`、`futex.*`、信号/TLS及两架构现场 |
| B：文件后端负责人 | 固定上游C版lwext4、独立块适配、对象/元数据操作和后端专项 | 新库源码/许可/配置、专用适配模块和测试；先独立验证，不同时改A的公共文件 |
| A统一接线，B提供合同和补丁 | 新后端路径、设备/分区、构建、运行入口、mmap/exec | `file.*`、`sysfile.c`、`linux_fs.c`、`linux_mount.*`、`linux_system.c`、`linux_poll.c`、`defs.h`、syscall、`Makefile`、`disk.h`、`virtio_disk.c`、`scripts/mkaux.py` |
| A统一维护，B提供证据 | 总计划、状态表及公共spec/ADR；两线分别提供实现、限制与专项结果 | 不以各自计划副本作为实时锁，不重复维护成绩表；日志不提交仓库 |

每个公共补丁在交接时列出接口原型、所有权、错误、锁序与依赖提交，再由A串行整合。
B0/B1可与P3并行；线程功能用现有后端独立回归，不等lwext4。B不得为适配库另造同名fd/VFS接口。

## 3. A线：P3同步收口

| 小阶段 | 实施范围 | 完成门槛 |
| --- | --- | --- |
| P3.0：复用基线 | 复用G0原ELF/调用矩阵、P1/P2合同和当前初始futex；只复核实际源码与原调用变化 | 固定本批最终源码/输入身份和失败分类；已有证据仍有效时不重复建设或重跑 |
| P3.1：最小REQUEUE（本批已完成） | 复用D的3/131、key/计数、原子wake+迁移及引用/原期限合同，不重复实现；CMP/PI等仍未支持 | 公共/生命周期、原cond/cond_smasher及完整平台约定验收已完成，见E73；后续扩展须有新真实消费者与独立范围 |
| P3.2：99/100 robust | 实现注册、注销、查询及访问检查；按LP64用户结构读取有符号offset、pending和链表 | 有界用户遍历，坏指针/循环不阻断退出；OWNER_DIED与唤醒正确；robust先于clear-TID；fork/exec/reset及失败路径有证据 |
| P3.3：取消32/33 | 依据原musl/glibc路径接入所需内部信号、定向发送及真实handler；保留SI_TKILL/发送者TGID | cancel/detach/once与普通信号、STOP/exec、阻塞及清理交错通过；不扩大为完整实时信号排队；原盘缺libgcc_s等资源问题单列 |
| P3.4：TLS与四组合收口 | 回归RV/LA各自参数槽、TLS/TP、4字节TID、FP/信号帧及join所需退出顺序 | 原static107/dynamic110四组合逐身份完整运行；TLS、join、mutex、cond、sem、robust、cancel按原断言逐项记账，未通过项有真实分类 |

P3初始切片的持久等待节点及原期限协议必须延续：EQ513/STOP不得丢WAKE、到期或REQUEUE结果。
WAKE/退出清理不得因获取旧mm的可睡眠VM事务而与exec等待peer形成环；引用释放保持在允许睡眠的锁外。
不将新增原用例通过等同于socket、locale或整个libctest全部通过。

## 4. B线：lwext4后端

| 小阶段 | 交付内容 | 验收与依赖 |
| --- | --- | --- |
| B0：版本与块层合同 | 固定可追溯的上游C版提交、源码校验、许可、配置与修改清单，离线构建；明确特性/clean状态/journal支持与拒绝范围 | 与P3并行；双架构可编译；不依赖F7LY的C++、EASTL、PMM或预编译库 |
| B1：独立后端 | 文件/内存块适配、创建/读写/目录/rename/symlink/截断及对象保留 | 专用私有镜像验证4MiB文件、两份8000KiB文件并存、ENOSPC、短IO、IO故障及失败回收；不计guest块适配或官方成绩 |
| B2：真实资源与对象 | B提供mount/inode引用、open-unlink保留及块适配；A统一增加辅助盘p3、slice/minor、节点、raw写互斥与构建检查 | 两架构真实virtio、重挂读回、最后引用、busy卸载；sector边界/溢出、只读拒写、故障通过；p1/p2身份与官方只读盘保持 |
| B3：公共路径和基础IO | A接open/stat/getdents/dirfd/cwd及定位/向量IO、truncate、fsync；B交付后端操作 | 依赖B2；真实短IO/偏移/append、跨后端错误和持久化；原生/FAT/只读lower不回退；未交付的操作不开放 |
| B4：exec/mmap与并发 | A整合exe对象、装载/执行写互斥、映射、EOF/脏页及新后端SHARED futex key | 依赖B3；同mm/共享files并发、close/unlink/fork/exec、OOM/回滚及资源恢复通过后才开放；不从native写回证明推导新后端正确 |

首批采用满足真实IO的有界分段缓冲，不为接库实施伙伴算法或128KiB连续分配。
保留官方只读盘和自有辅助盘两个设备；p3几何按真实工作量与元数据核定，不能仅生成分区而漏改解析、边界、导出与检查。
库缓存写回、journal策略和设备FLUSH分别验收；不支持的脏日志/特性应拒绝，不虚报恢复或持久化。

## 5. 公共接口必须保留的合同

以下是已有P1/P2接缝及新增后端必须遵守的约束，不把它们重新列为C0待实现。

| 接缝 | 现有约束及新增后端义务 |
| --- | --- |
| fd/OFD | 槽锁内取得引用，解锁后IO；安装成功转移引用、失败由调用者释放。close先摘槽后put，final put可睡眠。CLOEXEC属于槽，偏移/status属于OFD |
| 后端对象与挂载 | 对象身份包含挂载实例与inode；路径只用于查找。OFD、metadata、cwd、exe和VMA分别持必要引用；rename/unlink后旧对象仍有效，新路径可复用，busy卸载真实检查 |
| 位置IO与append | 内核缓冲、64位偏移、有界长度，返回真实字节数或负errno。pread/pwrite不改变共享OFD位置；append的EOF选择和写入对同一文件串行；不以short IO冒充完整完成 |
| 锁与用户复制 | fd/ftable自旋锁不跨IO、睡眠或final put；后端操作不依赖可睡眠VM锁内的用户缺页。沿用PT短锁/VM事务分工，明确OFD、inode、mount、块层锁序 |
| VM/EOF | 初始映射保持现有eager策略；对象pin覆盖准备、IO与发布，按当前VM事务重查身份。新后端首批保留活跃映射中truncate的EBUSY；若未来放开，须另交付PTE撤销、远端TLB与fault/EOF合同 |
| exe与写互斥 | 按真实对象固定装载内容/size；执行期间写打开、write/pwrite、O_TRUNC与截断冲突返回ETXTBSY，并处理在先写打开/共享可写映射与exec竞争；跨别名/OFD验证后开放 |
| task身份 | 睡眠锁拥有者使用稳定task cookie；TGID、de_thread改号或共享mm不能替代拥有者身份；后端使用已有同步原语 |
| 新SHARED futex key | 当前native inode key只适用于现有后端。新增后端须用不会因unmount/inode复用混淆的挂载实例+inode身份，并pin真实对象；按byte offset匹配。由A统一扩展futex/VM合同，B提供稳定对象，不套native指针 |
| exec晚写与清理 | robust/clear-TID可能修改旧SHARED页。新后端必须重新证明可恢复PREPARE、失败保持旧状态及提交后清理/写回；不能直接照搬native无分配覆盖写回的证明 |

## 6. 新套件取证与优先级

1. **首先libcbench原入口诊断。** 固定实际ELF、脚本、库、cwd及输入，观察所有原RUN和子进程状态。
   四组合真实ELF已只读提取并记录SHA，均为去符号文件，未执行；参考源码27个RUN不等于实际完成27项，也不等于通过。核验putcgetc约5MB工作文件、可能约80KB栈帧
   与当前64KB Linux栈的实际ELF行为，同时核对32MiB brk、单次mmap及VMA容量（原取证时32项，本轮已扩64项）；完整bench仍依赖足够的可写资源。`smaps`缺失单列，零输出不当成零内存。
   不先扩大栈或资源来猜测修复，先确认原指令、故障和工作量；诊断结果进入已有P4，不另建重复阶段。
2. **线程收口后、后端具备条件时扩展文件套件。** iozone先取证原`-t4`多进程、共享匿名映射/进程同步、
   preadv/pwritev等实际依赖；当前匿名MAP_SHARED未支持，不能认为有futex就具备跨进程共享内存。
   不降低原4MiB/并发工作量，不把FAT容量自动算到当前cwd。
3. **lmbench分项探索。** 先验证公共benchmark框架与alarm/select/信号，再跑原syscall、pipe、proc子项；
   文件/VM项等可写后端。原96进程档超过当前NPROC64，需连父进程/shell一同核算；扩大资源须依据实际压力独立决定。
4. **UnixBench及后续。** 原脚本有相对资源、shell链和大文件；SIGALRM/alarm等定时路径连纯计算项也会使用。
   先核对盘内`sort.src`缺失、脚本执行权限和lmbench的51B `hello`，不拿源码树同名文件代替；网络另规划真实本机IPv4回环socket，不自动加入外网驱动。cyclictest需额外affinity/实时策略及定时合同；
   hackbench还需核验IPC。LTP先按已有机制挑选真实原用例，精选结果不冒充全量LTP覆盖或分母。

新增运行入口由A维护，B提供可写挂载。使用通用可写目录及普通链接/复制准备相对资源，核对真实身份；
官方盘和原脚本只读、不改字节。既有basic/BusyBox/Lua/libctest维持已验收cwd，不为新增套件引入完整overlayfs。

## 7. 集成检查点与统一验收

- **C1：合同与基线。** 冻结本批最终产品和原身份；A记录P3已有/待做，B交付B0。确认公共文件责任和依赖后各线推进。
- **C2：各线最小切片。** A每个P3子阶段交付真实消费者及竞态/坏地址/失败回收；B1先独立验收。
  不把后端宿主测试算成guest通过，不等所有功能写完才第一次运行。
- **C3：真实块与基础接线。** B2合同明确后A串行接入资源和B3；核验旧后端、官方只读保护、短IO及持久化。
- **C4：交叉生命周期。** P3同步与B4分别稳定后，再验收共享后端的阻塞/取消/退出、SHARED key和exec晚写；
  每次仅合入已有代码与证据的能力，缺项保持明确未支持。
- **C5：最终回归。** 固定同一源码快照，运行双架构相关专项、原生/SMP、完整入口和无输入平台；
  四组合完整libctest逐身份对照旧PASS。新增套件按原入口/原断言/真实子退出分别计数，不用总分增益掩盖回退。

统一使用规定Docker镜像并记录实际ID，**QEMU仅9.2.1，不再测试10版本**；
源码、构建、日志、容器和可写盘各自隔离，官方源盘只读。保留libctest原runner5秒及各套件原工作量。
记录源码/输入SHA、架构/libc、CPU/RAM、命令、日志与结果；失败、超时、未支持、资源阻塞、未运行分列。
只在最新测试状态表维护正式成绩，不拼接不同快照的最好结果，不把本地参考评分当作新线上分数。

## 8. 性能工作的启动条件

可以先采样扫描/锁、分配、调度、IO、清零/复制等开销，不立即换机制。
等相应功能基线稳定后，从讨论簿选择一个实测热点，建立同工具/资源/负载A/B，
同时检查吞吐、尾延迟、公平性和内存代价。channel索引、Pipe门槛、buddy、调度及FP上下文分别立项，
一次只改变一个机制；没有收益时保留负结果，不把候选框架留入产品。
正确性修复不受“先不优化”限制，但必须保持真实错误、生命周期和验收条件。

## 9. 下一批实施范围

以下保留审阅时的批次分工，实际已交付状态见第10节，下一步调整建议见第11节。

- **A线：** P3.2—P3.4，依次交付robust、取消及原线程/TLS收口；同时做libcbench原入口取证/诊断。
- **B线：** B0/B1 已交付可追溯的 lwext4 源码和 host 私有镜像证据；B2–B4 的后端对象、块适配和页源也已在 `kernel/lwext4` 落地。guest p3、公共 VFS/syscall 和原负载运行仍按 C3/C4 等 A 的接线。
- **统一整合：** 先复用已通过的P1/P2与最小REQUEUE；B2—B4按第7节检查点完成接口交接和接线。

第一批结束时，交付逐身份失败分类、线程回收/竞态证据、libcbench真实资源缺口和B线后端能力表。
若基准确认需要新SHARED模型、栈/资源扩容或额外ABI，先提出最小调整及验收影响，
不以stub、删断言、改官方盘或降低工作量代替。既定范围内的常规实现和验证不重复审批。
本方案已审阅确认，按上述范围及第7节检查点分批推进；代码和验收完成后再更新对应状态。
robust、取消和新增套件尚未完成验收。lwext4 后端已有独立实现和 host 验收，尚未链入产品内核，也不计 guest 或官方成绩。网络、实时调度、全量LTP及性能机制另按后续批次推进。

## 10. P3.2—P3.4 实施批次（2026-11-18）

状态：本批约定实现与回归已完成，完整P3仍有下述限制；起点为合并独立 lwext4 后端后的 `a196966`。本批只推进线程线，
不接入或修改 `kernel/lwext4/`。依赖现有 P2、持久 futex 等待、最小 REQUEUE 及稳定 task cookie。

先交付 99/100 的逐 task 注册/查询、24 字节 LP64 robust head、有界链与 pending 清理；
退出在 clear-TID 之前以原子操作设置 OWNER_DIED，坏地址、循环及不支持的 PI 项不阻断回收。
成功 exec 清理旧登记，失败 exec 保留；不得获取 exec 等待 peer 时所持的 VM 事务。
再开放真实 libc 消费的内部信号 32/33，保持定向身份、SI_TKILL、阻塞/恢复及信号帧合同，
不开放完整实时排队。最后执行 TLS/join 与四组合原线程身份回归，剩余资源或功能缺口分别记录。

验证按切片推进：raw ABI/坏地址/owner-death/等待唤醒、fork/exec/退出及压力专项；
双架构 1/4 CPU 与现有 futex/线程回归；最终同一快照的完整入口、平台和原 libctest 逐身份比较。
仅用 QEMU9.2.1，优先复用兼容空闲容器，独立源码/构建/日志与可写盘 snapshot，官方盘只读。
实现完成与验收完成分记；下述结果仅对应明确绑定的源码快照。

首轮原消费者定位出两个现有调用链的前置：glibc pthread_create使用MAP_STACK，
当前mmap白名单拒绝该Linux提示位，导致进入clone之前EINVAL；P3.4按Linux的无操作提示
语义接收它，仍执行原分配、guard/mprotect及资源限制，不引入栈增长。
musl取消点清单最后的shm_open在标准`/dev/shm`缺失时进入错误输出，输出触发待处理取消；
统一libctest启动准备真实的`/dev`、`/dev/shm`目录，沿用身份核验和只清理自建对象，
不修改原脚本/测例、不新增匿名SHARED模型。这两项均随原消费者和错误路径验证。

### 10.1 本批交付与续接

P3.2非PI robust与P3.3内部定向32/33已实现并通过专项；P3.4已完成四组合原清单回归和失败取证，
不把仍有失败的完整P3标为全部完成。F3的341文件/mode快照SHA为
`517872261d5e980d0fea038b82ab4322da04bdfc064fc927b261e3d9801d658b`，实际验证见
[E74测试表](../spec/official-test-status.md#p3线程批次e74f3)。四组合libctest为215/178/215/178，
共786/868；相对E73原1252身份及原评分断言零回退、50增益。54专项、32/56生命周期、
未插桩产品完整入口19/19通过。旧私有cwd误跑已排除，正式成绩来自原平台整轮，不拼窄测。

当前交付在`xv6-test`，基点`a196966`，尚未commit/merge/push；所有本批源码、测试和文档修改
需一起保留。此前Docker规范、模板及并发的VirtIO格式修改不归本批，未覆盖。
相对证据目录为`logs/run/p3-threads-7uj311qe/`，归档`final3-source.tar`、清单
`final3-source-manifest.json`、总核验`verification.json`、逐项比较`final3-comparison.json`，
原命令与复用驱动也在该目录。`final3-results/`保留专项/完整平台，`public-entry/`保留产品入口；
私有诊断均有source-delta，不纳入产品成绩。完整libctest仍82项FAIL，线上回执仍587。

F3交付时的续接决定是不重做P2、REQUEUE或已通过的robust/取消基础；按第11节闭合动态TLS资源边界，
并继续定位glibc动态取消的用户态/装载路径。glibc static取消点已有宿主同源Linux对照，后续又核验G0历史RV原同ELF参考的相同断言，
dynamic取消点/退出取消明确缺libgcc_s；不同原因分记，不借资源缺失推断全部取消失败。
lwext4公共接线、libcbench、网络和性能机制本批未启动。

## 11. P3.4收口：VMA资源与动态取消（2026-11-18实施及验收）

私有F3诊断对原glibc dynamic TLS用例取证：RV在32项VMA时，GNU RELRO的4KiB mprotect
需要拆分并由`range_vmas()`返回ENOMEM；LA在31项时，对24KiB间隙设NONE同样无法放入准备表。
这发生在dlopen失败之前，已经区分于空指针调用造成的后续崩溃；库文件真实存在。
之后的malloc还尝试64/128MiB映射，超出既有32MiB单次上限；该后续错误不倒置成dlopen首因。
证据见`tls-diagnostic3-results/`及`tls-diagnostic4-results/`的原调用和明确RANGE-FAIL记录。

用户已要求继续完成完整P3，以下有界调整进入实施。验收沿用第7节C5，同一最终快照覆盖双架构QEMU9.2.1、专项、生命周期、公开入口和原1252身份。

1. 将mmap/munmap/mprotect所用的两份VMA准备/旧表快照移到有界页分配缓冲，保留VM事务、
   PT锁、引用转移和失败保持旧状态的协议。源码`KSTACK_PAGES=2`实际为8KiB内核栈，
   原文4KiB描述有误；直接改成64项会使数组本身达到5120字节，仍须迁出以保留深层调用余量。
2. 核算`mm_context`、各准备缓冲和每task/事务开销后，再选择覆盖原10线程+DSO/RELRO的容量；
   本轮已采用64项：单表2560字节、每mm仍为一页；每次相关事务临时两页，已完成编译栈用量检查及双架构OOM回滚专项。
3. 首先只调整VMA容量与准备存储，不同时扩大32MiB brk/映射上限、不引入lazy allocation、
   buddy或新的匿名SHARED模型。容量修复后重跑原TLS用例，再判断后续大malloc请求是否仍为必要阻塞。
4. 验证双架构原TLS/并发mprotect、表满及两次准备分配失败、引用/页回收，再做完整入口及平台逐身份比较。
   保持官方盘、原脚本与5秒预算；不以新增通过掩盖旧PASS回退。

F3起点的glibc dynamic pthread_cancel仍为真实5秒超时。当时只见创建、信号量WAIT/WAKE和32处置注册，
未观察到定向32发送，不能由此断言信号丢失。本轮已追到原libc的`__libc_unwind_link_get`：注册处置后先
openat查找libgcc_s。只读盘冷请求每512B首轮立即yield，在忙循环peer下实测多次各约100ms，
使缺库查找耗尽原runner预算。产品改为最多1ms短轮询，其后保留yield及原2秒设备超时，
完成序号/id/长度/status和失败下线/缓存无效化合同不变。同tracer A/B已由超时转为明确缺libgcc_s的abort，
仍计真实FAIL；不能把诊断变明确算成用例通过。该修复属于真实消费者阻塞，不开展全局调度/缓存性能改造。

本轮源码已具备64项VMA和无分配最终清理；两架构原TLS窄测已通过，无须扩大32MiB上限。
两次准备分配失败已在私有副本覆盖匿名/SHARED×新建/FIXED/munmap/mprotect，双架构1/4CPU共64次命中，
旧PTE/数据/权限、VM/RSS/物理页、缓存引用与inode pin保持并恢复。私有故障证据不计产品通过率。
最终产品归档为`logs/run/p3-completion-tl624pqm/final-source.tar`，341项内容和mode清单对应同目录manifest；
最终同源回归已完成：54条专项、4组ext4映射、32/56生命周期及公开入口19/19均通过；
完整四组合788/868（musl各215、glibc各179），1252原身份和评分断言零回退，新增两架构动态TLS。
原评分器本地重放1448/1544，线上仍587。64次VMA准备OOM、10次RO坏完成/可见性延迟私有验证通过，
私有副本只作失败/生命周期证据，不计产品通过率。源归档SHA为
`e537bb563286cc4e6bfdae6760b98b6e8c96c6e5ebd94d0544ab4c6af5890869`，
最终汇总`verification.json`、逐身份`final-comparison.json`、原命令与失败初轮均在同一证据目录。
LA完整protect仍受固定9.2.1 PNX环境限制，仅mapping与容量正式通过；首次缺盘配置失败未掩盖。
相对E74产品仅5文件变化，全部源码/mode与被测快照一致；其余既有改动、规范及未跟踪模板保留。
完整P3原身份总门槛未满足，不标阶段全部完成。
本轮不接lwext4、不自动启动libcbench/socket/新性能机制。

### E75交付时的原身份总门槛与下一步

以下保留E75当时的缺口；源码资源方案已在第12节获批接线，不再把它视为待审阅事项。

本轮源码收口不能代替“create/join、mutex、cond、sem、robust、cancel原身份逐项通过”的P3总门槛。
取消相关原FAIL继续保留分母，缺库不改记PASS，也不据此宣布完整P3已验收完成。
下一步仍在P3内，最终清单已确认每架构以下4身份仍FAIL：static `pthread_cancel_points`及dynamic
`pthread_cancel_points`、`pthread_cancel`、`pthread_exit_cancel`；下一步逐身份闭合原因与后续断言：

- 动态三身份最终正文均明确缺libgcc_s而abort，后续取消断言尚未完成。先形成可追溯、同ABI、符合源码/离线交付要求的展开运行库资源方案；当前不复制工具链库的边界保持。
  补充第三方源码、构建及辅助盘资源属于新的具体交付方案，未经审阅不先植入产品，也不修改官方盘。
- 静态取消点：G0历史RV原同ELF Linux-user参考已复现第141行非阻塞join断言，SHA与当前盘绑定；
  它采用历史QEMU-user8.2.2直接entry，支持分类但不计WHU通过。LA没有该同ELF参考，不借RV结果外推；
  当前固定9.2.1工具资源只有两套system模拟器，同源Linux/glibc2.39失败另作补充。
  只有确认内核存在差异才修改内核，不人为迫使glibc经过它本来不执行的取消路径。

socket、locale与会话等其余libctest失败分别留在对应后续范围，不都归入P3。
在原线程身份门槛闭合前，不标记完整P3完成，也不自动转入线程性能优化、P4或lwext4公共接线。


## 12. P3取消资源与断言闭合（2026-11-18继续实施）

起点为E75的788/868与每架构4个glibc取消FAIL；延续E75实现，不接lwext4、socket或性能机制。
本轮先完成可审阅的展开库资源原型及原ELF参考，获批后正式接线；实现与最终验收分别记录。

- 原资源：从原glibc实际`__libc_unwind_link_get`需求核对完整DWARF/强制展开路径与符号，
  采用固定上游C实现、完整所需源码与许可，双架构按原用户运行库ABI构建；不得复制工具链预编译库或造返回成功的展开stub。
- 可交付性：核对离线make all、隐藏文件过滤、辅助盘空间、真实native ELF/mmap、通用路径准备和对象清理；
  准备/失败/已有对象及回收路径共同验收，原官方盘、脚本和每项5秒不变。具体源码资源接线方案按第11节先形成审阅材料。
- 静态取消点：继续核对POSIX强制取消点与原glibc的非阻塞join快路，补LA原同ELF Linux参考；
  新参考仅使用QEMU9.2.1，明确为Linux-user/直接entry诊断，不计WHU或原runner通过。
  RV已有历史同ELF参考不重新冒称本轮实测。未经证实的库行为不能变成内核按case分支或延迟TID清理。
- 完成门槛：原取消三dynamic在真实展开路径上继续运行到后续断言；必要内核修复须有具体消费者与错误/生命周期证据。
  最终变更快照重新按第7节C5覆盖双架构相关专项、入口和完整平台1252身份，保留所有真实FAIL与资源/符合性限制。

本轮证据独立保存于`logs/run/p3-cancel-resource-hxa2abbt/`，实施、参考与最终验收状态分别续写本节。


### 12.1 可审阅的最小资源接线方案

私有原型已用原runner5秒跑完双架构8身份：dynamic `pthread_cancel`及`pthread_exit_cancel`
四身份PASS；static/dynamic `pthread_cancel_points`四身份仍到原第141行非阻塞join断言FAIL，
不从缺库解除推导全部取消完成。新构建QEMU9.2.1 Linux-user直接运行双架构原static ELF也复现
相同断言；这是参考证据，不计WHU成绩。F7LY参考快照没有可借用的libgcc_s构建/补库方案，
其musl实际运行和空白glibc scoreboard不作为WHU验收依据。

用户已明确批准正式接入以下具体方案，当前进入产品实施，最终成绩仍以新快照回归为准：

1. 在`user/runtime/`保存固定GCC13.2提交`c891d8dc23e1a46ad9f3e757d09e57b500d40044`的
   30个上游源码/许可文件（471596字节）及逐文件SHA来源。采用真实C DWARF2/FDE/personality、
   POSIX同步和原两架构Linux信号帧支持；不复制预编译库、不新增展开stub、不改内核语言或模型。
2. 用规定Docker内的RV/LA Linux GCC按lp64d离线构建，版本表沿用原上游生成器；
   编译核对siginfo/ucontext/mcontext布局。仅为现有native mmap初始跨度补ELF末尾零，
   保持原PHT、所有LOAD/ALLOC/CFI字节不变。实测资源RV36864B、LA40960B。
3. Makefile仅在安装`linux_libctest`时安装其真实运行依赖；`make all`自然包含，默认无launcher的
   原生盘保持现有容量。库作为独立mkfs输入安装根文件`/libgcc_s.so.1`，保留标准ELF OSABI；
   资源源码、构建工具和独立编译配置进入缓存键，不在构建时下载，不依赖隐藏目录。
4. `linux_libctest`对glibc族统一准备普通默认搜索链接：RV `/lib/libgcc_s.so.1`、
   LA `/usr/lib64/libgcc_s.so.1`，目标均为根库。原LD_LIBRARY_PATH、盘、脚本、runner、
   预算与成功控制输出不改。核验根库身份/ELF、已有目录和链接；仅在子代闭合后逆序按身份清理自建对象，
   借用对象和持久根库保留。不经`/glibc/lib`的lower同名目录制造无法清理的upper路径。
5. 接线后覆盖缺库/错误ELF、已有错误/正确对象、重复调用、准备失败及身份替换的清理路径，
   核对默认/选装/提交各自真实空间；完成原动态取消、TLS、专项及第7节C5最终同源回归。

资源库新增源码和构建/辅助盘资源涉及第11节明确要求审阅的交付范围；用户批准后已正式接入产品源码。
本方案不豁免取消点FAIL、不变更P3原身份总门槛，也不自动开始P4/lwext4/socket或性能机制。


本轮F7LY核对：参考目录无可核实Git HEAD，因此以逐文件SHA和只读资源探针绑定该快照。
其LA glibc与当前官方盘库SHA一致，但默认目录同样缺libgcc_s，未找到展开资源的源码构建或安装路径。
可参考其robust先于clear-TID、定向信号唤醒中断等待的调用关系；WHU保持自己的CAS、siginfo布局、
SHARED key及既有生命周期合同，不照搬其按路径/偏移修改用户ELF的适配。
证据在本轮`f7ly-cancel-resource-reference.json`，不是F7LY或WHU新增通过成绩。

### 12.2 接线实现与验收状态

正式产品相对E75只修改`Makefile`、`user/linux_libctest.c`，新增`user/runtime/`下32个文件；
本批不再修改内核。373项产品源码及mode已冻结，归档SHA256为
`c15a72a74681e1b90bf2cb30c9aee4286c043859c49109efaf5f8f86c5624454`。
规定Docker镜像内复用既有空闲容器、独立源码/构建/日志目录，所有新增客体运行仅使用QEMU9.2.1。

- 双架构离线构建、有效缓存不改写、跨路径字节复现、损坏库/缺成功标记恢复及真实编译失败重试均通过。
  RV库36864B，LA库40960B；默认LA原生盘仍余334KiB，选装launcher和库后余279KiB。
- 双架构1/4CPU、九种场景共36项私有资源检查通过：缺库、错误ELF/目录/链接、正确对象借用、
  重复调用、真实ENOSPC、身份替换拒删及未知后代defer；逐场景检查空闲内存、FD容量和对象身份。
  unknown只证明产品延迟清理，后代结束后的fixture由私有probe核验回收，不宣称产品有自动补清理队列。
- 原runner八身份窄测：两架构dynamic取消及退出取消共四项PASS，static/dynamic取消点共四项仍在
  原第141行非阻塞join断言FAIL。双架构原static/dynamic ELF的QEMU-user9.2.1 Linux参考复现同一断言，
  不计WHU成绩；LA dynamic取消的Linux参考SIGSEGV单列inconclusive，不外推。
- 最终同源规定回归完成：54条专项、4组真实ext4映射、32场景exec/信号及56场景futex生命周期、
  公开入口19/19全部通过；完整平台792/868，相对E75的1252原身份及评分断言零回退、4增益。
  原评分本地重放1452/1544，线上仍587；严格CLI保留1，未豁免真实FAIL。

构建证据在`candidate1-results/build-validation.json`，私有36项在
`resource-negative-results/verification.json`；首轮私有inventory误用旧inode宽度的检查器失败保留，
修正后结果见`candidate1-resume.log`。官方盘前后SHA一致；不修改原脚本、有效断言或原5秒期限。
最终汇总`verification.json`、原始`final-results/verification.json`与逐身份`final-comparison.json`
均在同一证据根；最终源码373项内容/mode零漂移。分段交付记录见Git历史，不改变上述实测身份。

当前P3只剩每架构static/dynamic取消点两个原身份：原glibc在目标TID已为零时走不进入内核的
join快路，pending取消未在返回前处理；Linux参考复现支持该分类，不等于符合性要求已满足。
后续不再通过改调度、延迟clear-TID或改原ELF追分。任何新的运行库修复或验收边界调整
须形成独立可审阅方案；在此之前保留四项原FAIL及P3未完成状态，不自动转入P4、lwext4公共接线或性能机制。
