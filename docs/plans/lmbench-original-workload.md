# lmbench 原负载取证与公共接口路线

状态：LM0、LM1-A 和 LM2-R 的整合验收已完成。2026-11-25 补齐单 p3 工作区四组合的独立证据，见第 12.2 节。lmbench 整套仍待验收，默认入口为六组。
其余LM1/LM2扩展及LM3—LM4仍按原消费者证据明确接口、规格、ADR及验收，不因本计划存在自动获准。

## 1. 目标与基线

建议下一项推进原lmbench，而非立即进入优化阶段：它能继续检验现有文件、pipe、fork/exec、信号与等待链路，
同时原脚本的资源、select与共享映射缺口已可定位。UnixBench、网络工具和LTP继续单列，不批量执行。
网络保持此前暂缓决定；本地管道与进程通信不需要先实现IPv4 socket。

本路线起点IO-ENTRY的运行时代码为`92031cf`，公共前置为`a94acc3`；389项输入归档SHA256：
`bb19d5e99df45b962c560a3df80474e2ed6df39906280ae8ed3d8e0c3ffccd5d`。
原六组、1252身份/1544断言及libctest792/868的真实成绩见[唯一测试表](../spec/official-test-status.md)。
iozone原向量模式unsupported和libctest原FAIL保留；分段commit、静态核对均不算新运行成绩。

## 2. 已核对的输入与尚未证明的能力

只读提取两架构、两libc原`lmbench_testcode.sh`、`lmbench_all`、BusyBox与`hello`。
每份原脚本均有24次顶层`./lmbench_all`调用；最后一次lat_ctx含2/4/8/16/24/32/64/96共8个配置。
四份lmbench_all均为本架构ELF64、ET_EXEC、无PT_INTERP；不能沿用iozone动态装载的前提。

| 原lmbench_all | 字节数 | SHA256 |
| --- | ---: | --- |
| RV musl | 1454976 | `3a49367cf24e9e243d8b0b558c263b379a7539457e33a9e053cab09006890a26` |
| RV glibc | 1914080 | `d86c7ec376eb6c5f1065f81dddee04883a16435b8c16b800c514db6c65e5af54` |
| LA musl | 1520560 | `2105bdf0bfff6633411fce46b9e2e5108ec3b113fbae7ebb43614c38150c0450` |
| LA glibc | 8453456 | `64e466131bed13bc5bbf3e8b9e24b456151113257515658091e715aad704c334` |

四份`hello`均是0755普通文件，51字节、无shebang，SHA256为
`f0dc2bf7d21824d36febfd9671f4077791d915483aa91b0653a2478486260e3a`，原内容为：

```sh
/code/lmbench_src/bin/build/lmbench_all hello "$@"
```

这是原guest资源路径。只读核对在两张源盘均未找到该绝对目标；实际执行路径及合理资源方案仍由LM0继续复核。
原脚本还使用裸`cp hello /tmp`、`lat_sig`文件operand、`/bin/sh`及`/var/tmp`；
这些路径/程序必须逐一登记，不能只核对主ELF。`hello`的无shebang与内核正确ENOEXEC分开记账。
不能给原文件添加shebang、改写原脚本或用私有ELF替换后计原身份通过。

此次提取记录在既有`logs/run/staged-commits-20261122/lmbench-inputs/manifest.json`；
只保存摘要到仓库，镜像/ELF/完整输出不提交。正式LM0须重新核对源盘SHA及完整输入身份。

| 对象 | 当前源码/输入事实 | 规划判断与待取证项 |
| --- | --- | --- |
| select | LM0时pselect6仅支持nfds=0；LM1-A已补正数fd集合，具体合同与验收见第9节 | 原首条公共框架与独立lat_select均消费该入口；不能以首条有效测量代表整套完成 |
| task/fd容量 | NPROC=64、NOFILE=128、NFILE=100；lat_ctx请求到96上下文 | 96配置无法由64-task模型完整满足；参考C先建管道再fork，需核算控制进程、双端点及父进程fd峰值。不能先统一加大常量 |
| select的100个fd | 参考lat_select C使用dup，同一OFD可有多个fd | 不把100个fd误当100个独立文件对象；实际ELF/打开峰值仍需确认 |
| 可写工作集 | 原脚本在`/var/tmp/XXX`写1MiB并映射512KiB，native单文件上限约268KiB | p3有容量，但当前只支持单个活跃挂载；`/tmp`与`/var/tmp`布局、覆盖/别名所有权需具体方案 |
| 文件映射 | 当前可写ext4仅eager PRIVATE；SHARED拒绝。参考lat_mmap请求RW/SHARED，lat_pagefault、bw_mmap_rd请求R/SHARED | 参考C不代替实际ELF消费证据；私有页源/执行pin和SysV共享段均不能直接算文件SHARED已完成 |
| 文件缺页 | 当前文件映射为eager，未提供可睡眠的按需文件缺页/完整页缓存 | lat_pagefault须核对madvise/msync、冷热页与实际缺页；不得只让mmap返回成功就称缺页工作量完成 |
| 公共harness | 参考lib_timing含alarm/getrusage调用，当前无103/165分派 | 先核验编译条件、原ELF真实调用及返回处理；不预设它们必为首因，也不返回伪统计/伪成功 |
| exec/shell | 参考lat_proc直接exec或交给/bin/sh，父进程waitpid忽略status | 必须采集真实子进程exec/退出，不能以时间输出、父进程0或组END判通过；原资源缺口单列 |

参考对象为已核对的测试源树`lmbench_src/src/`中的lat_select、lat_ctx、lat_proc、lat_mmap、lat_pagefault、
bw_mmap_rd和lib_timing。其宏、编译配置及调用关系必须与原ELF核验，不把参考源码当成本内核实现或当前成绩。

## 3. 分批路线与审阅点

| 阶段 | 工作范围 | 交付与转入条件 |
| --- | --- | --- |
| LM0：原入口取证（已完成） | 冻结四组合原输入；核对24个argv及全部operand/辅助路径；先RV musl单条原argv定位common harness首个阻塞，再对照其余组合及原整脚本 | 逐身份记录完成、失败、观察超时、未到达、环境/资源阻塞；交付首因与最小接口建议。仅进程0、计时或shell0不通过 |
| LM1：公共接口（A已验收，其余待审） | 优先闭合原消费者需要的普通文件/管道fd集合等待；若确认harness需要额外计时/统计，再提最小真实合同 | FD引用、EBADF/坏指针、期限/临时mask、EINTR、STOP/CONT、并发close和exec暂停均有正反验证；原六组零回退 |
| LM2：文件资源与映射候选（另行审阅） | 形成原guest路径的可写布局/必要普通链接方案；核对真实文件SHARED与缺页需求，分别给A/B接口提案 | 新模型的跨mm同页、fd与映射可见性、脏页/同步、EOF、截断/执行互斥、fork/exec/退出及OOM不能只放开flag。若暂缓，相关原项如实保留未支持 |
| LM3：上下文资源候选（待实测审阅） | 依原管道拓扑核算96配置的task、fd、OFD、页表、内核/用户栈及内存峰值，再定有界容量调整 | 覆盖全部数组/分配者、限制查询、/proc枚举、失败回滚与关闭/回收；保持原2—96参数，不引入新调度器或伙伴算法 |
| LM4：原身份验收与接线建议 | 四组合原24调用逐项验收；诊断与无探针结果分开；预算和资源闭合后才审阅第七组接入 | 旧六组逐身份、原断言、iozone既有边界不回退；独立冷启动/共享guest、错误资源/后代/卸载、自然关机及源盘SHA均验证 |

