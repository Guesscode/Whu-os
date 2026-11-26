# 实际负载运行器与专项入口

本页维护复现入口与协议；当前成绩只见[测试表](official-test-status.md)，
阶段演进见[总结](../plans/README.md)。原盘、独立构建、日志和snapshot规则见[资源清单](test-inventory.md)。

## 包装器与小探针

linux_run /absolute/path [args ...]在子进程真实execve并等待，输出真实退出，不截获syscall
或伪造正文。docker-workloads.sh每架构分别调用两libc BusyBox的true/false/echo/basename，
仅8次小探针；false预期1，其余0，并检查具体正文。它不代表完整BusyBox脚本成绩。

```sh
bash scripts/boot/docker-workloads.sh riscv-qemu <RV官方盘>
bash scripts/boot/docker-workloads.sh loongarch-qemu <LA官方盘>
```

## 完整BusyBox与Lua

linux_suite以本libc真实BusyBox shell执行原busybox_testcode.sh，保持cwd/PATH和脚本字节，
按序保留55条记录及重复命令。原wrapper只报告success/fail，false被豁免、回显受read/eval
影响，未采集原exit记未知。另测false=1、追加内容、后台终止与回收；不拿补充结果倒填原调用。
参考评分期待盘缺的kill10，故55条完整记录也不等于55分。

linux_lua执行原九项嵌套脚本，内核通过有界shebang启动真实解释器；用户态准备/核对普通
链接并按身份/拥有权清理。另测日期、文件、数学/字符串、随机有限性质、真实退出与耗时。
数学/排序仍由真实Lua/libm执行，不在内核实现测例算法。原脚本、语义检查与参考评分分别报告。

```sh
bash scripts/boot/docker-busybox.sh riscv-qemu <RV官方盘>
bash scripts/boot/docker-lua.sh riscv-qemu <RV官方盘>
```

另一架构替换profile和匹配官方盘；具体参数先读脚本，完整平台以提交运行器为准。

## 完整libctest与窄回归

完整命令为linux_libctest <musl|glibc> suite；host运行：

```sh
bash scripts/boot/docker-libctest.sh riscv-qemu <RV官方盘> --full
bash scripts/boot/docker-libctest.sh loongarch-qemu <LA官方盘> --full
```

每libc独立私有VM，官方盘只读，native snapshot。通过同libc真实BusyBox ash执行原top/
run-static.sh→run-dynamic.sh，107+110身份；不过滤线程/socket，不跨libc调度，不重放改写
脚本。四份BusyBox已核验支持ash；LA sh选择hush且无无shebang回退，不能从sh的零退出推断执行。
cwd、PATH=/本libc/bin:/本libc、LC_ALL=C、LD_LIBRARY_PATH=/本libc/lib明确准备。

musl解释器普通链接、/tmp、/bin/sh只能借用正确旧对象或创建缺失对象；冲突拒绝，回收只
删除本方创建且身份/类型/目标仍一致的对象。full可能派生/关闭fd，使用独立负载、单调PID、
稳定controller下的多轮proc证明新增成员已Z/消失；未知活成员、读取/容量/稳定性不确定
均defer，不清资源，停止平台或整个私有VM。未来PID复用/线程模型须重新设计。

解析器逐身份检查原START/END/Pass!/FAIL、次序、正文与控制记录，保留原字节及独立退出。
原runtest在Pass时也可exit1，top末尾echo又可exit0；harness与functional状态分别报告，
真实FAIL仍使严格driver1。普通body异常字节影响该case，控制标记污染/组外异常是协议错误。
原runner每项5秒不变，参考220与盘217的三缺项分别记录，不能补造。

原五项argv/clock_gettime/env/fdopen/string的窄CLI仍保留，用于定位和回归，不外推全套。
线程批次统一准备普通可写目录`/tmp`、`/dev`、`/dev/shm`，使shm_open可通过真实文件接口工作；
不挂载tmpfs、不开放匿名MAP_SHARED，不修改官方脚本。目录借用/创建均核对身份和类型，
只在负载关闭后按身份清理本方创建的空目录，已有目录保留。缺少该环境时，原取消点用例会在
shm_open失败后的错误输出中触发待处理取消；这与前六个取消场景是否正确是两个判断。
glibc族还统一准备源码构建的展开运行资源：先核对根库普通文件身份及ELF machine/ABI，
再建立RV `/lib/libgcc_s.so.1`或LA `/usr/lib64/libgcc_s.so.1`至根库的普通链接。
原LD_LIBRARY_PATH、原脚本、runner及控制输出不变；正确旧目录/链接仅借用，错误对象拒绝。
子代闭合后按link→dir→parent顺序、dev/ino/type及目标一致性删除自建对象；根库是持久安装资源，
不随调用清理，未知活子代仍defer。此准备按glibc家族统一执行，不按测例名称分支。

