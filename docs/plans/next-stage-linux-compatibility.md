# 下一步合作计划：共享mm线程与可写ext4

状态：**原两线合作草案，部分已实施**。更新：2026-11-16。
后续实施顺序已由[ADR 0007](../adr/0007-follow-f7ly-sequence.md)与
[代码编写计划](f7ly-followup-implementation.md)确定；本页保留接口、分工和资源细节，
其中“并行”描述不再决定公共代码接线的先后。
前置成果及当前代码见[阶段总结](README.md)；当前成绩只维护在[测试表](../spec/official-test-status.md)。
阶段11的线程/futex与lwext4后端按第6节分工并行设计，公共接口统一整合；
本机socket继续保留为阶段12的独立后续方案。下文是原拟议接口与分工；部分前置已落地，
准确实现范围和测试证据以[当前代码计划](f7ly-followup-implementation.md)为准。

## 1. 已有能力与剩余缺口

当前普通 fork 仍有独立地址空间；clone 已有基础 `CLONE_VM`、共享 files/fs/sighand、
child-TID 生命周期及 `CLONE_SETTLS`。共享 mm 的用户执行以 ticket 串行化，`gettid` 是
task TID，但 `CLONE_THREAD`/TGID、futex消费者及真正线程组 `exit_group` 尚未实现。
不能只据共享地址空间或 TLS 初始化就声称完整 pthread 可用。真实文件、匿名/文件映射、
普通信号、阻塞等待和双架构TLB服务已存在，但其并发语义仍按当前实现边界判断。

musl每组合剩25个失败为23线程/futex与2socket。glibc另有额外futex消费者、libc契约/
locale资源与会话模型差异。完整清单原5秒超时及细分身份保留；不能按名字跳过或加时取得PASS。
LA printf窄复核4次通过不覆盖原整轮timeout；RV setvbuf串行8次仍有1次timeout，
后者反复ungetc到耗尽且无循环次数上限，需独立测量实际耗时路径。

文件系统方面，原生单文件上限268KiB、分区约1.95MiB；FAT16虽有32MiB，但仅支持8.3名称，
没有rename/symlink/mmap/exec，打开对象删除仍返回EBUSY；官方ext4仅只读。
iozone首项需要4MiB文件，lmbench需要MiB级可写文件，UnixBench最大文件档为8000KiB。
这些是后续文件负载的能力缺口，lwext4不直接解决现有libctest的线程/socket失败，
也不自动补齐定位/向量I/O、truncate、fsync或进程间同步。需求来源见
[官方测试要求](../spec/official-test-requirements.md)。

## 2. 建议阶段11：先建立真实线程模型

继续使用当前C/汇编与调度算法，复用现有架构接口。以下为拟议契约，实施时应补充对应spec/
决策，不提前将设计写成当前能力。并行实施前明确公共接口、模块负责人和依赖交付，
避免同一机制出现相互不兼容的实现。

| 增量 | 必要工作 | 通过门槛 |
| --- | --- | --- |
| 公共前置C0：引用接缝 | 在独立mm模型内交付fd取引用/安装/关闭及files/fs上下文引用接口；迁移全部裸ofile消费者，保留未支持clone组合的拒绝 | 受控交错的引用获取/摘槽/回收、既有dup/fork共享OFD和失败路径通过；真实共享fd并发留11B验收 |
| 11A：共享mm基础 | 将页表、VMA、brk、ELF/栈等权威状态集中到可引用mm；定义锁序、copy/PTE访问、fork/exec/exit所有权与真实远端TLB完成；前置每task独立trapframe及RV supervisor alias，LA维持自身CSR/DMW路径 | 双task共享读写/映射，坏指针/权限/失败回滚、最后引用回收、双架构多核无泄漏 |
| 11B：task/线程组 | 在11A独立trapframe基础上完善每task内核栈/TLS、线程组及共享files/fs/sighand引用/锁、fdget/fdput并发close保护；区分TID/TGID、TLS、clone parent/child TID、exit/exit_group、wait与exec边界 | 普通进程与线程身份、TLS、join所需清TID、一个线程退出和整组退出、exec失败保持/成功清理均真实 |
| 11C：futex | 在11B共享资源契约上完成futex原子比较→发布等待→唤醒、超时/中断/时钟及clear_tid | create/join、mutex/cond/sem真实原断言；等待登记与唤醒竞态、地址错误/重用、OFD和fd生命周期专项 |
| 11D：robust/取消 | 明确robust链用户拷贝边界、OWNER_DIED、取消信号与普通信号/清TID/退出顺序 | robust、detach、cancel、once等原用例和错误路径，无锁/引用遗留 |
| 11E：全量回归 | 固定最终源码和输入重新执行原static107/dynamic110、平台入口、basic/BusyBox/Lua及SMP/失败路径 | 逐身份对照，旧通过不退、剩余失败重新分类；源码完成和验收通过分别记录 |

