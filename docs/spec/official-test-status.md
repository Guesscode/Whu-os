# 官方测试集最新通过情况

最后更新：**2026-11-15（Asia/Shanghai）**。

服务器与本地使用相同测试集，已由用户确认。本页统一维护该测试集的最新本地实测结果；
服务器实测回执尚未录入。用户批准的278已实现，最新234输入候选static20/20、musl
dynamic10/10通过；glibc dynamic两次argv仍映射失败、其余8项未运行。完整入口及独立
basic/BusyBox/Lua及两版完整平台均已通过；阶段8已批准范围完成，mmap新机制仍只规划，其余8类未运行。
本表分别绑定最新234与历史A+B源码，不将小集合通过表述为全套libctest通过。
各套件统计单位不同，不将它们相加计算总通过率或服务器得分。

## 1. 最新结果

RV表示RISC-V，LA表示LoongArch；musl/glibc是两套C运行库。
“规模”按一个架构、一套libc计算；“未运行”没有通过率，不能填写为0/N。

| 测试集 | 单组合规模/单位 | RV musl | RV glibc | LA musl | LA glibc | 最近实测与证据 |
| --- | --- | --- | --- | --- | --- | --- |
| **basic** | 32个程序 | 32/32 | 32/32 | 32/32 | 32/32 | 最新234，2026-11-15；独立/同次E44、两版平台E43，原断言各102/102 |
| **BusyBox** | 55条原wrapper记录 | 55/55+补充通过 | 55/55+补充通过 | 55/55+补充通过 | 55/55+补充通过 | 最新234，2026-11-15；E44/E43，参考54/55另述 |
| **Lua** | 9个原脚本 | 9/9+补充通过 | 9/9+补充通过 | 9/9+补充通过 | 9/9+补充通过 | 最新234，2026-11-15；E44/E43，原judge9/9 |
| libctest | 全套static107/dynamic110，本轮各选五项 | static5/5；dynamic5/5候选通过 | static5/5；dynamic argv失败，其余4未运行 | static5/5；dynamic5/5候选通过 | static5/5；dynamic argv失败，其余4未运行 | 278候选，30通过/2失败/8未运行；E41；不是全套217成绩 |
| libcbench | 1次程序调用，内部含多项基准 | 未运行 | 未运行 | 未运行 | 未运行 | — |
| iozone | 8次工具调用 | 未运行 | 未运行 | 未运行 | 未运行 | — |
| lmbench | 24次顶层工具调用 | 未运行 | 未运行 | 未运行 | 未运行 | — |
| UnixBench | 27次基准调用 | 未运行 | 未运行 | 未运行 | 未运行 | — |
| iperf | 6个网络场景，另启服务器 | 未运行 | 未运行 | 未运行 | 未运行 | — |
| netperf | 5个网络场景，另启服务器 | 未运行 | 未运行 | 未运行 | 未运行 | — |
| cyclictest | 4个场景，另有hackbench负载 | 未运行 | 未运行 | 未运行 | 未运行 | — |
| LTP | musl2820/glibc2840个候选普通文件 | 未运行 | 未运行 | 未运行 | 未运行 | 尚无有效执行用例分母 |

最新62入口/234源码在QEMU10.0.2/9.2.1完整平台链均通过，每版本每架构basic64/64、
BusyBox两组各55条、Lua两组各9项；四个架构/版本均单核1GiB，无输入执行后关机，两个
外层driver均exit0，官方源盘及原生辅助盘前后hash一致，导出产物两版一致（E43）。
同一234源码独立/同次启动basic四轮各64/64，共256/256；独立BusyBox四组各55条、Lua
四组各9项及补充通过，八driver和outer0、源/盘hash闭环（E44）。
A+B的61入口历史为E36/E34，137轮为E25/E26，阶段7为E15/E16；不借旧成绩代替本轮实测。

BusyBox的55条记录含2条提示，保留原顺序与重复项。独立补充检查已验证false退出1、
追加内容、后台终止及回收；原脚本未采集的逐命令退出码仍为未知，不倒填补充调用的结果。
最新独立四组及平台八组在固定参考评分器中各得score/pass/all=54/54/55，它期待当前盘中没有的`busybox kill 10`；
完整执行、补充语义与参考计分分别保留，不能把55条记录直接写成55分。当前独立/平台
原评分器重放见E44/E43，A+B历史为E36/E34、137轮为E25/E26、阶段7/6分别为E17/E6；
没有改源盘补造kill10。