它们的继承EOF证明限于原范围，不能套到full。rawexec诊断只分清exec失败与loader退出，
不能代替原runner。提交链的整组预算/门闩/自动关机见[提交契约](platform-submission.md)。

## 项目专项

| 程序 | 主要检查 | 安装范围 |
| --- | --- | --- |
| linux_names | 长名称、边界、同前缀/枚举、旧格式拒绝 | 默认；盘格式见名称契约 |
| linux_vm / linux_sparse | VMA/共享文件、空洞、MADV_DONTNEED匿名私有页、OOM/fork/exec/exit和回收 | 默认 |
| linux_protect | normal含NX/icache及文件/共享生命周期；mapping含NONE/FIXED/ext4 EOF | 默认；LA完整NX限制单列 |
| linux_fd / linux_entry | OFD/CLOEXEC/管道/向量I/O及clone/TID/ppoll | 默认 |
| linux_exe + linux_exetest | 当前执行对象、rename/unlink/替换、fork/exec/引用回收 | 选装 |
| linux_pread + linux_preadtest | native真实位置读写、truncate/ftruncate、共享位置不变、64位seek及溢出/EOF | 选装；带官方盘 |
| linux_synctest | 跨mm共享缓存同步、只读稀疏页、mprotect/exec、截断与退出回收；prepare/verify冷盘持久化 | 选装；仅私有可写辅助盘 |
| linux_futextest | WAIT/WAKE/BITSET/REQUEUE参数、期限、PRIVATE隔离、跨mm原生SHARED alias、discard、信号及clear-TID真实唤醒 | 选装；raw Linux ABI ELF |
| linux_futexex | 原futex期限/结果跨exec ABORT、COMMIT与STOP/CONT保留和资源回收 | 选装；futex-exec-matrix.py的私有overlay仅在测试快照 |
| linux_execmat | pending/STOP-CONT后非leaderexec；私有切点覆盖prepare信号/回滚与commit KILL | 选装；私有overlay仅测试快照，使用exec-signal-matrix.py |
| linux_devtest / linux_mounttest / linux_systemtest | zero/设备、FAT定位写/截断/挂载/统计、proc/系统观察 | 选装 |
| linux_rlimittest / linux_timedwaittest / linux_sigwaittest | NOFILE/固定STACK/身份、137/133/信号/错误/guard | 选装 |
| linux_randomtest | 278参数/short read、fork/exec和AT_RANDOM域、资源回收 | 选装；样本不重复不是熵证明 |

选装由SMOKE_TEST_PROGRAMS传入；不要一次装满所有程序再拿有限默认盘的writebig作比较。
示例为已用过的选装组合，不在这个盘上追加默认盘容量验收：

```sh
SMOKE_TEST_PROGRAMS='linux_exe linux_exetest linux_pread linux_preadtest linux_rlimittest linux_devtest' \
  bash scripts/boot/docker-smoke.sh riscv-qemu --cpus 4 --bootargs boot.selftest=services \
  --commands 'linux_pread,linux_exe,linux_run /linux_devtest'
```

无官方盘参数的normal专项不证明ext4；mapping原输入依赖匹配盘，按实际运行器带盘取证。
故障注入仅私有快照，补丁/ABI差异另记，不能提交私有诊断syscall或计入官方成绩。
`linux_synctest prepare`在另一个mm仍持有脏映射时打印PREPARED并保持父子阻塞；
host终止本QEMU后，在同一私有盘的新QEMU中运行`linux_synctest verify`逐字节读回。
该流程必须禁用snapshot并保留私有磁盘，普通pread命中缓存或丢弃snapshot不能证明持久化。
host脚本的协议反例/算法模型不替代真实页表、架构或客体EINTR/确定跨CPU迁移验证。


futex生命周期矩阵分别构建公开/私有源码副本，覆盖两架构1/4CPU：公开WAKE及100/200ms
到期，私有PREPARE暂停中原字未变的WAKE、100/200ms原期限、COMMIT清理，以及STOP期间
WAKE/到期。私有exec/futex观察点核验确实已入队、持有inode引用、停在原生命周期切点，
再核验保留的结果/期限；模拟预提交EIO只证明ABORT，不作为物理设备故障证据。
每次场景检查真实子退出及内存、缓存、task槽/文件资源恢复；公开与私有用户ELF保持相同。
复现先生成本轮源码归档，执行：