先明确CLONE_VM/FILES/FS/SIGHAND/THREAD各flag的合法组合及拒绝顺序；futex首批的
PRIVATE/跨mm范围和支持命令也必须按真实调用确定。没有实现的组合返回真实错误。
调度性能、CPU放置和新时间片不在本功能阶段自动实施。
线程线使用现有原生/FAT/只读ext4独立回归，不等待lwext4完成；C0交付引用接口不代表已开放共享fd线程。

## 3. 建议阶段12：有界真实IPv4回环socket

在上述进程/文件等待契约稳定后，单独实现原functional/socket的本机消费者：
UDP bind/send/recv及TCP bind/listen/connect/accept、收发、关闭与引用；处理NONBLOCK、
CLOEXEC、接收超时、poll、信号中断和端点资源耗尽。两个架构/两套libc均需原断言与错误专项。

首批范围是本机IPv4回环。VirtIO网卡驱动、外部网络、路由及完整socket API需另行决定；
不以假连接、空返回或按测例分支代替真实数据传输。具体syscall/协议参数先对照原调用，
F7LY只作源码参考，不能自动迁入其C++/HAL、全部网络模型或历史成绩。

## 4. 平行但不混淆的工作

- glibc的24个契约差异及locale/gconv资源先核对原ELF、原断言、参考Linux行为及实际文件，
  不一律当成内核错误，也不改官方盘补造。当前只读调查证据仍保留。
- daemon/会话用例兼有setsid157真实缺口和musl特定不fork假设；如支持需定义真实session/
  process-group生命周期，不加固定成功stub。
- 两项未明超时单独测量，保持原runner5秒。资源/工具准备超时与测例超时分别记账。
- [讨论簿](discussion-issues.md)的channel索引、Pipe零等待省唤醒、伙伴分配器与调度候选，
  等功能基线稳定后用相同负载测收益，再决定是否实施。

## 5. 实施前与交付门槛

遵守项目贡献与评审规范，明确公共mm/fd/信号接口负责人和依赖，不使用尚未交付的接口。
核对官方盘SHA、固定Docker、QEMU/CPU/RAM和脚本实际参数。

公共机制改动先做双架构最小复现、并发/错误/生命周期专项，再执行完整入口与官方基线。
使用私有源码/构建/日志、只读源盘和独立snapshot，原测例/有效断言/5秒界限保持。
证据绑定当前源码（包括未提交修改），分别记录通过、失败、未运行、未支持和环境阻塞。
每批同步必要契约、决策、状态表及本计划，不恢复一份小修正一份计划的流水体系。

## 6. 两线协作与统一整合

### 6.1 角色与修改范围

