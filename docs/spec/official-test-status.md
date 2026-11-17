# 官方测试集最新通过情况

维护日期：2026-11-17（Asia/Singapore）；最近内核实测：2026-11-17。
用户确认服务器与本地使用相同测试集；环境、源码绑定和原评分器仍需分别核对。
**当前完整libctest未全通过，线上最新回执仍为587分。**
本轮G1已接入单成员组与稳定task身份，证据E68；完整多成员组及futex仍未支持。
QEMU10.0.2与9.2.1均已完成本轮平台回归，与各自E66旧PASS逐项对照零退化。

## 最新本地结果

RV=RISC-V，LA=LoongArch。每个组合为一架构×一libc，各套件单位不同。

| 测试集 / 单位 | RV musl | RV glibc | LA musl | LA glibc | 证据 |
| --- | --- | --- | --- | --- | --- |
| basic / 32程序、102原断言 | 32/32；102/102 | 32/32；102/102 | 32/32；102/102 | 32/32；102/102 | 两版平台及原评分重放，E68 |
| BusyBox / 55条原记录 | 完整55条+语义通过 | 同左 | 同左 | 同左 | E68；本轮原评分各54/55，见下文 |
| Lua / 9脚本 | 9/9+语义通过 | 9/9+语义通过 | 9/9+语义通过 | 9/9+语义通过 | 两版平台，E68 |
| libctest平台10.0.2 / static107+dynamic110 | 192/217 | 154/217 | 192/217 | 154/217 | E68；692通过/176失败/0未运行，旧PASS零退化 |
| libctest平台9.2.1 / 同上 | 192/217 | 154/217 | 192/217 | 154/217 | E68；692通过/176失败/0未运行，旧PASS零退化 |
| libcbench / 27项多项基准 | 未通过：15项输出计时，12项子进程访问故障；parent exit 0 | 未通过：set_robust_list/tgkill缺失并有子进程fault；parent exit 0 | 未通过：多个子进程fault；parent exit 0 | 未通过：set_robust_list缺失并有子进程fault；parent exit 0 | E69，官方二进制原样直接运行；不计完整套件通过 |
| iozone / 8次工具调用 | 未运行 | 未运行 | 未运行 | 未运行 | — |
| lmbench / 24次顶层调用 | 未运行 | 未运行 | 未运行 | 未运行 | — |
| UnixBench / 27次调用 | 未运行 | 未运行 | 未运行 | 未运行 | — |
| iperf / 6个网络场景 | 未运行 | 未运行 | 未运行 | 未运行 | — |
| netperf / 5个网络场景 | 未运行 | 未运行 | 未运行 | 未运行 | — |
| cyclictest / 4场景+hackbench | 未运行 | 未运行 | 未运行 | 未运行 | — |
| LTP / musl2820、glibc2840候选普通文件 | 未运行 | 未运行 | 未运行 | 未运行 | 候选含辅助程序，非有效用例分母 |

本轮两版平台均1CPU/1GiB，
官方盘x0/原生辅助盘x1、无输入执行后关机。不同轮不拼成最好成绩。
原shell/launcher0及harness通过不等于功能通过；两版平台严格CLI均保留1。
旧独立full（E55）为QEMU10.0.2、1CPU、RV128MiB/LA256MiB，四组合为192/154/192/153，
合691/868；本轮未重跑该独立配置，不把平台成绩回填为新独立full结果。

### 剩余失败与评分差异

musl每组合25失败=23线程/futex+2socket；glibc通常63失败=25线程/futex、4额外futex
消费者、2socket、24libc契约差异、6locale资源/libc、2会话模型。用户将线程/futex/robust/
取消与socket留到下一阶段；仍执行原清单并计真实失败，未跳过。

历史独立LA glibc dynamic printf_fmt_g_zeros、旧平台9.2.1 RV glibc dynamic setvbuf_unget
各有一次原5秒timeout。E66平台9.2.1的后者通过，比更早轮多1个PASS；
本轮G1对E66无状态变化，不将该历史增益归给G1；未证明偶发超时根因已消除。
LA两RAM冷暖窄复核4次Pass（E64）仍不改原整轮；RV历史串行8次
7Pass/1次9.2.1 dynamic暖启动5.165秒timeout（E63），根因未证明。原setvbuf反复ungetc
到EOF、无循环次数上限；未profile前不能定性并发、QEMU或某个分配路径。
窄复核的私有launcher/生命周期与full环境差异保留；启动观察预算不是case5秒预算。

pread/seek/zero修复使fflush_exit、lseek_large、syscall_sign_extend共24个旧FAIL转Pass。
34次原glibc ELF的Linux参考诊断支持库/locale分类；不计WHU通过，不借宿主库。盘无locale/
gconv数据与真实futex98缺口分开；daemon_failure同时涉及setsid157和musl特定不fork假设。

参考libctest每组合220身份，盘仅217，缺static crypt/pleval、dynamic crypt；不补造。
BusyBox55记录含提示及重复命令，原wrapper未记录的逐命令exit仍未知；参考评分期待盘中
没有的busybox kill 10，故各54/55。补充false/追加/后台/回收语义另计。
本轮原参考评分器从完整原字节日志重放，两版均1352：basic408+BusyBox216+Lua36+libctest692。
E66的两版重放也均为1352；更早平台为10.0.2总1352、9.2.1总1351。
各批次分别记录，均不是新线上得分。

## 最新线上回执

2026-11-15用户回执587及下载原输出归档于E47，原参考评分器离线重放一致。

| 评分单位 | RV musl | RV glibc | LA musl | LA glibc |
| --- | --- | --- | --- | --- |
| basic原断言 | 102/102 | 102/102 | 102/102 | 102/102 |
| BusyBox参考分 | 53/55；组240秒超时、缺最后find | 未运行 | 54/55 | 54/55 |
| Lua | 未运行 | 未运行 | 9/9 | 9/9 |
| libctest | 当时未接入 | 当时未接入 | 当时未接入 | 当时未接入 |
| 合分 | 155 | 102 | 165 | 165 |

RV最后完成rm后组超时，后续组没有START；不能把零分记成已运行失败或断言find死锁。
LA与当时本地一致。服务器未提供源码/产物/盘SHA及完整QEMU构建信息，不能独立证明
线上二进制与某一本地冻结逐字节相同。阶段9锁优化和阶段10接入的线上结果仍待用户复测。

## 源码与环境绑定

### G1单成员组与稳定身份（E68，约定验收完成）