Lua修复前完整wrapper四组均有9次脚本exec错误、0/9条结果记录，外层仍exit0；直跑和显式
解释的9/9仅为定位诊断，不替代完整脚本结果。修复后四组原wrapper各9/9，补充语义通过，
原judge_lua.py@44fa7ac65f...对独立四组及最终平台八组完整日志重放均score/pass/all=9/9/9
（E9、E17）；A+B独立四组及平台八组原judge重放也均9/9/9（E36/E34），没有服务器实测回执。
最新278独立四组及平台八组原judge同为9/9/9（E44/E43）。
历史libctest调查使用早于最终Lua修复的阶段7E快照（E10）；没有借用最终冻结标签。
五候选原runner共40次计划，实际八次argv均为sigtimedwait失败、signal Killed、无Pass!；
余32次候选未运行，不把它们记为失败。单独static entry四组0与dynamic四组127仅是诊断。
阶段8新基线也复现上述137失败（E19）；137后四次static argv主体Pass但setup-blocked，
四次dynamic argv失败，各模式其余16次not-run（E20/E21）。完整通过仍为0；最终host
解析器重放上述新旧16份日志，分类不变，拒绝诊断碎片及EOF裸CR误通过（E22）。
后续A-only原static20为15/20，四fdopen因/tmp缺失而ENOENT；私有预建真实/tmp后19/20。
B统一准备/tmp和真实运行库资源后，原static19/20，唯一RV glibc clock仍因启动时278
ENOSYS遗留errno38失败；硬件断点证明113 raw/libc返回0。B的musl dynamic双架构各5/5；
glibc dynamic均已找到libm，222首错EINVAL：RV文件映射flags0x802，LA匿名PROT_NONE
预约flags0x822。未实测到MAP_FIXED或FD_EXT4/ENODEV；不能按后续静态缺口冒充首错（E29—E31）。
用户随后批准真实278，新234快照原static20/20、musl dynamic10/10，32次已执行原调用均
runner256/1、launcher0、真实EOF/cleanupok；glibc仍两次libm映射FAIL/127，余8not-run。
没有修改原断言、清errno或按case特判（E41）；先前19/20及GDB失败原样保留。
其余套件规模来自原脚本及
[测试要求分析](official-test-requirements.md)；LTP候选文件还含辅助程序，不能当成独立用例数。

## 2. 结果绑定的源码与环境

| 项目 | 当前记录 |
| --- | --- |
| worktree / 分支 | `/home/sevailen/whu-os-platform-submit` / `fix/platform-submission` |
| 测试时HEAD | `9af2721880925808747c6321dd783d018d152d3f`，测试时另含阶段6/7/8未提交实现；该历史标识不改写 |
| 已提交源码 | `8bf3deb`及其前置提交已收录全部234项产品输入，与最新冻结逐项一致；后续文档提交不改变被测源码 |
| 阶段6历史快照 | `logs/run/stage6-final-acceptance-q511l_9u/source.tar` |
| 阶段6历史SHA-256 | `7a98e4adb2c18540ac3c24eed3db25d60309af416ca0ffeb532623c9bc9c44d0` |
| 源码清单 | 同目录`source.sha256.json`为阶段6的222项历史通过基线；阶段7已改变，不再零差异 |
| 阶段7最终冻结 | `logs/run/stage7-final-acceptance-vtz0dy59/`；227输入，archive SHA `45a9c449cb1d0adc1ed95f8c6531f8b35e9788664742426e4062e7134c39965c`；最终验收通过，证据E0 |
| 137轮最终冻结 | `logs/run/stage8-final-candidate-_cu09e34/`；231输入，archive SHA `f1141768e647b88223f75c1850d25b88c59d02d5a7cd5b8a54b2517ff844135f`；历史E27 |
| A+B历史冻结 | `logs/run/stage8b-launcher-ggtvrfi5/candidate-buildfix/`；233输入，archive SHA `131575032ebfd519b7f962b14603656a3d7f3fb825a20079a2f9b9da1d2b702c`；当时static19/20 |
| 最新278冻结 | `logs/run/stage8-getrandom-candidate-wbpijbn1/`；234输入，archive SHA `f50a1776cf5ee428b4e97b5dad8e09e44290cd65edf36ae7bbffcddb9b347eba`；本轮批准机制/专项/static20及约定回归通过，整合E45 |
| Docker | `zhouzhouyi/os-contest:20260510` |
| 镜像ID | `sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d` |
| QEMU | 10.0.2及既有只读工具卷中的9.2.1 |
| basic资源 | 单核；日常RV128MiB、LA256MiB；独立/同次启动分别记录 |
| 平台资源 | 每架构单核/1GiB，原平台磁盘顺序，无人工输入 |
| 测试盘 | 项目固定初赛盘；路径、来源和SHA见[资源清单](test-inventory.md) |

