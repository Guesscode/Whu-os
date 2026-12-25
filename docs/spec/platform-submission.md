# GitLab 平台提交契约

关联：[阶段总结](../plans/README.md)、[兼容性决策](../adr/0006-linux-compatibility.md)。
外部依据见[官方平台提交要求原文与来源核对](official-platform-submission-requirements.md)，
其中区分官方指南、平台截图补充和实际运行参数。
本次目标是让平台真正加载内核、运行已支持测试和收到结果；不等于完整 Linux 兼容。

## 构建与交付

平台在仓库根目录执行 `make all`，离线构建四个文件：

| 文件 | 内容 | 平台用途 |
| --- | --- | --- |
| `kernel-rv` | RISC-V ELF64，machine=243 | RV `-kernel` |
| `kernel-la` | LoongArch ELF64，machine=258 | LA `-kernel` |
| `disk.img` | RV 163MiB MBR辅助盘：原生v3 p1含用户程序、FAT16 p2、128MiB ext4 p3 | RV 第二块盘 x1 |
| `disk-la.img` | LA同布局辅助盘，含对应架构用户程序 | LA 第二块盘 x1 |

产物从 `build/submission/<profile>/` 导出；每次复制当前构建结果，不能靠旧同名文件。
源码无需 `.git` 或其他隐藏目录，不提交预编译二进制。`make build` 继续输出
`build/<profile>/` 的交互模式，进入 shell，保留已有开发测试入口。
提交镜像的原生用户 ELF 在链接时省去 DWARF 调试段，为 p1 上的真实测例写入保留数据块。
原生入口、可装载段及辅助盘分区几何沿用相同构建契约。

安装`linux_libctest`时（包含`make all`）同时从`user/runtime/gcc-unwind/`固定上游源码
离线构建真实C展开资源，作为独立mkfs输入放入原生p1的`/libgcc_s.so.1`。
默认未安装该launcher的交互盘不新增该依赖；四个导出产物和分区几何保持不变。
编译使用独立Linux GCC用户ABI参数（RV/LA均lp64d），不经过原生程序改ELF OSABI的规则。
源码/许可、构建脚本、实际工具及ABI摘要纳入缓存身份；失败或损坏缓存不得被mkfs消费。
提交构建兼容 Python 3.8。展开库脚本按块计算文件的 SHA-256，并在解析符号链接后检查源码路径。
用 Python 3.8.20 在比赛工具链镜像中从干净源码执行 `make all`，两个架构均生成了内核和辅助盘。
两个架构的 `--tool-id` 均与原脚本在 Python 3.12 下的结果相同，随后增量构建的四个产物散列也与首次构建一致。

构建 `libgcc_s.so.1` 时，以交叉编译器报告的 DWARF 寄存器布局选择展开列映射。RV 已验证的
`__LIBGCC_DWARF_FRAME_REGISTERS__` 值为 66（直接映射）和 129（含 VLENB 映射及按需读取），
两者的信号返回列为 64、栈指针列为 2。其他 RV 布局会报出实际值并终止构建。LA 沿用直接映射。
编译器缺少 CIE 数据对齐因子宏时，脚本用目标 `readelf` 读取同一编译器生成的探针 ELF，
取其中唯一的数据对齐因子。构建记录保存所选布局及探针实际取得的值。
用 RV GCC 12.3 和 13.3 分别执行干净的 `make all`，两次均生成四个提交产物。GCC 12.3 探得的数据对齐因子为
`-4`。在 WHU-OS 上，RV（GCC 12.3）和 LA（GCC 13.2）均通过官方盘 glibc 动态
`pthread_cancel`、`pthread_exit_cancel`。RV GCC 13.3 和 LA GCC 13.2 产出的展开库与修复前逐字节一致。
该资源只提供GCC C展开/personality接口，不宣称完整算术libgcc或C++运行库；来源与许可见
[固定源码清单](../../user/runtime/gcc-unwind/SOURCE.json)。本轮新资源的最终实测仍查状态表。

