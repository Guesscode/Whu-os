# 阶段 8 规划：基础 libctest 原 runner 与动态入口

状态：**本阶段已确定范围完成：137、A+B及278机制/专项、原static20/20、musl dynamic10/10与约定保基线验收通过；glibc dynamic两次映射失败、八次未运行，后续mmap仅规划。不是全套libctest通过声明。**
日期：2026-11-15。前轮完成讲义与草案；本轮用户要求“继续往下执行阶段8，同时对比当前实现和F7LY”。

## 1. 真实起点与本阶段目标

HEAD 为 `9af2721880925808747c6321dd783d018d152d3f`。实现依赖阶段 6、7 全部候选文件；
不能只从 HEAD 新建目录，就认为依赖齐全。

阶段 7 最终 227 项构建输入位于 `<测试记录目录>`，
归档 SHA 为 `45a9c449cb1d0adc1ed95f8c6531f8b35e9788664742426e4062e7134c39965c`。
本轮已对照这些输入，讲义和规划修改不改变该源码快照的测试结论。当前 basic、BusyBox、Lua
及两版 QEMU 平台通过，详细计数、评分差异及限制统一查[状态表](../spec/official-test-status.md)。
服务器与本地测试集相同；服务器执行回执尚未录入。

依赖：[阶段 7 交接](stage-7-lua-and-libctest-discovery.md)、[ABI](../spec/syscall-abi.md)、
[ELF](../spec/linux-dynamic-elf.md)、[负载](../spec/workload-probes.md)、
[ADR0014](../adr/0014-basic-and-busybox-roadmap.md)、[ADR0015](../adr/0015-exec-errors-and-shell-fallback.md)。
教学阅读顺序为[16](../lecture/16-linux-compatibility-roadmap.md)→
[17](../lecture/17-sparse-elf-and-page-protection.md)→[18](../lecture/18-basic-and-busybox.md)→
[19](../lecture/19-lua-exec-and-test-evidence.md)。

首个实施目标是补齐原 runner 的通用普通信号同步等待，并争取 `argv、env、string、clock_gettime、fdopen`
五项 static 在四组合的 20 次原调用逐项通过。dynamic 的同 20 次候选先作精确分类诊断；
动态修复增量在取证后明确范围，不把 dynamic 全通过作为首批固定交付，也不预批全部217项。
源码完成、调查完成和测例通过分别登记；
若仍有阻塞，阶段不能被写成“全部通过”，应交付具体依赖与未完成项。

不包含共享 mm 线程/futex、实时信号队列、进程组、网络、完整 rlimit、全量 LTP、通用动态链接器
重写或改变正式 QEMU 画像。LA 固定 QEMU 的完整 NX 已知限制保留，不将其混作 libctest 失败。

## 2. 已有证据与尚未定位的问题

7E 调查证据为 `<测试记录目录>`，来自它自己的
较早 227 输入快照，不能冒充阶段 7 最终源码。其五项 × 四组合 × 两模式共 40 次候选中：

- 八次原 runner 的 argv 均出现 syscall137 未实现、sigtimedwait 失败、`FAIL argv [signal Killed]`；
  无 Pass!、runner exit1。其余 32 次候选明确未运行。
- 四组单独 static entry 的 argv exit0，仅作诊断；不能替代原 runner。
- 四组单独 dynamic entry exit127，尚未分清 exec 负 errno 与 loader 自身退出。

原调用链来自固定 testsuits 提交 `8b58dd16d26d30f7c74d48d5832d870d3051b703`：

`text
父：屏蔽 SIGCHLD，安装 handler，fork
子：t_setrlim(RLIMIT_STACK, 100*1024) → execv(entry-static/dynamic.exe, case)
父：sigtimedwait({SIGCHLD}, NULL, {5,0}) → 必要时 kill → waitpid
    → 检查真实状态 → Pass! 或 FAIL → END → return 1
`

因此不能以“runner 退出 0”为验收目标。参考文本位于上述证据目录的
`reference-source/libc-test/src/common/runtest.c`、`reference-source/libc-test/src/common/setrlim.c`、
`reference-source/libc-test/entry.c`，
版本和逐文件 SHA 见 `reference-source/provenance.json`。

### 本轮重读旧日志新增的认识

`results/riscv-qemu/glibc/static-runner/argv.log` 与 `dynamic-runner/argv.log` 第12—13行实际有
第二次 `261(pid=0,resource=3,new=NULL,old=ptr)`，紧接 `getrlimit 3: Function not implemented`。
这证明这两次子进程已进入 t_setrlim/getrlimit；先前“仅静态依赖”的概括已在阶段 7 计划纠正。
但 start 忽略 helper 的返回值，仍有后续 execv 路径，所以不能由此证明测试主体已执行，
也不能把 261 认定为唯一阻塞。其他组合仍按各自观察记录，不由 RV glibc 外推。

此处引用的是旧日志的新解读，没有重新运行。原始日志及旧 verification.json 保留不改。

## 3. 实施顺序和完成门槛

| 增量 | 工作范围 | 完成门槛 |
| --- | --- | --- |
| 8A：输入、基线和判定 | 核对当前盘内五项身份/顺序、原 runner/entry、ELF、cwd/argv/env；按阶段 7 最终核心重新建立窄基线 | 四组合、两模式的版本和首阻塞可追溯；未运行项明确；解析器拒绝伪通过 |
| 8B：普通信号同步等待 | 通用 syscall137、真实 pending 消费、超时/中断/错误与原子等待登记；双架构专项 | 第4节契约及正反例通过，旧133/handler/pipe/wait不回退；不按 SIGCHLD 或测试名特判 |
| 8C：原 runner 最小闭环 | 先恢复四组合static原argv；检查setup错误、信号等待、超时杀死和wait回收；核实261影响 | 原static入口可可靠判定；仍有初始化错误时保留并定位，不过滤成成功 |
| 8D：dynamic 精确定位 | 保持原参数，区分raw exec errno、解释器/库资源、用户态loader失败，形成必要修复增量 | 四组合有精确失败层或真实通过证据；修复须取证后明确范围，不猜测替换运行库 |
| 8E：五项小集合 | static20以真实通过为目标；dynamic20候选按诊断条件运行/分类，保留全部状态字段 | 逐项列真实结果；共同阻塞后的项记not-run；失败不冒充通过或全部217覆盖 |
| 8F：保基线与交接 | 相关 ABI/信号/exec/文件回归、basic/BusyBox/Lua与平台验收；维护状态表 | 同一最终快照的证据齐全；源码/各项验收状态分别收口 |