本轮在生命周期修复基线上实现独立group附件/TGID、可见TID访问器和64位稳定cookie，
迁移scheduler、sleep owner及proc/prlimit/信号身份消费者；未新增syscall、THREAD或组退出/exec。
产品A/B各240项，A归档SHA-256为
`5aa55403851c20253a7220b426a823ba590d7da0930d5ed322eb783643537d29`，B为
`0a19244419913e986b1acc663d719a704fda0df34d70879523d1c9661c669da6`。
两者仅选装的linux_systemtest源码不同；两次实际default make all的双内核/辅助盘
四产物逐字节一致。A运行不能记为B重新实跑，源清单、实际产物与等价性证明分别保留。

A的双架构1CPU identity、4CPU完整linux_task/fd/VM/信号/usertests -q均通过，
另有双架构4CPU prlimit通过。B的干净源码完整入口19/19，运行前240项清单含mkfs全部匹配。
首轮A入口的239项与额外pyc记录另存，不代替最终B完整绑定。初次systemtest在proc目录类型断言失败，
同一旧断言已在E66基线实跑复现；B按名称严格验证self/exe链接类型、inode、目标与目录计数，
保留原偏移/权限/快照/内存/负载断言后，两架构4CPU完整systemtest均通过。
初次失败与历史复现保留为FAIL，没有回填PASS；未修改官方测试脚本、输入盘或有效断言。
生产sleeplock真实C代码的optimized和ASAN/UBSAN host压力均通过，各8000次获取，
该模型不计guest成绩。每task增加一页group的回收由原生资源失败/回收及多核实际路径覆盖。

固定Docker镜像/ID沿用下文；专项RV128MiB/LA256MiB，1/4CPU；平台两架构各1CPU/1GiB，
原runner每项5秒。两版均完成basic/BusyBox/Lua/完整libctest及自动关机，逐身份与各自E66
输入/资源相同、零回退零状态变化；每版libctest仍692/868，原评分重放各1352。
10.0.2使用A，9.2.1使用B，实际默认产物等价性已核对。完整脚本因真实libctest缺口保留driver exit1，
不能把G1基线不退化写成完整libctest已通过。线上仍为旧587分回执。

### 生命周期修复基线（E66）

基点`0af6cd338e1156ba1a23958af1a637d22446a446`加生命周期批次修复，产品源码240项。
实际源码归档SHA-256为
`d536a2d720ab1fc30b43a96ca9c4070eb1367c6451f161bd966e04ef30e4cffe`；
产品补丁SHA-256为`96b06f32078dfc97d4cbbb61f2ccc31205a19bdd7128d2f307ba102e29fd05ed`。
两版平台与四组专项的容器源码清单均逐文件匹配该候选；未以单一HEAD代替未提交源码身份。
两版的官方源盘前后SHA不变，容器内官方/辅助盘前后SHA也相同，辅助盘使用独立snapshot；
增量`make all`与首次构建导出产物逐字节相同。

Docker仍为下文固定镜像/ID；专项为RV128MiB、LA256MiB，单核和4CPU；
平台为两架构1CPU/1GiB、QEMU10.0.2及9.2.1，原libctest每项5秒保持。
实际运行现有`docker-smoke.sh`、`firmware-entry-test.sh`及`docker-submission.sh`，
使用可用Docker客户端，官方盘只读挂载；客户端路径适配、完整命令/参数、源码与输入散列均存E66。
没有把QEMU10的结果当QEMU9结果，也没有重写官方盘或断言。

与各自旧平台逐身份、顺序及输入清单对照：10.0.2零退化、零状态变化；
9.2.1零退化，仅上述setvbuf_unget从旧timeout转PASS。原评分器源码及输入/输出散列保留。
两轮共1736次libctest调用均实际执行；每轮仍有176个真实FAIL，未计成通过。

### G0合同取证（E67，不是WHU测试成绩）

产品240项逐文件仍匹配E66候选；本批只维护现有plan/spec/ADR，没有构建或重跑guest。
从两份只读官方盘核对四组合8份entry ELF、原runner/脚本及真实libc/解释器，保存SHA和
反汇编。固定Docker镜像/ID沿用E66，Linux原生raw SYS_clone参考为x86_64 Linux6.6.87.2，
容器256MiB/2CPU/96pid，35秒上限；43条记录的16项一致性检查成立。
原ELF的Linux-user参考使用另记的QEMU8.2.2：RV56次，48次exit0、5次exit1、3次SIGABRT；
LA12次，2次exit0、2次exit1、6次超时、1次SIGSEGV、1次SIGABRT。
这些是合同观察，均不计上方WHU通过率，亦不替代原runner的5秒验收。

