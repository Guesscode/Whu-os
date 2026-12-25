# iozone 原负载与公共接口接续

> 2026-11-23接续：用户已批准先合并#11，再分项处理#13。#11已合入xv6-test，
> 本批仅整合可写ext4符号链接，目标、依赖及验收见第9节；网络部分保持独立。

状态：2026-11-21 批准范围内源码、独立原入口和六组默认提交回归已收口；原11/12向量模式不支持保留，未满足原8请求全部通过。网络与性能优化不加入。
依赖[历史合作分工](https://github.com/sevailen/Whu-os/blob/5bd0604392247698a649c4f132ba6460e9f3b70d/docs/plans/next-stage-linux-compatibility.md#2-两线角色与文件归属)、
[B后端合同](../spec/next-stage-functional-contract.md#4-上游-lwext4-可写后端)及P4-ENTRY已验收输入。
基线HEAD为`1fdd842`，包含未提交P4成果的381项实际输入归档SHA256为
`8b82cfb521d69733500b510476578ed1e857d68b4245968483d642dc40bcbfee`；不能仅用HEAD代表当前实现。

## 目标与责任

推进原iozone脚本8次调用，保留4MiB首项、后七项4进程×1MiB、记录长度和原ELF/脚本。
先原入口失败基线，再按真实消费者补A负责的公共接口；文件侧原负载验证与后端能力仍沿用B分工。
B当前并行状态未知；本批不修改`kernel/lwext4/`后端/上游或B专属计划，不重做已交付的页源/pin接口。
公共fd、用户拷贝、syscall、mm/futex、exec/VMA、路径/运行入口和最终整合由A负责。
如后端接口确实不足，记录具体原型、所有权、错误及依赖，不能猜测B尚未交付的行为。

## 阶段与验收

1. **IO0：固定输入与原失败基线。** 核对双架构musl/glibc原脚本、iozone、BusyBox、解释器及库身份。
   四份iozone均有PT_INTERP（RV/LA musl为ET_EXEC，glibc为ET_DYN），不能沿用libcbench的静态前提。
   从RV musl开始，以原cwd/原脚本诊断，再核对其他组合；普通与私有诊断结果分别保留。
   不把shell0、组标记或吞吐数字单独当通过；记录8个真实调用、失败/超时/未到达和后代状态。
2. **IO1：最小资源和运行链。** 复用p3容量、设备租约及B对象/文件接口，核对可写cwd、
   相对程序、动态解释器和库的实际解析。IO0时p3尚未接exec/mmap；本轮已消费B的既有接口完成公共接线，按原路径真实依赖验证，
   不擅自迁整棵测试树、不修改官方盘或用私有ELF代替官方程序。
3. **IO2：A公共缺口。** 只实现取证确认的SysV IPC_PRIVATE共享段、sync81及必要文件/装载生命周期；匿名SHARED和定位向量IO仍是未证实候选。
   共享段须真实跨fork可见、引用释放/OOM/回滚正确，不能只放开flag或以CLONE_VM替代四个进程。
   B4公共接线如确为必要，复用B对象pin/页源，证明EOF、写执行互斥、卸载/close/unlink与失败路径；
   不将PRIVATE验收外推SHARED，不新增无消费者机制、网络或新分配器。
4. **IO3：原负载与回归。** 四组合原8次调用逐项核验规模、实际完成/错误、等待和资源回收。
   公共ABI双架构验证，mm/锁修改补1/4CPU与exec/信号/futex/TLB相关回归，重大链路跑完整入口。
   最终对照原1252身份、1544断言和libcbench负载，保留libctest792/868的76项原FAIL及原5秒预算。
   默认提交接线须在独立原负载验证完成后交付，并核实总预算和无输入双架构关机；未接入不得写成已接。

## 验证与交接

仅规定Docker镜像和QEMU9.2.1，复用兼容空闲服务容器；独立源码/构建/日志和snapshot，源盘只读。
原共享盘及其他对话不写入，不新开测试容器。CPU/RAM、镜像ID、实际命令、源码/输入SHA、
原失败和修复结果写入既有`logs/run/`与唯一[测试表](../spec/official-test-status.md)。
正式成绩、原输出合同、私有工作量诊断和后端专项分别记账；旧B5盘准备不代表整套iozone已通过。

实施批次当时未授权提交；2026-11-22用户已明确授权按阶段本地commit，交付记录见第8节。
本轮不执行merge、push或清理；源码与证据仍按各自快照绑定。
续接位置为本计划：追加具体完成项、关键接口、证据、B依赖和下一步；不另建重复过程日志。

## 4. IO0实测前提修正与最小SysV IPC（已批准）

RV musl/glibc原脚本及私有调用轨迹已确认：首项在原生upper写第268个1KiB块时返回EFBIG；
七个`-t4`程序首先调用`shmget(IPC_PRIVATE,8192,IPC_CREAT|0666)`，syscall194返回ENOSYS，
尚未创建4个worker。原shell最后echo仍返回0，故不算通过。
原ELF均导入shmget/shmat/shmctl；实际进程共享前置是SysV IPC，不是原方案候选匿名MAP_SHARED。
四组合均已复核；LA首项分别在musl第255块、glibc第254块遇到ENOSPC。模式11/12另有原程序“Selected test not available on the version”输出，
是否编入向量测试继续通过原ELF核验，不把新增preadv/pwritev分派当作自动解决方案。

用户已批准纳入本轮，最小调整为只支持原消费者需要的IPC_PRIVATE真实共享段：

- 194 shmget、196 shmat、195 shmctl的IPC_RMID，以及197 shmdt/退出清理；
  保留共享段ID、真实页对象与引用，不用返回地址冒充ID，不用malloc或CLONE_VM模拟四进程。
- 大小沿用有界普通映射上限，段数有界；支持已证实flags，其他命名key/命令明确拒绝；
  不扩大SysV消息队列、信号量或IPC namespace。实际进程权限/错误和RMID后存活须有合同。
- fork继承同一物理页，exec/退出/解除附接及失败回滚释放本方引用；RMID后最后附接关闭才回收。
  页表/TLB、VMA拆分及相关共享等待必须复用既有公共生命周期，不能只增加syscall分派。
- 验证跨fork双向可见、RMID/最后引用、坏ID/地址/大小/flags、OOM和多核，随后原脚本和旧身份回归。

该调整已获用户明确批准；继续双架构原入口、ELF能力核验、B接口交接并实施最小对象模型。
不将原程序的模式能力问题计为内核修复后的PASS。

## 5. 已实现的公共契约

以下源码已完成，内核回归绑定`final8`，不是把IO0失败记录改写为成功。

| 接口 | 当前合同与边界 |
| --- | --- |
| SysV 194—197 | `linux_shm.c`持有真实零页；64段、每段32MiB、正int ID单调不复用，仅IPC_PRIVATE/root凭据/自动附接/READONLY/IPC_RMID。未RMID的段不随创建者退出伪自动销毁；RMID后最后引用释放才销毁。 |
| VMA生命周期 | fork共享原物理页；mprotect、分片、FIXED、munmap、shmdt、exec/退出和失败回滚保留正确引用。shmdt按原附接基址撤掉该附接存活片段，保留中间私有替换；TLB完成后才释放页。普通匿名SHARED仍拒绝；SysV非PRIVATE futex返回EOPNOTSUPP。 |
| VM统计 | shmat/shmdt接入`proc_publish_vm`；附接/双别名/最终解除的VM/RSS断言已执行，虚拟别名不代表另分配物理页。 |
| sync81 | 写回原生共享页缓存、等待native日志、同步活跃p3缓存并flush真实设备；错误传播，不复用native-only成功返回。 |
| B4公共exec | 消费既有执行pin/读接口；先权限/ETXTBSY和pin再读稳定内容，主程序引用转交exe_file；fork、删除后proc-exe和最终卸载释放闭合。native事务只由native execfile持有，不跨入lwext4锁。 |
| B4公共PRIVATE | eager私有真实页，原范围pin跨close/unlink/fork/VMA分片；允许真实EOF洞，访问洞SIGBUS。含洞原pin期间禁止别名fd追加/越过EOF写/改变大小的truncate，最后解除后恢复增长。SHARED文件映射和可变EOF页缓存未开放。 |
| pselect6(72) | 原iozone的select(0)消费者；nfds=0复用ppoll原deadline、临时mask、EINTR和内部exec暂停协议。无fd无期限睡signal channel；默认STOP/忽略唤醒保留等待，真实handler仍EINTR。负nfds为EINVAL，正数fd集合EOPNOTSUPP。 |

VMA为56字节、每64项一页，仍8192项，mm_context仍一页；未引入新页分配器。
以上只改A公共接缝，未编辑B的`kernel/lwext4/`后端或上游，也不宣称B当前任务被本批独占。

## 6. 原负载与产品入口

`linux_iozone`已接入默认提交，排在两组libcbench之后；完整六组回归已完成，原向量模式不支持保留。启动器合同：

1. 独占新建`/iozone-stage`，借用路径或非空p3一律拒绝，保留原数据。
2. 在空p3逐字节复制本组原iozone、BusyBox、脚本及必要libc/loader；O_EXCL创建，核对权限、长度、回读内容。
3. 卸下staging，准备真实musl解释器链接，再把同一卷挂到原`/musl`或`/glibc`目录；原BusyBox ash、cwd、脚本和8个argv不变。
4. shell退出后以既有有界/proc方法确认新增后代已关闭资源，才按dev/ino/type清理本轮拥有的文件、链接、空卷与staging并卸载；活后代/未知身份保留现场并失败。

失败准备也回滚本轮复制资源；借用错误解释器链接、已有staging及非空卷不删除。
共用`linux_runner_lifecycle.h`只提取libcbench原逻辑，双架构提取前后的libcbench ELF逐字节相同。
`linux_iozonecheck`专门验证上述3个失败保留场景，不替换原脚本。

原8次argv见`scripts/boot/iozone_validate.py`。四个原ELF均没有preadv/pwritev实现，
原函数表只有0—10：第8次请求11/12时打印版本不可用，随后只执行普通initial writers/rewriters。
它必须记为原程序不支持，不能计向量IO通过；本批不新增无消费者的preadv/pwritev。
原命令未带`-x`，默认stonewall允许部分worker在最快者结束后停止计时，因此最小吞吐/传输可为0。
保持原参数，不用聚合吞吐推断每个worker完整读写1MiB，也不把诊断/无探针时长作性能A/B。

新增host验证器固定原输入SHA、架构/PT_INTERP、8次argv/阶段/完成标记和准备/清理顺序；
严格保留7项输出完成与1项unsupported，harness通过不代表全套请求通过。
独立原入口的实际命令、驱动与源码随io-entry2证据归档；正式复现沿用现有
`docker-submission.sh`及容器复用入口，记录源盘/辅助盘前后SHA。
验证器已有缺项、错序、重复、工作量变化、故障、假成功、清理失败和截断检查；真实日志重放另记。

## 7. 验证证据（以快照为单位）

固定镜像`zhouzhouyi/os-contest:20260510`，ID
`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`；
仅QEMU9.2.1，复用现有兼容容器，构建/测试串行，官方盘只读、辅助盘snapshot。
日志均在`logs/run/iozone-20261121/`及既有平台/入口目录，未向官方源盘回写。

| 快照/证据 | 实测结论 |
| --- | --- |
| IO0，`baseline/evidence-complete.tgz`，归档`657040ccd6cc23756c8f6a5ea74acde3fd168dcb50b4fddc6238a5cac57c9700` | 四组合普通/诊断共8轮；0/32，RV两首项EFBIG、LA两首项ENOSPC，28并行项shmget ENOSYS/exit119；shell0不是通过。 |
| `final8`384项输入，归档`36581e56743b9f4921263130e4c3cf569504c2449ebf7c224fade3f3559cc22b` | 双架构×1/4CPU共28条SysV/真实OOM/B4/72/futex/exec专项通过；32条exec信号、56条futex/exec矩阵通过。见`final8/interfaces-and-matrix-evidence.tgz`。 |
| 同内核`final8/vm-evidence.tgz` | 双架构4CPU的VM/稀疏/保护映射共6项通过；LA未运行的normal NX不冒记通过。 |
| `logs/run/firmware-validation-v9r_4sej/` | 完整入口19/19；RV1/3/8核auto/SBI、LA1/4/12核、usertests、故障/关机与既有perf通过。归档元数据不同，逐文件与final8构建输入一致。 |
| `logs/run/submission-docker-phwb_zxi/` | final8完整5组平台双架构构建/增量/导出、无输入执行及自动关机；libctest792/868、76原FAIL、0初始化阻塞。原1252身份/1544评分断言零退化零增益，重放1452/1544。真实FAIL使严格driver退出1，不称全PASS。对照`platform-compare/platform-comparison.json`。 |
| `b4-7/iozone-first-reviewed.tgz` | RV glibc原8调用诊断完成，所有父/worker真实exit0、后代closed、源盘SHA不变；7项目标负载完成，末项向量模式不支持。旧63—66字节计含loader/不含67/68，不是总IO字节。约854秒仅观察时长。 |
| `io-entry2`，归档`ef89b197f72b632725acffe82510b87f6715c6df42177519e2e27bcbeb294d6a` | 四组合原脚本均结束：各7项输出完成+1项unsupported，后代closed/清理成功、源盘/辅助盘SHA不变；双架构6个负向场景通过。严格验证器重放四组合通过harness，未改功能状态。证据`io-entry2/entry-evidence.tgz`及`replay/verification.json`。 |
| IO-ENTRY六组，389项输入，归档`bb19d5e99df45b962c560a3df80474e2ed6df39906280ae8ed3d8e0c3ffccd5d` | 双架构无隐藏源码make all、旧产物替换/增量一致、无输入六组及自动关机完成。原1252身份/1544断言零回退零增益，libctest792/868、76原FAIL、0初始化阻塞，原评分1452/1544。iozone四组合各7项输出完成+1项unsupported、harness/清理通过；严格driver保留1。证据`logs/run/submission-docker-byjwdkux/`、`logs/run/iozone-20261121/verification.json`和`entry-platform-compare/platform-comparison.json`。 |

原失败/主动终止记录保留，防止将不同版本拼成一次成功：

| 中间输入 | 原因及状态 |
| --- | --- |
| shm2/shm3 | VM60秒观察器超时未定性；后一次因公共源码更新主动停止旧ext4耗尽检查，均未算整轮完成。 |
| b4-3 | 24条公共专项通过；原并行负载暴露72 ENOSYS持续重试，主动终止。见`b4-3/iozone-pselect-gap.tgz`。 |
| b4-4/b4-5 | 新72断言分别在无限等待状态、STOP后失败；断言保留，后由b4-6/final8复验。 |
| b4-6 | 28条专项通过，但RV glibc8调用均loader exit127：原libc长1209480，mmap请求1257296超旧限制。见`b4-6/iozone-glibc-eof-gap.tgz`；不是正文通过。 |
| b4-7普通RV glibc | 公共统计小修后主动停止旧快照，未算完成；其已完成诊断轮不回填final8或io-entry2。 |

## 8. 续接与交付边界

2026-11-22 已按用户要求将完整阶段快照形成以下项目交付提交：

| 阶段 | 提交 | 对应实测源码 |
| --- | --- | --- |
| 容器复用 | `873125a` | 复用入口与原P4/IO验收脚本一致 |
| P4资源与可写文件接线 | `8131466` | final5，379项输入，归档`1c92ec99…` |
| 默认libcbench入口 | `616ff9d` | P4-ENTRY，381项输入，归档`8b82cfb5…` |
| iozone公共前置 | `a94acc3` | final8，384项输入，归档`36581e56…` |
| 默认iozone入口 | `92031cf` | IO-ENTRY，389项输入，归档`bb19d5e9…` |

分段起点为`1fdd842`；本轮未执行合并或推送。公共接口阶段超过3个文件的依赖原因已写入提交正文。
暂存时只从对应已验收归档取明确文件，不覆盖工作副本；每个阶段源文件与归档逐项匹配，
最终产品输入与IO-ENTRY完全一致。提交整理不是新一次QEMU验收，原实测日期与失败状态不改。
第3、第5阶段另外在独立Git索引导出上通过host协议检查；当前阶段不新增运行时功能。

本阶段批准范围内的源码、独立原入口及默认六组回归已收口；不是原8模式全部通过。
最终总收据`logs/run/iozone-20261121/verification.json`，逐身份/原断言对照在
`entry-platform-compare/platform-comparison.json`，全部新正式正文重放与已保存结果一致。
原脚本/ELF、libctest逐项5秒及host4200秒均保持，iozone每组watchdog1800秒。
公共内核与final8逐文件相同，未重复其全部专项；两个新内核所有SHF_ALLOC节地址/大小/内容相同，
见`kernel-elf-compare.json`，全ELF散列不同。旧19项入口仍记为final8实测，非IO-ENTRY新跑。
新增host检查67+5+11项通过；源盘/辅助盘前后SHA保持，无新线上成绩或性能增益结论。

下一步仅保留待办：向平台核实原iozone 11/12的资源能力或另行审阅向量IO范围；
本轮不修改官方ELF/脚本来获得8/8，不新增无消费者preadv/pwritev。
网络继续暂缓；命名IPC/信号量/消息、SHARED文件页缓存和性能优化未加入。
其他未运行套件继续按原合作分工单独立项，不自动开始下一阶段。

## 9. PR13文件部分整合（2026-11-23，已批准）

目标：初始在已合并#11的`e72a26c`基线上整合#13的可写ext4符号链接，不等待独立网络部分。
验证期间远程前移到`b174257`；其后端及构建修复已保留，最终只交付剩余公共接线，见第9.2节。
来源为#13的`ae6be141`后端及`2cc80cda`公共接线；本批新增差量不含socket、额外容器入口改动或新的默认套件。
A负责串行整合、公共接口及验收，使用B已提交的后端变更，不代表B其他并行任务由本批接管。

范围与合同：真实symlink创建、lstat/readlink、按公共解析规则跟随链接、unlink/rename及重复名字拒绝；
后端保留真实链接元数据，长目标分配失败回收已发布目录项/inode，平衡上游writeback状态。
原官方盘只读、p3容量/准入/单挂载/对象引用、exec与PRIVATE边界保持，不扩SHARED或文件懒缺页。
LM1-A/LM2-R及教程独立交付，不在本批文件整合范围，也不借其成绩代替本批结果。

验收依次进行：

1. 规定Docker中的后端私有镜像、原错误合同与卸载重挂、e2fsck；新增长链接ENOSPC/回滚核对。
2. QEMU9.2.1双架构1/4CPU的公共ext4专项，覆盖链接及现有exec/PRIVATE、fd/cwd/租约等合同。
   用独立可写盘在两次guest启动之间验证链接与文件冷读；snapshot只用于不需跨guest持久化的轮次。
3. 最终候选完整入口、六组平台及原1252身份/1544断言对照。libctest原792/868与iozone
   原向量模式不支持保持；严格driver保留真实失败，不把无输入关机记作套件全通过。

记录实际源码快照、私有测试补丁、镜像ID、QEMU/CPU/RAM、命令、磁盘散列、日志和结果；
复用空闲兼容容器，同容器测试串行。源码完成与验收完成分别记录。
通过后按后端、公共接线、证据文档分目的提交，注明不可分割的跨文件原因；作者/提交者使用项目指定身份。
用户本轮已授权推送与PR合并；本批通过后形成独立文件PR合入xv6-test，不改写队友分支，不合入网络。
若#13仍包含已整合内容，给出准确交接，不用关闭整包PR掩盖其未整合的网络工作。

本批验证期间新增[#14](https://github.com/sevailen/Whu-os/pull/14)，基于#11合并后的xv6-test重放。
其前四提交的文件树与原#13一致，文件部分与本候选等价，不重复整合或废弃既有证据。
新增七提交另含会话/urandom、网络选项、独立基准与工具链构建兼容；pselect6与LM1-A的接口重叠。
本候选范围不扩大，后续网络以filepoll接缝消费既有select，避免用另一套实现覆盖已验收LM1-A。
作者的整轮成绩绑定其早期源码，后续构建专项不借作本批新整轮证据；归档源码及B交接继续分项核对。
其线上回执另指出Python3.8缺少`hashlib.file_digest`及RV GCC12的66列展开布局问题。
这两项修复随后已由远程单独接入，见第9.2节；本批没有新增异版本工具链实跑，不将固定镜像验收外推为全部线上环境已通过。

### 9.1 本批源码与验证

公共实现、固定快照的后端/文件专项、完整入口及六组原身份回归已完成。
后续远程更新的构建绑定见第9.2节；本批按已批准的独立文件PR交付，最终整合记录见Git历史。
389项产品输入的专项归档SHA256为
`47be6d1787391e7363d7a75efee1d4a355d4b3839a7e8ca425933c14bfb27355`；
入口及平台脚本归档均为`641d8a648a1db59dd9605fc333445dd8b4f77ce43872d46ffb5216e9ee715c79`，
逐文件内容与权限相同；不是仅按归档时的HEAD推断源码相同。

实际使用`zhouzhouyi/os-contest:20260510`，镜像ID
`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`，
两套QEMU均为9.2.1，复用既有容器且串行执行。专项256MiB、1/4CPU；
完整平台1GiB、1CPU，保留原参数与预算。完整命令、构建收据与盘散列见以下证据：

| 检查 | 本批结果与记录 |
| --- | --- |
| 后端私有镜像 | Docker内`sh scripts/test-lwext4-host-image.sh`通过，含长目标ENOSPC回滚、writeback层次、故障、时间戳、卸载重挂及e2fsck。`logs/run/pr13-filesystem-20261123/final/evidence/host-image.log`。 |
| 公共文件接口 | 两架构各1/4CPU运行`linux_run /linux_ext4test interfaces`；再各运行完整`linux_run /linux_ext4test`及独立冷启动`linux_run /linux_ext4test verify`，合8条全部通过。独立可写盘跨guest保留真实写入，四次p3离线e2fsck及落盘链接检查通过；官方源盘不变。`final/evidence.tgz`与`targeted-summary.json`。 |
| 完整入口 | `bash scripts/firmware-entry-test.sh`，19/19通过，含原生usertests、多核、负向、关机及既有perf门槛；不宣称一般性能提升。`logs/run/firmware-validation-370fuwvu/`。 |

上述`final/`及汇总文件均位于`logs/run/pr13-filesystem-20261123/`。
完整平台采用`bash scripts/boot/docker-submission.sh <RV官方盘> <LA官方盘>`；
源码绑定见同目录`source-bindings.json`，最终身份/评分及未通过项在[唯一状态表](../spec/official-test-status.md)收口。

### 9.2 远程更新后的差量与证据边界

验证期间作者关闭#13、#14，未整体合并。`xv6-test`已分别加入后端修复`4b3e88e`、
构建修复`fbff380`/`1c01d1d`及交接`b174257`。本批已整合这一新基线，
不重复交付后端，不回退构建修复；剩余差量是A的公共符号链接接线、既有回归及必要契约/讲义。
网络后端与公共接口的当前状态按[网络合同](../spec/next-stage-functional-contract.md#loopback-network-contract)和独立网络计划处理。

新组合仍389项产品输入，归档SHA256为
`5079666bdeae98d4f4fbb5e3d35d911918695711f17b8b23a97c809b5225829e`；
相对第9.1节固定快照仅`user/runtime/build-unwind.py`和`scripts/docker-run.sh`不同，
全部内核C/汇编与用户程序源码相同。新基线在相同镜像中完成两次`make -j4 all`，
两架构内核的全部PT_LOAD头/字节、SHF_ALLOC节、入口、架构/ABI标志一致；
完整ELF散列不同，仅调试节变化，RV非装载属性段的文件偏移随之移动、内容不变。
两套原生分区、FAT分区及实际安装的展开库均逐字节相同。

辅助盘整体散列不同：p3仅格式化时间与未启用目录索引所用的hash seed变化。
逐字段核对超级块及inode1/2/11时间，并确认剩余全部分区字节相同；两份新p3的e2fsck通过。
未声称整个ELF或辅助盘相同，也未把新基线构建绑定写成新一次完整guest实跑。
正式平台成绩仍绑定第9.1节实跑；本节通过相同执行内容关联交付源码。
Python3.8/GCC12支持沿用B的既有回执，本批新增实测仅为规定镜像的现有工具链。

证据为`logs/run/pr13-filesystem-20261123/updated-base/`的`source.json`、
`build.log`、`artifact-comparison.json`、`load-equivalence.json`及两份e2fsck日志。
首次完整平台、原身份/评分、严格失败与本节构建绑定统一索引于同目录上级`verification.json`。