```sh
python3 scripts/boot/futex-exec-matrix.py --source <源码归档.tar> --output <独立证据目录> \
  --docker <Docker客户端路径> --cpus 1 4
```

运行器只用QEMU9.2.1及原生snapshot，不挂载/改写官方盘。单独公共探针使用
`SMOKE_TEST_PROGRAMS=linux_futextest`及`linux_run /linux_futextest`；它的clear-TID场景
要求先观察等待者真实睡眠，再要求WAIT返回0，EAGAIN不计成功。discard/brk交错证明
语义与回收边界，不宣称已直接观察物理页号变更；专项通过也不代替原libctest评分。


C250上述专项通过后，完整平台仍发现两架构musl static/dynamic `pthread_cond`共4个
旧PASS回退；不能用专项通过替代完整清单门槛。用户批准后，D250已补最小REQUEUE3/131。
双架构1/4CPU公共探针及56场景/8启动扩展矩阵全部通过，新增场景覆盖PREPARE暂停后
REQUEUE再WAKE/原期到达、COMMIT回收、STOP期间迁移后WAKE/到期，并观察同一节点、
原WAIT参数及当前目标key/pin；不改变产品内核的判断路径。
另以原launcher和未改断言的libctest.py，仅在私有副本扩充白名单/CASES，运行两架构
musl static/dynamic的pthread_cond和pthread_cond_smasher共8身份，全部通过；
原ELF/runtest/5秒及只读官方盘字节保持，前后SHA一致。窄测不是完整清单；
D随后已完成完整平台逐身份对照，正式结果与剩余失败统一见[测试表E73](official-test-status.md)。
原5秒预算和有效断言保持，详细状态见[代码计划](https://github.com/sevailen/Whu-os/blob/5bd0604392247698a649c4f132ba6460e9f3b70d/docs/plans/f7ly-followup-implementation.md)。


## libcbench私有诊断

`scripts/boot/libcbench.py`用于P4独立输入核验、私有构建与故障归因，未进入contest或make all。
它运行盘内原`libcbench_testcode.sh`，保持原ELF/脚本，当前私有launcher创建真实/tmp并挂载辅助p3，
以同libc的BusyBox ash、原cwd、PATH及LC_ALL=C执行；当前四份程序均为静态ELF。
父进程等待原脚本所在子进程结束，再真实卸载；挂载、wait、脚本退出或卸载失败均保留错误。
这项可写资源变化与最初P4.0原生tmpfile失败基线分开记录。

- `prepare --work <新证据目录>`在工作树打包真实产品输入与工具并记录SHA/mode，拒绝覆盖已有目录。
- 用已有兼容空闲容器的cp/exec，把source.tar解入独立的`<容器证据根>/source`。
  在该源码副本执行`build --work <容器证据根>`，生成reference/diagnostic两套快照及双架构构建；
  launcher与Makefile安装规则仅在快照内，诊断C只消费普通syscall/退出/故障路径，工作树内核保持原样。
- `inputs --work <容器证据根> --rv-disk <原RV盘> --la-disk <原LA盘>`只读核验源盘SHA，
  提取原程序/脚本/BusyBox及四份反汇编。`run`使用相同磁盘参数，每组合/模式独立VM和原生snapshot；
  `--timeout`是外层观察窗，默认120秒，不能称为官方逐项预算。已有results目录拒绝覆盖。
- 导出证据后用`analyze --work <证据目录>`读取原日志和ELF，核对27次真实调用的标签/函数及子进程关系，
  生成verification.json与items.json/items.csv。去符号输入通过ELF指令/GOT常量核对，不只计参考源码字符串。
  模糊身份、未闭合、未到达、故障和忽略的clone/IO失败分别记录，0退出仅记待语义核验。

诊断记录只用于归因，存在观察者扰动，不能用其计时评价性能；资源峰值是边界采样而非精确最大值。
原`/proc/self/smaps`尚未支持，程序打印的virt/res/dirty零值不计为内存测量。
成功exec后旧用户路径地址的诊断文本不可靠，不用于输入身份。观察窗结束即关闭私有VM，
不假设残余后代已闭合，也不继续串行其他套件。官方盘前后散列、原生输入SHA、内核和源码身份随证据保存。
脚本不创建/删除容器；复用、工具环境及实际命令遵守agent.md和[验收说明](firmware-dual-entry-validation.md)。
最新结果只维护在[状态表](official-test-status.md)，后续修复与B线接线范围见[合作计划](https://github.com/sevailen/Whu-os/blob/5bd0604392247698a649c4f132ba6460e9f3b70d/docs/plans/next-stage-linux-compatibility.md#14-p4规划先诊断libcbench再补真实缺口)。


P4验证可通过现有入口复用已确认空闲的同镜像服务容器：设置`DOCKER_REUSE_CONTAINER`，
并传实际QEMU9.2.1二进制的`QEMU_RISCV`/`QEMU_LOONGARCH`。
`scripts/firmware-entry-test.sh`与`scripts/boot/docker-submission.sh`调用
`docker-validation-reuse.py`，验证镜像ID、sleep-infinity服务入口与无活动QEMU/build后，
在独立目录流入无隐藏文件源码，独立构建/venv/日志；不重启或删除容器。
提交验证还要求`DOCKER_REUSE_RV_DISK`/`DOCKER_REUSE_LA_DISK`指向容器已有官方资源，
其SHA须与两个宿主参数一致；不把不存在的bind mount当成已接盘。
复用保持原构建、产物替换/增量、平台磁盘顺序、无输入运行、关机和状态导出检查。
普通调用和失败收据仍存既有`logs/run/`目录，不将复用成功视作内核功能通过。


## libcbench默认提交启动器

`user/linux_libcbench.c`为标准Linux ABI静态启动器，通过`make all`安装；交互盘可用
`TEST_PROGRAMS=linux_libcbench`选装，以`linux_run /linux_libcbench musl`运行，glibc同理。
产品只用现有syscall与真实p3，不带私有诊断钩子；独占挂载、后代闭合和错误清理见
[提交契约](platform-submission.md)。上述`libcbench.py`仍是独立私有诊断工具，不能替代默认链验收。
`libcbench_validate.py`保留原输出，只核对固定输入身份、27项顺序/正计时和launcher协议；
创建量及500万字节读写由私有诊断单列，内存统计尚不可用，不从计时推断性能收益或工作量。
平台错序、缺项、重复、错误身份、残余生命周期、外层非零和未知输出均应失败；
对应混合日志测试在`scripts/test-submission.py`，实际原盘及故障结果见统一测试表。

## lmbench LM0原入口诊断

`scripts/boot/lmbench.py`只用于原输入取证与私有诊断，不接contest或make all，也不输出官方PASS。
`prepare --work <新证据目录>`冻结实际产品输入与工具；`inputs`同时接收`--rv-disk`和`--la-disk`，
只读核对两盘SHA，提取四组合的原脚本、lmbench_all、BusyBox、hello、lat_sig及inode信息，登记原24次调用。
它不重编原测试、不修补hello、不改变ENOUGH/LOOP_O/TIMING_O或原warmup、重复次数和进程数。

在兼容空闲的既有容器，把快照解到`<私有证据根>/source`，从该目录执行
`build --work <私有证据根>`，仅在私有副本中安装lm0_entry与reference/diagnostic双架构产物。
内核使用PLATFORM_SUBMISSION的诊断与磁盘角色，用户init保持交互入口；官方盘为x0且readonly，
辅助盘为x1并使用snapshot。此只读设备配置用于诊断，不替代正式平台的设备特性/无输入提交验收。
诊断副本只增加有界syscall观察、退出与故障记录，不改变返回值、信号/等待协议或调度规则；
观察会影响耗时与调度时序，不能用其时间评价性能。

`run`接收上述磁盘与work参数，默认独立运行原第一条`lat_syscall -P 1 null`；
`--ordinal 1..24`只从完整原清单选择相应argv，保留带空格的参数边界，不能传入替代命令；
它与`--suite`互斥。独立运行不自动重放原脚本的前序准备，资源前提须另记，不能当成原整脚本成绩。
私有启动器由四组合冻结清单生成原argv，host只传序号，避免包装层超过原生sh的MAXARGS；
实际原argv/序号及生成启动器SHA随命令/overlay保存，不改原程序参数或扩大产品shell参数上限。
`--suite`执行同libc原BusyBox ash与原脚本，保持原cwd、PATH=/本libc和LC_ALL=C。
每组合/模式均冷启动私有VM，创建真实小目录与/bin/sh链接；不挂载新后端、增加容量或改写官方文件。
`--profiles`、`--libcs`、`--variants`只选诊断范围，`--label`区分证据批次，已存在的目标目录拒绝覆盖。
`--timeout`是外层观察窗，非原逐项时限；启动失败、观察超时、非零退出和退出0待语义核验分别记录。
原脚本可能在缺少有效结果时仍退出0，不把组END、计时文字或原shell0当作全部工作量完成。

每轮记录完整命令、源码/产物及原输入SHA；辅助盘逐轮核对，官方盘在串行profile批次前后核对，
批次中断时不伪造最终SHA。观察超时即结束该私有VM，不在残留后代旁启动下一负载。
脚本不创建/删除容器；容器选择、占用核验、镜像与QEMU版本记录及证据导出由调用者完成。
导出后运行`analyze --work <证据目录>`，按诊断中的原主程序exec次序建立24项账目，
将已执行但harness阻塞、观察未完成、非零退出、未到达和完成待语义核验分开。
普通运行不具备逐项生命周期可见性，不能借诊断结果填作它的独立逐项实测；全部账目均不自动计PASS。
`python3 scripts/test-lmbench.py`检查退出0、组结束、缺失证据、额外exec、截断清单与工作树构建拒绝，
防止将不完整观察改写成成功。
后续诊断按首次错误去重，避免同一syscall先成功后失败时漏报；open/shared mmap/clone/wait/103参数有界记录。
新增host检查覆盖清单序号、带空格argv的边界、完整清单和suite互斥；私有overlay仅记录实际返回，原程序不变。
当前诊断以QEMU9.2.1、1CPU/1GiB运行；性能、原身份验收与后续机制范围见
[LM0—LM4计划](../plans/lmbench-original-workload.md)，实际状态只见[测试表](official-test-status.md)。

## LM1-A pselect集合与exec续接

`linux_sigwaittest`覆盖普通文件、管道数据/满/EOF/错误、三集合计数、fd70/127/255、nfds裁剪、
EBADF/EFAULT、跨页/只读输出、别名、真实期限、临时mask、EINTR、STOP/CONT及共享fd表close/复用检查。
由`make build ... TEST_PROGRAMS=linux_sigwaittest`安装，以`linux_run /linux_sigwaittest`执行；
按双架构1/4CPU核对。观察者采样真实`/proc`睡眠状态前先yield，保留S状态和有界等待断言。

容器内新增`python3 scripts/boot/select-exec-matrix.py --source <源码.tar> --output <全新父目录>/evidence`，
默认双架构×1/4CPU×ABORT-ready/ABORT-expired/COMMIT共12个私有切点场景。
复用既有exec矩阵的私有钩子，确认peer已park且保存72输入页后，改写用户集合/timeout，
核对ABORT仍用旧输入和原期限、COMMIT不返回旧用户态及页回收。public树只证明构建身份，不计功能场景。
脚本不创建容器，不改官方盘，QEMU9、独立源码/日志及原生盘snapshot；实际命令和overlay随证据保存。

`linux_sigwaittest oom`仅供私有一次失败的scratch分配overlay，验证ENOMEM、mask恢复及重试；
普通产品路径不注入失败，也不将该场景称为真实物理内存耗尽。原32项exec/信号和56项futex/exec矩阵仍分别回归。
原lmbench首条及原脚本使用上述LM0工具的reference模式独立复验，原输入和参数不变；
完整六组默认入口另验，专项、有效测量和完整套件通过分别记账。

### LM2-R只读共享映射专项

带官方盘时运行`linux_run /linux_protecttest /musl/lmbench_all roshare`及`roshare-oom`，
前者覆盖独立open、fork、初始NONE/RX、升W拒绝、PRIVATE隔离、fd关闭、拆分/FIXED、
EOF尾页/洞、128页耗尽与容量恢复、重复文件引用回收和双进程冷加载；后者制造真实客体内存压力。
`roshare-alloc-fail`/`roshare-read-fail`仅配私有受控失败overlay，不能在公开内核上期待其通过。
同帧私有观察借用getpid的忽略参数，不增加生产ABI；记录两个PTE帧及缓存身份，fork另核对父子帧。
冷加载诊断等待真实sleep-lock waiter后继续，分别标注同帧、竞争和受控失败，不把受控读取错误当物理盘故障。
带只读SHARED旧映射的exec矩阵另验证实际PREPARE/ABORT/COMMIT及MemFree/Cached恢复。
原`lat_sig prot`按冻结清单序号10重放四组合，诊断仅打印每task最初四次故障，退出汇总故障与139次数、
首地址/PC及变化次数；原argv、ELF、校准和次数不改。原prot最终在处理函数内退出，
所以保护worker的故障总数比139次数多1；须同时核对原store反汇编、实际映射地址和正常退出。去探针结果与诊断证据分别保存，不作性能对比。
具体已运行范围、失败及最终平台回归见[LM2-R阶段](../plans/lmbench-original-workload.md#lm2-r-proposal)。

### LM2 可写工作区探针

私有探针将辅助盘 p3 挂在 `/var/tmp`，创建 `/tmp -> /var/tmp`，经两条路径访问同一文件。
检查 1 MiB 写入与同步、逐字节回读、512 KiB PRIVATE 内容以及当时可写 ext4 的 SHARED 错误返回。
额外检查已占用的文件、目录、悬空链接和 p3 挂载。卸载后核对借用目录和原内容，再清理自有资源。
探针直接走 Linux ABI，所选 libc 目录用于核对原盘 ELF 可打开。运行方法和证据见[LM2 工作区验收](../plans/lmbench-original-workload.md#lm2-workspace-check)。

原第 15–17 条在同客体上使用第 15 条的实际输出文件，第 18 条单独冷启动。
按顺序核对原 argv、fsync 和读回、实际映射返回值及 worker 退出、创建删除计数和卸载前空间恢复。
原第 16、17 条顶层可能在 worker 失败后返回 0，判定须覆盖 worker 和映射。
当时的阻塞证据见[原文件负载取证](../plans/lmbench-original-workload.md#lm2-original-file-workloads)。

接入 p3 共享映射后，用 `linux_run /linux_ext4test interfaces` 验证同页、映射与普通 I/O、
部分范围同步及重挂载，构建使用 `TEST_PROGRAMS=linux_ext4test`，以 1/4 CPU 分别执行。
通过隔离观测记录原第 16 条的逐页缺页和 MS_INVALIDATE、第 17 条的实际共享写及写回，
保留原 ELF 和 argv。局部运行的方法与回执见[LM2 实施验收](../plans/lmbench-original-workload.md#lm2-mapping-implementation)。

### LM3 task、fd 和文件对象容量

从原 lmbench 的冻结清单选择第 24 条，在独立客体执行
`linux_run /lm0_entry <libc> item 24`。普通轮核对原八档均有正且有限的计时。
诊断轮另核对实际 fork、管道消息、wait 回收、系统 task/OFD 及单进程 fd 峰值。
原 ELF、参数、校准和两张官方盘保持一致，诊断计时用于确认负载输出。

双架构 1/4 CPU 分别运行 `linux_fd`、`linux_task lifecycle-pipe`、`linux_rlimittest`、
`linux_sigwaittest`、`linux_futextest`、`linux_threadtest pressure`、`linux_systemtest`
及 `linux_exetest` 的 ENFILE/exec 回归。私有长 PID 场景将 PID 序列推进到十位，
填满 task 槽后验证 `/proc` 目录超过 4 KiB 时的完整枚举、seek cookie、EAGAIN 和资源恢复。
实际命令、镜像、日志与原六套件对照见[LM3](../plans/lmbench-original-workload.md#lm3-resource-budget)。

## 回环网络独立验证

`linux_run /linux_socktest`覆盖UDP、TCP、半关闭/背压、非阻塞/超时、poll/select、
OFD复制/关闭、fork/exec/CLOEXEC、socket stat、fd及文件表耗尽、accept坏地址和安装失败回滚，
以及真实定向信号中断与部分IO。`linux_socktest oom`真实消耗客体内存，检查端点/UDP分配失败及恢复；
保留一块brk清理空间，仅在已观察ENOMEM后缩回，因为既有事务式munmap仍可能需要临时内存。
`linux_devtest`补urandom的读取边界、readv、短读/坏页及设备号；`linux_systemtest`检查继承PGID/SID。

`python3 scripts/boot/network-exec-matrix.py --source <源码.tar> --output <全新父目录>/evidence`
在已选空闲容器运行；双架构各1/4CPU，UDP/accept的ABORT就绪、原期限到期、COMMIT，
TCP发送及WAITALL接收的部分完成/COMMIT，共40个私有切点。只在私有副本加已有exec错误/阶段钩子，
不新增产品ABI；检查真实park、原始字节数与最终资源恢复。

`netbench.py --suite iperf --repeat 2 --check-timeout-cleanup`使用原脚本及冻结输入清单，
默认1CPU/1GiB，可显式指定`--cpus`/`--memory`。每轮核对双端正字节/速率、UDP报文与丢包，
五路并行和反向流；额外强制超时后检查私有后代回收、TCP/UDP端口重绑及同guest再次运行。
运行器的单调PID清理仅适用于没有其他负载的私有guest，尚未接默认提交入口。

NET2的Linux原ELF参考记录在`logs/run/net2-startup-20261124/`：使用规定镜像和
QEMU Linux-user9.2.1，四组合分别核对普通daemon/原首条客户端、监听前受控暂停及恢复后的相同客户端。
ptrace只控制服务端自身进程树的执行次序，未改返回值；暂停于Linux真正执行listen之前，
确认daemon父进程已退出0时，四组客户端均得到ECONNREFUSED，恢复真实listen后均完成正字节传输。
两张官方盘前后散列相同；四份静态ELF及其中daemon实现、实际argv、原始输出、清理与重绑分别归档。
这是宿主Linux参考，不是WHU原六场景验收或性能结果，普通首条4/4不能回填WHU原47/48。
`--forceflush`前台监听行的四组合管道预核验服务于[已批准NET2-R方案](../plans/loopback-network-public-integration.md#net2-r)；
现有`netbench.py --suite iperf`的原脚本身份与验收要求保持。

`netbench.py --suite iperf-ready --repeat 2 --check-timeout-cleanup`为独立同步诊断。
官方盘仍只读；运行器以O_EXCL创建私有脚本副本，替换后台启动及组标识，并在原客户端调用前
读取有序令牌。监督者运行原前台ELF，初始监听至多等待3秒，每次看到对应真实监听行后才发送令牌，
全部准备和六场客户端仍共享45秒预算；没有连接重试或固定就绪sleep。
服务端输出持续排空，仅保留16KiB前缀与总字节/截断标志；就绪前错误、EOF、超长行、
就绪乱序和运行中服务端退出均失败。所有自有后代、管道和临时脚本须回收，再验证端口重绑。
每架构的强制1秒整组期限通过实际`timeout_phase`区别就绪前和运行阶段，不能要求必已进入首个客户端。
新组标识为`iperf-ready-{libc}`，结果身份为`synchronized-diagnostic`，不能回填原iperf或接入默认评分。

`netbench-readiness-matrix.py --source <源码.tar> --output <全新证据目录> --resources <已核验原盘目录>`
仅在私有展开副本加入用户态fixture，产品无故障参数，内核源码不变。
双架构各1/4CPU覆盖提前退出、不就绪、半行EOF、超长行、就绪后退出、运行超时、拆分输出、
管道背压、后续监听缺失、乱序和逐次1—6令牌；真实完整六场景另用产品运行器验证。

`TEST_PROGRAMS=linux_itimertest`选装103裸ABI专项，执行`linux_run /linux_itimertest`。
双架构各1/4CPU校验旧值与指针错误、单次/周期、SI_KERNEL、线程组生命周期及阻塞IO中断。
关注原期限上的fork/exec、STOP/CONT、leader退出和退出后复用。信号等待、futex及socket专项作为邻接回归。

`netbench.py --suite netperf --repeat 1`运行冻结原盘中的四组合，每组合保留五个场景和45秒整组期限。
判定使用原场景退出及正吞吐、UDP双端消息数或往返事务数，结束后检查后代回收和TCP/UDP端口重绑。
原脚本后台启动netserver后立即连接，首场控制连接错误随原日志保留。

`netbench.py --suite netperf-ready --repeat 2 --check-timeout-cleanup`运行独立就绪诊断。
原服务端以前台参数 `-D -L 127.0.0.1 -p 12865` 运行，监督者最多等 3 秒并占用 45 秒整组预算。
成功监听后，服务端输出完整就绪行，监督者通过管道放行由同 libc BusyBox ash 执行的私有脚本。
私有副本沿用原五场景的客户端 argv 与顺序。监督者排空服务端输出并核对存活，收尾检查后代、脚本删除
及 TCP/UDP 端口重绑。结果标记为 `netperf-ready-{libc}` 和 `synchronized-diagnostic`。
原入口与官方盘保持原状。测试判定还要求一条完整的服务端监听证据，缺失或重复时失败。

`netbench-readiness-matrix.py --suite both`在私有源码快照验证两个监督路径，
也可单选 `--suite netperf-ready`。包括就绪前退出、超时、半行 EOF、超长或端口不匹配的输出，
以及就绪后服务端退出、运行超时、拆分输出和管道背压。故障参数只存在于专项快照。

### netperf 单组提交候选

在私有源码快照用 `TEST_PROGRAMS=linux_netbench` 构建，运行 `linux_run /linux_netbench musl netperf-submit`，
glibc 使用相同入口替换 libc 参数。宿主可用 `netbench.py --suite netperf-submit --repeat 2 --check-timeout-cleanup`
验证官方盘散列、从原脚本提取的服务端与客户端 argv、场景顺序、实际退出码及原业务量断言。
测试身份为 `netperf-submit-{libc}`，与原组及 `netperf-ready` 独立。

监督者在对应 libc 目录直接运行原 ELF。收到原服务端完整就绪行后，顺序启动五个原客户端。
从准备起用单调时钟控制执行预算，默认 45 秒。启动就绪等待最多 3 秒，归入该预算。
结束时只终止并收割仍由启动器拥有的直接子进程。服务端派生进程由有界 `/proc` 快照验证退出或已关闭资源。
收尾观察最多 6 秒，覆盖 UDP 接收端原有的 1 秒测试加 4 秒定时余量。无法证明资源闭合时，
返回失败并保留依赖资源，宿主中止同客体后续组。确认闭合后按身份回收自建解释器链接和父目录，检查 TCP/UDP 端口重绑。

`netbench-readiness-matrix.py --suite netperf-submit` 在私有快照覆盖该路径的就绪故障、实际退出码、
借用及冲突链接保留，以及派生进程未关闭时拒绝继续。默认六组不安装此候选。
[实施与验收](../plans/loopback-network-public-integration.md#net4-entry)

### iperf 单组提交候选

在同一选装构建中运行 `linux_run /linux_netbench musl iperf-submit`，glibc 替换 libc 参数。
宿主用 `netbench.py --suite iperf-submit --repeat 2 --check-timeout-cleanup` 验证脚本散列、原客户端参数、
场景退出码及双端流量。服务端用原 `iperf3` ELF 的 `-s -p 5001 --forceflush` 前台方式，保留原端口。
宿主分别核对服务端真实监听行及每场客户端启动前的编号。监听 #7 可在最后一场关闭后自然出现。

启动器按原 ELF 的默认路径准备 `/tmp` 供 `mkstemp` 使用。已存在的目录及内容借用，自建目录在进程闭合后
按身份移除。路径类型冲突、残留文件或派生进程未闭合时会报错。45 秒执行预算和 6 秒收尾观察沿用单组候选合同。
`netbench-readiness-matrix.py --suite iperf-submit` 验证监听分段、缺失、乱序、提前出现以及 `/tmp` 归属。
`iperf-submit-{libc}` 是独立身份。[实施与验收](../plans/loopback-network-public-integration.md#net4-iperf)

<a id="lm4-optional-runner"></a>

### LM4 可选 lmbench 启动器

`make build PROFILE=<profile> TEST_PROGRAMS=linux_lmbench` 将
`/linux_lmbench` 与从源码编译的 `/lmbench_hello` 安装到辅助盘。
在规定的 QEMU 9.2.1 环境按交互画像运行
`make run PROFILE=<profile> CPUS=1 QEMU_MEM=1G TEST_PROGRAMS=linux_lmbench XV6_TEST_EXT4=<对应官方盘>`，
然后在独占客体执行 `linux_run /linux_lmbench musl` 或 `linux_run /linux_lmbench glibc`。
验收使用私有 shell 入口配合提交磁盘顺序，以便对照默认提交的磁盘布局。
[hello 源码](../../user/lmbench_hello.c) · [平台提交契约](platform-submission.md)

启动器在新建的 `/var/tmp` 挂载辅助盘 `/dev/vda3`，仅接受空卷
（允许格式化器留下的 `lost+found`）。`/tmp` 指向该卷，同 libc 的 BusyBox 提供
`/bin/sh` 与 `/bin/cp`。相应 libc 目录的原 `lmbench_all`、`busybox`、`lat_sig`
以普通链接加入 p3 的 `/var/tmp/lmbench-run`。进程使用此目录作为 cwd，保留
`PATH=/<libc>:/bin`、`LC_ALL=C`，由同 libc 的原 BusyBox ash 打开官方盘的绝对脚本路径。

运行前以独立 inode 在 cwd 和 `/tmp` 各创建一份 `hello`，核对类型、执行权限和字节。
该 ELF 执行 Linux `write` 写入 12 字节，随后退出 0。原负载在 exec 前会关闭 stdout，
与测试仓库参考程序一致，写入该描述符失败也会正常退出。原脚本先测 exec，
再运行裸 `cp hello /tmp`，然后测经 `/bin/sh` 运行的路径。

已有非空卷或资源名冲突时拒绝启动。共享的 `/var`、`/bin` 仅在它们是实际目录时借用。
等待原脚本退出后，沿 [现有运行器](../../user/linux_runner_lifecycle.h) 的私有客体规则
检查新增进程已关闭资源。核对两份 ELF、按文件身份删除自建资源和已知输出文件，然后卸载 p3。
身份不符、卷出现未知残留或存在未关闭的后代时返回失败并保留相关现场。
外层运行器负责等待期限、关机及结果判定。脚本退出 0 或打印组结束标记只证明启动器观察到的
生命周期，逐条工作量、实际子进程退出和验收限制见 [LM4 计划](../plans/lmbench-original-workload.md#lm4-hello-and-suite)。
