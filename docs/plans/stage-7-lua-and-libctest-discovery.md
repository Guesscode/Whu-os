# 阶段7规划：完整Lua与基础libctest前置调查

状态：**7A—7E已完成本阶段确定范围；源码、回归及平台验收完成。7E交付调查，不表示libctest通过**。
日期：2026-11-15。
各测试集的当前通过情况统一见[最新状态表](../spec/official-test-status.md)，后续实测同步更新该表。

用户在阶段6交付后要求“完成以后开始进行下一步计划”。仓库没有既定阶段7，故先沿
[官方测试依赖顺序](../spec/official-test-requirements.md#8-建议的通过顺序与阶段验收门槛)
形成路线：先完成Lua，再调查基础libctest原runner。用户随后明确要求“针对测试继续往下完善当前
内核……现在开始执行阶段7的规划”，据此实施7B—7E；仍不扩展为全部libctest或其他官方套件。

依赖：[阶段6交接](stage-6-basic-and-busybox.md#11-阶段6最终验收与交接)、
[ABI契约](../spec/syscall-abi.md)、[ELF契约](../spec/linux-dynamic-elf.md)、
[负载与证据规则](../spec/workload-probes.md)、[ADR0011](../adr/0011-workload-driven-abi.md)、
[ADR0014](../adr/0014-basic-and-busybox-roadmap.md)。

## 1. 实际起点与操作边界

  HEAD / Git基点：`9af2721880925808747c6321dd783d018d152d3f`。
- **实施依赖包含阶段6全部候选源码**，不能从HEAD单独创建新树后认为依赖齐全。
  当前222个构建输入与`<测试记录目录>`
  逐项相同，冻结archive SHA为
  `7a98e4adb2c18540ac3c24eed3db25d60309af416ca0ffeb532623c9bc9c44d0`。
- 阶段6实际结果：双架构basic独立/同次启动各64/64、BusyBox四组各55条及补充语义通过；
  QEMU9.2.1/10.0.2平台链和19组完整入口通过。它们是阶段6快照的证据，**不包含Lua/libctest**。

- 总计划索引负责方未知，不修改`docs/plans/README.md`。该索引、旧总体计划与DISC-001有
  过时状态，不能据此重复实现稀疏ELF、mprotect、挂载或nanosleep。

## 2. 当前取证与待证实事项

本轮只读证据放在`<测试记录目录>`；debugfs读取不带`-w`，
不启动QEMU，不向官方盘写入。具体工具、输入hash来源及前后stat由该目录记录。
宿主工具为debugfs1.47.0、readelf2.42、Python3.12.3；这不是Docker客体运行证据。
最终`inventory.json`的SHA-256为
`20348d1973d5b4f48c5321e2ea6c16a72096c1764c26635670e9d87eb4cc1749`。
不把本轮只读目录/ELF提取说成重新计算了全盘散列。

| 已核对事实 | 对实施的影响 |
| --- | --- |
| 每个架构/libc都有12个套件入口；Lua原wrapper调用9次`./test.sh <name>.lua` | 保留原序、工作目录和依赖，不能把9次独立exec冒充完整脚本 |
| 四份`/<libc>/lua`均ELF64小端、ET_EXEC，无PT_INTERP/DT_NEEDED；machine为243/258 | Lua本身不以新增动态loader为前提；静态程序仍可能调用真实内核接口 |
| RV最低LOAD为0x10000，LA为0x120000000；LA glibc Lua文件约5.89MB | 保留稀疏装载，不能搬低地址或把文件大小当实际RAM需求 |
| 顶层lua_testcode.sh无shebang；嵌套test.sh为`#!/bin/busybox sh`，两盘lower均无/bin及/bin/busybox | 顶层可显式交给BusyBox sh；嵌套脚本仍有实际exec与解释器路径前提 |
| 阶段6起点`exec.c`只装载ELF，`sys_linux_execve`将装载失败统一折算ENOENT | 有脚本格式/错误分类缺口；是否首先阻塞Lua仍需真实运行证据 |
| `linux_suite <musl\|glibc>`当前仅启动BusyBox脚本及其补充语义 | 不能假定已经有通用Lua启动器或Lua专用host验证器 |
| libctest每组107次static、110次dynamic，合217次；四份runtest.exe均静态ET_EXEC | 原清单身份与顺序分别保留，217不是计划全通过数；entry-dynamic仍需另查 |
| 参考runtest使用SIGCHLD、sigtimedwait、kill/wait及栈资源限制；当前无rt_sigtimedwait分派 | 必须先核对盘中ELF调用及实际失败路径，不能仅凭分派缺失就认定唯一根因 |

Lua LOAD按4KiB页取整的静态映射量已核对如下；它们不包括运行期堆、栈、页表或库行为，
不是实测RSS或运行峰值。

| Lua ELF | LOAD映射量/字节 | entry |
| --- | --- | --- |
| RV musl | 319488 | 0x10248 |
| RV glibc | 770048 | 0x1060c |
| LA musl | 376832 | 0x120000254 |
| LA glibc | 1400832 | 0x12000059c |

固定参考BusyBox仅在ENOEXEC时回退解释脚本，ENOENT走失败；该源码结论不替代当前盘二进制
的执行证据。原生运行后overlay没有留存镜像可供本轮只读目录核验；源码init/mkfs/suite未见
创建或重映射/bin/busybox，不能据lower缺失推断任何运行时namespace都不存在。
以上为7A起点取证；7B—7E实测见第7节，不用本节静态推测替代结果。运行期峰值未做私有
插桩测量；实际资源边界、OOM回滚和完成结果分别记录。

## 3. 目标与非目标

第一交付目标为RISC-V/LoongArch × musl/glibc的**原样Lua九项完整链**，另有独立补充语义。
第二交付为基础libctest的原runner取证与下一批依赖建议，不承诺全217次通过。
每个增量都保留阶段6的basic、BusyBox及输出行序。

不包含共享mm线程/futex、实时信号队列、网络、完整VFS、全量LTP、性能套件或更换QEMU。
不修改官方盘/脚本，不按用例名称特判内核，不以删断言、假成功或增加RAM掩盖缺口。
若实际负载需要这些新目标，先给出调用证据与独立调整方案。

## 4. 顺序、范围与验收门槛

| 增量 | 范围 | 达到什么条件才交付 |
| --- | --- | --- |
| 7A：输入与依赖核对（本轮完成） | 只读清单、脚本文本/ELF、源码调用链及版本对应 | 四组Lua与libctest清单可追溯；不把静态推测写成实测失败 |
| 7B：Lua执行与真实失败基线 | 基于现有shell建立最小Lua完整脚本启动和逐项记录；先不补猜测接口 | 四组均有原始日志、明确退出/超时/未运行项与实际首阻塞；定位用直跑单项另标诊断 |
| 7C：按真实阻塞补齐Lua契约 | 只修入口、脚本exec、文件/时钟/内存等实际必需路径；补独立语义检查 | 四组各9项均success，无fail/异常/超时；补充语义通过，失败路径及资源回收有证据 |
| 7D：回归与平台接入 | Lua单独验收后接入平台顺序；保留basic与BusyBox原分组/护栏 | 两架构及两版QEMU平台无输入完成basic+BusyBox+Lua并关机；镜像不变；必要完整入口回归 |
| 7E：基础libctest前置调查 | 以原runtest选择少量真实清单项，分static/dynamic核对首阻塞 | 交付错误路径、信号/超时/资源依赖及后续建议，不扩大为全套实现 |

7B—7E已获本轮实施范围，按真实首阻塞逐步推进；完成状态以第6节逐快照证据为准。

### 4.1 Lua嵌套脚本与exec

优先测`/<libc>/lua`直跑、BusyBox显式解释原test.sh、原wrapper完整嵌套三条路径，
分别定位ELF启动、cwd/文件访问及脚本exec。直跑或显式解释仅为诊断，不能代替最终原脚本。
对ENOENT与ENOEXEC的分类、shell fallback和真实shebang的选择，先以盘内BusyBox及运行记录
判定，不能为了触发fallback把所有exec失败改成ENOEXEC。

若确需内核shebang：按通用格式实现有界解释器解析、可选参数和argv/envp重组，使用真实路径；
检查长度/参数容量/递归/缺失解释器/坏用户指针。失败保留原mm、fd/CLOEXEC及信号状态，
遵守真实mode及后端执行限制，保留权限拒绝等错误；
成功只提交一次新镜像。若需`/bin/busybox`，建立到原盘真实BusyBox的普通链接，明确双libc
串行切换与生命周期，不能用内核测例路径特判或覆盖官方test.sh绕过解释器。
保持原生/旧私有ELF ABI及Linux入口a0=0、AT_RANDOM、稀疏LOAD和SIGTRAMP边界。

启动器沿用`linux_suite`的cwd/PATH/clone/wait方式；实际采用独立选装`linux_lua <musl|glibc>`，
保持原单参数BusyBox调用、源文件及二进制不变。完整Lua运行入口为
`bash scripts/boot/docker-lua.sh <profile> <官方盘>`，真实契约见负载spec与ADR0015。

### 4.2 Lua判定与补充语义

原始顺序为date、file_io、max_min、random、remove、round_num、sin30、sort、strings。
每组按输入hash/序号/脚本名记录9次wrapper结果，检查START/END唯一性、顺序、丢项/重复/
超时/异常。官方wrapper只按Lua进程退出判断；各脚本的顶层return通常不改变进程exit，
sort比较两个table的身份，strings的uppercase判断反向；sin30精确浮点比较有判定脆弱性，
尚不能预判四组具体结果。不能把脚本缺陷或脆弱判定伪装成内核错误或通过。

独立补充脚本放在隔离可写位置，显式assert/os.exit失败，不改官方原文。覆盖真实日期字段与
时钟来源、创建/读回/关闭/删除后ENOENT、max/min、随机范围与实际时间播种、floor/ceil、
合理且明确的浮点误差界、逐元素排序及字符串操作。保存补充脚本及hash，逐项区分官方
wrapper、补充语义、实际进程状态和参考评分；参考评分版本未核对前不承诺服务器满分。

### 4.3 libctest调查的硬边界

先选两清单均存在的`argv`、`env`、`string`、`clock_gettime`、`fdopen`五项，按四组×
static/dynamic分别调查；身份经本轮盘内清单核对，但这些是**诊断候选，不是已通过项**。
使用原runtest/entry及原有参数，不自写一个跳过SIGCHLD/超时的wrapper替代原入口。

固定参考runtest成功打印`Pass!`后仍return 1，因此需核对实际ELF及START/END内的
Pass!/FAIL、信号和超时，不能将普通“exit0即成功”规则直接套用。单独执行entry仅作定位。
若证实需要rt_sigtimedwait、rlimit或动态装载扩展，先列真实接口、错误码、生命周期、
两架构验证及依赖，再形成实施增量；本计划不预批全部POSIX信号/线程/loader能力。

## 5. 验证、文档与协作

内核实施沿用`zhouzhouyi/os-contest:20260510`，已确认镜像ID为
`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`，执行时重新记录。
日常RV128MiB/LA256MiB、平台1CPU/1GiB；固定QEMU10.0.2与既有9.2.1工具卷，LA NX已知
环境限制仍单列。每轮使用实际源码私有快照、独立日志和可写snapshot/副本，官方盘只读并
核对前后散列。超时值先实测基线再确定，不借用BusyBox的240秒作为未核对的Lua资源契约。
保持35MiB辅助盘及原生p1的2000块容量；Lua从官方ext4原路径执行，不复制约5.89MB ELF到
原生盘。阶段6已处理过LA writebig缺块回归，新增suite代码或测试程序安装前先测实际占块，
必要时沿用可选诊断安装，不能加大FSSIZE、删旧程序或降低writebig断言。历史余量不作本轮实测。

公共exec/ABI改动覆盖双架构、原生及Linux入口、失败exec回滚、CLOEXEC、信号和相关
文件/VM/原生回归；最终复验basic与完整BusyBox。影响平台和最终候选仍运行现有
`scripts/boot/docker-submission.sh`，不得用交互smoke替代；重大exec/VM变化运行完整入口。
若仅完成本轮规划，检查文档本地链接、路径和术语，不重跑无新疑点的阶段6内核测试。

源码行为改变时维护现有ELF/ABI/负载/platform spec；保持当前契约与拟议内容分开。
脚本exec或资源策略若形成新决策，再记录专门ADR并说明与ADR0014的关系，不为只读调查
重复创建同义ADR。新Lua验证器应覆盖缺项/重复/错误分组/失败退出/异常及补充语义失败，
不能只测试打印PASS的正常路径。修已确认的runner元数据printf缺陷时保留旧日志，记录差异。

并行实现先分配启动器/host验证、exec/错误与生命周期、libctest调查等边界，共享
defs/syscall/proc等由明确负责人整合。跨对话使用独立工作副本；当前源码依赖必须
按明确文件/补丁交接，不覆盖其他对话的目录，不更新归属未知的总索引。

## 6. 本轮交接

7A取证以`<测试记录目录>`最终清单为准。新实施前已核对222个构建
输入仍匹配阶段6冻结版，保留既有差异/未跟踪依赖；起点源码记录位于
`<测试记录目录>`。基线独立快照在`<测试记录目录>/`，
复制前/副本/复制后222项hash一致；其后的候选不能混入修复前基线。

## 7. 阶段7实施与证据

### 7.1 实际修复及定点结果

| 增量 | 结果与证据 |
| --- | --- |
| 7B真实基线 | 四组直跑/显式解释各9项exit0；完整wrapper0/9记录、shell0。`<测试记录目录>`；原judge基线0/0/9，显式解释诊断9/9/9，分别保留 |
| errno后的真实fallback | 修正ENOEXEC仍未恢复原链；私有跟踪实际是`./test.sh -> -8`、`/proc/self/exe -> -2`。`<测试记录目录>`，不将参考ash的普通回退假设当盘中事实 |
| 通用shebang与真实链接 | exec.c最多4层/首行256B/可选单参数/argv与env/AT_EXECFN；失败不改mm/fd/signals。linux_lua用普通/bin/busybox链接，真实身份校验清理；不实现proc executable identity。详见ADR0015、ELF/ABI spec |
| 真实时间 | glibc time调用clock_gettime(5)，原实现返回EINVAL；补充时间夹界真实失败后才接入CLOCK_REALTIME_COARSE读取。`<测试记录目录>`；clock_nanosleep(5)仍EINVAL |
| 双架构exec三模式 | `SMOKE_TEST_PROGRAMS=linux_execerrtest bash scripts/boot/docker-smoke.sh <profile> --cpus 4 --commands 'linux_execerrtest errno,linux_execerrtest script,linux_execerrtest oom,linux_entry,linux_fd,linux_clocktest'`两轮exit0；实际目录`<测试记录目录>`、`<测试记录目录>` |
| 第三轮完整Lua | 两架构各用docker-lua.sh运行两libc，四组均9/9原记录、补充PASS、shell0、launcher0；目录`<测试记录目录>`、`<测试记录目录>`，外层exit0、源盘前后hash相同 |
| Lua独立复核/原评分 | `<测试记录目录>`；固定judge_lua.py@44fa7ac65f292580c3974a8252f533c4484ebe6b、文件SHA b07d38ab9bb12c67d1ef5c9adfcd9012671cdcb1c44f21498c9449f8e1b1634f；四组完整日志各score/pass/all=9/9/9。非服务器回执 |
| 容量 | `<测试记录目录>`；FSSIZE2000不变，LA默认空270，clocktest仍5块；RV默认空534。Lua与exec探针选装，诊断盘不跑writebig |
| 平台host | 原22方法和两护栏逐字保留；basic34+BusyBox26+Lua17=77通过。`<测试记录目录>`，126个额外边界反例均拒绝，复核见`<测试记录目录>/verification-final.json` |

所有相对运行目录均在本版本的`<测试记录目录>`。第三轮Lua与exec定点的kernel/user核心与最终
冻结相同，差异只在随后平台contest和两host接线文件；定点结果通过逐文件hash绑定，不能
仅凭相同HEAD推定。首次遗漏stat.h的编译失败、首次trace诊断cast编译失败均保留，未计有效测试。

### 7.2 7E：原libctest前置调查完成

证据`<测试记录目录>`，SHA
`d00ae6de188b7801c5b4c94d996bb16c05b969542c95ac6ced9e0a01cdcb146c`。
调查冻结227输入，前后相同；此快照早于后续Lua最终修复，不能冒充最终候选。
五候选×四组合×static/dynamic共40次原调用计划，实际每组先执行argv，八次均为：

`text
unimplemented syscall 137
argv sigtimedwait failed: Function not implemented
FAIL argv [signal Killed]
`

无Pass!、runner exit1，argv主体是否成功尚不能确认；每组余4项共32次明确未运行。
单独entry-static argv四组exit0仅作诊断；entry-dynamic四组exit127，未定位exec拒绝还是
用户态loader失败。musl所需`/lib/ld-musl-riscv64-sf.so.1`及
`/lib64/ld-musl-loongarch-lp64d.so.1`在根与对应musl/lib均缺；libc.so存在不证明ABI可替换。
glibc已有已核验的镜像解释器适配，不能把其失败也简单归为缺路径。
后续讲义/阶段 8 规划的只读复核修正了资源限制线索：RV glibc 的 static-runner 与
dynamic-runner 两份 argv.log 第12—13行均有 resource=3 的再次 syscall261 及
`src/common/setrlim.c:11: getrlimit 3: Function not implemented`，证明这两次子进程已进入
t_setrlim/getrlimit。原 start 忽略该 helper 返回值，因此仍不能认定它是当前阻断，
也不能证明已执行 execv 或 argv 主体；其他组合的启动261不作同样推断。原始日志与先前
verification.json保留不改，本次新增认识详见[阶段 8 规划](stage-8-libctest-runner-and-dynamic-entry.md)。

后续建议：先独立定义/验证rt_sigtimedwait的pending选择、mask/信号消费、超时/错误与生命周期，
再恢复原五项调查；dynamic entry精确errno与解释器/库ABI另查。fdopen还需核对真实/tmp可写。
本阶段**没有实现137、线程/futex或全量217项，不宣称libctest通过**；新增阶段另行规划。

### 7.3 最终快照与7D验收

- 最终冻结：`<测试记录目录>`，227项输入；
  SHA-256 `45a9c449cb1d0adc1ed95f8c6531f8b35e9788664742426e4062e7134c39965c`；
  同目录`source.sha256.json`与`freeze.json`标识候选源码。
- 平台入口已按basic两组→BusyBox两组→Lua两组运行；Lua每组180秒、BusyBox240秒、basic每项30秒。
  超时停止整轮并关机，不在未知残余后代旁继续。原脚本与逐项判定不改。
- 已通过默认盘4CPU回归：双架构entry/fd/sparse、usertests -q（含writebig）；RV另protect。
  证据`<测试记录目录>`，227输入与冻结相同、盘hash不变。
- 完整入口19/19、外层exit0；`<测试记录目录>`，
  原目录`<测试记录目录>/firmware-full-d3vwuu1z/`。既有脚本漏列mkfs的元数据由
  实际私有容器输入hash补充；8个生成pycache不作为构建输入，canonical227均绑定。
- 双架构后端专项：既有linux_mounttest通过；私有probe先验证有效PT_INTERP正向退出42，
  再测proc/FAT各5种路径（含/./、//、/../、symlink）×direct/shebang/PT_INTERP共30次EACCES，
  每次检查原PID/mm/CLOEXEC/fd偏移；96次mount/umount与288次exec有限并发、60秒严格上限通过。
  证据`<测试记录目录>`及probe.patch；仅私有Makefile安装
  与probe差异，kernel与冻结相同。此为有界压力证据，不是对所有锁竞争的形式证明。
- 最终basic独立/同次启动四轮各64/64（合256/256）、BusyBox四组各55/55与补充通过；
  六driver exit0、源盘host/container前后hash一致，证据`<测试记录目录>`。
- QEMU10.0.2/9.2.1双架构平台全部通过，两个外层脚本均exit0：每架构basic64/64、
  BusyBox两组各55条及补充、Lua两组各9条及补充、无输入自动关机、官方/native盘hash不变。
  `<测试记录目录>`；实际QEMU10目录为
  `<测试记录目录>`、9.2.1为`<测试记录目录>`，按qemu-version.txt核对，
  不按并行生成的目录名猜测。离线隐藏文件过滤构建及重复make all导出一致性也通过。
- 原评分器最终平台重放见`<测试记录目录>`：
  八组Lua各9/9/9；八组BusyBox各score/pass/all=54/54/55，仅缺原盘不存在的kill10；
  八份execve各3/3、mount及umount各5/5。原body与评分器未修改；不是服务器分数回执。
- 全阶段最终证据索引为`<测试记录目录>`；
  `stage7-product-delta.json`列出相对阶段6的11个修改与5个新增构建输入，无删除。
  文档事实复核见`<测试记录目录>`，主路径两阶段限制
  和shebang仅空格/tab的契约已校正。
- Docker固定镜像ID与第5节一致。源盘只读、每轮独立snapshot；平台1CPU/1GiB，
  日常RV128MiB/LA256MiB，多核定点为4CPU；LA完整NX专项仍未计通过。
- Git仍在来源版本/fix/platform-submission、HEAD9af2721；阶段6和7必要候选文件均须保留。
本轮不自动启动阶段8。

### 7.4 续接与下一步边界

仍为`9af2721880925808747c6321dd783d018d152d3f`；所有阶段6/7源码、文档与
各阶段日志由上节指向，可用于重现当前候选。

当前basic/BusyBox/Lua已经完成本地固定测试集与两版平台验证；最新逐组合表统一在
[状态表](../spec/official-test-status.md)。Lua原脚本逐项raw exit未知的限制、BusyBox参考评分
缺kill10、LA固定QEMU完整NX阻塞、有限VFS/普通信号/独立mm边界继续保留。

下一阶段建议以7E的rt_sigtimedwait真实契约与dynamic entry精确错误定位为起点，再恢复
原runner五项小集合。不能从本轮调查完成推定全217项已批准实施，也不能通过替换ABI不明的
musl解释器、跳过runner信号等待或改变官方脚本得到通过。本轮到阶段7收口，不自动实施阶段8；