仅检出HEAD不能还原完整阶段6或7实现。Lua第三轮核心与最终冻结相同，只有后续平台入口
和两host接线文件改变；逐文件hash绑定于E9/E13，最终平台已按完整冻结独立实测通过（E16）。
137轮的137专项及原runner用较早231候选`2f18b8f8...`，仅两个host parser与该轮最终
`f1141768...`不同；该轮核心、构建输入及客体runner/命令相同，最终判定经E22重解析。
E23的11个实际调用脚本与137轮最终候选逐文件相同，不能把相同核心写成全231文件相同，
也不把137轮核心冒充后续增加261的A+B核心。
A+B默认/平台回归用首个233归档`55b9cd01...`；其中可选B程序清零触发memset、选装链接失败，
后修正版`13157503...`仅改变该未在默认/提交盘安装的C文件，232/233相同。两版归档保留；
修正版已独立重建默认两架构六项产物及提交四导出，与实测字节相同（E35），不能写全源码相同。
B选装Lua的两架构内核/两盘及各50个实际用户ELF也已由修正版独立重建，完整SHA相同，
ELF头/machine核验通过；排除原glob采到的.d文件，原辅助magic采集不足的exit1保留，不
归成内核回归失败。绑定见E36同目录`lua-rebuild-binding/verification.json`。
B选装、实际原runner及生命周期验收直接用修正版233（E31）；没有用默认构建替代可选B构建。
最新278改变真实内核接口，因此234重新执行专项、原runner、完整入口、独立基线和两版
平台（E39—E45），不沿用A+B的233相同产物绑定来宣称新内核通过。

## 3. 项目回归与补充检查

以下区分阶段8已完成回归与阶段6/7历史专项。它们不加入官方套件分母，
也不将19个回归分组写成19类官方测试。