LM0优先顺序：先核对公共harness，再lat_syscall六种原模式；随后pipe/信号/fork；
exec/shell先厘清原hello资源，再处理文件/映射组，最后核对lat_ctx全配置。
独立执行只选择原argv，不改变参数、数据量、线程/进程数、warmup或重复次数。
最终仍须原脚本覆盖，不能把一组窄测拼成整套通过。

LM2的新文件SHARED与可睡眠缺页超出本轮已交付模型，必须先形成具体spec/ADR和验收调整供审阅；
不能把RW/SHARED偷偷降为PRIVATE，或借用SysV段伪装文件一致性。
原hello资源若无法在字节不变、正常exec语义下完成，保留资源限制，另给可审阅的修复建议。

## 4. 合作分工与接口交接

- A：原程序/harness取证、公共syscall/fd/等待、task/mm/exec与资源限额；统一运行器、测试表及集成。
- B：已有lwext4后端的文件/元数据/同步、对象生命周期、格式容量及页源/pin合同；不要求其代写A的select或线程机制。
- 文件共享与缺页跨两线：先确认对象身份、pin所有权、锁序、页源错误、写回/EOF及卸载责任，列出依赖提交后再分工实施。
  现有B接口尚不等于共享页缓存或文件缺页已交付，不造第二套同名接口。
- B的后端和网络交接以当前明确交付为准；开工前确认接口依赖与文件归属，不根据旧计划推断并行任务。

两线均可在各自已明确范围内独立推进；公共头文件、Makefile与总索引由确认的整合负责人统一接线。
F7LY仅作设计对照，先核实其模型/接口和当前消费者，不引入独立HAL、切换语言或移植整套线程模型。

## 5. 验证与判定

只用规定镜像和QEMU9.2.1，复用兼容空闲服务容器；同容器构建/QEMU串行，官方源盘只读，
可写盘使用独立snapshot/overlay，保存实际源码和构建输入、命令、镜像ID、架构/libc、CPU/RAM、原输入及前后散列。
正式原负载先沿用平台1CPU/1GiB；公共ABI双架构，锁/mm/task变更补多核与资源失败回归。
改变资源配置必须单列；不得拿更大RAM或较小进程数掩盖原配置失败。

原libctest逐项5秒不改。lmbench的外层观察窗口须依据原harness和实测确定，
未知服务器总时限不等于预算充足；观察器截断记为观察超时，不冒充原程序完整失败或完成。
超时/活后代时终止本轮私有guest，保留日志，不在未知残留旁启动下一组。

先对照原judge的格式/有效值要求，再定义本地验证器；每个结果绑定原argv、真实工作量与退出/资源状态。
不以吞吐数字证明每个worker工作量；计时噪声不作为内核收益证据。
仅在真实功能和资源验收稳定后讨论性能，DISC候选不在本草案实施范围。

## 6. 当前交接

