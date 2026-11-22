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
原5秒预算和有效断言保持，详细状态见[代码计划](../plans/f7ly-followup-implementation.md)。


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
最新结果只维护在[状态表](official-test-status.md)，后续修复与B线接线范围见[合作计划](../plans/next-stage-linux-compatibility.md#14-p4规划先诊断libcbench再补真实缺口)。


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

## 回环网络原版负载

`linux_netbench` 通过 `TEST_PROGRAMS` 装入交互盘。它在私有客体中用对应 libc 的
BusyBox ash 启动盘内 `iperf_testcode.sh` 或 `netperf_testcode.sh`。cwd、加载库和
PATH 指向同一个 libc 目录。musl 需要的解释器链接放在私有辅助盘。脚本仍从原盘读取，
保留原来的端口、场景、参数和分组标记。iperf3 的 UDP 目标速率仍为 `1000G`。

在缓存 Docker 镜像 `zhouzhouyi/os-contest:20260510` 的独立源码目录中运行以下命令。
示例使用 RISC-V。LoongArch 使用 `loongarch-qemu`、对应原盘和 `QEMU_LOONGARCH`。

```sh
make -j4 build PROFILE=riscv-qemu TEST_PROGRAMS=linux_netbench
export QEMU_RISCV=/submission-qemu/bin/qemu-system-riscv64
python3 scripts/boot/netbench.py --profile riscv-qemu --disk /evaluation/sdcard-rv.img \
  --suite iperf --repeat 2 --check-timeout-cleanup --logs logs/run/iperf-rv
python3 scripts/boot/netbench.py --profile riscv-qemu --disk /evaluation/sdcard-rv.img \
  --suite netperf --repeat 2 --guest-timeout 15 --logs logs/run/netperf-rv
```

`netbench-inputs.json` 固定原盘和两套程序的脚本、ELF 及 BusyBox 哈希，也记录了 DNS 对照
采用的 glibc 原 ELF、加载器和库。原盘以只读 VirtIO 盘接入，辅助盘使用 QEMU snapshot。
宿主运行器保留串口原始输出，并在结束后复验原盘哈希。

启动器等待原脚本退出，超限时终止其工作负载。私有客体在此期间只执行这一组测试，启动器按
单调分配的 PID 检查 `/proc`，清理脚本退出后仍存在的后代，再用真实 TCP 和 UDP socket
绑定测试端口。正常退出和超时均检查进程清理与端口回收。`--repeat 2` 在同一客体重复执行，
`--check-timeout-cleanup` 额外测试超时清理并复用同一个客体。

原 shell 的退出码可能为 0，即使场景内部返回了失败。运行器在 `results.json` 中记录
原标记、启动器退出码、清理结果和每个场景的状态。iperf3 需要每条流的发送和接收报告
均为正数，五路测试还核对聚合行。UDP 保留收发吞吐和精确丢包分子、分母。netperf 流测试
要求实际吞吐，UDP 还要求收发报文数为正。请求响应测试根据程序报告的速率和耗时检查
是否发生事务。最新逐项结果与共享接口的复现见[测试状态](official-test-status.md)。