| 检查 | 最新可绑定结果 | 证据 |
| --- | --- | --- |
| 完整入口矩阵 | 最新234输入19/19，RV8CPU/LA12CPU默认盘usertests/writebig、双架构4CPU entry/fd/sparse、RVprotect通过；62次QEMU/source/kernel/backing闭环，outer0 | E42 |
| 文件/描述符/入口/稀疏内存 | 最新234双架构4CPU entry/fd/sparse通过；clock专项见E40。137轮exec三模式、clone/TID/ppoll及文件专项为E24历史，本轮未重复这些独立测试；初次资源漏配失败仍保留 | E42、E40；历史E24 |
| 系统观察 | 阶段6历史双架构4核专项通过；阶段7未重跑独立systemtest | E1 |
| 页保护专项 | 最新234 RV通过；LA含NX的完整专项仍有固定QEMU环境阻塞，**未记通过** | E42及[阶段5交接](../plans/stage-5-elf-and-page-protection.md#9-本轮验收与续接) |
| 内存统计核验 | 阶段6私有插桩累计263555次真实PTE比较，零差异；阶段7未重跑该插桩 | E5 |
| 挂载/exec后端拒绝与并发 | 阶段7双架构mount回归、proc/FAT三种exec路径拒绝与有限并发通过；测试仅私有probe，kernel同冻结 | E14 |
| 普通信号同步等待137 | 阶段8候选双架构4CPU新137/旧133/signal通过，真实launcher0；500ms等待约597ms。137相关保基线回归见E23/E24/E26，原runner仍有其他阻塞 | E18、E22—E24、E26 |
| 固定栈查询与信号回归 | A候选双架构4CPU rlimit/137/133/signal/clock客体PASS、launcher0；每架构8次真实guard/hole SIGSEGV+wait11。中断导致Docker外层码未采集，不补造0 | E28 |
| B资源与生命周期 | 双架构各76条namespace断言通过；真实继承EOF、异常活后代/exec失败deferred及资源保留；55host和3506独立检查通过 | E31/E32 |
| 最新278随机及旧机制 | 双架构4CPU random/rlimit/137/133/signal/clock六项PASS及launcher0、两Docker/outer0，234源及native盘hash闭环；OpenSSL独立KAT/耗尽/并发/清零host测试另列 | E39/E40 |
| mount/umount原断言 | 最新234平台八份libc body中，mount/umount各5/5；execve各3/3；完整32项共102/102断言 | E43；历史E34/E1/E17/E26 |

阶段6记录的cooperation原basic CLI因保留行尾LF，mount/umount实际各2/5；这是另一评分器
的历史差异，本阶段未重复运行该CLI。当前使用原testsuits CLI重放，正文及评分器均未改写。

## 4. 证据入口

路径均相对worktree根目录；完整日志不纳入Git。最新批准范围完成索引为E45（阶段8），
静态20门槛达到，动态glibc仍两失败/八未运行，不能把已批准范围收口写成全套通过。
阶段7历史总索引为E0，阶段6历史索引为
`logs/run/stage6-final-acceptance-q511l_9u/verification.json`。
137轮整合索引为E27；A+B历史整合及当时未完成项为E37。

| 编号 | 路径 |
| --- | --- |
| E0 | `logs/run/stage7-final-acceptance-vtz0dy59/verification.json`，阶段7最终历史总索引 |
| E1 | `logs/run/stage6-final-basic-system-qfdg5glp/verification.json` |
| E2 | `logs/run/stage6-platform-final-qemu1002-hf0pho94/verification.json` |
| E3 | `logs/run/stage6-platform-qemu921-postperf-6ctahrhv/verification.json` |
| E4 | `logs/run/stage6-final-acceptance-q511l_9u/firmware-verification.json` |
| E5 | `logs/run/stage6-la-sparse-audit-kccrqn1p/audit-verification.json` |
| E6 | `logs/run/stage6-platform-final-qemu1002-hf0pho94/offline-final/verification.json` |
| E7 | `logs/run/stage7-resource-audit-ap9m5jxg/inventory.json`，只读资源证据 |
| E8 | `logs/run/stage7-lua-baseline-3yqd7a4h/verification.json`及`reference-lua/verification.json`，修复前真实基线 |
| E9 | `logs/run/stage7-lua-third-review-rIHx4JnO/verification.json`，四组第三轮及原judge离线重放 |
| E10 | `logs/run/stage7-libctest-discovery-anmi578l/verification.json`，原runner小范围调查 |
| E11 | `logs/run/stage7-final-acceptance-vtz0dy59/firmware-verification.json` |
| E12 | `logs/run/stage7-native-final-xpzilzk7/verification.json` |
| E13 | `logs/run/stage7-final-acceptance-vtz0dy59/exec-clock-verification.json`及`targeted-source-binding.json` |
| E14 | `logs/run/stage7-exec-backends-jiptto72/verification.json`，私有probe差异见同目录probe.patch |
| E15 | `logs/run/stage7-final-basic-busybox-rkoo35z7/verification.json`，最终basic四轮与BusyBox四组 |
| E16 | `logs/run/stage7-final-acceptance-vtz0dy59/platform-verification.json`，两版QEMU双架构完整平台链 |
| E17 | `logs/run/stage7-platform-reference-1BYeFwNu/verification.json`，最终平台原评分器离线重放 |
| E18 | `logs/run/stage8-timedwait-probe-4vh4qrc5/verification.json`，231输入候选137及旧信号定点 |
| E19 | `logs/run/stage8-libctest-baseline-vhm04gv8/verification.json`，阶段7最终核心上的本轮新基线 |
| E20 | `logs/run/stage8-runner-after137-u5o2lwph/verification.json`，137后原runner仍有setup/动态阻塞 |
| E21 | `logs/run/stage8-dynamic-f7ly-UY2Ww0AO/verification.json`，rawexec动态定位及F7LY只读对照 |
| E22 | `logs/run/stage8-libctest-parser-fix-lw0senr5/verification-final.json`及`logs/run/stage8-timedwait-probe-4vh4qrc5/parser-audit/review-5514fbe91226.json`，最终parser及新旧16日志重放 |
| E23 | `logs/run/stage8-firmware-native-rOAni5il/verification.json`，19组完整入口、默认盘及当前候选核心绑定 |
| E24 | `logs/run/stage8-exec-task-nf307e88/verification.json`，exec/ppoll/文件专项与保留的资源漏配失败 |
| E25 | `logs/run/stage8-final-basic-busybox-lua-fqug2xa0/verification.json`，当前独立basic四轮、BusyBox/Lua各四组合及原评分器重放 |
| E26 | `logs/run/stage8-platform-final-80q24ml6/verification.json`，两版QEMU完整平台链及原评分器完整正文重放 |
| E27 | `logs/run/stage8-final-candidate-_cu09e34/verification.json`，本轮137及保基线整合索引，明确阶段8仍未完成 |
| E28 | `logs/run/stage8-rlimit-probe-sewah93j/verification.json`，A固定栈查询及新旧信号专项 |
| E29 | `logs/run/stage8a-static-recovered-3ejv0s27/verification.json`，A-only原static20为15/20 |
| E30 | `logs/run/stage8a-static-fixtures-nlzzt9z7/verification.json`，真实/tmp正对照19/20及原RV ELF硬件GDB取证 |
| E31 | `logs/run/stage8b-launcher-ggtvrfi5/verification-corrected.json`，B机制、原runner及私有生命周期；原report保留，修正仅RV映射说明元数据 |
| E32 | `logs/run/stage8-b-independent-parser-q51sx14c/verification.json`及`buildfix-review.json`，独立3506检查及修正版绑定 |
| E33 | `logs/run/stage8-ab-firmware-native-9a2vkfeq/verification.json`，A+B首233的19组及默认原生 |
| E34 | `logs/run/stage8-ab-platform-pd0chufz/verification.json`，两版完整平台及原评分器重放 |
| E35 | `logs/run/stage8-ab-artifact-binding-bt7zjx33/verification.json`，修正B可选C后的真实默认/提交产物相等绑定 |
| E36 | `logs/run/stage8-ab-basic-busybox-lua-_0hl1c1m/verification.json`，当前内核独立basic/BusyBox/Lua |
| E37 | `logs/run/stage8-ab-execution-1gfrnbni/verification.json`，A+B历史整合，当时static19/20 |
| E38 | `logs/run/stage8-f7ly-getrandom-review-sbr0k3uo/verification.json`，F7LY随机链源码查询，非执行成绩 |
| E39 | `logs/run/stage8-getrandom-host-review-tekATO8h/verification.json`，真实provider/函数私有host机制测试及OpenSSL oracle，不能代替guest |
| E40 | `logs/run/stage8-getrandom-probe-zk8d2grq/verification.json`，最新234双架构4CPU random及旧机制专项 |
| E41 | `logs/run/stage8-getrandom-libctest-jde3tr65/verification.json`，最新234原static20、musl dynamic10及glibc首阻塞 |
| E42 | `logs/run/stage8-getrandom-firmware-native-dyukvqtj/verification.json`，最新234完整入口及默认原生 |
| E43 | `logs/run/stage8-getrandom-platform-220b79jc/verification.json`，最新234两版完整平台/关机/原score |
| E44 | `logs/run/stage8-getrandom-basic-busybox-lua-b11rjz77/verification.json`，最新234独立basic四轮、BusyBox/Lua及原score |
| E45 | `logs/run/stage8-getrandom-execution-carxlcw8/verification.json`，最新234及本阶段批准范围整合/续接 |
| E46 | `logs/run/stage8-f7ly-mmap-review-c8f9eu5y/verification.json`，参考mmap机制及回滚限制的只读源码查询 |

实施过程见[阶段6](../plans/stage-6-basic-and-busybox.md#11-阶段6最终验收与交接)，
阶段7实施与交接见[阶段7](../plans/stage-7-lua-and-libctest-discovery.md)，
本轮继续见[阶段8](../plans/stage-8-libctest-runner-and-dynamic-entry.md)。

## 5. 后续维护规则

1. 每次正式测试或阶段验收后更新本页相应组合、实测日期、源码清单、环境和证据入口；
   阶段文档保留历史过程，其他文档以链接引用本页的最新状态。
2. 未执行填“未运行”；只执行一部分时分别写通过、失败、超时和未运行数量，保留原顺序与身份。
   静态发现的缺口只记为依赖线索，不能冒充已经测出的失败。
3. 影响相关套件的内核/ABI/启动器改变后，旧通过数标为“历史通过，当前待回归”，回归通过后
   才恢复当前通过；纯文档修改不使既有源码结果失效。不得用旧快照绿色结果覆盖新失败。
4. basic、BusyBox、Lua、static/dynamic libctest及补充/原生回归分别计数。记录完整执行、
   输出语义和参考评分的差异；有服务器实测回执时另记来源，不覆盖本地记录。
5. 不为更新状态表自动扩大实现或测试范围，不在没有授权时提交、合并、推送或清理worktree。