8D 的只读定位可与 8B 独立进行；公共 exec、信号、syscall/头文件改动由整合负责人统一应用。
发现线程、完整资源限制或不同 loader 模型等新目标时，先给可审阅的具体补充方案，再决定范围。
不能以这张路线表自动授权实现所有新依赖。

## 4. 8B syscall137 契约

本节由原草案在本轮实现；137已接入，定点与原runner结果分阶段记于第10节，不能据接口存在推定整套通过。
`user/linux_sigwaittest.c` 实际覆盖的是 **133 rt_sigsuspend**，不能按文件名当成137的测试。

| 事项 | 当前行为 |
| --- | --- |
| 原始 ABI | `rt_sigtimedwait(set, info, timeout, sigsetsize)`；raw set为8字节；timespec为两有符号64位字段 |
| 成功 | 返回实际取得的普通信号编号，只消费该信号的pending/info；不运行其handler，不回收子进程 |
| 选择 | 从 `pending & wanted` 取目标，不能与 `~blocked` 相与；多目标按所引Linux next_signal的普通同步故障信号优先集合，再按位序选择，专项固定具体规则 |
| mask | KILL/STOP从wanted移除；返回后保持原mask。不要求调用者一定预block，更不为未block自造EINVAL |
| 支持范围 | 普通信号1—31；wanted中的32—64位请求明确EOPNOTSUPP，不用单bit冒充实时队列；四份原runner均等待普通SIGCHLD，高位拒绝另有专项 |
| 超时 | NULL无限等待；{0,0}轮询，无目标pending返回EAGAIN；有限值按单调硬件时钟经过时间，不提前到期 |
| 输入错误 | size不为8为EINVAL；set/time坏指针为EFAULT且在消费前；负秒、负纳秒或纳秒≥10⁹为EINVAL |
| 输出错误 | info可NULL；非空则输出现128字节siginfo。参考Linux先消费再copyout，所以输出EFAULT时信号已消费 |
| 中断 | 非目标、可交付信号导致EINTR，不因SA_RESTART重启；不复用可重启I/O的512、sigsuspend的514或其延迟mask恢复路径 |

高位等待集合的拒绝是本项目当前子集边界，区别于完整 Linux；不把其写成通用 POSIX 要求。
输入检查优先级、KILL/STOP-only 或空集合、已有pending与超时同时满足时的顺序，均需在专项
中固定并与所引 Linux 路径核对，不依赖测例名称或恒定成功返回。
默认终止、STOP等动作仍按既有真实处置处理，不能用一次表面的EINTR代替这些动作。

### 已有机制与必须补的竞争处理

[linux_signal.c](../../kernel/linux_signal.c)已有 ordinary pending、发送者/子状态信息、
合并与 `proc.lock` 保护；入队会清等待 chan 并唤醒目标，即使该信号被屏蔽。
当前 `pending_locked` 只报告未屏蔽的可投递信号，不能直接用来决定同步等待是否成功。

新的“选择/消费 wanted pending、检查其他中断、登记 chan”必须在同一 `proc.lock` 保护下完成：
否则第一次检查后 SIGCHLD 入队，旧 helper 又因它被block而看不到，就可能覆盖刚清掉的chan并睡下。
沿用 [proc.c](../../kernel/proc.c) 的 `sleep` 最后检查chan机制，不忙轮询、不新增第二套等待队列。

有限超时维持已有 `tickslock → proc.lock` 锁序；用 `r_time/clock_frequency` 分秒比较，
避免把任意用户秒数乘成纳秒导致溢出。当前 tick 为100ms，可有调度粒度的晚醒，不能提前返回。
信号本身立即唤醒；无关tick、被屏蔽的非目标信号和伪唤醒都不能重置最初截止时间。

不要为捕获默认忽略信号而偷偷改变处置：未预block且仍DFL/IGN的SIGCHLD，在Linux也可能被丢弃。
原runner既block又安装handler；通用专项还须覆盖未block但有handler的目标。WHU入队直接唤醒，
可保持原blocked而不复制Linux为唤醒所需的临时解除/real_blocked机制；不新增“block-wanted保留一切”的规则。

siginfo复用当前 `save_info` 的wire编码并先清零保留字节；分别验证RV/LA的128字节大小和字段
偏移、signo/code、真实sender、UID0和SIGCHLD的真实status。消费SIGCHLD后，waitpid仍须能回收
同一个真实子进程；信号与wait事件是两种生命周期。

