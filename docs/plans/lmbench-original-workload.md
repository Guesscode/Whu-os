# lmbench 原负载取证与公共接口路线

状态：2026-11-22 草案待审阅。此次只完成规划前的只读核对，未运行lmbench，未改变六组默认入口。
建议先审阅并实施LM0；LM1—LM3按LM0原消费者证据再明确接口、规格、ADR及验收，不因本计划存在自动获准。

跟进实施以本页末尾的顺序为准。上面的状态和下文前六节记录原草案提出时的基线。

## 1. 目标与基线

建议下一项推进原lmbench，而非立即进入优化阶段：它能继续检验现有文件、pipe、fork/exec、信号与等待链路，
同时原脚本的资源、select与共享映射缺口已可定位。UnixBench、网络工具和LTP继续单列，不批量执行。
网络保持此前暂缓决定；本地管道与进程通信不需要先实现IPv4 socket。

运行时代码基线为`92031cf`，公共前置为`a94acc3`；389项IO-ENTRY输入归档SHA256：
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
| select | 原argv含`lat_select -n 100 -P 1 file`；当前pselect6只支持nfds=0，正值EOPNOTSUPP | 原ELF使用哪个入口、fd集合及控制管道由LM0轨迹确认；不能以零fd等待能力代表完成select |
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
| LM0：原入口取证（建议先实施） | 冻结四组合原输入；核对24个argv及全部operand/辅助路径；先RV musl单条原argv定位common harness首个阻塞，再对照其余组合及原整脚本 | 逐身份记录完成、失败、观察超时、未到达、环境/资源阻塞；交付首因与最小接口建议。仅进程0、计时或shell0不通过 |
| LM1：公共接口候选（待LM0后审阅） | 优先闭合原消费者需要的普通文件/管道fd集合等待；若确认harness需要额外计时/统计，再提最小真实合同 | FD引用、EBADF/坏指针、期限/临时mask、EINTR、STOP/CONT、并发close和exec暂停均有正反验证；原六组零回退 |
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
- B当前并行进度未知；此表为拟定分工，开工按明确交接确认，不占用其后端文件或根据worktree列表宣布独占。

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

静态准备已完成，LM0运行基线、LM1—LM4均未实施；lmbench仍是未运行状态，不新增通过数或线上分数。
本轮只授权当前成果的本地分段commit和本草案，未授权据此实施新机制、合并、推送或清理。
后续开工先核对实际HEAD、未提交变更、服务占用、资源及本草案的批准范围；不能把文档当成跨对话锁。

## 跟进实施从原盘取证走到默认入口验收

以 [PR #11](https://github.com/sevailen/Whu-os/pull/11) 的 `49ae4c8` 为比较基线。固定两架构、两套 libc 的原脚本、ELF、参数与镜像哈希。先跑现有六组入口，留下每个测点的基线，再按实际故障推进下面各批。

| 顺序 | 改动 | 验收证据 |
| --- | --- | --- |
| 第一批 | 可写 ext4 符号链接 | 目标解析、原子失败、冷启读回 |
| 第二批 | `pselect6` 描述符等待 | 读写集合、超时、信号、100 个描述符 |
| 第三批 | 客体 IPv4 TCP 和 UDP 回环 | 原版 socket 测点、数据报和半关闭 |
| 第四批 | 实时计时器和资源统计 | 信号触发、注销、原版计时用例 |
| 第五批 | ext4 共享映射与文件缺页 | 跨进程同页、同步、截断和按需加载 |
| 第六批 | 96 进程环的系统容量 | 八个原参数档位、耗尽和回收 |
| 最后一批 | 原脚本入口和正式回归 | 四组合逐项结果、六组旧测点对比 |

测试层级由需要的反馈决定。文件格式或算法可以先用宿主测试定位，涉及系统调用、并发、启动或原始负载时，可以直接使用 `scripts/docker-run.sh`。同一批的首次测试可以只选能区分故障原因的架构。影响提交的结论要有 RISC-V 和 LoongArch 的实测支持，最终再用冻结的代码快照运行完整入口。

IPv4 回环使用客体内的端口表，地址范围为 `127.0.0.0/8`。UDP 接收队列保存每个数据报的来源和边界。TCP 监听队列连接客户端与服务端，两个方向各有字节队列，读写、阻塞和关闭继续走普通描述符接口。

文件按需加载也要检查内核对未访问页的操作。补测 `wait4` 跨页写回、`clone` 写入父进程 TID、资源上限和信号状态写回，以及从文件页执行的信号处理器。涉及锁的路径在持锁区外处理可能等待磁盘的缺页。

原 `lat_ctx` 环的 96 个进程需要 192 个管道描述符，运行器和原有描述符还占用额外槽位。任务、进程描述符和系统文件表分别按 128、256、320 配置，并用原参数跑满八档。扩大描述符上限后，`exec` 的待关闭清单放进单独分配的页，避免深层文件读取和中断合计耗尽内核栈。

独立 `linux_lmbench` 入口用 `TEST_PROGRAMS=linux_lmbench` 构建。用 `CPUS=1`、`QEMU_MEM=1G` 和 `XV6_EXT4_IMAGE` 启动对应架构的 Docker 开发入口后，在客体里运行 `linux_lmbench musl` 或 `linux_lmbench glibc`。运行器使用原盘的 BusyBox ash，准备可写临时路径，并核对子进程退出和清理。每个组合都保留脚本结束、清理结果及逐项输出。

`lat_proc exec` 直接执行 `/tmp/hello`。两张正式盘上的四份 `hello` 都是没有解释器声明的文本，原程序收到 `ENOEXEC` 后仍会打印耗时。
官方打包规则把构建树里的包装脚本复制进测试盘，原测量脚本也在 `exec` 之后才复制 `hello`。
[原打包规则](https://github.com/oscomp/testsuits-for-oskernel/blob/4b40ee92e8b594fb20e3957ebc2f79ad43aca538/Makefile.sub#L65-L68) ·
[原测量脚本](https://github.com/oscomp/testsuits-for-oskernel/blob/4b40ee92e8b594fb20e3957ebc2f79ad43aca538/scripts/lmbench/lmbench_testcode.sh#L19-L22)

候选补丁使用现有 `hello_main` 构建独立的静态 ELF，测量脚本在执行前将它复制到 `/tmp/hello`。
两张私有候选盘沿用了原 `lmbench_all` 和原参数。单独运行 `lat_proc exec` 与 `lat_proc shell` 时，四组合共 1,506 次装载成功并正常退出。
用本机竞赛镜像跑完整候选脚本时，四组合各有 24 个子项和 `lat_ctx` 八档输出，均正常结束并清理资源。原盘和候选盘各自的前后哈希一致。
候选补丁和两轮收据在 `logs/run/pr11-followup/official-lmbench-fixture/`，文件名分别为
`upstream-hello-executable.patch`、`hello-elf-receipt.json` 和 `candidate-full-receipt.json`。
正式评测配置仍引用 `pre-20250615`。默认第七组接入要等修复后的正式测试盘发布，再用该盘完成四组合逐项验收。
[官方评测运行说明](https://github.com/oscomp/autotest-for-oskernel#3-prepare-auxiliary-test-data)

提交前比较原六组的逐项得分、工作负载输出、自然关机结果和镜像哈希。通过验证的实现先推送到 `Guesscode/Whu-os` 的主题分支，再以 PR #11 的头分支为基底向 `sevailen/Whu-os` 提交跟进 PR。若 #11 已合入，则以包含该提交的上游目标分支为基底。