| 角色 | 主要交付与文件归属 | 协作边界 |
| --- | --- | --- |
| A：线程负责人，兼公共接口整合 | `kernel/proc.*`、`mm.*`、`vm.c`、`linux_mmap.*`、`exec.c`、信号/TLS和两架构现场；files/fs上下文、C0及线程11A—11E | 负责共享对象生命周期、clone组合和锁序；独立推进线程基线 |
| B：文件系统负责人 | 拟引入的上游C版lwext4源码、库专用配置/构建清单、内核缓冲区块适配、后端对象/元数据操作及专用测试 | 先交付独立后端；提出公共接线补丁，由A统一应用，避免同时改公共文件 |
| A统一维护、B参与评审 | `kernel/file.*`、`sysfile.c`、`linux_fs.c`、`linux_mount.*`、`linux_system.c`、`linux_poll.c`、`defs.h`、syscall分派及`Makefile`；`disk.h`、`virtio_disk.c`和`scripts/mkaux.py` | B提供能力、错误码和块层需求；公共补丁有明确依赖，未交付的接口不视为可用 |
| 交叉评审 | A审后端引用/锁及集成；B审文件相关共享资源改动；各线负责自身专项，A汇总集成回归 | 合并前按TEAM评审规范检查；总计划、状态表及公共spec/ADR由A统一维护 |

具体认领和依赖提交在对应PR标明。实现使用独立工作副本，测试分别隔离源码、可写盘和日志；
计划只记录角色、接口和技术状态。并行修改共同文件前先交付依赖或由A串行整合，
不另建同名fd/VFS接口，也不将B线后端测试直接计作线程或官方套件通过。

### 6.2 C0必须固定的接口契约

先在评审中固定原型、所有权、错误码和锁序；实际接口随首个真实调用者交付，避免无消费者框架。
下表约束贯穿两线；C0先实现fd/files/fs引用部分，真实线程并发与VM扩展分别在11B/B4验收。

| 接缝 | 待实现契约 | 首批验证 |
| --- | --- | --- |
| fd表与OFD | fd表锁内取得有效OFD引用，解锁后I/O；安装成功转移引用、失败由调用者释放。close先摘槽再解锁put，最后put允许睡眠。CLOEXEC归fd槽，偏移/status归OFD | C0覆盖sysfile及linux_fs、linux_mmap、linux_poll的全部裸ofile访问和受控交错/失败回收；11B补齐共享fd表真实并发close/dup |
| 后端对象与挂载 | get/put管理真实对象及mount引用，身份绑定挂载实例与inode，路径仅用于查找。OFD、临时metadata、cwd、exe pin与VMA各自持有必要引用；共享cwd归fs上下文 | rename/unlink后打开对象仍有效；busy卸载、最后引用和中途失败正确回收，不按路径重新打开旧对象 |
| 按位置I/O | 后端接受内核缓冲区、64位偏移和有界长度，返回真实字节数或负errno；定位读写不改变OFD偏移。普通I/O由公共层更新共享偏移；append的EOF选择与写入须对同一文件原子串行 | 短I/O、EOF、洞补零、越界、跨两个OFD的append及IO错误；错误不改写成完整成功 |
| 锁与用户拷贝 | fd/ftable自旋锁不跨I/O、睡眠或最后put；后端锁内不做可触发VM缺页的用户拷贝。当前native持inode锁copyout与mmap从VM读文件的反向路径必须一并处理 | 明确mm、OFD、对象、mount/namespace及块层锁序，覆盖坏指针、并发unmap、内存不足和等待唤醒 |
| VM与文件变化 | 保持现有eager填充；映射准备/文件I/O前pin对象，释放不允许跨I/O的mm锁，完成后重查映射操作及mm/PTE身份再发布。可写文件另定义脏页、读写可见性及EOF/SIGBUS；首批保留映射中truncate的EBUSY边界 | 当前只读ext4按值inode/固定EOF不能复用为可写对象；若放开映射中truncate，须同时交付PTE撤销、远端TLB完成与并发fault规则。本计划不新增demand paging |
| task身份与同步 | 锁拥有者保持唯一task/TID身份；getpid改为TGID时不能改变睡眠锁的拥有者判定。文件后端同步使用已有睡眠/锁原语 | 两线程同时访问同一对象、等待中退出/中断及最后关闭，无误判递归持锁或错误释放 |