包含 `linux_libctest` 的构建使用 `localedef`，从随仓库发布的 locale 文本和 UTF-8 字符映射
离线生成标准小端 `C.UTF-8` 归档。校验源码后，构建将 emoji 转写规则临时转换成 2.35 和 2.39
均支持的 Unicode 符号写法，继续校验原定归档散列，再将 gzip 包安装到
辅助盘 p1 的 `/locale.gz`。提交入口在 glibc 整套运行前创建专用目录，挂载辅助 p3，由盘内
BusyBox 解包到 RV 的 `/usr/lib/locale/locale-archive` 或 LA 的 `/usr/lib64/locale/locale-archive`。
已有挂载目录或同名归档会使准备失败。后代关闭后按对象身份清理归档并卸载 p3，再交给后续套件。
[数据来源与离线构建](../../user/runtime/glibc-locale/README.md) · [双架构原用例对照](official-test-status.md#libctest-identity-locale)

LA 辅助盘名称按用户提供的平台示例使用 `disk-la.img`。重新提交时应在实际 QEMU
日志确认平台收集了第二块盘；不能只上传内核而遗漏构建生成的辅助盘。

## 磁盘和设备

提交模式：官方未分区 ext4 为 x0，自带原生盘为 x1。日常模式保持原生 x0、官方 x1。
通过编译期 `PLATFORM_SUBMISSION` 选择两个明确配置，不扫描猜测磁盘角色。
官方ext4仍只读；写入沿用原生upper，另提供受限真实FAT16及辅助p3可写ext4 mount。
libcbench启动器使用独占`/tmp`挂载p3；默认接线的实际验收状态见统一测试表。辅助盘分区和逻辑设备身份见
[挂载契约](mount-resources.md)，不能把默认/dev/vda2当成字符串别名或虚构设备。

平台官方盘没有 `readonly=on`；驱动的“只读访问”不要求设备本身设置 RO feature，
只提交 IN 请求。可写原生驱动仍拒绝只读设备。RV 同时接受 MMIO 1/2：平台默认
legacy 通过 PFN 和连续队列定位，日常 modern 继续使用独立 desc/avail/used 地址。
LA 仍通过 PCI capability 配置队列。

## 自动执行

提交 init 打开控制台，启动 `contest`。runner 按 `pre-20250615` 官方磁盘中
`/{musl,glibc}/basic/run-all.sh` 的顺序执行各 32 项。每项通过既有 `basic_prep`
切换工作目录，再执行磁盘里的真实 ELF；不生成测试成功内容。

组标记与对应 `basic_testcode.sh` 一致，例如：

```text
#### OS COMP TEST GROUP START basic-musl ####
Testing brk :
contest: start /musl/basic/brk
（真实测试程序输出）
contest: end /musl/basic/brk exit=0
...
#### OS COMP TEST GROUP END basic-musl ####
```

随后运行`basic-glibc`，再由`linux_suite musl/glibc`依次执行两份盘内原样BusyBox脚本；
本组cwd/PATH和真实ls/sleep链接安装由用户启动器负责，脚本自己打印busybox-libc组标记。
每组240秒watchdog，原shell退出码与自有false/追加/后台/回收专项分别输出。
随后由`linux_lua musl/glibc`运行原样Lua九项脚本及独立补充语义，每组180秒watchdog；
/bin/busybox普通链接由启动器按libc创建/核对/回收，原盘及脚本不改。
随后由`linux_libctest <libc> suite`执行各组原`libctest_testcode.sh`，通过同libc的
`busybox ash`执行原run-static.sh→run-dynamic.sh（107+110次），实际dispatcher/applet写入
协议。LA盘内`sh`选hush且无无shebang回退，不能用它的零退出或其他架构成绩填补未运行。
glibc族调用统一预检持久根库的文件身份、ELF架构及ABI，并准备默认搜索路径的普通链接：
RV为`/lib/libgcc_s.so.1`，LA为`/usr/lib64/libgcc_s.so.1`，都指向`/libgcc_s.so.1`。
错误资源不启动原程序；正确已有对象只借用，自建对象在子代闭合后按身份核对逆序清理，
持久根库始终保留。身份被替换时拒删；未知活后代仍defer，不新增自动补清理队列。
该namespace合同限当前私有单工作负载VM，不承诺与任意外部重命名竞争时的原子删除。
完整组watchdog为1800秒，原runtest每项5秒不变。启动门闩保证watchdog先建立再运行launcher；
完整组使用有界多轮/proc快照确认新增后代已经退出/成为已关闭资源的Z，遇活任务、
读取失败、容量上限或未稳定即defer并中止剩余提交，不沿用固定五项的继承fd假设。
`exit=0` 仅是子进程退出码，本地还检查用例内容；不能当作
测试一定通过。非零退出继续下一项；basic每项约30秒超时后停止本轮，明确剩余项未运行。
当前没有进程组kill，任何组超时即终止本轮并关机，不在未知残余后代仍运行时继续测试。
已知 basic 的正常路径会等待自己的子进程；runner 没有为任意未知测试提供通用的
后代进程隔离机制，也不据此自动扩大到其他套件。

libctest之后串行执行`linux_libcbench musl/glibc`：父进程独占mkdir `/tmp`并记录底层
目录身份，真实挂载`/dev/vda3`，再fork，以同libc静态BusyBox ash执行原
`libcbench_testcode.sh`，cwd为`/<libc>`、PATH为`/<libc>`、LC_ALL=C。
已有`/tmp`（含目录/文件/软链接）一律拒绝，不能隐藏、借用或删除别人的对象。
原脚本退出后沿用有界多轮/proc确认新增后代资源已关闭，才核验挂载根、真实卸载、
核验底层目录dev/ino/type后删除自建空目录；未知后代defer，卸载或身份失败保留现场。
原脚本和27次RUN的工作量不变，整组watchdog600秒，不套用libctest逐项5秒预算。
任意launcher非零或超时均中止本轮并关机，不继续下一组。以上闭合依赖当前私有VM、
稳定native父进程/watchdog及单工作负载，不承诺对任意外部rename的原子删除。
host按固定四份ELF/BusyBox/脚本SHA及P4指令审计身份核对27标签/正计时、组序及清理协议；
输入变化要求重做审计。输出完成不等于创建量/实际IO完成，二者由私有诊断另外核验。
`smaps`未支持，virt/res/dirty的0不作为测量。服务器总时限未有数值证据；项目host每架构
4200秒窗口只用于本地验证，不能据此宣称线上预算充足。

libcbench之后串行执行`linux_iozone musl/glibc`。启动器独占新建`/iozone-stage`，
拒绝覆盖已有路径或非空p3；只在独占空卷复制本组原iozone、BusyBox、脚本与libc/loader，
O_EXCL创建后核对权限、长度及逐字节回读。随后卸下staging，准备真实musl解释器链接，
把同一卷挂到原`/<libc>`目录，以原BusyBox ash、cwd/脚本/8个argv执行；PATH和LD_LIBRARY_PATH
分别指向该组原目录与lib目录。已有正确解释器链接只借用，错误链接保留并失败。
原首项4MiB和后续4进程×1MiB、1KiB记录及stonewall均不改；每组1800秒watchdog。
完成后先证明新增后代已关闭资源，再按dev/ino/type只清理本轮拥有的复制资源、数据文件、
解释器别名和staging，检查卷只余原lost+found并真实卸载；失败或未知后代即中止剩余提交。
该租约/删除合同仍限私有串行VM，不提供任意外部rename下的原子清理。
host固定四组合原输入SHA、架构/PT_INTERP，逐行核对8个argv、阶段、完成标记与清理顺序。
四个原ELF未编入11/12向量模式：末项只回退普通写入，严格保留unsupported，不能算8/8。
默认stonewall允许最小吞吐/传输为0；输出完整不代表每个worker均传完1MiB，也不代表性能增益。
本地每架构4200秒外层窗口保持，原程序与libctest预算不变；服务器总时限仍无数值来源。

init 在 runner 结束后 `sync()` 并调用原生 poweroff：RV 使用 SBI SRST，LA 使用
QEMU GED，只允许 PID 1。GitLab `whu-os` 默认依次运行 basic、BusyBox、Lua、libctest、
libcbench、iozone、iperf、netperf、LTP、lmbench 和 cyclictest，各组先 musl 后 glibc。
结束汇总记录每个套件的实际组数，默认轮中的 LTP、lmbench 和 cyclictest 分别记录
`ltp-groups=2 lmbench-groups=2 cyclictest-groups=2`。
其中nonzero统计launcher/原生子程序退出，不表示全部libctest断言通过：原runtest在Pass
时也exit1，原top脚本最后echo仍可返回0。host对全部217身份的START/END/Pass/FAIL、
正文与控制记录严格判断，分别报告harness_status和functional_status；任一真实FAIL
仍使严格平台driver非零；iozone原向量模式不支持也保持非零，不为暂缓socket或原资源限制改成skip/PASS。
当前完整结果和源码绑定见[阶段总结](../plans/README.md)及
[状态表](official-test-status.md)，不是全套libctest已通过声明。

### 网络测试

辅助盘安装 `linux_netbench`。iozone 清理后，runner 依次执行
`iperf-musl`、`iperf-glibc`、`netperf-musl`、`netperf-glibc`。
两套同步启动器使用原盘的组名、场景边界、程序和客户端参数。iperf 每场 2 秒，
前台服务端每次监听就绪后放行对应客户端。netperf 等待前台 netserver 首次监听，
再串行执行五个原 1 秒场景。两者只使用客体回环地址。

每组有 45 秒执行预算、6 秒有界回收观察及 55 秒外层看门狗。
监听、argv、真实退出及清理记录写在计分组外。host 核对原输入散列、逐场流量、
退出码和资源闭合。若启动、运行、清理或记录写入失败，runner 中止后续组，由 init 关机。
旧候选与新整机状态见[NET4 默认网络入口](../plans/loopback-network-public-integration.md#net4-default-network)。

### LTP 提交范围

`linux_ltp` 按官方盘 `runtest/syscalls` 的顺序执行审核过的 337 条原命令。
构建从源码清单生成启动器的参数和时限表。启动前逐条核对盘上的名称和参数，串口保留
原 ELF 的断言、实际退出状态及装载失败的 errno。用例沿用原时限，超时后向直系子进程
及遗留后代发送 SIGKILL。两秒回收期限耗尽时可使用每组共享的六秒回收余量。

每组独占辅助盘 p3，并提供私有 `TMPDIR`。确认后代结束后，启动器的清理子进程核对
目录设备及 inode，按目录描述符删除本组目录，再核对 p3 根目录并卸载。清理子进程向
监督者报告已完成的删除，超过 15 秒没有进展即触发超时。持续推进时可使用组内剩余时间，
最长清理 60 秒，并预留回收及卸载时间。构建核算各用例时限、回收时间和 15 秒清理预算，
337 项的最坏预算为 4178 秒，组看门狗为 4180 秒。从 265 项扩展的 72 条命令各使用
8 秒用例时限和 2 秒回收预算。原 265 项保留相同参数、相对顺序及单项时限。
glibc 组临时在官方动态加载器的默认目录提供官方 `libc.so.6` 的别名，供替换环境的子进程使用。
启动器确认后代结束后核对设备、inode 和链接目标，清理本组创建的别名。回收状态无法确认时
停止后续组，由 init 同步并关机。

### lmbench 提交入口

普通 `make all` 在辅助盘安装 `linux_lmbench` 和源码构建的 `lmbench_hello`，
在 LTP 后串行运行 musl、glibc 盘内原脚本。独立诊断可用 `WHU_SUBMISSION_LMBENCH=0`
关闭本组。构建在各架构的 `run.conf`
写入生效的 `SUBMISSION_LMBENCH`，Docker 验收入口将同一开关传给构建和验收器。

每个 launcher 有 3600 秒客体看门狗，超时或退出非零时停止后续组，由 init 同步并关机。
每组重新取得 p3 和辅助路径，检查独占卷及清理回执，沿用
[LM4 运行契约](workload-probes.md#lm4-optional-runner)。
正常 runner 汇总在 `ltp-groups=2` 后带有 `lmbench-groups=2`。

使用相同 Docker/QEMU 配置运行 `WHU_SUBMISSION_LMBENCH=1 bash scripts/boot/docker-submission.sh`。
验收记录原盘脚本、ELF 和 24 个 argv，逐组核对 24 条负载输出、36 个计分字段、
外层运行顺序、看门狗 tick、后代闭合和清理。原串口及保护故障诊断完整保存。
输出覆盖、独立诊断验证的工作量和平台实际得分分别记录。
`qemu-runtime.json` 记录 QEMU 墙钟时间和退出状态。每架构本地验收仍为 4200 秒。
观察上限为基本窗口加已启用套件的组看门狗总量。lmbench 另加 7200 秒，
LTP 和 cyclictest 的观察上限按两种 libc 各加一个 LTP 组看门狗和 225 秒 cyclictest
看门狗计算。超出验收窗口后继续保存证据，验收判为失败。
正式启用的条件见[阶段计划](../plans/lmbench-original-workload.md#lm4-entry-candidate)。
默认八套件后的双架构本地预算与字段覆盖见[同源码联合轮](official-test-status.md#integrated-lmbench-20261128)。
GitLab 十一套件恢复候选的预算与字段覆盖见[单核 sysinfo 纳入后的联合复验](official-test-status.md#单核-sysinfo-纳入后的联合复验)。

### cyclictest 提交入口

`linux_cyclictest` 在 lmbench 后执行官方盘原脚本，保留有压力和无压力的 1、8 线程场景、
原亲和性和实时优先级、hackbench 启动时序和原 SIGINT。启动器独占使用 p3，下一组开始前确认
进程及盘面回收。脚本退出和实际采样分开核对。需要强制回收时在同一个有界窗口内
终止并等待脚本和遗留后代，随后核对并清理工作目录。225 秒组看门狗保持，严格验收
报告实际采样失败和回收情况。回收无法确认时结束本轮并由 init 关机。

初赛 LA musl 的 `sched_getscheduler` 和 `sched_getparam` 在库内直接返回 ENOSYS，
导致原 cyclictest 在创建采样线程前结束。LA 的辅助盘从 `user/linux_sched.c` 构建
`/linux-sched.so`。cyclictest 和 LTP 的 LA musl 启动环境通过 `LD_PRELOAD`
加载它，由原 libc 的 `syscall()` 将四个调度查询与设置函数转发给内核，并设置
`errno`。其中 `sched_setparam`（118）在目标任务锁内保留原调度策略。工作量、参数、
原动态加载器与 libc 均来自初赛只读盘。运行环境的来源见
[BoaROS 初赛启动脚本](https://gitlab.eduxiji.net/T2026104879913135/boaros/-/blob/3b7d665eb683a9421f1b77556c1b12c5760e73ff/tests/oscomp/init.sh#L53-102)。
[LA musl 故障定位与原盘复测](la-musl-cyclictest.md)

### 提交模式的 syscall 诊断

`PLATFORM_SUBMISSION` 构建不打印未实现 Linux syscall 的通用诊断，避免动态装载器
调用在真实测例正文中插入额外行；交互构建仍保留该诊断。分派和错误语义不变：
未实现调用一律返回 `-38`（ENOSYS），不按测例名称、路径或 syscall 号码选择静默。
测例自身输出、runner 退出状态以及内核故障诊断保持原有路径。

提交验收还须检查 `execve` 的有序正文，而不能只依赖本地 basic 验证器搜索成功文本。
该检查对应已核对版本的官方断言，不表示执行了服务器完整评分流程或获得新平台分数。

## Docker 复现

```sh
bash scripts/boot/docker-submission.sh \
  /path/to/oscomp-preliminary-riscv64.img \
  /path/to/oscomp-preliminary-loongarch64.img
```

WSL 可设置 `DOCKER_BIN` 指向 Docker Desktop 客户端。无法直接 bind WSL 路径时，
使用现有运行器相同的 `DOCKER_TEST_VOLUMES_FROM` 和 `DOCKER_TEST_IMAGE_DIR`。
可选 `SUBMISSION_QEMU_VOLUME` 挂到 `/submission-qemu`；通过 `QEMU_RISCV`、
`QEMU_LOONGARCH` 指定其中的二进制，用于核对平台 QEMU 9.2.1。

脚本执行源码私有快照、无隐藏目录的 `make all`、增量构建、ELF/导出散列检查，
以平台单核/1 GiB、磁盘顺序、网络和默认 VirtIO 参数启动，无 stdin 注入。
双架构提交评测按 2026-12-21 串口命令使用
`-icount shift=3,align=off,sleep=off -rtc base=utc,clock=vm`。
每次检查各架构的 `command.json`。客体运行时间来自虚拟时钟，宿主验收预算仍按墙钟计。
旧版默认时钟的性能结果不能直接与此配置比较。
只增加 `-snapshot` 保护原盘；底层设备仍表现为可写，避免掩盖 RO feature 差异。
检查自动分组、64 项顺序/真实输出/退出状态、自然关机、既有通过项和前后镜像散列。

历史 GroveS 回放使用 `python3 scripts/boot/historical_scores.py <双架构结果目录> <d1bb3a3裁判目录>`。
仅接受 22 份公开裁判文件组成的已核对清单。对每种 libc 分别跨架构汇总 LTP
Summary 的 passed，按 `500 * log10(1 + 9 * min(raw, 10000) / 10000)` 折算。
退出码为零的用例数只用于诊断。按历史回执保留 glibc libctest 原值但不加到总分。
计分组缺失时总分为 null，真实零分照录。本地历史模型不代表最新平台实际回执，
也不覆盖完整性检查。仅有 a8583923 裁判集时缺少 LTP，不能据此推算整机总分。

平台文档的 LA 示例把 PCI 设备指定到 MMIO bus，与实际评测日志矛盾；复现采用实际
日志里的 `virtio-blk-pci,drive=xN`，不添加该无效 bus 参数。

### 复用已有测试容器

按[AI规范](../../agent.md#6-docker-环境与验证)，先核对容器镜像、工具、服务入口与占用。
同一服务容器一次运行一批验证，完整入口与平台提交复用入口共用容器内批次锁。当前脚本支持：

```sh
export DOCKER_REUSE_CONTAINER=<已核对的空闲服务容器>
export DOCKER_REUSE_RV_DISK=/container/resources/riscv64.img
export DOCKER_REUSE_LA_DISK=/container/resources/loongarch64.img
export QEMU_RISCV=/qemu-9.2.1/bin/qemu-system-riscv64
export QEMU_LOONGARCH=/qemu-9.2.1/bin/qemu-system-loongarch64
bash scripts/boot/docker-submission.sh /host/resources/riscv64.img /host/resources/loongarch64.img
```

路径为示意，须指向已存在的同一批官方资源，脚本比较host/container散列。
复用模式只接受已运行、指定镜像ID且入口为`sleep infinity`的服务容器；
每轮新建私有源码、构建、venv和日志，前后校验源盘，保留原严格退出状态；不创建/删除容器。
本阶段只使用QEMU9.2.1。上述工具路径为已确认的安装布局，其他兼容布局可显式设置。

### 双架构并行验证

完成上述环境配置后，在同一快照上可并行验证两架构：

```sh
WHU_SUBMISSION_JOBS=auto bash scripts/boot/docker-submission.sh \
  /host/resources/riscv64.img /host/resources/loongarch64.img
```

`auto`在容器内读取`MemAvailable`、可见cgroup v2内存上限/用量和CPU配额。
至少有4 GiB可用内存和2个有效CPU时，最多运行两个QEMU，每架构仍为1核/1 GiB。
资源不足或无法读取时串行。默认及显式`WHU_SUBMISSION_JOBS=1`均串行。
两架构使用同一源码快照、各自的构建目录和QEMU写盘snapshot，日志分架构保存。
客体内按配置串行运行所有套件，保留原超时、断言、退出码及源盘前后散列检查。
`schedule.json`记录实际并发数、资源预算与各架构耗时。若并发轮出现疑似受宿主竞争影响的
超时，用同一快照串行复验并保留两轮证据。性能数据使用独占环境采集。

开发迭代先在私有快照构建受影响画像并通过[smoke入口](../../scripts/boot/docker-smoke.sh)运行相关专项，
同一快照、同一画像的多个专项可复用本轮产物。公共机制改动覆盖双架构，阶段交付再对最终快照运行完整平台。
修改日志解析器时，先用已有的原串口日志检查解析行为，保留日志所属的源码和工具版本。

### QEMU 9.2.1 工具来源

现有 Docker 镜像内 QEMU 为 10.0.2；为验证用户提供的平台版本，在相同基础镜像的
独立工具容器内从 <https://download.qemu.org/qemu-9.2.1.tar.xz> 构建 9.2.1。
源包 SHA-256：`72874fe9c395ced0c7fd7c22c43744072697f7ee1926a72237bd81784b2faf62`。
仅工具构建容器安装 `ninja-build`、`libslirp-dev`，没有改动原测试镜像。

```sh
./configure --prefix=/qemu-9.2.1 \
  --target-list=riscv64-softmmu,loongarch64-softmmu \
  --disable-docs --disable-werror --disable-guest-agent \
  --disable-tools --disable-capstone --enable-slirp
make -j8
make install
```

安装目录位于持久 Docker 卷 `whu-qemu-9-2-1`。该卷只读挂入原测试镜像；已检查
两种二进制的动态库无缺失、固件可加载。复现环境变量为：

```sh
export SUBMISSION_QEMU_VOLUME=whu-qemu-9-2-1
export QEMU_RISCV=/submission-qemu/bin/qemu-system-riscv64
export QEMU_LOONGARCH=/submission-qemu/bin/qemu-system-loongarch64
```

`docker-submission.sh`、`docker-smoke.sh`及`firmware-entry-test.sh`均透传这三个变量；
后两者同时记录所选QEMU版本。当前新增验收按用户决定只运行9.2.1，保留历史10.x记录。
`scripts/docker-run.sh` 使用同一个只读工具卷，并按画像选择相应的 QEMU 变量。
交互检查可通过 `TEST_PROGRAMS=linux_ext4test` 将对应专项程序加入私有盘。

卷内 `BUILD-RECORD.txt`、`build-logs/`、`binaries.sha256` 保存构建依据。
RV/LA 二进制散列分别为：

```text
21636c04ee2c84ffaaff2b3be8ce083e1f26bd2ee68e762202c1aa280dcc4e25
8942b2e0de8b16c533955d21e20bf5d65ba8910040937514f293a0f6a6c4901e
```

这验证给定 QEMU 版本和启动命令；平台完整 QEMU 构建参数与实际测试盘散列尚未提供，
不能声称工具二进制和测试内容与服务器逐字节一致。内核提交本身不依赖该工具卷。

## 验收与成绩

当前版本的源码/产物绑定、命令、原judge重放和残余失败统一见
[最新测试表](official-test-status.md)，不再在本契约重复保存每轮旧平台日志。
交付前检查 source-only make all、增量重建、四导出ELF/盘、平台磁盘顺序、无输入执行、
原组标记及全部身份/正文、真实shell/launcher、自动关机和前后源盘散列。

完整libctest存在真实FAIL，host严格CLI会返回1，即使harness已闭环和QEMU自然关机。
不要为交付将它改成0；平台原参考计分、功能验收和用户线上回执分开记录。
仅文档整理且被测源码、构建输入与产物不变时，可引用已绑定的证据，明确不是新客体实跑。