LM0、LM1-A及后续取证见第7/9/10节；LM2-R源码与规定验收已完成，见第11节。
LM1-A/LM2-R 已完成第 13 节的基线整合。单 p3 布局已完成[独立验证](#lm2-workspace-check)，
下一批从第 12.3 节的原文件负载接续。LM2 产品接线和 LM3 容量方案分别审阅。
后续开工先核对实际HEAD、未提交变更、服务占用、资源及本草案的批准范围；不能把文档当成跨对话锁。

## 7. LM0取证结果（2026-11-22，取证完成）

该LM0批次沿`49ae4c8`接续，仅增加诊断/重放工具与文档。当时已有389个产品输入相对IO-ENTRY逐项无漂移，
没有修改内核、Makefile、用户程序、B后端或官方盘；不重跑未受影响的六组验收，不借用旧成绩作为lmbench通过。
运行器与复现协议见[负载说明](../spec/workload-probes.md#lmbench-lm0原入口诊断)。

Docker Desktop Linux引擎最初不可用，启动现有引擎后复用原sleep-infinity服务容器；镜像ID仍为
`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`。
四个reference/diagnostic双架构产物均完成规定环境构建，仅QEMU9.2.1、1CPU/1GiB，
官方盘x0 readonly、辅助盘x1 snapshot、无网络；这不是默认提交链或性能比较。

原盘前后SHA核对及四组合五文件提取已完成，主ELF与第2节一致。补查确认：

- `lat_sig`同样是无shebang的53字节脚本，内容指向缺失的`/code/lmbench_src/bin/build/lmbench_all lat_sig`；
  本测试把它作为文件operand，不能据包装脚本本身推定lat_sig的执行失败。
- 两盘均没有`/musl/cp`、`/glibc/cp`，原脚本使用裸`cp hello /tmp`，须核验shell能否正常解析。
- 四份原ELF均含`/tmp/hello`路径；原`do_forkexec`和`do_shell`的反汇编与参考调用相符，
  父进程忽略子wait状态。原51字节hello不能直接作为可执行ELF；正确ENOEXEC不应由内核改成成功。
  原脚本还先执行lat_proc exec，之后才cp hello；不能假定新guest此前已有该辅助文件。
  实际资源失败与后续绕过公共harness后的子exec仍分开取证，不提前计为正文已运行。

已完成RV musl原首条`lat_syscall -P 1 null`的私有诊断：

1. 计时校准调用165/getrusage，真实ENOSYS；不能仅凭该错误称为首个致命原因。
2. 公共`benchmp_parent`对管道使用72/pselect6，实测nfds=4、read/except集合含fd3，返回EOPNOTSUPP。
   原ELF选择错误路径，未产生有效`Simple syscall`测量。
3. 清理调用103/setitimer，真实ENOSYS；父程序仍退出0。退出0不等于原负载完成。

首条实测与原ELF反汇编已闭合72的消费者证据，不再只是独立lat_select命令的静态猜测。
四组合原脚本的普通/诊断共8轮观察已串行完成；8轮均在外层180秒观察窗内未到原脚本结尾。
观察超时不冒充原测试自身超时，不把未到达调用标FAIL。诊断逐项账目如下，每组合分母仅为24次顶层调用：

| 组合 | 公共框架缺口 | 观察结束时尚未完成 | 未到达 |
| --- | ---: | ---: | ---: |
| RV musl | 9 | 1 | 14 |
| RV glibc | 8 | 1 | 15 |
| LA musl | 8 | 1 | 15 |
| LA glibc | 5 | 1 | 18 |

30项均观察到正数nfds的72返回EOPNOTSUPP；原主程序即使退出0，也不计原工作量完成。
另4项仍在观察窗内、62项未到达，没有新增PASS；不同组合的到达数量不作性能比较。
普通4轮不具备逐项生命周期可见性，不能借上述诊断账目填成普通运行的独立逐项实测。
BusyBox准备中另见166/umask的ENOSYS，但对应mkdir/touch真实退出0；目前不将该探测当作首因或自动扩大实施范围。

证据根为`logs/run/lmbench-lm0-20261122/`。当前有效运行输入归档在`accepted/source.tar`，SHA256：
`bf5089064f8dbc4aa9d0f3585f0a5e8e73d6aa3e43e074b913d99d33501ee97e`；
`artifact-reuse.json`记录仅修正host磁盘顺序后复用同源已构建产物，生成的C/内核输入未变。
初次交互诊断的165大量打印及一次磁盘角色错配启动失败分别保留，均不计作正式基线或内核新故障。
host后处理扩展与5项防误计检查另记源码SHA，不改原客体收据。

`accepted/verification.json`汇总8轮和96条诊断账目，`items.json`保留原argv/主TID/退出及错误；
两盘的profile批次前后SHA一致，辅助盘逐轮一致，4组内核/辅助盘产物最终散列未漂移。
后处理与5项host检查的当前391项源码归档在`delivery/source.tar`，SHA256：
`1ed81396ee11fd62114ce1532e2b1f484f553abc87d0872abd0cb024749d5fc6`。
它相对运行快照只扩host重放和防误计检查；AST及生成C核对表明提取、构建、运行逻辑与客体输入未变。
所有实际命令、版本、镜像ID、原输入/源码/产物及散列收据随既有证据根保留；详见唯一测试表的LM0段。

本批未提交、合并、推送或清理，保留运行器、host测试、相关plan/spec与导航的未提交修改。
续接从第8节审阅LM1-A开始，先核对远程及局部差异，不重做本轮基线；新源码修改后再建立对应实测快照。

## 8. LM1最小实施建议（LM1-A已批准）

**本轮已批准LM1-A：补正数nfds的pselect6，暂不同时扩文件SHARED、task容量或网络。**
缺口已由原首条调用证明，影响公共框架；现有`filepoll`已覆盖普通文件、管道和设备，
不要求B重做文件读写或引入新的VFS。

- 复用`linux_poll.c`的原deadline、临时mask、EINTR、STOP/CONT及EQ513/exec ABORT/COMMIT协议；
  fd集合与pollfd的输出规则不同，不能直接把集合地址传给现有poll_wait。
- 明确当前有界fd表与nfds/集合长度合同，先完整复制输入；read/write/except分别回写真实就绪位，
  返回三集合的就绪位总数。无效已选fd按select规则报告EBADF，不能当作poll的POLLNVAL成功结果。
- 管道数据/EOF/关闭和普通文件必须真实探测；except只对应异常事件，不能把普通POLLHUP/ERR误放入except。
  保持锁序、坏指针/跨页/别名、OOM、并发close及fd复用的明确边界；不持spinlock跨后端探测/释放。
- 暂停保存必须维持原输入和期限，成功exec/退出回收全部私有资源；若新增跨等待OFD引用，
  必须先解决linux_wait_reset同时存在可睡眠与持锁调用者的生命周期，不能直接塞入fileclose。
- 验收先双架构管道/普通文件/错误/信号专项及原首条四组合，再原脚本观察；公共机制补多核/exec矩阵，
  最终按现有六组原身份与断言零回退验收，不用原程序0退出代替有效测量。

103/165是已观察的额外接口缺口，**不能用恒定0掩盖**。LM1-A后重新核验它们对原工作量的实际影响：
103若纳入，应是组内真实ITIMER_REAL设定/取消/查询、SIGALRM及fork/exec/退出生命周期，
不是仅在syscall返回时检查的假定时器；165若纳入，应消费已有组内user/system/child统计并明确其真实粒度，
其他字段的支持合同和必要计数先审阅，不编造CPU时间、峰值RSS或缺页统计。

B可独立补齐新后端软链接的lstat/unlink合同和专项；底层`whu_lwext4_mapping_page_read/writeback`等原语已存在，不重复实施。
当前`ext4_rw_mapping_pin/read`适配仍只消费PRIVATE范围pin/页源，尚未接入shared-writable pin或写回调用链；
不能将底层原语等同于当前mm已具备文件SHARED。
lmbench文件SHARED、可睡眠缺页、EOF/截断与写回一致性仍按LM2先明确公共映射与文件后端的模型；
原hello/cp打包问题、A的select/资源限制和B的后端操作分别处理。B当前并行进度仍未知。

<a id="lm1-a-validation"></a>

## 9. LM1-A实施与验收（2026-11-22）

用户已要求按第8节继续，实施范围为正数nfds的pselect6及其必要测试/契约。
依赖当前filepoll、wait_restart、信号mask与内部EQ513续接，不新增103/165、SHARED文件映射、任务容量或网络。
前批LM0未提交文件全部保留；本批同样不自动commit/merge/push，不修改B后端或官方盘。

- 支持LP64三组fd位图；负nfds为EINVAL，正nfds按当前已分配的NOFILE表容量裁剪，超出部分不读写。
  输入完整快照后探测，输出按read/write/except依次复制，返回三组就绪位总数；有效范围外的尾位清零。
- 每次扫描以proc_fdget/fileclose保护正在探测的对象，不跨sleep保存OFD引用。
  共享fd表并发close若先于下一次探测则可EBADF；复用可观察到新槽对象，不保证固定原OFD。
  这是明确的并发close边界，不为此改动持锁的linux_wait_reset调用者。
- 只有私有位图页跨EQ513保留；原期限、mask及输入保持，真实EINTR不回写位图，正常返回/退出释放页。
  正常EOF按read就绪，写端无读者按write错误就绪，except仅PRI，已选坏fd返回EBADF。
- 先双架构1/4CPU正反专项、分配失败和exec/信号生命周期，再核验四组合原首条与原脚本观察。
  最后执行规定入口和六组默认平台，按原身份/断言及iozone原限制零回退；每批冻结含未提交变更的实际源码。

计划、ABI和既有ADR同步当前范围；源码完成与验收完成分别续记，不提前宣布lmbench整体完成。

LM1-A实现与规定验收已完成。候选1的正数fd等待暴露原观察者与waiter同tick醒来的采样同步，
私有日志确认失败发生在正数fd的await_sleep。候选2只在采样前让waiter先获得一次调度机会，
保留原真实S状态及次数断言；双架构1/4CPU的sigwait/正数fd、futex和线程signal共12项通过。
初次失败与私有观察补丁保留，不回填候选1为通过。

同内核输入的12个新增私有select/exec切点场景通过：原输入与deadline已保存在task页时进入PREPARE，
控制方改写用户集合/timeout，再验证ABORT后仍按原管道就绪或原期限到期；COMMIT验证peer不返回用户态，
组回收后真实MemFree/Cached恢复。4个私有scratch分配失败/重试/mask场景通过；
这是受控分配失败，不伪称真实物理内存耗尽。原32个exec信号、56个futex生命周期场景均通过。

证据根沿`logs/run/lmbench-lm1a-20261122/`，当前运行输入为`final/source.tar`，SHA256：
`ff764d7db284073a39e5ac21e6ae6b141ad1900260cf45e02d3eec9754eac2d7`。
`candidate1/evidence.tgz`保留原失败与观察日志，`candidate2/evidence.tgz`绑定12个公共窄测；
`final/select-matrix-evidence.tgz`及`final/mechanisms-evidence.tgz`保留新增切点/分配失败和原矩阵证据。
四组合原首条`./lmbench_all lat_syscall -P 1 null`均真实退出0并产生正且有限的`Simple syscall`测量，
原公共框架的正数fd阻塞已解除。原argv、ELF、脚本及120秒外层观察窗内的工作量保持不变；
`final/first-measurements.json`保存具体结果，测量值只证明结果有效，不作性能比较。

随后各运行一轮普通原脚本，180秒外层观察窗内四组合均未到原END：

| 组合 | 已观察到的有效测量输出 | 原脚本状态 |
| --- | --- | --- |
| RV musl | 六种Simple、100 fd select、signal install/catch，共9条 | 外层观察超时 |
| RV glibc | 六种Simple、100 fd select，共7条 | 外层观察超时 |
| LA musl | 六种Simple、100 fd select、signal install/catch，共9条 | 外层观察超时 |
| LA glibc | 前五种Simple，截至fstat，共5条 | 外层观察超时 |

普通模式没有逐项exec/退出轨迹，以上是输出观察，不能直接填成相应数量的完整原身份PASS，
也不能把剩余调用标成FAIL或精确未到达。未重跑LM0的四轮诊断，旧30/4/62账目只属于旧快照。
`final/original-evidence.tgz`、`final/runs/`及`final/original-commands.json`保存命令、构建、原输出和散列。
103/165仍缺失，但本次不再阻挡首条有效结果；其余计时、资源、文件共享/缺页与容量仍按原路线单独取证/审阅。

规定完整入口19项通过，证据为`logs/run/firmware-validation-bdwa7ryi/`。
最终六组平台`logs/run/submission-docker-9zx3sm6t/`完成双架构1CPU/1GiB、无输入串行执行及自然关机；
入口、平台与上述最终快照的392项源码逐文件一致。官方源盘及辅助backing盘前后SHA保持。
相对IO-ENTRY，1252个原身份与1544个原评分断言零回退、零增益，原评分仍1452/1544；
libctest仍792/868，76个原FAIL保留，iozone四组合仍各7项输出完成+1项原向量模式不支持。
严格driver真实退出1，原因仅为这些原失败/不支持项，不标整套通过。
`final/platform-compare/`保存逐身份与原评分重放，`final/verification.json`汇总源码、命令、环境、散列和各批结果。

本批源码功能与规定回归收口；不是LM1全部接口或lmbench整套验收完成。
下一次先对本快照尚未完成的原调用补逐项诊断，并核对原harness所需观察窗；
新证据再决定103/165、资源布局、文件SHARED/缺页或容量的具体范围，继续按第8节及LM2/LM3审阅。
不凭观察超时确定首因，不自动开始下一模型或第七组接线。
交付沿`49ae4c8`接续，本批未提交、合并或推送；保留前批LM0工具、本批内核/用户回归、select矩阵和关联文档的未提交内容。

<a id="lmbench-followup-diagnosis"></a>

## 10. LM1-A后续原调用取证（2026-11-22，已完成）

用户已要求继续下一步。本批先完成第9节末尾的诊断工作，不直接实施尚待审阅的timer/stat、
文件SHARED/缺页、容量或新提交组。依赖LM1-A已验收源码、四组合原24条清单及既有私有诊断运行器。
该批源码和文档的后续整合见第13节，不自动扩大后续实施范围。

- 运行器增加按原清单序号选择单条的能力，只能选择完整冻结清单中的原argv，不能传入替代参数。
  独立调用不冒充原脚本，也不默默重放未执行的前序资源准备；原文件operand和环境保持。
- 优先四组合第10条`lat_sig prot lat_sig`，检查真实mmap/worker退出和父进程等待；
  再对照第11/12条pipe/fork，并按实测选择原整脚本的后续诊断和观察窗。
  若原整脚本未达第24条，则另起guest独立选择原第24条，保留2…96完整参数；不倒填为原整脚本已到达。
- 修正私有诊断的错误去重：此前按“首次调用”决定是否记录错误，会漏记同一syscall先成功、后失败的情况。
  新记录按首次错误去重，并有界记录共享映射、open、clone、wait及103参数；只观察，不改变内核返回值和原程序。
- 仅规定镜像、QEMU9.2.1、1CPU/1GiB，复用空闲服务容器；每次独立guest/snapshot，官方盘只读，
  保存本批实际源码、私有overlay、原输入、构建产物、命令与前后SHA。观察超时和真正失败分别记账。
- 验收为定位可闭合的首因、逐身份诊断账目及下一最小方案；未支持内容不算PASS。
  host范围保护检查和相关原程序实测必须完成；产品C不变时不重跑已验收六组。

本批修正首次错误去重，并补原清单序号选择。独立第24条初次未启动：包装参数超过原生sh的
MAXARGS=10，不能当成内核失败。随后私有启动器从四组合冻结清单生成真实argv，host仅传序号，
保留原2…96全部参数；9项host检查和双架构构建通过，初次工具失败日志保留。

| 原调用 / 范围 | 本轮实测 | 判定 |
| --- | --- | --- |
| 10 prot / 四组合独立诊断 | open成功；4KiB R/SHARED为-95，worker1、主程序0 | 文件共享映射不支持，未计通过 |
| 11 pipe、12 fork / 四组合各独立去探针 | 均真实退出0，生成正且有限的原指标 | 有效输出，未将时长当性能收益或全部worker工作量证明 |
| 24 ctx / 四组合独立诊断 | 最大96配置的overhead准备阶段pipe2为ENFILE(-23)，worker1、主程序0 | 先耗尽全局NFILE=100；2…96各档尚未测量，不能只增NPROC |

另以原RV musl脚本做一轮900秒外层诊断观察，原参数、校准、次数和资源不改：
19条已启动，18个主程序退出0，第19条bw_pipe观察未完成，20—24未到达。
其中1—9、11—12共11条仅记完成待工作量复核；另7条有以下真实缺口，不因主程序0计通过：

- 10：上述官方只读源SHARED失败；13/14：真实子exec的`/tmp/hello`缺失，脚本还报裸`cp`未找到。
- 15：请求1MiB，实测`write: wanted=8192 got=4096`短写，仍打印带宽并退出0；
  16/17随后分别报工作文件太小，尚未进入它们后续映射/缺页工作量。
- 18 lat_fs：实际出现inode不足及块空间不足，仍有计时输出；资源不足不算完整文件创建/删除完成。

900秒是外层观察窗，不是原官方逐项时限；到达数量和私有打印时长不作性能比较。
独立第24条不回填原整脚本的未到达项。pipe清理子进程的SIGKILL及fork用例子进程主动exit1是参考原程序行为，
不能一概把非零子退出当失败；上表失败均有实际错误调用/原正文闭合。
103/165继续ENOSYS，但本批已定位缺口不能由伪timer/stat成功解决；没有据此扩大实施范围。

证据根`logs/run/lmbench-followup-20261122/`：`verification.json`汇总12次独立调用、四次修复包装后的ctx及24项RV账目，
`final/`运行输入归档SHA256为`31a60bb36c7e156ccbec0dd1e55a7fdbf2f4f7df0f264297899332464d352981`；
修正长argv传输后的`context-final/`为`c04090a2e1b9b1fec72f8a1f82f1ace1864db96740b1716fb87a7f0e6d150beb`。
两批都只相对LM1-A改两个host工具文件，392项输入中的产品源码不变，故不重跑原六组，也不新增官方PASS。
各批保存源码、实际overlay/构建、原输入、命令、客体输出、前后官方盘/辅助盘SHA及产物；未借用其他批次回填。
该批只改诊断工具和关联文档；后续LM2-R见第11节，本次基线整合见第13节。

<a id="lm2-r-proposal"></a>

## 11. LM2-R只读文件共享页（源码及规定验收完成）

实施前四组合原第10条均有同一首因：原`lat_sig`成功open，随后请求4KiB、PROT_READ、MAP_SHARED，
官方只读ext4路径返回EOPNOTSUPP，worker退出1而主程序仍退出0。本阶段闭合这一真实映射合同，
不将1MiB工作区、hello打包问题、可写SHARED、文件按需缺页、msync或容量扩展一并纳入。

- 沿GNU11与现有VMA/VM事务实现官方只读ext4普通文件的真实共享页，保持eager填页。
  key必须绑定稳定卷/文件身份及页偏移；不同open、不同mm和fork映射同一源页，不能把SHARED降为PRIVATE。
- 保留fd关闭后映射、VMA拆分/合并、mprotect、fork、exec ABORT/COMMIT、退出及OOM/I/O回滚的引用合同；
  原生SHARED不回退。只读源的写映射/写权限升级仍拒绝，尾页清零、整页EOF洞/SIGBUS和TLB回收保持正确。
- 实施前populate/fork/remove_pages等共享路径使用原生`ip`；本阶段按文件类型接入取页/持有/释放，
  不持spinlock进行可睡眠读取或回收，未将SHARED降为PRIVATE。
- A负责mm、官方只读源与调用链；R阶段不修改B的可写后端。B底层已有页源/写回，不等于A适配已接线；
  可写共享的一致性、脏页/写回、截断/执行互斥与卸载仍留待后续明确公共映射与文件后端合同。
- 验收：两架构1/4CPU的独立open/fork同帧私有见证、只读权限/EOF、fd关闭/局部unmap、
  OOM/I/O与exec续接/回收；四组合原第10条去探针/私有诊断；规定入口和六组逐身份/原断言零回退。
  原第10条要求真实Protection fault工作量，不能只以计时或主程序0退出收口；不据此声称lat_pagefault已完成。

参考F7LY当前只读快照的`mmap -> acquire_shared_file_object -> FileVmObject/source页 -> PTE引用/fork重映射`，
文件身份与双重引用可作设计对照；其全局clean页缓存明确只用于PRIVATE候选、绕过MAP_SHARED，不能混为同一机制。
10份参考文件SHA见`logs/run/lmbench-followup-20261122/final/f7ly-reference.json`；未构建或借用参考成绩，不迁入C++、HAL、PMM或预读优化。
当前契约见[ABI映射段](../spec/syscall-abi.md#内存边界)，决策背景在[既有ADR](../adr/0007-follow-f7ly-sequence.md#lm2-r只读文件共享页已采用)；
用户已要求按本节继续，范围与验收按上列合同执行。本阶段未授权提交、合并或推送。

实施设计：在`linux_mmap.c`内维护独立、最多128页的只读共享表，以只读卷的read/ctx/capacity/UUID、
inode号和页偏移为key；缓存项持file引用保护身份，每个准备中/已安装PTE持页引用，最后引用在TLB确认后释放。
使用一把可睡眠锁串行初次读页及引用操作，不持spinlock进行I/O；Cached统计用独立原子页计数，
避免统计调用者睡眠或与PT锁形成倒序。原生128页共享表、56字节VMA布局及B后端保持。
只读源的get/put由明确文件类型分派，fork复用已有页而不重新读盘；EOF洞不占缓存条目。
先原保护/映射专项与新增只读共享边界，再私有同帧/OOM/I/O/exec验证、四组合原10和最终入口/六组回归。
证据沿`logs/run/lmbench-lm2r-20261122/`保存，源码完成与规定验收分别记录；不提前标整套lmbench完成。

源码已接入`populate/fork/remove_pages/release_shared`及`linux_cached_pages`；新增公开回归位于
`linux_protecttest`的`roshare/roshare-oom`。最终候选源归档为`final2/source.tar`，SHA256：
`5aaa9093a8969057df28fb649b1c92ff1a4cd1d5721416b1692f6a5777808ddf`（392项）。
双架构1/4CPU的32项新增私有同帧、冷加载竞争、第二冷页受控失败及带RO映射exec切点检查已通过；
具体实际物理帧、锁waiter、原权限及MemFree/Cached恢复保留在`final2/private-evidence.tgz`。
初版私有工具的锚点、编译及注入提前返回错误单独保留，修正只在测试overlay，不改产品语义。

最终公开RV4的`linux_vm`首轮240秒外层观察超时，未见断言失败或panic；初始候选同项曾完成。
已核对两批内核text/rodata/data运行段逐字节一致；不据此猜定超时首因或将首轮改为PASS。
该项目压力回归复测观察窗增为600秒，断言及客体负载保持；官方参数、校准、原5秒预算不变。
复测公开16项、四组合原第10条普通/诊断8轮完成；既有exec/信号32项、futex生命周期56项及完整入口19项通过。
最终六组平台及原身份/原断言对照也已完成，结果与源版本绑定如下；本阶段源码和规定验收均收口。

原第10条逐worker核验：共享映射成功、首故障地址等于映射首地址、PC对应原ELF的字节store，
重复故障地址/PC保持，原worker及父程序正常退出，四组合去探针/诊断各有正且有限的Protection fault输出。
诊断只打印每task最初四次故障，后续只计数。原`prot()`最后经`benchmp_interval`在处理函数内退出，
因此最终SIGSEGV次数比139次数多1；初版后处理错误地要求相等，其失败收据保留，修正判读后复用同一轮原始日志，未重跑或改写原程序。

| 组合 | 实测保护故障次数 | rt_sigreturn次数 | 原store PC | 地址/PC变化 |
| --- | ---: | ---: | --- | ---: |
| RV musl | 16791 | 16790 | 0x1b384 | 0 |
| RV glibc | 17369 | 17368 | 0x19568 | 0 |
| LA musl | 25104 | 25103 | 0x12000c0b0 | 0 |
| LA glibc | 26719 | 26718 | 0x12000cab0 | 0 |

20份原输入逐项SHA及原store反汇编与命令已保存；次数受原自动校准影响，不用于架构/libc性能比较。
此结果仅闭合独立原第10条，不把原整脚本900秒旧取证中的该项倒填为通过，也不增加默认平台评分分母。

首次正式六组平台在RV musl iozone第6调用期间因Docker引擎退出而中断，
已导出的部分现场为`logs/run/submission-docker-6vps546l/interrupted-evidence.tgz`，
缺少完整架构清单、自然关机和末尾SHA收据，明确不计正式平台完成。恢复同一容器后仅重新运行平台链，
已完成的16/32专项、8轮原prot、32/56既有矩阵和入口19项不重跑；392项源码保持同一快照。

最终入口证据为`logs/run/firmware-validation-59l73jn3/`，六组平台为
`logs/run/submission-docker-thc8r3bb/`。两者与上述快照的392项源码内容/模式一致，
归档SHA均为`f049cb467b4d9620a8b5c92ce988e675d471d5ce530dde6c3a221e339cf79ae7`；
归档容器格式与专项的`source.tar`不同，逐文件内容/模式已校验，不能仅凭两种tar的总SHA推断源码漂移。
规定镜像ID为`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`，
所有新增运行仅QEMU9.2.1；专项256MiB/1或4CPU，正式平台1GiB/1CPU、官方x0只读、辅助x1 snapshot。
双架构无输入执行六组并自然关机；官方源盘和辅助backing盘前后SHA保持。
相对LM1-A的1252个原身份、1544个原评分断言零回退、零增益，原评分仍1452/1544；
libctest仍792/868，76个原FAIL保留；iozone四组合各7项输出完成/1项原向量模式不支持。
libcbench四组合各27条输出完整、清理通过；本轮未新增工作量插桩或smaps统计，不借旧诊断写成本轮新测量。
严格平台driver真实退出1，原因仅为上述既有失败/不支持，不标整套全通过；线上最新回执仍587分。

复现入口为`bash scripts/firmware-entry-test.sh`和`scripts/boot/docker-submission.sh`；
实际完整argv、镜像/工具版本、环境、资源、源码/产物与散列、私有补丁及原始日志统一在
`logs/run/lmbench-lm2r-20261122/final2/verification.json`及相邻证据中。
`platform-compare/`保留原身份/原评分逐项重放；首次项目观察超时、工具判读修正和环境中断记录均保留。
上述验收绑定原LM2-R候选；当前基线整合及重新验收见第13节。

后续先审阅LM2的辅助程序与可写路径资源方案，分别闭合原13/14的hello/cp和15—18的容量/布局问题；
A负责公共调用与运行器，B继续可写后端及既有交接范围，其当前并行进度未知。
原24的ENFILE按LM3核算task/fd/OFD与内存峰值，保持原2…96参数；本轮未扩容、补timer/stat、网络或第七组入口。

## 12. LM2资源合同核验与下一切片（实施前取证）

用户要求继续原路线，本批接第11节的资源方案核验。先确认辅助程序执行方式、单挂载下的
`/tmp`与`/var/tmp`布局和真实1MiB工作集，不将资源补全自动扩为可写SHARED或文件懒缺页。
依赖已验收LM2-R、原四组合输入及B已交付p3普通文件接口；B当前并行进度未知，不改其后端。

- 仅在私有源码快照增加资源探针，使用本轮产品源码重新构建双架构，保留原输入字节及argv；
  探针不作为原lmbench身份，不据其退出0增加官方通过数。
- 核验原无shebang的hello直接exec与经原BusyBox ash解释的差异；核验原multicall ELF需要argv[1]，
  不将其直接改名为hello后当作正确资源。核对原exec调用先于`cp hello /tmp`的顺序。
- 核验普通`/bin/cp`链接、缺失绝对目标的普通链接和`/tmp -> /var/tmp`单挂载候选；
  临时路径只在新guest snapshot内创建，发生冲突即保留报错，官方源盘只读。
- 在p3验证1MiB写入、同步、跨别名回读、文件大小/身份及清理和卸载；同时记录现有PRIVATE与
  SHARED拒绝边界，不为得到PASS而改变返回值。核验不等于原15—18全部完成。
- 如探索源码构建的独立hello，只用于确认来源、构建和资源需求；不替换原官方hello并计分。
  将所需新增运行资源与完整原身份的差别写为具体可审阅方案。
- 使用既有空闲服务容器、规定镜像、QEMU9.2.1、1CPU/1GiB与独立snapshot，记录源码、私有补丁、
  原输入、实际命令、产物、盘前后SHA及结果。产品代码不变时不重跑已验收六组。

本批交付为已实测资源合同及最小接线建议。生产运行器、独立hello资源及新的文件映射模型仍按
具体方案分别审阅，不提交、合并、推送或启动第七组默认入口。结果与建议续写于本节。

### 12.1 本批资源探针结果与PR依赖核对

本批产品源码392项的内容/模式与LM2-R一致，归档SHA仍为
`5aaa9093a8969057df28fb649b1c92ff1a4cd1d5721416b1692f6a5777808ddf`。
在规定镜像/QEMU9.2.1、1CPU/1GiB重建双架构，资源探针只进入私有快照，不修改产品内核。

| 合同 | RV musl | RV glibc | LA musl | LA glibc |
| --- | --- | --- | --- | --- |
| `/bin/cp`普通链接、原`cp hello /tmp`及51字节核对 | 完成 | 完成 | 完成 | 完成 |
| 原无shebang hello直接exec返回ENOEXEC | 已核验 | 已核验 | 已核验 | 已核验 |
| 缺失绝对目标用普通链接供应后，原ash执行`/tmp/hello` | Hello world、退出0 | 同左 | 原ash仍报告Exec format error、退出2 | Hello world、退出0 |
| 单挂载p3与`/tmp -> /var/tmp`、1MiB同步/同对象回读、PRIVATE及SHARED拒绝边界、卸载 | 完成 | 完成 | 探针在前项失败后停止，本项未运行 | 完成 |

因此当前候选不是四组合验收通过。LA musl不提供所需ENOEXEC回退，直接exec四组合均不可用；
补路径仍不能闭合原13/14。把原multicall ELF放到另一个普通链接名称下并只传argv[0]，
三个完成该步的组合均按原分派返回1，不能把它直接改名为hello作为修复。

私有编译探索保留原hello.c字节，通过`hello_main=main`及只包含write声明所需头的独立构建，
得到静态musl/GNU资源：RV 9624/475008字节，LA 17280/926136字节；均仅构建、未安装或执行，
不计原身份通过。原完整bench.h因无关RPC头依赖编译失败另存。glibc资源已大于原生单文件上限，
如采用此路线还需明确p3安装或动态资源方案、同libc依赖、来源许可与原资源身份差别后审阅。

首次私有画像配置不匹配导致启动失败，第二版在p3创建探针辅助链接遇到现有EOPNOTSUPP；
修正仅在私有配置/路径，原失败保留。最终资源探针3组合完成，LA musl为真实候选阻塞；
四轮官方/辅助backing盘前后SHA保持。证据位于`logs/run/lmbench-resources-20261122/`，
原始命令、源码、私有探针、构建、候选失败和最终输出均归档。未重跑六组、未增加成绩。

只读参考F7LY时发现它对lmbench包装内容和`/code/...`路径使用内核专门重写；
该方案与本项目禁止按测例改变内核执行行为的边界不符，不迁入。普通资源路径与源码资源仍分别讨论。

用户随后要求先判断远程两个PR。已核对[#11](https://github.com/sevailen/Whu-os/pull/11)
为P4/iozone基线到xv6-test，389项源码内容与原六组实测归档一致；
[#13](https://github.com/sevailen/Whu-os/pull/13)以#11分支为基点，新增可写ext4符号链接和回环socket。
#13不是可写SHARED/文件懒缺页实现，不能消除以上原hello执行格式问题或LM3容量缺口。
LM1-A/LM2-R当时未随#11交付；文件部分后来经#16/#17分项进入主线。
网络作者回归与本项目独立实测分开，不能据其改写其他候选成绩。

下一步建议先整合#11统一基线；#13按文件与网络两部分核验，网络不作为本次资源规划的硬依赖。
若#11使用squash，#13需基于合并后xv6-test整理其独有四个提交再转目标，避免重复包含P4历史。
本轮只读取与分析PR，未发送评论、合并、改远程分支或推送；新的产品资源接线待具体方案与整合决定。

<a id="lm2-workspace-check"></a>
### 12.2 单 p3 工作区独立验收（2026-11-25，已完成）

在当前开发快照上拆出工作区验证，解除第 12.1 节因 `hello` 导致的 LA musl 覆盖缺口。
依赖现有辅助盘 p3、可写 ext4 挂载和普通符号链接。私有诊断按官方盘架构和 libc 目录冷启动四次，
先检查官方盘对应目录的原文件可打开，再验证文件系统路径。探针直接调用 Linux ABI。

- 在 `/var/tmp` 单挂载 p3，以 `/tmp` 作为符号链接。写满 1 MiB 并同步，从别名逐字节回读，
  比较设备、inode 和文件大小。验证 512 KiB PRIVATE 映射内容及可写 ext4 的 SHARED 拒绝边界。
- 覆盖已占用的 `/tmp`、其他 p3 挂载和已有工作文件。核对退出后保留借用的目录和原内容，
  并在关闭所持文件后卸载自有挂载、删除自有文件和链接。
- 复用规定镜像及 QEMU 9.2.1，1 CPU、1 GiB，官方盘只读，辅助盘每次独立 snapshot。
  归档源码、私有探针和构建配置、命令、退出与盘散列。资源证据单列，完整原脚本和产品接线继续按原范围审阅。

实际快照以 `xv6-test` 的 `5bd0604` 为基点，包含现有未提交源码。405 项输入归档 SHA-256 为
`8da4916322bf2b19dbc3d49ec44810d7cb5912e00b643b33663daae42c1e1de9`。私有 Makefile
仅安装探针并采用提交模式内核的磁盘角色，保留交互 init。镜像为 `zhouzhouyi/os-contest:20260510`，
ID 为 `sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`。
同一批内双架构并行，每个架构依序冷启动 musl、glibc 两次，运行 `linux_run /lm2_workspace <libc>`。
双架构构建、四次探针、证据导出均退出 0。两张官方源盘和两套辅助盘的 SHA-256 前后一致。

| 核验 | RV musl | RV glibc | LA musl | LA glibc |
| --- | --- | --- | --- | --- |
| 1 MiB 写入及 fsync、别名同 inode、逐字节回读 | 通过 | 通过 | 通过 | 通过 |
| 512 KiB PRIVATE 内容、只读和读写 SHARED 拒绝、持 fd 时拒绝卸载 | 通过 | 通过 | 通过 | 通过 |
| 已占用路径和 p3 挂载、同名文件、借用目录和被覆盖文件、自有资源清理 | 通过 | 通过 | 通过 | 通过 |

证据目录为 `logs/run/lm2-workspace-oANfowmO/`，包含 `command.txt`、`frozen/source.json`、
`evidence/verification.json`、`evidence/schedule.json` 和各次串口。探针使用裸 Linux ABI，libc 标签指所选原盘目录。
本次交付为文档差异和独立探针证据，现有未提交源码保留。提交、合并、推送均未执行。

<a id="lm2-original-file-workloads"></a>

### 12.3 下一批原文件负载取证

1. 在私有冷启动中使用上述单 p3 布局，按冻结清单运行第 15 条。保留同 libc 工作目录和原 argv，
   包括单个带空格的 `label=File /var/tmp/XXX write bandwidth:` 参数、`of=/var/tmp/XXX`、
   `move=1m`、`fsync=1` 和 `print=3`。先用空工作区核验原 `lmdd` 的写入完成量、原 fsync
   返回、文件 1 MiB 长度、回读和真实退出。历史短写可伴随带宽行和退出 0，判定必须覆盖工作量。
2. 同一私有客体保留第 15 条实际生成的文件，按冻结清单依序检查第 16 条 `lat_pagefault`、
   第 17 条 `lat_mmap`。记下各自第一次映射的参数、真实返回与 worker 退出。第 18 条 `lat_fs`
   单独核对创建和删除工作量，以及实际失败时的 inode 和块空间。私有诊断独立记账。
3. `hello` 沿第 12.1 节单列。原第 13 条直接 exec，原脚本随后才复制 51 字节包装脚本。
   启动前放入的辅助 ELF 还要面对后续复制写入同一路径。源码编译的独立 ELF 可另验证资源效果，
   其接线与身份须先形成方案。可写 SHARED、按需缺页和 LM3 容量依各自原消费者取证后审阅。


<a id="lm-mainline-integration"></a>
## 13. LM1-A/LM2-R与当前主线整合（2026-11-23，源码及规定验收完成，已分段交付）

本阶段按当前接续要求，整合已独立验收的fd集合等待和官方只读ext4共享页到`ea5e8be`基线。
依赖LM1-A归档`ff764d7d…eac2d7`、LM2-R归档`5aaa9093…808ddf`，保留主线#16/#17、固定资源入口及B抽查记录。
范围为既有公共等待/只读共享实现、调用者、原回归和工具、契约同步；不引入新的hello资源、
可写文件SHARED、文件按需缺页、任务容量、timer/stat、网络、LTP或第七组入口。

验收依次为：host工具与文档检查，规定Docker/QEMU9.2.1的双架构构建和相关1/4CPU专项、
select/exec及既有exec/futex生命周期，四组合原首条和原prot的真实工作量，完整入口与六组原身份/原断言对照。
每轮绑定实际源码/模式、镜像ID、原输入、CPU/RAM及日志，原FAIL/unsupported保持。
旧候选成绩仅作基线，整合候选重新取证；源码完成与验收完成分开，未完成不得标全阶段完成。
本阶段整合和规定验证已完成；2026-11-24已批准分段交付。

整合保留主线可写ext4符号链接、构建兼容和固定资源入口；产品C变更仅为
`kernel/linux_poll.c`、`kernel/linux_mmap.c`及对应的`linux_sigwaittest`、`linux_protecttest`。
host工具9项检查通过；本轮393项实际输入与最终入口/平台已逐文件核对内容及模式一致，专项归档SHA256为
`447bc286bf7ebf6221bc89d99cb6998f4a13eb4b19a9373f19725a8b55d5516b`。
完整源码/模式清单与本轮证据入口为`logs/run/lm-integration-20261123/frozen/source.json`及同级目录。

### 13.1 整合专项结果

规定镜像ID仍为`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`，
仅用QEMU9.2.1并复用服务容器，测试串行、独立构建与snapshot、官方盘只读。
公共/私有机制专项为双架构各1/4CPU、256MiB；原lmbench为四组合各1CPU、1GiB。

| 检查 | 本轮实际结果 |
| --- | --- |
| host诊断工具 | `python3 scripts/test-lmbench.py`，9/9 |
| 公共机制 | sigwait/select、futex、thread signal、roshare、真实OOM、原mapping和VM，共28/28 |
| 只读共享私有见证 | 同帧、冷读竞争、受控分配/读取失败及exec切点与回收，32/32 |
| 等待与exec生命周期 | select/exec 12/12、原exec/信号32/32、原futex/exec 56/56 |
| 原首条 | 四组合均有正且有限的Simple syscall输出，真实等待并退出0；仅证明首条 |
| 原第10条 | 四组合各去探针/诊断，共8/8完成原Protection fault工作量核验；整套仍未验收 |
| 正式入口 | `logs/run/firmware-validation-pn_nvpre/`，19/19通过 |
| 六组平台 | `logs/run/submission-docker-89qpkzq6/`，双架构六组完整执行及自然关机；原失败/不支持保留，严格driver退出1 |

原第10条诊断worker的故障/139次数为RV musl 36182/36181、RV glibc 33839/33838、
LA musl 5343/5342、LA glibc 55494/55493；最后一次从原handler退出，故两者差1。
实际地址等于映射首址，PC分别为`1b384`、`19568`、`12000c0b0`、`12000cab0`，
对应原ELF字节store；地址/PC未变化。次数受自动校准影响，不作性能比较。

专项原始日志、命令、输入和补丁在`targeted-evidence-recovered/`，
审计收据为`protection-recovery-command.json`，其路径均相对上述证据根。
首次控制器重复等待已消费退出标记的失败保存在`attempt1/`；后续客体均完成，但审计脚本沿用旧输入目录名，
原driver退出1及原日志亦保留。只修正审计路径并重放同一轮原日志，断言与产品输入不变，未重跑负载。
导出工具同时改用仅匹配顶层构建目录的排除项，避免漏掉reference/diagnostic运行目录；完整12轮原日志已导出。

### 13.2 正式链与原身份回归

正式命令为`bash scripts/firmware-entry-test.sh`与
`bash scripts/boot/docker-submission.sh <RV官方盘> <LA官方盘>`；实际argv、复用环境、镜像ID、
构建、输入/产物及盘前后SHA见证据根的`formal-results.json`、两批`reuse.json`与相邻日志。
两架构平台均1CPU/1GiB，官方盘x0只读、辅助盘x1 snapshot，无输入串行执行六组并自然关机。
官方源盘及辅助backing盘前后SHA保持；入口退出0，平台严格CLI因原功能失败/不支持退出1，导出均为0。

入口与平台源码归档SHA均为
`4f796a2bf00b9f0a681fffa33560a0b635c3fa94fe8a5d6894a80d77ef3092d6`。
它们的tar格式与专项归档不同，但393项内容/模式逐一相同，当前源码也无漂移；
`source-bindings.json`保存核对结果，不能仅凭整包SHA不同判定产品变化。

相对最新已验收PR17固定平台，前四组1252个原身份、1544个原评分断言均零回退、零增益，
原评分仍1452/1544。libctest四组合为215/181/215/181，合792/868、76个原FAIL，
无未运行或初始化阻塞；原5秒预算保持。libcbench四组合各27条原输出完整、清理通过；
iozone四组合各7项输出完成、1项原向量模式不支持，全部8次调用及清理均核对。
后两组不加入前四组评分分母；本轮未新增每worker字节量或smaps诊断，限制沿原合同保留。
`platform-compare/`保存原身份、原评分及后两组逐清单检查，`final-checks.json`两项均退出0。
最新正式成绩与源码绑定已同步[唯一测试表](../spec/official-test-status.md)，线上最新回执仍587分。

### 13.3 交付与下一步

本阶段源码和规定整合验收已完成，393项输入内容/模式与已验收快照一致；实现提交43770d4、6a5162b，取证工具5c768bb。推送状态以实际远程引用为准。
393项源清单、需保留的未提交文件、操作授权与续接信息统一在证据根的`verification.json`；
发布范围包含必要技术文档与代码，历史候选成绩仍按各自快照理解。

后续从第12节的hello资源与单p3布局方案审阅接续，再分别闭合可写SHARED/文件缺页及LM3容量。
这些内容不属于本阶段交付；完整lmbench及第七组提交入口仍未验收，网络/LTP继续独立排期。

后续优先级调整建议见[IPv4回环网络接线方案](loopback-network-public-integration.md)：建议先以socket/iperf闭合新增功能，
本LM资源/映射/容量路线仍独立保留。该方案NET0—NET2已获批准，不改变本阶段范围或将网络变为LM前置。