lwext4句柄本身不证明Linux式open-unlink成立；若库未提供所需inode保留语义，
B必须交付对象保留方案及验证，再由A接入Linux路径，不以当前FAT的EBUSY限制替代该契约。
保留执行权限检查和真实exe对象引用；当前exe pin仅保证生命周期，尚无全局执行文本写入互斥。
B4须为新增可写后端实现按真实对象身份的装载/执行与写入互斥：保证装载内容及size稳定，
执行期间的写打开、write/pwrite、路径/O_TRUNC及fd截断冲突返回ETXTBSY，并处理在先写打开/
共享可写映射与exec的竞争。相应跨别名、跨OFD和并发验证通过后才开放新后端exec。

### 6.3 B线：lwext4交付顺序

| 增量 | 工作与依赖 | 交付门槛 |
| --- | --- | --- |
| B0：版本与块层合同 | 与C0并行；固定可追溯的上游C版提交/版本、源码校验和、许可及修改清单，提供离线构建。核对所需ext4特性、clean状态、日志策略、分配器/锁和512字节sector单位 | 形成明确支持/拒绝表；两架构可从源码构建；不依赖F7LY的C++/EASTL/PMM环境 |
| B1：独立后端 | 使用专用私有镜像及文件/内存块适配器验证读写/目录/元数据，提供待接真实slice的内核缓冲区适配。与A的mm工作并行，不依赖新分区已接入 | 创建、删除、rename、symlink、截断、定位I/O、空间耗尽、短读写/IO故障及失败回收；4MiB单文件和两份8000KiB文件并存且内容可核对。该结果不作为guest块适配成绩 |
| B2：对象与资源 | 依赖C0合同与B1；交付对象/mount引用及open-unlink保留，提出辅助盘扩容/p3方案；A整合分区、镜像构建、节点/minor与raw写busy规则，B验收真实块适配 | 两架构私有盘真实读写、重挂读回、打开对象删除后仍可用；库句柄/内存/块引用无泄漏。资源解析、sector边界/溢出、只读拒写和IO故障专项通过 |
| B3：公共路径与基础I/O | 依赖C0与B2；A接入open/stat/getdents/dirfd及cwd，按原调用补齐所需pread/pwrite、向量I/O、truncate和fsync，B提供后端实现 | 原生/FAT/只读lower不回退；定位调用不改共享位置，权限/RO/跨后端错误准确，fsync只在所需写回和设备同步真实完成后成功 |
| B4：exe/mmap与并发 | 基础接线稳定后，由A整合exe对象、装载/执行写互斥和可写文件映射；涉及共享mm/共享files并发的验收依赖11A/11B交付 | fork/exec/关闭/卸载、映射后close/unlink、读写/映射可见性、映射期间路径/O_TRUNC与fd截断拒绝及EOF/SIGBUS、OOM/回滚均通过；映射引用覆盖fork，未验收能力不开放 |
| B5：原脚本入口 | 依赖B4及实际子项所需syscall/同步；接入iozone/lmbench/UnixBench。lmbench复制hello到可写路径后执行，必须已有可写后端exec | 原脚本、原工作量、真实指标与子进程状态；先记录功能通过，功能基线稳定后再比较性能 |

B0/B1不依赖线程完成；B3可以在仍为独立mm的模型中验收。B4的共享并发必须等相应A线提交，
B5另核对匿名MAP_SHARED、进程共享同步、信号/计时和资源上限，不能把文件后端完成写成整套通过。
iozone的`-t 4`默认是多进程，不能据此强制依赖pthread，也不能忽略进程间同步缺口。

F7LY用于核对调用关系和实现思路，引用时记录来源与借鉴点。它的128KiB连续bounce不能直接套入
当前单页分配器；先采用满足真实I/O的有界分段缓冲，不为接库顺带实施伙伴算法。
其关闭journal的配置也不证明崩溃恢复或持久化成立。库支持、缓存写回和设备flush分别验证；
不支持的脏日志/特性应拒绝，不能虚报恢复或fsync成功。
首批面向可信测试/自建镜像，明确后端缓存与块层读写的一致性；损坏输入专项不等于已支持任意不可信镜像。