参考：[Linux v6.12 signal.c](https://github.com/torvalds/linux/blob/v6.12/kernel/signal.c#L3629)、
[sigwaitinfo(2)](https://man7.org/linux/man-pages/man2/sigwaitinfo.2.html)。参考只用于核对契约，
不搬入另一内核的任务、调度或实时队列模型。

### 必要专项

保留已有133全部断言，独立137探针为选装的`linux_timedwaittest`，安装和命令见
[负载契约](../spec/workload-probes.md#阶段8普通信号等待与原libctest小集合)。
覆盖已有pending、调用中异步到达、普通信号合并、多目标选择、blocked/caught/ignored
非目标打断与SA_RESTART、零/有限/无限超时、输入EFAULT/输出EFAULT消费差异、坏size/nsec，
登记前后竞争、多核反复运行、SIGCHLD消费后wait回收，以及失败后mask/进程资源仍正确。
用握手和真实进程状态证明等待，不以sleep固定时长猜测“已进入睡眠”。

## 5. 8C 的资源限制门槛

137完成后重新运行原argv，保留 `t_setrlim` 的原始错误输出，确认对runner/测试启动的实际影响。
如果确需 prlimit64/RLIMIT_STACK，先形成独立可审阅增量，至少包括：

- 16字节cur/max ABI、`cur<=max`、允许的资源/目标PID及权限；未支持资源明确失败。
- fork继承、exec保留、进程释放生命周期，以及真实栈约束的执行位置。
- 当前 `LINUX_USERSTACK=16` 为64KiB固定初始栈，helper请求100KiB；不能把一个大常数当查询值，
  也不能只保存限制而完全不执行它。支持范围须与实际栈分配/可增长模型匹配，扩大模型需另列目标。
- new/old坏指针与别名。参考Linux先读new、执行更改，最后输出old；old输出EFAULT时新限制可能
  已生效，不能错误承诺“任何EFAULT都回滚”。见[Linux v6.12 sys.c](https://github.com/torvalds/linux/blob/v6.12/kernel/sys.c#L1600)。

这不是预先批准完整rlimit。若setup仍不可靠，应标基础设施受阻而继续独立定位dynamic，
不能修改原runner忽略错误或过滤诊断以制造通过。

## 6. 8D 的动态入口定位顺序

`basic_prep.S`自己的chdir/exec失败均折为127，旧直接entry结果不足以知道是哪一层失败。
拟用独立诊断入口保持原cwd/argv/env，记录exec是否返回、返回的负errno与完整stderr；
成功exec后的loader退出127必须与exec本身失败分开。诊断不能替代最终原runtest验收。

先读当前盘中ELF头/flags/LOAD/PT_INTERP/DT_NEEDED、真实loader和库文件，再决定改动：

| 已有线索 | 下一步核对 |
| --- | --- |
| RV musl请求`/lib/ld-musl-riscv64-sf.so.1`，LA请求`/lib64/ld-musl-loongarch-lp64d.so.1`，精确根路径及对应musl/lib名称均缺 | 核实盘中libc.so是否确为可执行loader、机器/浮点ABI/入口与依赖兼容；不能仅因文件存在就作alias |
| RV musl dynamic ELF flags=0，glibc使用double-float ABI | 逐文件核验调用约定，不把同ISA等同于相同运行库ABI |
| glibc的`/glibc/lib`解释器存在，当前exec已有受限镜像适配 | 核实本次是否选中alias、实际execerrno/段校验/库加载路径，不归因成“根目录缺loader”后停止 |

已有输入核对见 `<测试记录目录>`。
只有ABI已核验、且确为同一真实运行库的路径绑定，才形成普通用户态链接或现有明确布局适配的
修复建议，写清生命周期及缺失/冲突验证；取证后明确纳入范围再实施。不改官方源盘，
不重新编译原测试，不静默换成另一libc。
若需要static PIE、重叠LOAD、ext4 mmap、TLS/线程等尚未批准机制，单列依赖，不按日志ENOSYS批量实现。

## 7. 五项清单与判定口径

| 测例 | 本阶段要观察的真实行为 |
| --- | --- |
| argv | 原entry分派后测例argc=1、argv[0]非空、argv[1]=NULL且路径字符串有效；保留原runner等待/退出闭环 |
| env | 原测试检查environ、clearenv/putenv/getenv/unsetenv/setenv及非法空名；保留原始输入，不额外注入测例专用变量 |
| string | 用户态字符串例程与必要内存边界，不误造“字符串syscall” |
| clock_gettime | 原断言仅检查CLOCK_REALTIME调用成功且errno=0；更强的时序另属既有clock专项，不倒填成原覆盖 |
| fdopen | 在/tmp用mkstemp取得fd>2，写含NUL的6字节hello，fdopen后偏移6→seek0→fgets读回，再关闭/删除 |

按架构/libc/static-dynamic/序号/名称绑定输入SHA，保留完整原runner正文、正确且唯一的START/END、
Pass!/FAIL、初始化诊断、runner实际退出、子进程信号及host超时。固定原runner的exit1可以是正常
协议结果，但缺Pass!、有FAIL/致命setup错误、丢项/重复/错误组别/超时均不能通过。
setup错误的严重性用源码和新执行证据说明，不能仅因最终Pass!就删去。

独立小集合运行器为`scripts/boot/libctest.py`及`docker-libctest.sh`，解析器反例为
`scripts/test-libctest.py`；具体协议和限制见[负载契约](../spec/workload-probes.md#阶段8普通信号等待与原libctest小集合)。
默认只运行五项，完整107/110不作为默认值。共同runner阻塞后停止相应组，其余项标not-run；
原entry直跑保留为诊断列，不能替代原runner列。最新结果只更新[状态表](../spec/official-test-status.md)，
不在讲义或另一张总表重复维护成绩。

## 8. 开发文件、验证与资源

预计信号核心为 `kernel/linux_signal.c/.h`，分派为 `kernel/syscall.c/.h`，按实际调用链
补必要声明；`proc.c`/时钟路径仅在确需修复等待登记时修改，不为统一风格重写调度器。
新探针及安装涉及user、Makefile；运行器与host反例涉及scripts。exec/资源限制只在8C/8D证据
确立后修正，不能为了绕过未交付接口另造同名实现。

实施时维护现有ABI/ELF/负载spec与阶段plan；新的机制决策若不能归入既有ADR，再建立明确ADR，
不预占未知并发任务的编号。本次不改归属未知的总计划索引 `docs/plans/README.md`。

构建/运行继续使用 `zhouzhouyi/os-contest:20260510`，已测ID为
`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`；实施时复核实际环境。
日常RV128MiB/LA256MiB，信号竞争4CPU；平台1CPU/1GiB及固定QEMU10.0.2/9.2.1。
官方两份源盘保持只读并核对前后hash，测试源码/日志/可写盘使用私有快照。

新增探针显式选装，不挤占默认盘writebig；FSSIZE仍2000。最终至少覆盖：

1. 双架构新137专项及旧signal/sigsuspend、ppoll/pipe/wait、clock、fd/entry/exec失败回滚。
2. 相关多核与资源回收、默认盘usertests -q含writebig；选装盘与默认盘分开。
3. 双架构双libc原五项static20次；dynamic20候选的诊断与条件运行记录，真实失败/未运行分别登记。
4. basic独立/同次启动、完整BusyBox/Lua；最终候选完整入口及两版平台验收。
5. 本阶段默认保持提交入口basic→BusyBox→Lua。小集合libctest仅独立验收；扩大平台接入需先
   明确清单、watchdog、Pass!/FAIL协议及评分器，不能自动把完整libctest加入contest。

每轮记录含源码差异的源码manifest、镜像ID、架构/libc、CPU/RAM、命令、原始日志和实际退出。
没有新改动/失败/疑点时不重复已完成检查；最初规划轮仅检查文档，实施轮按实际修改运行上述验收。

## 9. 规划轮交接与操作边界（历史）

本轮新增第16—19讲及本草案，更新lecture目录/旧讲版本提示；修正页保护spec的SIGTRAMP与
阶段6信号交付现状，以及阶段7计划对资源限制helper的旧概括。既有内核、测试程序、运行器
和所有源码依赖均保留，未开始8A—8F实施，也没有新的官方通过数。

验证为本地Markdown路径/围栏/表格/术语和源码映射、Mermaid语法解析及图示/数字例人工核对，

结果记录在 `<测试记录目录>` 与同目录
`mermaid-check.json`；这不是Docker/QEMU实测证据。源码事实、读者路线及拟议信号契约已完成只读复核。

本计划不安排自动提交；未来如明确授权，仍遵守单一目的及原则不超过3文件，跨文件不可分割时
规划轮当时未开始实施；后续后续已启动阶段8，实际进展与新增范围决定见第10节。

## 10. 阶段8实施续接

源码记录 `<测试记录目录>` 含before.patch、before-status、before-source清单。
Docker daemon29.7.2正常，固定镜像ID与上节一致；已有whu-qemu-9-2-1-build不停止、不改动。

当前137候选已接入ordinary pending消费、128字节siginfo、原子登记、相对单调等待及错误顺序；
零超时无wanted优先EAGAIN、输入EFAULT在消费前、info输出EFAULT在消费后。源码和验收分开，
首轮双架构编译/新旧信号定点已通过，最终回归另行收口。Linux v6.12原文及hash保存在本轮证据目录，
按实际do_sigtimedwait/next_signal定位核对，不依赖早期引用的行号。

### 10.1 首轮137通过与已实测的后续门槛

231输入候选`<测试记录目录>`，SHA
`2f18b8f88231b1c1f8da3fcbea26299578aad93f819d5ffacf5174aff7820ad7`。
双架构4CPU137/旧133/signal均真实PASS及launcher exit0；500ms有限等待约597ms，
证据`<测试记录目录>`。旧133断言未改。

同一候选的原runner证据`<测试记录目录>`：
四组static argv均Pass!/runner1，137阻塞消失；但四组均有真实getrlimit初始化错误，
完整通过仍为0，后续static16未运行。dynamic两musl明确exec ENOENT；两glibc已进入loader，
找不到libm.so.6而exit127；其余dynamic16未运行。源盘前后hash不变。

### 10.2 最小补充方案（A+B历史方案，已实施）

按第5节的资源限制门槛，提出以下具体增量；它们不等于完整rlimit或完整dynamic20交付。
阶段决定为“纳入A+B，继续实施（建议）”；此前等待授权的记录保留为137轮历史，
后续实施范围和进展以第10.5节为准。

A. **只读、当前进程的真实RLIMIT_STACK查询**：为261支持pid=0/本PID、resource=3、
new=NULL的查询，输出两个64位值cur/max。两者反映现有固定Linux exec栈策略的64KiB上限
（LINUX_USERSTACK×PGSIZE），现有ELF栈分配、guard及Linux不自动补栈洞真正限制这一边界；
不是返回任意大数。fixed cap无可变状态，fork与exec保持同一策略。新限制设置、其他PID与
其他有效资源仍明确EOPNOTSUPP；无效资源/EFAULT按声明子集验证，不谎称可变资源限制。
原t_setrlim请求100KiB大于真实hard cap时会自行返回-1；start忽略这一结果。这一事实保留，
不修改runner、不宣称已设置100KiB。专项验证真实查询值、guard/不增长、fork/exec、一切
拒绝分支不变更状态，原argv无getrlimit错误后再复验static五项。

B. **经ABI核验的用户态运行库绑定，先诊断再决定后续功能**：RV
/lib/ld-musl-riscv64-sf.so.1、LA /lib64/ld-musl-loongarch-lp64d.so.1普通链接指向各自
/musl/lib/libc.so；两者已核对machine/flags及ELF entry=_dlstart，不能据文件名猜测。
glibc显式提供LD_LIBRARY_PATH=/glibc/lib，记录与旧空env基线的差别；新独立launcher保留
原runtest参数/cwd并传真实env，不能继续经会清空env的basic_prep。所有目录/链接仅回收
自己创建且身份/类型/目标未变的对象，回收前等待后代。官方源盘与脚本不改。

绑定诊断证据`<测试记录目录>`及同目录
`dynamic-analysis-and-proposal.json`。12份原脚本均未自行设置LD_LIBRARY_PATH；不把新增环境
写成官方原设置。此方案未预批ext4 mmap、MAP_FIXED、PROT_NONE或更多loader机制；若下一
真实阻塞涉及它们，另行形成范围建议，不能由F7LY覆盖广度自动扩大WHU实现。

### 10.3 137轮冻结候选与判定修复（历史）

当前231输入冻结为`<测试记录目录>`，SHA
`f1141768e647b88223f75c1850d25b88c59d02d5a7cd5b8a54b2517ff844135f`。
相对阶段7最终归档，仅修改Makefile、signal实现/头、syscall分派/号五文件；新增独立137探针、
libctest Python/ Docker运行器及host反例四文件。原133源码与断言保留，无261或新动态绑定。

首版host解析存在两处误通过风险：内核诊断可打断source错误的文件名/行号，EOF裸CR又可能
被当作完整CRLF剥除。现保留物理行并拒绝诊断碎片及不完整控制字符；最终parser SHA
`5514fbe912268425ba0c14ae66b24875185729502ab11fba4f9284081bfea542`。
36项项目单测、143项独立检查通过，16份新旧真实日志分类一致；旧归档、旧原始日志/报告
均保留不改，单独重解析证据见`<测试记录目录>`。

完整入口及默认原生回归证据`<测试记录目录>`：
19组全通过，含RV8CPU/LA12CPU默认盘usertests/writebig；另双架构4CPU entry/fd/sparse及RV
protect通过，LA完整NX不跑、不记通过。该轮仍使用首版231归档，但与当前候选180项核心/
构建输入及11个实际调用脚本完全相同；只有两个未调用的host libctest parser文件不同，
不能写成全manifest相同。全部62次QEMU均snapshot，backing盘前后hash不变。

额外exec三模式、clone/TID/ppoll断言双架构4CPU通过。root初次附跑filetest时遗漏其要求的
官方只读盘，namespace对/musl/busybox的stat断言失败、外层exit1；这份失败保留。随后从
当前完整231归档，接入真实只读盘后filetest双架构完整PASS、launcher0，盘前后hash相同，
未改源码或断言。详见`<测试记录目录>`。早期137核心的
signal/133/clock/fd/entry通过与本候选的绑定另见冻结目录`initial-signal-clock-binding.json`，
其Makefile差异仅选装137，不能把较早227文件记录冒充当前完整231清单。

F7LY实际机制及边界见[源码对照](../spec/f7ly-comparison.md)。其21文件版本由SHA固定，
无.git所以HEAD未知；本轮没有构建运行F7LY，不引用其成绩或作性能排名。对照和文档复核
见`<测试记录目录>`；两处语态/超时细分问题已由root修正文档。

第10.2节A/B仍待用户明确纳入；没有把等待时间当批准，也未开始ext4 mmap、MAP_FIXED、
PROT_NONE、线程/futex或下一阶段。**137源码/专项完成不等于阶段8验收完成**：static20
仍有四次setup-blocked、十六次not-run；dynamic四次失败、十六次not-run。最新保基线与
平台结果继续统一维护在[状态表](../spec/official-test-status.md)。

### 10.4 137轮保基线验收及续接（历史）

整合证据为冻结目录`verification.json`，不是阶段8所有目标完成证明。
独立结果为`<测试记录目录>`：当前完整231
输入，basic独立/同次启动四轮256/256，BusyBox四组合各55条及补充通过，Lua四组合各9项
及补充通过，八driver均exit0。四个basic原脚本遗漏的mkfs清单项用实际容器SHA补齐；
官方盘host/container和八套原生源盘前后hash一致。日常单核RV128MiB/LA256MiB，独立basic
每driver最多2VM，其余每driver1VM；参数、命令和实际日志目录均在该证据的runs中。

两版平台结果为`<测试记录目录>`：
QEMU10.0.2/9.2.1各从当前完整231源码独立执行`docker-submission.sh`，两driver均exit0，
四个版本/架构均单核1GiB、平台x0/x1顺序、snapshot、无输入执行并自动关机，源盘和辅助盘
hash未变，双架构导出产物两版相同。实际命令：

`sh
bash scripts/boot/docker-submission.sh \
SUBMISSION_QEMU_VOLUME=whu-qemu-9-2-1 \
  QEMU_RISCV=/submission-qemu/bin/qemu-system-riscv64 \
  QEMU_LOONGARCH=/submission-qemu/bin/qemu-system-loongarch64 \
  bash scripts/boot/docker-submission.sh \
`

原评分器与输入不改、不删行：平台八份basic body每份32项/102断言全通过（execve3/3、
mount/umount各5/5）；独立/平台BusyBox均54/54/55，仅保留原盘缺少的kill10；Lua均9/9/9。
它们是本地固定原评分器重放，没有服务器执行回执，也不能把55条wrapper记录写成55分。

| 增量 | 本轮交付状态 |
| --- | --- |
| 8A | 当前核心的新基线及严格判定完成，旧137阻塞已复现 |
| 8B | 源码、双架构4CPU正反例及旧133/signal回归通过；零轮询与同时非目标pending精确优先仅源码核对 |
| 8C | 普通信号等待闭环恢复，static argv仍有真实getrlimit错误，未完成初始化闭环 |
| 8D | 四组合失败层及真实库资源/ABI定位完成，F7LY只读对照完成；新绑定尚未实施 |
| 8E | static完整通过0/20、四次setup-blocked/十六次not-run；dynamic四次失败/十六次not-run，未完成 |
| 8F | 当前137候选的相关、原生、basic/BusyBox/Lua及两版平台验收通过；不代表8C/8E已完成 |

保留全部阶段6/7
源码依赖，以及第10.3节九个产品文件和本轮plan/spec/ADR/对照文档；仅检出HEAD不足以续接。
完整源码可由当前231归档及其manifest还原；文档和其余既有工作保留在本版本。

下一步先等待第10.2节A/B范围决定，再按所选增量实施及专项验证，恢复原五项static20；
若批准B，只推进已核验库绑定并记录新的真实首阻塞，不预批更大的mmap/loader模型。
总计划索引归属仍未知，本轮未改；

### 10.5 A+B实施契约与分工

已纳入第10.2节A+B。
起点为137轮最终231输入`f1141768...`，逐文件核对相同；源码记录为
`<测试记录目录>`的before.patch、status及base.json。

A由相关模块修改linux_system.c/.h及syscall.c/.h，相关模块负责独立选装linux_rlimittest；
B由相关模块负责选装linux_libctest及其host接线/反例，Makefile由root统一维护。
相关模块只读复核真实栈模型与Linux ABI。所有测试从明确冻结的私有副本构建，官方盘只读。

261子集先按pid:int32/resource:uint32规范化：资源编号不在0—15或负PID先EINVAL；其后
非STACK、非0/self PID或new非NULL均EOPNOTSUPP，拒绝路径不访问new/old用户指针。
支持的查询允许old=NULL返回0，否则copyout两个uint64 cur/max=LINUX_USERSTACK×PGSIZE，
16字节输出失败为EFAULT。跨页EFAULT可能已写old的前缀，内核固定策略不变，不承诺原子copyout。
此顺序是明确的只读子集；Linux完整实现先读new并可能对负PID返回ESRCH，不冒充完整错误优先级。

64KiB是标准Linux ELF exec的固定栈策略上限，不是当前已分配字节、SP剩余空间或任意mmap
自建栈的总量。旧ff/2私有ABI_LINUX镜像仍仅分配一页且不自动增长，一页小于这个cap；
不新增可变rlimit状态，不改变栈/guard、fork或exec模型，也不宣称helper已设置100KiB。

B的固定CLI为`linux_libctest <libc> <mode> <case>`，保留原runtest argv/cwd；static及
musl dynamic为空env，glibc dynamic显式LD_LIBRARY_PATH=/glibc/lib。原runner真实退出与
launcher/清理状态分别记录；host继续拒绝setup/body/protocol错误。正常原runner wait闭环
及继承保活pipe真实EOF是安全清理的前提；EOF表示固定继承者关闭fd/终止，不保证init已
wait回收所有孤儿zombie。异常退出不能证明安全时保留别名并报告cleanup-deferred/失败，
由本轮私有VM结束收束，不能靠ECHILD冒称所有后代已回收。

验收先覆盖261 ABI/错误/guard/fork/exec专项、原static五项20次和B绑定正反例，再观察dynamic
真实首阻塞。新机制及可选盘分别回归137/133/signal、默认原生、basic/BusyBox/Lua和平台链。
未批准ext4 mmap、MAP_FIXED、PROT_NONE、共享线程/futex或阶段9；新阻塞单列，不按ENOSYS批量实现。

### 10.6 A首轮证据与中断后的续接

A-only原static使用231输入`<测试记录目录>`，SHA
`b600668a5266e22c4ffeb1dc91b4faca7ac34918b1340fa26dc8f6ddecb50018`；它是137最终归档加
root五文件明确增量，不含并发中的A probe/B launcher。A专项另加独立probe为232输入，
`<测试记录目录>`，SHA
`1baa54b7dbb02548353353fd3fcd07dc0d40c2c23ad640e2a5aafae70e806f95`。

用户中断后要求继续。已只读确认没有遗留的本轮Docker/QEMU进程，保留原attempt，不清理
他人资源。原static旧attempt只保存wrapper状态行，完整container日志未复制，不能当完整
验收；从同一A-only归档在`<测试记录目录>`重跑，使用实时绑定
的/evidence保留原日志。新客体结果15/20，四fdopen首错mkstemp errno2（/tmp缺失），
RV glibc clock_gettime原断言errno38；两者另做资源/调用层诊断，未改原测试或清用户errno。

A专项客体结果完整保存于`<测试记录目录>`：
双架构4CPU rlimit/137/133/signal/clock均真实PASS及linux_run exit0，各8次guard/hole
真实SIGSEGV与wait11断言，最终native盘及232源码hash闭环。因中断未采集host Docker退出码，
记录为unknown，不补造outer0；未发现正确性疑点，不为补造绿色重复既有内核测试。

新启动器统一准备真实/tmp目录，作用于所有五项，已有正确目录借用，新建目录记录身份并在
继承管道EOF后仅清理自己拥有且身份未变的空目录。不改默认init或扩大FSSIZE，选装盘不跑
writebig；这是原fdopen真实调用所需资源，资源差异必须与原空盘失败并列，不归成内核功能修复。

### 10.7 新首阻塞与最小278增量（已确定实施）

A+B完整原runner结果为static19/20、musl dynamic10/10；glibc dynamic的两次argv失败、
其余8项not-run。原空盘static15/20中的四fdopen由真实/tmp资源补齐，测试源码不改。
RV glibc clock唯一剩余失败已用原ELF硬件断点定位：getrandom278 raw返回-38，glibc写
errno38；到原clock测试入口仍为38，而clock113 raw/libc都返回0、不更改errno。
这是启动阶段真实随机字节接口缺口，不能靠clock成功时清errno或修改原断言解决。
原字节/参数/环境不变的取证见`<测试记录目录>`。

建议先补充一个独立、可审阅的最小278增量，以恢复最后一次static调用：

| 事项 | 拟议范围 |
| --- | --- |
| 来源 | 沿用已核验DTB真实种子及现有ChaCha20；public随机读与AT_RANDOM采用不同nonce域/独立有界计数器，不复用block，不以时间/PID/常量或已有用户栈数据代替真实源 |
| ABI | syscall278，任意调用者通用buffer/size_t length/低32位flags；支持0和GRND_NONBLOCK1，已知其他flags明确EOPNOTSUPP，未知bits EINVAL；不按测例名或固定8字节分支 |
| 有界生成 | 每次最多真实返回256字节，长请求允许short read；长度0不访问buffer，不消耗状态；copyout按页，前缀已成功时返回实际字节，否则EFAULT |
| 状态与错误 | 计数器不回绕；临时字节擦除，锁内仅生成/分配block、锁外用户copy；无种子时NONBLOCK为EAGAIN、普通请求EIO，耗尽EIO，不以虚构熵或假成功回退 |
| 边界 | 只提供boot-seeded有界生成，不新增运行时熵采集/重播种、GRND_RANDOM池、/dev随机设备或一般阻塞熵服务；与完整Linux的未就绪阻塞模型有区别 |
| 验收 | 双架构raw指针/flags/长度/跨页/并发/fork/exec、零/拒绝路径和AT_RANDOM域不复用；原static20复验，保留旧19/20和GDB证据；受影响基线重新绑定实际源码 |

此增量扩展原先仅供AT_RANDOM的exec_random接口，并新增公共syscall。用户先要求查询
F7LY，随后已明确说“继续往下实施278方案”，现按本节实施；不把此前A+B授权自动扩大。
F7LY278为每次固定seed的LCG，不能照搬为真实随机源，本项目继续真实DTB种子/ChaCha20。

glibc dynamic下一条链路先规划，当前不实施：私有单文件包装保留原mmap body取得首个222：
RV为/glibc/lib/libm.so.6、FD_EXT4/fd3、len0x70090、prot5、flags0x802；
LA为匿名预约、fd=-1、len0x90090、prot0、flags0x822。两者真实首错均EINVAL，先被现有
flags白名单拒绝；未实测到FD_EXT4/ENODEV或MAP_FIXED。后续需分别评审兼容flag、真实
PROT_NONE预约、只读ext4 PRIVATE映射与可能的FIXED替换/回滚，不能只放行flags制造成功。

### 10.8 A+B本轮交付与后续边界

机制源码完成，原runner初始化不再有getrlimit错误；最终B修正版为
`<测试记录目录>`，233输入，SHA
`131575032ebfd519b7f962b14603656a3d7f3fb825a20079a2f9b9da1d2b702c`。
相对137轮231输入，新增user/linux_rlimittest.c和user/linux_libctest.c，修改Makefile、
kernel/linux_system.c/.h、kernel/syscall.c/.h及三份libctest host文件，其余既有依赖保留。

首个233归档`<测试记录目录>`为`55b9cd01...`，可选B中
aggregate清零触发编译器memset，nostdlib链接失败，双架构均未进入guest；原失败保留。
修正版仅该C文件改为显式volatile清零，其余232/233文件相同，不能写全manifest相同。
默认/提交盘不选装B；修正版独立重建默认内核及两盘、提交四导出均与实测首版字节相同，
见`<测试记录目录>`。
选装Lua两架构内核/两盘及各50个实际用户ELF也完成实际重建/完整SHA/machine绑定，见
`<测试记录目录>`。

最终原runner及资源/后代机制证据为`<测试记录目录>`：
static19/20，musl dynamic10/10，glibc argv各失败、各后4项not-run。所有已执行原runner均
raw256/exit1，真实保活EOF、cleanupok、launcher0；这不等于测试正文通过。55项host反例、
双架构各76条namespace断言及正常/异常活后代/exec失败保留的私有fixture通过；3506项
独立host检查及16份旧baseline重解析见`<测试记录目录>`。
私有fixture、mmap包装仅是明确delta诊断，不借作官方测例成绩。原report与raw日志保留；
corrected版只修正RV映射说明误套LA“匿名预约”的元数据，实际参数/结果不改。

保基线验收：

- 完整入口19组、默认盘RV8CPU/LA12CPU usertests/writebig、双架构4CPU entry/fd/sparse、
  RVprotect通过；62次QEMU均snapshot/backing不变，最外层及三个真实脚本exit0。见
  `<测试记录目录>`。
- basic独立/同次四轮256/256，BusyBox四组各55条及补充通过，Lua四组各9项及补充通过；
  八driver及最外层exit0，source/官方盘/native盘hash闭环。见
  `<测试记录目录>`。
- QEMU10.0.2/9.2.1两版完整docker-submission双架构单核1GiB通过/自动关机，外层均0，
  源码及源盘不变；原basic每份32程序/102断言全过，mount/umount各5/5、execve3/3；
  BusyBox参考54/54/55保留缺kill10，Lua9/9/9，无服务器执行回执。见
  `<测试记录目录>`。

旧测试以首233归档记录，当前B修正版通过实际重建相同产物绑定；没有借用137轮通过数，
也没有用默认构建证明B选装可运行。A专项因中断缺最外层码的限制仍如第10.6节保留。
Lua旧辅助magic采集漏掉已退出RV容器而exit1原样保留，它不是内核回归；后续重建同SHA的
两架构50个实际用户ELF补足，原glob中的.d依赖文件已另表过滤，不计为安装程序。

整合证据为`<测试记录目录>`。续接目录/分支仍为
阶段6/7/137/A+B候选实现及plan/spec/ADR。
没有改总计划索引。源码及机制验收完成，阶段8static20的验收目标仍未完成。

对278提案，用户最新要求先查F7LY；这是只读研究指令，不是批准实施。当前278/mmap均未改，
不自动开始阶段9。下一步在固定参考源码/真实调用链比较后明确是否纳入第10.7节的最小278，
glibc映射仍需独立规划，不能把一架构首调用及F7LY模型自动套给另一架构。

### 10.9 278获批后的实施续接

第10.8节末尾为查询F7LY时的历史边界；之后用户明确批准继续实施第10.7节278，mmap仍未批准。
起点为A+B最终233输入`13157503...`，已逐文件核对，源码记录为
`<测试记录目录>`。相关模块负责kernel/Makefile/docs，
random_probe仅新增user/linux_randomtest.c；verify_rlimit做只读/私有host机制验证，
finish_launcher在统一冻结后重跑原static20、musl dynamic10及glibc两个argv首阻塞。

源实现采用旧AT_RANDOM nonce0/counter不变、公用random_lock和key、新public nonce1/独立
counter；内部user_random仅收kernel buffer/1—256字节，预检完整block余量，不复用counter。
syscall278先验低32位flags，0长度不访问buffer/状态；支持0/1，其余已知2/4组合EOPNOTSUPP、
未知bit EINVAL。真实copyout按页，失败返回成功前缀或EFAULT，生成过的block即消费；临时
block和syscall缓冲擦除，copyout在random_lock外。无种子NONBLOCK为EAGAIN、普通请求EIO，
计数器耗尽EIO；这仍是明确的boot-seeded子集，不声称完整Linux的未就绪等待/熵池语义。

没有按测例名、固定8字节或清errno改变行为；新程序仅选装、不进入默认/提交NAMES，
FSSIZE仍2000，不在选装盘跑writebig。新专项/原runner/旧AT_RANDOM及保基线按实际冻结
取证，未通过前不把新278或static20写成完成。

### 10.10 最新234输入验收与最终续接

最终归档为`<测试记录目录>`，234输入，SHA
`f50a1776cf5ee428b4e97b5dad8e09e44290cd65edf36ae7bbffcddb9b347eba`，逐项等于当前产品源码。
相对A+B修正版，新增user/linux_randomtest.c，修改Makefile、kernel/defs.h、
kernel/exec_random.c、kernel/linux_system.c/.h、kernel/syscall.c/.h七文件。四份B产品
及kernel/linux_mmap.c字节未变；没有借旧233的产物绑定替代本轮内核验收。

| 验收 | 本轮实际结果与证据 |
| --- | --- |
| RNG机制host审查 | 原AT_RANDOM及init函数体逐字不变；OpenSSL独立nonce0/1 KAT、完整请求余量/最后block/耗尽、无seed、flags/zero拒绝不消费、按页partial、8线程并发通过；O2及ASAN/UBSAN各814910检查，593/593锁，582次仍活跃block帧清零观察；syscall256B wipe仅源码/汇编检查，不读取已返回栈。`<测试记录目录>` |
| 双架构真实专项 | 234归档，RV4CPU128MiB/LA4CPU256MiB：random/rlimit/137/133/signal/clock均PASS及linux_run0；各8次rlimit guard/hole真实SIGSEGV wait11，native/source hash闭环，两Docker及host外层均0。`<测试记录目录>` |
| 原runner小集合 | static四组合各5/5合20/20；musl dynamic两组各5/5合10/10；glibc两argv仍libm映射FAIL/127、各后4项not-run。32份已执行原raw逐份核对Pass/FAIL及SHA，全部原runner256/1、launcher0/EOF/cleanupok；不借launcher0作为测例PASS，正文rawexit仍未直接采集。`<测试记录目录>` |
| 完整入口及默认盘 | 19组全通过，RV8CPU/LA12CPU默认盘usertests/writebig，双架构4CPU entry/fd/sparse及RVprotect通过；62次QEMU均snapshot/source/kernel/backing hash不变，三个driver及最外层0。未装选装probe，未跑LA完整NX。`<测试记录目录>` |
| 官方保基线 | basic独立/同次启动四轮256/256，BusyBox四组55条+补充，Lua四组9项+补充；八driver/最外层/验证脚本均0，原始字节及234源码/镜像/盘hash闭环。四basic原manifest缺mkfs项，以before/after容器实际SHA补齐。`<测试记录目录>` |
| 两版平台 | QEMU10.0.2与9.2.1各完整docker-submission，真实234源码独立make all、每架构单核1GiB/snapshot、无输入执行并关机；外层均0，源盘/辅助盘hash未变。原basic每份32程序/102断言全过，mount/umount各5/5、execve3/3，BusyBox54/54/55仅保留缺kill10、Lua9/9/9；无服务器回执。`<测试记录目录>` |

固定镜像`zhouzhouyi/os-contest:20260510`，ID
`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`，QEMU版本/CPU/
RAM/设备/命令分别在上述证据中；两官方源盘仍为原SHA95973543.../1aa79d03...。
所有新成绩来自同一真实234快照，不借F7LY运行成绩；F7LY随机/mmap只读研究及SHA分别见
`<测试记录目录>`、`<测试记录目录>`。

8A—8F及获批补充的机制和约定验收已经收口：static20门槛达到，dynamic20候选按真实
条件执行/分类（10通过、2失败、8未运行），没有把dynamic全部通过作为本轮门槛。
这不等于全套static107/dynamic110或其余8类官方测试已完成。后续glibc mmap仍需独立
规划，真实首错是RV flags0x802文件映射/LA flags0x822匿名prot0预约均EINVAL；不自动
实施MAP_FIXED、PROT_NONE、ext4 mmap或阶段9。

整合索引为`<测试记录目录>`，最新测试表
统一见[状态表](../spec/official-test-status.md)。worktree/分支仍是
保留全部阶段6/7/137/A+B/278源码依赖
和plan/spec/ADR/讲义文件，仅检出HEAD不足以续接。总计划索引归属未知，本轮未修改。

历史版本与输入校验标识：

- `7da9ccc23cce9952ffc497e98d1e0dc4a676dd38`
- `896b881`
- `c55d8d1`
- `f5bfbcb`
- `9ffd660`
- `35da5c6`
- `8bf3deb`