robust参考受工具99/100返回ENOSYS限制；glibc动态取消在已核对的原盘默认库布局缺
libgcc_s.so.1时中止，未补工具链库。解释器别名只为参考运行建立在抽取目录，官方源盘
只读且SHA保持不变。原指令、动态到达、未触达、工具/资源阻塞均在矩阵中分开。
结论见[目标规格§1.1—1.4](next-stage-functional-contract.md#11-g0-原调用矩阵与证据边界)，
G0交付时G1—G6尚未实施；后续G1实测见E68，线上回执仍单独保留。

### 阶段10历史绑定（不代表本轮重新运行）

阶段10实测产品共240项，B archive SHA为
`83716eebf7467188852c6c222d0b41c930769b5d88c2a32be1933c111428f922`；
A archive SHA为`333e4dd5d4557e174ac19e21c416c931f278083fd8fea20842f5469b5bc83324`。
归档位于E62同总目录candidate-final-a/b，均含逐文件manifest。
2026-11-16发布C240仅去除linux_exetest.c、linux_preadtest.c各一行EOF空白，语句/断言不变。
C archive SHA为806c0e7d5cf1adb20c026b7797325e7be4f233b2a21c9851ea4b7c0d909bbd3a，
清单与双架构实际产物绑定见logs/run/publish-main-20261116/release-source/和release-build/；
双内核、各55用户ELF和双原生盘共114产物实际构建与B逐字节相同。产品提交为1dd86a7。
根README、Makefile与其余238项B输入不改；提交时按C索引逐项核对。无新guest实跑，
不将旧B/A的成绩改写成C重新运行。两EOF专项本来不在提交NAMES，提交路径仍采用既有B绑定。

完整full/平台为A实跑；B唯一源码差异为未被原脚本调用的user/linux_filetest.c项目断言：
改验真实64位seek、EOF不回绕、INT64_MAX+1溢出且位置不变。B专项/入口另实跑。
独立full的B build只对实际采集的RV内核/launcher与LA内核/init/sh/linux_run/launcher
逐字节比较，辅助盘hash不同，不宣称全盘或未采集ELF相同；E55同目录supplement保存
后续证据，原A收据不改。平台全部执行输入及布局另由E56独立重建绑定。
**A实跑+B产物绑定不等于B重新运行完整清单或平台。**

Docker：zhouzhouyi/os-contest:20260510，ID
`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`。
官方盘只读、原生盘独立snapshot；路径/完整盘SHA见[清单](test-inventory.md)。
旧worktree的HEAD dbf2172不包含当时未提交阶段9/10，归档manifest才是历史实测依据。
本次发布提交见Git与交付回执；整合到主目录后不把同一证据冒充主目录新实测。

### E69：libcbench 首轮诊断与 madvise(233)

按官方盘核对，四份 `/musl/libcbench_testcode.sh`、`/glibc/libcbench_testcode.sh`
均在对应 libc 目录运行 `./libc-bench`。为避开 native shell 无法 chdir 到只读 ext4
下层目录的命名空间限制，诊断通过 `linux_run /<libc>/libc-bench` 直接执行同一份
官方 ELF；这不是原 shell 包装器的完整成绩。官方盘以只读方式挂载，native盘为 QEMU
snapshot；运行器要求真实 parent exit 记录，并把 child `usertrap` 列为失败。

RISC-V musl 原始运行发现 syscall 233 未分派；在实现匿名私有 `MADV_DONTNEED` 零页
语义后重跑，未再出现该 ENOSYS。该轮 27 个基准标签中 15 个输出时间，12 个子进程
访问故障；外层程序虽然 exit 0，仍判为未通过。glibc 观察到 set_robust_list(99)、
tgkill(131) 缺失及 `free(): invalid pointer`；LoongArch 两 libc 也有子进程访问故障，
glibc 同样有 robust-list 缺口。对应日志：

- RISC-V musl：`logs/run/smoke-docker-riscv-qemu-Kzq5GtXI/`
- RISC-V glibc：`logs/run/smoke-docker-riscv-qemu-1ximlwN6/`
- LoongArch musl：`logs/run/smoke-docker-loongarch-qemu-ipRJ9HUn/`
- LoongArch glibc：`logs/run/smoke-docker-loongarch-qemu-JpgLG6rk/`

新增的 `linux_vm` MADV_DONTNEED 零页断言及 `linux_vm,linux_task,usertests -q`
双架构回归通过，日志为 `logs/run/smoke-docker-riscv-qemu-JpRiIyXt/` 和
`logs/run/smoke-docker-loongarch-qemu-gAsa495U/`。这些结果只完成首轮定位；
线程组、robust/futex 和完整 libcbench 验收仍未通过。

### E70：G2 clone 首片回归

实现`CLONE_PARENT_SETTID`父地址空间4字节写入及坏地址不阻止创建，并接受当前空sem-undo
模型中的`CLONE_SYSVSEM`和旧式无效果`CLONE_DETACHED`；`CLONE_THREAD`仍拒绝。RISC-V与
LoongArch的`linux_task,usertests -q`均通过。首轮失败来自新测试未在clone子进程先检查返回值0，
修正测试分支后重跑通过。该证据仅覆盖G2首片，不代表线程组发布屏障、完整clone矩阵或G2完成。

- RISC-V：`logs/run/smoke-docker-riscv-qemu-MiXYwCX4/`
- LoongArch：`logs/run/smoke-docker-loongarch-qemu-79296oVs/`

### E71：parent TID 错误地址矩阵

扩充`linux_task`验证`CLONE_PARENT_SETTID`对NULL、地址1、未映射、只读页及跨入
`PROT_NONE`页的目标均不阻止有效子进程创建；测试不依赖跨页写入的原子性。RISC-V与
LoongArch的`linux_task,usertests -q`均通过。本项沿用E70实现，仅增加ABI边界覆盖。

- RISC-V：`logs/run/smoke-docker-riscv-qemu-CIrRiaWG/`
- LoongArch：`logs/run/smoke-docker-loongarch-qemu-ZDjYJhL2/`

### E72：clone exit_signal 与 wait 类型

拆分低8位`exit_signal`和clone功能flag；当前仅接受0和SIGCHLD。零信号子进程不生成SIGCHLD，
普通wait4返回ECHILD，`__WCLONE`与`__WALL`均可回收；其他退出信号保持EINVAL。RISC-V与
LoongArch的`linux_task,usertests -q`均通过。该结果覆盖零信号等待类别，不代表其他信号或
`CLONE_THREAD`支持。

- RISC-V：`logs/run/smoke-docker-riscv-qemu-J8LGTiqq/`
- LoongArch：`logs/run/smoke-docker-loongarch-qemu-KEOa1jFk/`

### E73：clone 进程槽高水位回收

`linux_task`使用独立栈与共享mm创建至少48个并发子task（NPROC=64），持续到clone不能再创建；
通过共享门闩让子task退出，逐一wait并核对完成标记，最后再成功创建/回收普通fork型子进程。
RISC-V与LoongArch的`linux_task,usertests -q`均通过。它验证进程槽高水位、共享mm task退出和
槽位复用，不是分配器故障注入；部分构造候选中的OOM引用回滚仍未验证。

- RISC-V：`logs/run/smoke-docker-riscv-qemu-hFU7ThEZ/`
- LoongArch：`logs/run/smoke-docker-loongarch-qemu-fpbEir6i/`

### E74：clone EAGAIN/ENOMEM 与匿名 VMA OOM 回滚

按进程槽耗尽返回EAGAIN、按task/mm资源分配失败返回ENOMEM；native fork的外部-1合同不变。
`linux_task`保留大规模匿名源映射，在预留task初始化空间后触发fork型clone的ENOMEM，随后
读写源映射、解除全部压力并成功重建子进程。RISC-V与LoongArch的`linux_task,usertests -q`
均通过。此项覆盖候选mm匿名VMA复制失败及恢复；不覆盖文件VMA引用失败注入或线程组发布屏障。

- RISC-V：`logs/run/smoke-docker-riscv-qemu-YrQIlYqx/`
- LoongArch：`logs/run/smoke-docker-loongarch-qemu-FKainYNh/`

### E75：候选 clone OOM 后释放文件 VMA 引用

在大匿名映射之前创建并映射native文件的私有VMA。fork型clone先持有/复制该文件VMA，随后在
匿名映射复制中返回ENOMEM。父文件映射保持有效；解除父VMA后重新打开文件并成功`ftruncate`，
验证失败候选释放inode `mmap_refs`。RISC-V与LoongArch的`linux_task,usertests -q`均通过。
这不覆盖ext4映射对象回收，也不验证线程组候选发布屏障。

- RISC-V：`logs/run/smoke-docker-riscv-qemu-Hrg8EFYw/`
- LoongArch：`logs/run/smoke-docker-loongarch-qemu-s5pqKapi/`

### E76：G3 exit / exit_group syscall 分流首片

`linux_task` 通过 raw syscall 分别让子进程以 syscall 93 `exit(37)` 与 syscall 94
`exit_group(41)` 退出，父进程 wait4 检查状态分别为 `37<<8` 与 `41<<8`。RISC-V 与
LoongArch 的 `linux_task,usertests -q` 均通过。当前仍拒绝 `CLONE_THREAD`，因此这只证明
入口分流和单成员组状态，不证明同组 peer 终止、leader先退、最后成员状态或组级父事件。

- RISC-V：`logs/run/smoke-docker-riscv-qemu-mYP2coWw/`
- LoongArch：`logs/run/smoke-docker-loongarch-qemu-EGbIsNtg/`

### E77：G3 组退出状态首次请求固定

`kexit_group` 现只允许首次请求设置组退出状态；后续请求读取已固定状态，并据此退出，避免多个成员
并发调用时后写状态覆盖先写状态。当前 `CLONE_THREAD` 仍关闭，因此双架构四核回归仅证明该改动编译并
兼容现有行为，不覆盖多成员并发竞态。RISC-V 与 LoongArch 的 `linux_task,usertests -q` 均通过。

- RISC-V：`logs/run/smoke-docker-riscv-qemu-4l5egy1F/`
- LoongArch：`logs/run/smoke-docker-loongarch-qemu-GJM8MPAh/`

### E78：G3 Linux 致命 task 退出接入组退出路径

Linux signal 默认终止与 Linux trap 中的 `killed` 路径现在调用 `kexit_group`；组状态保存首次退出请求的
致命信号，父进程 wait 仍可区分信号终止和普通退出。RISC-V、LoongArch 四核的
`linux_task,linux_signaltest,usertests -q` 均通过。`CLONE_THREAD` 尚未开放，本项只验证单成员行为和
兼容性，不证明多成员信号广播、组级pending或组级wait事件。

- RISC-V：`logs/run/smoke-docker-riscv-qemu-cESkeXig/`
- LoongArch：`logs/run/smoke-docker-loongarch-qemu-VAHuBQB7/`

### E79：G3 首片多成员线程组退出、wait 与内部回收

新增集成覆盖受限 `CLONE_THREAD` 创建：线程共享TGID、TID独立、exit_signal=10接受且不单独wait4；
线程clear-TID退出清零。leader先以31退出时父进程WNOHANG仍为0，阻塞peer最后以47退出后父wait一次回收TGID且状态为`47<<8`。
另验证leader调用`exit_group(41)`可唤醒阻塞读的peer，并只向父进程发布`41<<8`；多成员中exec返回EAGAIN保护旧组。
四核guest的`linux_task,linux_signaltest,usertests -q`在双架构通过。该证据不覆盖进程级信号组pending/广播、
robust/futex join、组级wait普通子进程的所有竞态或多成员exec。

- RISC-V：`logs/run/smoke-docker-riscv-qemu-6HlYHvh8/`
- LoongArch：`logs/run/smoke-docker-loongarch-qemu-SIICPMEJ/`

### E80：G3 线程组定向信号首片

新增`kill(tgid, SIGTERM)`集成场景：向含有阻塞读线程的线程组发送默认致命信号，
验证线程组退出、阻塞成员被唤醒、父进程只收到一次wait事件且wait状态报告SIGTERM。
同时回归init对默认致命信号/SIGSTOP的保护。RISC-V与LoongArch四核
`linux_task lifecycle,linux_signaltest,usertests -q`均通过。当前普通进程定向信号只排入一个成员的task队列；
独立组pending、待处理信号在成员退出时迁移及SIGSTOP/SIGCONT全组状态尚未验收。

- RISC-V：`logs/run/smoke-docker-riscv-qemu-CntBD236/`
- LoongArch：`logs/run/smoke-docker-loongarch-qemu-YhNKQGIO/`

### E81：G3 组 pending 与 STOP/CONT 状态

新增全组屏蔽SIGUSR1场景：父进程以TGID发送信号，子组通过`rt_sigpending`观察组pending，
解除屏蔽后按预期以SIGUSR1终止；新增多成员SIGSTOP场景，wait只在全组停止后收到一个停止状态，
SIGCONT恢复组并报告继续状态，随后SIGKILL能结束全组。双架构四核
`linux_task lifecycle,linux_signaltest,usertests -q`通过。task退出迁移逻辑已实现，
但没有专门制造“已选task在交付前退出”的竞态；clone与组停止交错、SIGTSTP/TTIN/TTOU handler组合及
组级`rt_sigtimedwait`专门用例也未覆盖。

- RISC-V：`logs/run/smoke-docker-riscv-qemu-BibXKEWk/`
- LoongArch：`logs/run/smoke-docker-loongarch-qemu-NrzItud0/`

### E82：G3 同组线程等待普通子进程

新增集成场景由一个`CLONE_THREAD`成员创建普通子进程，再由另一个同组成员执行`wait4`并检查退出状态；
随后等待该线程自身通过clear-TID完成退出。RISC-V与LoongArch四核
`linux_task lifecycle,linux_signaltest,usertests -q`通过。这验证了共享父组关系的常规路径，
不覆盖多个同组waiter竞争、leader退出/reparent交错及autoreap组合。

- RISC-V：`logs/run/smoke-docker-riscv-qemu-L1rVLbrD/`
- LoongArch：`logs/run/smoke-docker-loongarch-qemu-io4i6gO1/`

### E83：G4 多成员 exec 的失败语义前置

多成员线程组内验证：缺失可执行路径返回ENOENT、坏argv返回EFAULT；有效ELF完成候选镜像及共享
files/sighand准备后返回EAGAIN，并确认TGID/TID与组成员仍存活。双架构四核
`linux_task lifecycle,linux_signaltest,usertests -q`通过。此项仅验证拒绝前的准备和回滚；
peer可恢复静止、成功de_thread及leader/TGID移交仍未实现。

- RISC-V：`logs/run/smoke-docker-riscv-qemu-8UvRnHXz/`
- LoongArch：`logs/run/smoke-docker-loongarch-qemu-ZaU8SNiU/`

## 项目回归与证据入口

本轮E66：双架构4CPU的`linux_task lifecycle`、`linux_fd`、`linux_vm`、`linux_signaltest`与
完整`usertests -q`通过；单核完整`linux_task`（含既有断言及新增压力）均通过。
新增用例覆盖共享files成功/失败exec、两阶段各6000次pipe失败/槽复用、24轮共享mm与
匿名/文件VMA的exec/exit/reap和写回。旧基点仅替换同一回归程序后，单核RV确定性在
父CLOEXEC保留断言失败，修复版通过；竞态压力不宣称旧版每轮必失败。
完整入口19/19通过，含最高RV8/LA12核、原生测试及负向/电源。入口脚本的源码收据记录239项，
遗漏的仅是未修改的`mkfs/mkfs.c`；专项和平台完整240项清单另外核验，不伪称入口脚本自身记录了240项。
初稿曾有诊断PASS标记不匹配、选错VM测试入口及RV诊断程序隐式库调用的失败；均保留原记录，
不计为最终通过。最终候选重新构建并完成上述验收，没有改原测试断言或延长libctest时间。

以下为阶段10历史项目回归：

B240入口19/19、FDT37/37、负向27/27，RV8CPU/LA12CPU默认usertests -q及writebig
通过。双架构4CPU各12项专项通过；RV完整linux_protect含NX/icache通过，空闲页31714
前后一致，normal仅用native盘，ext4由mapping专项覆盖。LA完整NX固定环境限制仍未记通过。
FIXED三类故障注入共30/30，host解析器67+5+17+26共115通过；它们不加入官方分母。
实际guest pread锁等待EINTR未单独测到，yield不证明跨CPU迁移，host模型不代替客体证据。

以下相对仓库根；长日志不进Git。本机主目录保留必要证据副本，复制清单和来源记录于
logs/run/publish-main-20261116/。旧历史细节可查备份/Git，不在此重复维护所有旧通过数。

| 编号 | 证据路径 |
| --- | --- |
| E39 | logs/run/stage8-getrandom-host-review-tekATO8h/verification.json：未变随机源的算法/边界历史host证据 |
| E47 | logs/run/stage8-server-comparison-p6mgcbue/verification.json：线上587原字节、评分重放与差异 |
| E48 | logs/run/stage9-traversal-profile-27de6eqd/verification.json：匹配插桩、候选否决及du/find收益 |
| E49 | logs/run/sleeplock-host-0gev1t6z/verification.json：真实c/h竞争host模型 |
| E55 | logs/run/stage10-libctest-execution-2y2qu5za/full-final-a/verification.json；同目录supplement-verification.json及b-build-binding/verification.json |
| E56 | logs/run/stage10-platform-5ojzndt6/verification.json及A-runtime-B-build-equivalence.json：两版平台、原评分、CLI1 |
| E57 | logs/run/stage10-final-b-entry-native-sWmW3yKr/verification.json：B入口/默认多核；原缺一条收尾收据及同源补跑分别保留 |
| E58 | logs/run/stage10-libctest-execution-2y2qu5za/final-b-probes/verification.json及rv-full-protect/riscv-qemu/result.json |
| E59 | logs/run/stage10-mmap-faults-ohRKUM3y/verification.json：读EIO/旧SHARED写回EIO/目标PT预分配ENOMEM，各架构各5轮，私有499不属ABI |
| E60 | logs/run/stage10-glibc-audit-ZLs0dvHn/verification.json：资源/原断言及34次Linux参考诊断 |
| E61 | logs/run/stage10-default-fs-capacity-9wHWUz54/verification.json：仅vmtest去DWARF，全部ALLOC/PHT/entry不变 |
| E62 | logs/run/stage10-libctest-execution-2y2qu5za/verification.json：阶段10整体交付与保留缺口 |
| E63 | logs/run/stage10-platform-5ojzndt6/serial-setvbuf-verification.json：8有效身份7Pass/1timeout，误构建4static另存不计 |
| E64 | logs/run/stage10-libctest-execution-2y2qu5za/printf-g-zeros-recheck/verification.json：4窄复核Pass，原full timeout不改 |
| E65 | logs/run/stage10-libctest-execution-2y2qu5za/host-parser/verification.json：115host原stdout/真实退出/SHA |
| E66 | logs/run/lifecycle-evidence-o4tk4dtc/verification.json：本轮源码/补丁绑定、单/多核生命周期、入口19/19、双QEMU平台、逐身份比较及原评分器重放 |
| E67 | logs/run/g0-contract-82sj6y4o/verification.json：四组合原ELF/库ABI矩阵、Linux参考、当前消费者、状态/引用/锁序合同；非WHU成绩 |
| E68 | logs/run/g1-identity-ku9epbmg/verification.json：G1身份/锁/生命周期、单/多核、入口与平台回归；A/B及旧专项失败复现分别绑定 |
| E70 | logs/run/smoke-docker-riscv-qemu-MiXYwCX4/ 与 logs/run/smoke-docker-loongarch-qemu-79296oVs/：G2首片`linux_task,usertests -q`双架构回归 |
| E71 | logs/run/smoke-docker-riscv-qemu-CIrRiaWG/ 与 logs/run/smoke-docker-loongarch-qemu-ZDjYJhL2/：parent TID无效地址矩阵及双架构`linux_task,usertests -q` |
| E72 | logs/run/smoke-docker-riscv-qemu-J8LGTiqq/ 与 logs/run/smoke-docker-loongarch-qemu-KEOa1jFk/：clone exit_signal与wait类型双架构集成回归 |
| E73 | logs/run/smoke-docker-riscv-qemu-hFU7ThEZ/ 与 logs/run/smoke-docker-loongarch-qemu-fpbEir6i/：clone进程槽高水位、wait/reap与槽位复用回归 |
| E74 | logs/run/smoke-docker-riscv-qemu-YrQIlYqx/ 与 logs/run/smoke-docker-loongarch-qemu-FKainYNh/：clone错误分级及匿名VMA OOM回滚双架构回归 |
| E75 | logs/run/smoke-docker-riscv-qemu-Hrg8EFYw/ 与 logs/run/smoke-docker-loongarch-qemu-s5pqKapi/：候选clone在匿名VMA OOM后的native文件VMA引用释放与双架构回归 |
| E76 | logs/run/smoke-docker-riscv-qemu-mYP2coWw/ 与 logs/run/smoke-docker-loongarch-qemu-EGbIsNtg/：G3 syscall 93/94分流、单成员退出状态及双架构`linux_task,usertests -q` |
| E77 | logs/run/smoke-docker-riscv-qemu-4l5egy1F/ 与 logs/run/smoke-docker-loongarch-qemu-GJM8MPAh/：G3组退出状态首次请求固定改动的四核兼容性回归；不覆盖多成员竞态 |
| E78 | logs/run/smoke-docker-riscv-qemu-cESkeXig/ 与 logs/run/smoke-docker-loongarch-qemu-VAHuBQB7/：Linux致命task退出接入`kexit_group`及四核`linux_task,linux_signaltest,usertests -q` |
| E79 | logs/run/smoke-docker-riscv-qemu-6HlYHvh8/ 与 logs/run/smoke-docker-loongarch-qemu-SIICPMEJ/：多成员THREAD共享TGID、leader先退/末成员wait回收、exit_group唤醒peer及四核集成回归 |
| E80 | logs/run/smoke-docker-riscv-qemu-CntBD236/ 与 logs/run/smoke-docker-loongarch-qemu-YhNKQGIO/：`kill(tgid,SIGTERM)`唤醒线程组阻塞成员、SIGTERM wait状态及双架构四核集成回归 |
| E81 | logs/run/smoke-docker-riscv-qemu-BibXKEWk/ 与 logs/run/smoke-docker-loongarch-qemu-NrzItud0/：组pending屏蔽/查询/解除屏蔽、SIGSTOP全组停止/单次wait事件、SIGCONT恢复及SIGKILL回归 |
| E82 | logs/run/smoke-docker-riscv-qemu-L1rVLbrD/ 与 logs/run/smoke-docker-loongarch-qemu-io4i6gO1/：同组线程等待并回收另一成员创建的普通子进程，双架构四核集成回归 |
| E83 | logs/run/smoke-docker-riscv-qemu-8UvRnHXz/ 与 logs/run/smoke-docker-loongarch-qemu-ZaU8SNiU/：多成员exec错误分类、有效候选准备后回滚与双架构四核集成回归 |
| E84 | logs/run/smoke-docker-riscv-qemu-k1udvzST/ 与 logs/run/smoke-docker-loongarch-qemu-yMNpRvOS/：映射写回/销毁接口拆分后的双架构四核 `linux_task,linux_signaltest,usertests -q` 兼容性回归 |
| E85 | logs/run/smoke-docker-riscv-qemu-mVh9VkcF/ 与 logs/run/smoke-docker-loongarch-qemu-IuRPe0YP/：exec PREP发布门闩改动后的双架构四核 `linux_task,linux_signaltest,usertests -q` 兼容性回归；未覆盖定向exec/clone并发竞态 |
| E86 | logs/run/smoke-docker-riscv-qemu-uV1dpKV8/ 与 logs/run/smoke-docker-loongarch-qemu-xapTqcfZ/：QUIESCE checkpoint/阻塞syscall重启原语后的双架构四核构建及 `linux_task,linux_signaltest,usertests -q` 兼容回归；exec尚未接入该路径 |
| E87 | logs/run/smoke-docker-riscv-qemu-HUa0urxQ/ 与 logs/run/smoke-docker-loongarch-qemu-0yvgloKM/：非leader线程成功exec并验证TGID/TID与PPID移交，`linux_run`退出码为0；双架构四核 `linux_task,linux_signaltest,usertests -q` 集成回归 |
| E88 | logs/run/smoke-docker-riscv-qemu-ixJgbn6k/ 与 logs/run/smoke-docker-loongarch-qemu-PlqldOdB/：线程组leader已退出后，存活非leader成功exec；验证 `de_thread_dead_leader` 标记、原父进程wait状态为0及 `linux_run` 退出码为0 |
| E89 | logs/run/smoke-docker-riscv-qemu-xVGxOnEy/ 与 logs/run/smoke-docker-loongarch-qemu-K60lviTN/：`XV6_MMAP_FAULT=once` 私有构建注入首次共享映射写回EIO；`linux_task exec-rollback`验证exec返回EIO、peer从阻塞read恢复、旧映射可用、后续munmap写回和文件读回成功。不是产品构建测试 |
| E90 | logs/run/smoke-docker-riscv-qemu-ORjrvrrd/ 与 logs/run/smoke-docker-loongarch-qemu-tcaTkDcQ/：当前源码注入关闭的默认构建，双架构四核 `linux_task,linux_signaltest,usertests -q` 回归 |
| E91 | logs/run/smoke-docker-riscv-qemu-AdGIMGCx/ 与 logs/run/smoke-docker-loongarch-qemu-ewkW3SCQ/：parent-TID标记选择私有调度切点，使THREAD候选在准备完成后遇到exec PREP门闩；断言clone返回EAGAIN且候选未运行/未写child TID，exec共享映射写回注入EIO后peer恢复并保留旧组 |
| E92 | logs/run/smoke-docker-riscv-qemu-s3V3hBm1/ 与 logs/run/smoke-docker-loongarch-qemu-mOejrRpJ/：当前源码关闭私有fault/hook的默认构建，双架构四核 `linux_task,linux_signaltest,usertests -q` 回归 |
| E93 | logs/run/smoke-docker-riscv-qemu-f3Jf7M0P/ 与 logs/run/smoke-docker-loongarch-qemu-UIcHMXbh/：当前源码 `XV6_MMAP_FAULT=once` 私有构建重跑 `linux_run /linux_task exec-race`，双架构均输出 `PASS exec_clone_race_rollback` 且guest退出码为0；每份快照含源码SHA256、镜像ID、命令与guest结果 |
| E94 | logs/run/smoke-docker-riscv-qemu-j7nRZI6R/ 与 logs/run/smoke-docker-loongarch-qemu-sdUM29Sh/：`XV6_MMAP_FAULT=four`私有构建重复四轮受控clone发布/exec回滚；每轮均完成EIO、候选撤销、旧组恢复、munmap及文件读回，guest退出码为0 |
| E95 | logs/run/smoke-docker-riscv-qemu-JSzqx4Eh/ 与 logs/run/smoke-docker-loongarch-qemu-ORxrgKYp/：新私有故障模式代码对应的默认无注入双架构四核`linux_task,linux_signaltest,usertests -q`集成回归 |
| E96 | logs/run/smoke-docker-riscv-qemu-Z8WQQy55/ 与 logs/run/smoke-docker-loongarch-qemu-7qI0u8fu/：固定seed伪随机yield延迟（0—15次、至少8档）下16轮受控exec/clone发布竞态与写回EIO回滚；两架构guest均以0退出，每轮验证候选不发布、旧组恢复、文件读回与映射清理 |
| E97 | logs/run/smoke-docker-riscv-qemu-ayEf0s04/ 与 logs/run/smoke-docker-loongarch-qemu-Fm3AVl2H/：E96代码后的默认无注入双架构四核`linux_task,linux_signaltest,usertests -q`集成回归 |
| E98 | logs/run/smoke-docker-riscv-qemu-HGi8EffG/ 与 logs/run/smoke-docker-loongarch-qemu-oGNFyOJA/：多成员子组中exec worker就绪后，外部父进程触发SIGSTOP并收WUNTRACED事件、SIGCONT并收WCONTINUED事件，再放行exec/clone写回失败回滚竞态；双架构guest通过。STOP/CONT不在QUIESCE内部并发注入 |
| E99 | logs/run/smoke-docker-riscv-qemu-M7kNwPKj/ 与 logs/run/smoke-docker-loongarch-qemu-JR7f7xsK/：E98代码后的默认无注入双架构四核`linux_task,linux_signaltest,usertests -q`集成回归 |
| E100 | logs/run/smoke-docker-riscv-qemu-VZkWSdes/ 与 logs/run/smoke-docker-loongarch-qemu-TpErIfDe/：私有QUIESCE屏障通知外部父组，父组仅在全部peer静止后发送SIGSTOP并确认；exec继续遇写回EIO、回滚并唤醒peer，随后验证WUNTRACED、SIGCONT/WCONTINUED及子组正常退出。guest日志含`exec_quiesce_reached`和`PASS exec_clone_race_stop_in_quiesce`，退出码0 |
| E101 | logs/run/smoke-docker-riscv-qemu-ISvjQjv5/ 与 logs/run/smoke-docker-loongarch-qemu-MiuxqVZ4/：E100代码后的默认无注入双架构四核`linux_task,linux_signaltest,usertests -q`集成回归 |
| E102 | logs/run/smoke-docker-riscv-qemu-x8NS4pTe/ 与 logs/run/smoke-docker-loongarch-qemu-5nFoDDL1/：加入私有QUIESCE barrier后的当前源码重跑16轮固定seed伪随机yield exec/clone回滚压力，两架构均覆盖至少8种延迟档位并以guest退出码0结束 |
| E103 | logs/run/smoke-docker-riscv-qemu-I8ZCzOkp/ 与 logs/run/smoke-docker-loongarch-qemu-U8J0MoKl/：屏障确认exec仍在QUIESCE后，父进程依次发送SIGSTOP、SIGCONT，再确认并放行；`WNOHANG|WUNTRACED`轮询确认没有停止事件，写回EIO回滚后子组正常退出。guest含`PASS exec_clone_race_cont_in_quiesce`且退出码0 |
| E104 | logs/run/smoke-docker-riscv-qemu-G3rt1xpm/ 与 logs/run/smoke-docker-loongarch-qemu-Rln4ARIb/：E103代码后的默认无注入双架构四核`linux_task,linux_signaltest,usertests -q`集成回归 |
| E105 | logs/run/smoke-docker-riscv-qemu-kIHNTXUS/ 与 logs/run/smoke-docker-loongarch-qemu-tmLB2UgO/：仅启用QUIESCE测试屏障、不注入写回故障；全部peer静止时父进程发SIGKILL并放行exec，验证线程组以signal 9退出且只可wait/reap一次；双架构guest通过 |
| E106 | logs/run/smoke-docker-riscv-qemu-pjrc6XeB/ 与 logs/run/smoke-docker-loongarch-qemu-ALZQBnTw/：E105代码后的默认无注入双架构四核`linux_task,linux_signaltest,usertests -q`集成回归 |
| E107 | logs/run/smoke-docker-riscv-qemu-GY87J7Lx/ 与 logs/run/smoke-docker-loongarch-qemu-afN6JOwF/：在exec QUIESCE屏障等待外部确认时向线程组发SIGUSR1，再放行并注入exec写回EIO；失败后原自定义handler仍有效且只执行一次，被中断peer恢复，线程组正常退出；双架构guest退出0 |
| E108 | logs/run/smoke-docker-riscv-qemu-kFhIo4eJ/ 与 logs/run/smoke-docker-loongarch-qemu-EWlJ6P6d/：E107代码后的默认无注入双架构四核`linux_task,linux_signaltest,usertests -q`集成回归 |
| E109 | logs/run/smoke-docker-riscv-qemu-wn153rIW/ 与 logs/run/smoke-docker-loongarch-qemu-NDikec0v/：仅启用私有QUIESCE屏障的`exec-race-signal-success`；全部peer静止后向旧组leader发送SIGUSR1，非leader exec成功并退休leader，父进程最终观察到signal-10状态。两架构专项通过，guest均输出`PASS exec_clone_race_signal_success`；两份输入清单SHA-256相同，为`267e174ea6c4d57216ed2cdd490b5085fb2d6b63d70a9b60d9da1d9b9cc2c6f1`，Docker镜像ID均为`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`。 |
| E110 | logs/run/smoke-docker-riscv-qemu-TakWNZAX/ 与 logs/run/smoke-docker-loongarch-qemu-8NJ6sAPJ/：f29dd93代码后的默认无注入四核`linux_run /linux_task,linux_run /linux_signaltest,usertests -q`回归，两架构三项全部通过；源码清单SHA-256为`267e174ea6c4d57216ed2cdd490b5085fb2d6b63d70a9b60d9da1d9b9cc2c6f1`，Docker镜像ID同E109。 |
| E111 | logs/run/smoke-docker-riscv-qemu-z2SPNtqy/ 与 logs/run/smoke-docker-loongarch-qemu-STO6WyMJ/：仅启用私有QUIESCE屏障，连续运行`exec-race-signal-success`与`exec-race-stop-success`；SIGUSR1穿过成功de_thread后以signal-10退出，SIGSTOP场景验证exec后WUNTRACED、SIGCONT后WCONTINUED及最终退出0，检查TGID/TID/父关系。两架构均通过；输入清单SHA-256为`ef386f471f12fd60bc6efba8787e5e620fdc89e568ed6f8b84d2d2bb6bb3c4a0`，Docker镜像ID均为`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`。 |
| E112 | logs/run/smoke-docker-riscv-qemu-D1WDhuYN/ 与 logs/run/smoke-docker-loongarch-qemu-moH5UZJE/：3d6af86代码后的默认无注入四核`linux_run /linux_task,linux_run /linux_signaltest,usertests -q`回归，两架构三项全部通过；源码清单SHA-256及Docker镜像ID同E111。 |
| E113 | logs/run/smoke-docker-riscv-qemu-c07H5eQQ/ 与 logs/run/smoke-docker-loongarch-qemu-Zq1Rl6Yb/：仅启用QUIESCE屏障，连续运行SIGUSR1成功迁移、SIGSTOP成功exec后父进程停止/继续回收、QUIESCE内STOP再CONT后成功exec且无停止事件三个场景；双架构全部通过。源码清单SHA-256为`903257de476e0e5a71671b9982412700f40e22723b9c790cb246fe8b78a3513f`，Docker镜像ID均为E111记录的固定镜像。 |
| E114 | logs/run/smoke-docker-riscv-qemu-3wdrv9xv/ 与 logs/run/smoke-docker-loongarch-qemu-kqQuIYbS/：c2d7a7c代码后的默认无注入四核`linux_run /linux_task,linux_run /linux_signaltest,usertests -q`回归，两架构三项全部通过；源码清单SHA-256及Docker镜像ID同E113。 |
| E115 | logs/run/smoke-docker-riscv-qemu-i9867DLa/ 与 logs/run/smoke-docker-loongarch-qemu-Nn4V52Fp/：仅启用QUIESCE屏障，同一源码快照连续运行SIGUSR1、exec后SIGSTOP/CONT、QUIESCE内STOP/CONT取消和SIGTERM四种成功exec场景；两架构全部通过，SIGTERM以signal-15状态结束。源码清单SHA-256为`5217f642c2e04c427c3c9ca058b347b931f97d218cf79d58762af10b887a3e34`，Docker镜像ID均为固定镜像`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`。 |
| E116 | logs/run/smoke-docker-riscv-qemu-RejpZOyC/ 与 logs/run/smoke-docker-loongarch-qemu-1a6DjXFb/：686f504代码后的默认无注入四核`linux_run /linux_task,linux_run /linux_signaltest,usertests -q`回归，两架构三项全部通过；源码清单SHA-256及Docker镜像ID同E115。 |
| E117 | logs/run/smoke-docker-riscv-qemu-ATKEnqTP/ 与 logs/run/smoke-docker-loongarch-qemu-mAzgBqQR/：`XV6_MMAP_FAULT=barrier`仅测试构建在QUIESCE与COMMIT后提供分阶段屏障；精确COMMIT屏障后发SIGKILL并放行，父进程观察signal-9且第二次wait为ECHILD；同批重跑QUIESCE SIGKILL、SIGUSR1/SIGTERM迁移及STOP/CONT成功提交场景。双架构全部通过；源码清单SHA-256为`f8be5b68f0885039e1d7a29529e511ebce28a782f732bd65226d2c7bed70ed35`，镜像ID为固定测试镜像。 |
| E118 | logs/run/smoke-docker-riscv-qemu-VRwl1NxZ/、logs/run/smoke-docker-loongarch-qemu-AdooFoun/、logs/run/smoke-docker-riscv-qemu-xjpWbjD8/ 与 logs/run/smoke-docker-loongarch-qemu-SO9uucTG/：`XV6_MMAP_FAULT=once`分别独立启动`exec-race`和`exec-rollback`，避免一次性EIO预算被前一个场景消费；两架构四份guest均通过。源码清单SHA-256及镜像ID同E117。 |
| E119 | logs/run/smoke-docker-riscv-qemu-ycXSo8Zm/ 与 logs/run/smoke-docker-loongarch-qemu-wrZbEH7B/：eeeb624代码后的默认无注入四核`linux_run /linux_task,linux_run /linux_signaltest,usertests -q`回归，两架构三项全部通过；源码清单SHA-256及镜像ID同E117。 |
| E120 | logs/run/smoke-docker-riscv-qemu-mM1l3CAW/ 与 logs/run/smoke-docker-loongarch-qemu-zluJwuQT/：同一源码快照分别运行`exec-race-cleartid`、COMMIT后SIGKILL、SIGUSR1/SIGTERM及STOP/CONT成功exec场景；clear-child-TID位于仅由旧mm映射的共享文件页，成功de_thread后从文件重新读取为0。双架构全部通过。源码清单SHA-256为`f6ff435af902cbe47f3d5e16c19695e209153f9280f46070467a5ec3b66476d8`，Docker镜像为固定测试镜像`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`。 |
| E121 | logs/run/smoke-docker-riscv-qemu-yFFhuCqK/、logs/run/smoke-docker-loongarch-qemu-hrCj9L8f/、logs/run/smoke-docker-riscv-qemu-5ZBI8LL6/ 与 logs/run/smoke-docker-loongarch-qemu-7t6nBRAC/：`XV6_MMAP_FAULT=once`分别独立验证`exec-rollback`与`exec-race`写回EIO回滚，clear-child-TID原值在失败后保持并可再次写回；四份guest均通过。源码清单SHA-256及镜像ID同E120。 |
| E122 | logs/run/smoke-docker-riscv-qemu-SCSxOsfX/ 与 logs/run/smoke-docker-loongarch-qemu-JZsifTkI/：E120代码后的默认无注入四核`linux_run /linux_task,linux_run /linux_signaltest,usertests -q`集成回归，两架构三项全部通过；源码清单SHA-256及Docker镜像ID同E120。 |
| E123 | logs/run/smoke-docker-riscv-qemu-oRTW68N9/ 与 logs/run/smoke-docker-loongarch-qemu-tsHlC5zl/：`linux_task`定向集成覆盖CLONE_THREAD上的FUTEX_WAIT_PRIVATE/FUTEX_WAKE_PRIVATE、值不匹配的EAGAIN、未对齐地址EFAULT，以及线程退出清零child-TID并通过共享key唤醒WAIT；两架构guest均通过。源码清单SHA-256为`d1c9d91e0305cce337747172a161d70d2b8e3e04003a4484e932dc51f37c0d33`，Docker镜像为固定测试镜像`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`。 |
| E124 | logs/run/smoke-docker-riscv-qemu-B3ctmUC6/ 与 logs/run/smoke-docker-loongarch-qemu-jcPjpdv1/：E123代码后的默认无注入四核`linux_run /linux_task,linux_run /linux_signaltest,usertests -q`集成回归，两架构三项全部通过；源码清单SHA-256为`03720a2cc00251bdf7fecfe1cd550eeba1eacb6292c56ac58c1b905df5b3221f`，Docker镜像ID同E123。 |
| E125 | logs/run/smoke-docker-riscv-qemu-gqkPAhjI/ 与 logs/run/smoke-docker-loongarch-qemu-LaUFQ4b4/：`linux_task`定向集成覆盖FUTEX_WAIT_BITSET空超时（含PRIVATE与CLOCK_REALTIME flags）、WAKE_BITSET不匹配/匹配掩码、非空timeout明确返回ENOSYS、零bitset返回EINVAL；双架构通过。源码清单SHA-256为`90de5196312d3120af0ae5d8bb2c0d9a864b1271e3b1c02823ed163fdd76c0f2`，Docker镜像为固定测试镜像`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`。 |
| E126 | logs/run/smoke-docker-riscv-qemu-9L1fDzdV/ 与 logs/run/smoke-docker-loongarch-qemu-FOs3cT56/：`linux_task`定向集成覆盖FUTEX_WAIT相对monotonic超时、WAIT_BITSET绝对monotonic与CLOCK_REALTIME超时、期限等待后ETIMEDOUT、非法timespec EINVAL及坏timeout指针EFAULT；timer为最近futex期限提前编程硬件时钟，到期扫描后直接唤醒，无等待循环轮询。双架构通过。源码清单SHA-256为`dd75e2738ef675b9e65b7de20cde240d9c875c74c8aeb9c8a6648c135070a118`，Docker镜像为固定测试镜像`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`。 |
| E127 | logs/run/smoke-docker-riscv-qemu-aUtrNKyr/ 与 logs/run/smoke-docker-loongarch-qemu-Nuqk6nGk/：E126代码后的默认无注入四核`linux_run /linux_task,linux_run /linux_signaltest,usertests -q`集成回归，两架构三项全部通过；源码清单SHA-256及Docker镜像ID同E126。 |

后续每次正式验收更新对应身份、日期、源码、环境及真实退出，未运行没有通过率；
纯文档整理不使产品实测失效。线上回执单列，不用本地重放覆盖；各套件与项目回归不混分母。
下一步范围见[计划](../plans/f7ly-followup-implementation.md)，阶段总结见[入口](../plans/README.md)。