### 6.4 磁盘与实际运行路径

保持官方只读盘与自有辅助盘两个设备。当前辅助盘35MiB，仅有原生p1与FAT16 p2，
分区解析器和镜像检查均拒绝第三分区；当前资源事实见[挂载契约](../spec/mount-resources.md)。
拟在同一辅助盘扩容并增加可写ext4 p3，保留p1/p2身份、起点和内容以及现有FAT挂载用例。
128MiB可作p3容量候选，最终按原脚本峰值、元数据及运行所需文件核定，随B2固化几何。
该方案仍待实现，不能仅生成p3而漏改解析、slice/minor、边界校验、raw写互斥、inspect、
构建键及提交盘导出。官方盘不用于写入或日志恢复，不增加第三个设备。

iozone和UnixBench在cwd写相对文件，脚本还通过`./busybox`、`./iozone`、`./fstime`调用程序；
lmbench使用`/var/tmp/lmbench`、`/var/tmp/XXX`及`/tmp`。仅挂载某个目录不会自动迁移这些写入。
A负责运行入口，B提供可写挂载及目录能力。首选独立可写运行目录：用普通symlink保留相对程序名，
指向官方只读原程序/资源；需要写入的初始文件按字节复制，并核对原脚本所需全部相对资源。
绝对临时路径通过通用namespace挂载/链接路由进入可写后端，保持解释器及已核验库路径可达。
方案不要求引入完整overlayfs，也不按测例名改变内核路径行为；官方脚本和源盘字节保持不变。
此运行目录方案只用于新增B5负载，已有basic/BusyBox/Lua/libctest维持已验收cwd。
UnixBench还需核对`multi.sh`、`tst.sh`、`sort.src`及`/bin/sh`等脚本/输入链，不能只准备ELF链接。
先核对实际cwd、相对程序解析、文件身份和容量，再执行原负载。

### 6.5 集成检查点与验收

1. **接口交接**：A/B先评审C0；B0/B1与11A分别推进。C0交付后记录接口原型、调用者、
   所有权、锁序及依赖提交，双方后续提交基于同一合同。
2. **基础文件接线**：C0与B2通过后由A整合B3，先在独立mm中验证；线程线继续用已有后端回归。
   共享files/fs组合只有在引用迁移完成后开放，不用后端接入代替线程安全验收。
3. **并发与映射接线**：11A/11B及B3稳定后验收B4；再覆盖11C/11D的futex/robust/取消与文件阻塞交互。
   每次集成只纳入已交付能力；未完成的FS映射或同步子项保持未支持状态。
4. **分别验收**：线程运行原libctest static107/dynamic110四组合及竞态/退出专项；
   文件线验证上述容量、元数据、引用、IO故障、重挂及内核块适配。公共改动覆盖双架构、多核和失败路径。
5. **最终回归**：按实际脚本运行basic/BusyBox/Lua/完整libctest、相关原生/SMP回归与平台无输入提交闭环；
   文件负载按具备条件的原子项逐项执行。固定Docker与实际QEMU/CPU/RAM、libc、官方盘SHA，
   保留libctest原runner5秒及各套件原参数/有效断言，逐身份比较旧通过项，未运行/不支持/环境阻塞分别记账。

每个检查点的交付包含源码依赖、专项命令与结果、剩余限制；正式结果只更新
[测试状态表](../spec/official-test-status.md)。B线实施时由A维护现有
[挂载契约](../spec/mount-resources.md)、[映射契约](../spec/linux-memory-mapping.md)、
[提交契约](../spec/platform-submission.md)和[兼容性决策](../adr/0006-linux-compatibility.md)，
说明新增后端与仍只读的官方lower边界，不把拟议能力提前写成现状。
阶段12 socket、glibc库/locale差异及讨论簿性能候选继续单列；本协作计划不承诺它们随lwext4或线程一并完成。
