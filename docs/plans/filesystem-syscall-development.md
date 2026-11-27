# 文件系统调用后端开发计划（仅角色 B）

日期：2026-11-17。基线：`xv6-test` / `6e39a29`。实现采用 GNU11 C / 汇编。
本计划仅安排 B 的实现、专用验证和交接；实施进度记录在第 6 节。
沿用[当前 P4—P6 主计划](f7ly-followup-implementation.md)、
[原 B0—B5 分工](next-stage-linux-compatibility.md#63-b线lwext4交付顺序)及
[可写后端目标合同](../spec/next-stage-functional-contract.md#4-上游-lwext4-可写后端)。

## 1. B 的交付边界

B 负责可写 ext4 对应的后端能力：上游源码与许可、专用配置/构建清单、块适配、
对象引用、文件读写、目录与元数据、同步，以及这些能力的专用测试。
现有 openat/read/write/pread64/pwrite64/truncate/fsync 等入口已经存在，B 为它们提供
可调用且经过验证的新后端，不将已有入口重复列为待新增系统调用。

直接修改范围为新增上游源码、后端专用配置/适配文件和测试。目录按真实构建消费者确定。
`file.*`、`sysfile.c`、`linux_fs.c`、`linux_mount.*`、`linux_poll.c`、`defs.h`、`syscall.*`、
`disk.h`、`virtio_disk.c`、`exec.c`、`linux_mmap.*`、`Makefile`、`scripts/mkaux.py` 等公共文件
按既有分工由 A 整合；B 提供具体原型、接线补丁建议及验证输入，不自行扩张公共修改范围。

线程/futex、原有 native/FAT 修复、公共 VFS 重构、平台最终提交不列为 B 的独立实施任务。
相关能力不足时明确依赖；独立后端开发不等待线程完成。

## 2. 按系统调用消费者拆解 B 的能力

| 消费者 | B 实现与交付 | 边界 / 交接条件 |
| --- | --- | --- |
| mount/umount2、statfs/fstatfs | 卷打开/关闭、特性检查、统计、后端引用和同步 | 公共挂载路由、设备节点与 flag 解析由集成方提供 |
| openat/close、dup/fcntl | 对象获取/释放、打开模式对应能力、稳定 inode 身份 | fd 槽、OFD 偏移和 CLOEXEC 由公共层管理 |
| read/write、pread64/pwrite64、readv/writev | 内核缓冲区按位置 I/O、短完成、零区、原子追加 | 不直接接收用户指针；向量遍历与用户拷贝由公共层完成 |
| lseek、truncate/ftruncate | 真实大小/上限、截断/扩展、零填充与失败一致性 | seek 的 OFD 位置与用户参数检查留在公共层 |
| mkdirat/unlinkat、symlinkat/readlinkat、renameat/renameat2 | 目录增删、链接、改名、替换与 open-unlink 保活 | 路径路由、跨挂载错误及 Linux flags 转换按交接合同 |
| getdents64、chdir/getcwd、dirfd | 目录对象、遍历位置与稳定引用 | Linux dirent 布局及 cwd/fs 上下文由公共层管理 |
| fstat/newfstatat/statx、faccessat/utimensat | 真实 inode 元数据、mode/time、有效字段和修改操作 | 用户 ABI 结构、权限策略及 flag 检查由公共层完成 |
| fsync/fdatasync | 缓存/必要元数据写回、块 flush 调用及错误传播 | 设备必须提供可验证的 flush；不得将普通 write 当作同步 |
| execve、文件 mmap | 稳定 ReadAt、对象 pin、写入/执行互斥和映射引用、页源/写回能力 | 依赖公共 exe/VMA 生命周期；不修改页表或线程机制 |
| 条件新增 linkat 等 | 提供经验证的硬链接等后端操作及需求证据 | syscall 是否新增由公共计划确定，不仅因库有 API 就新增 |

## 3. B 必须落实的接口合同

- 对象身份绑定“挂载实例 + inode”，路径仅作查找；同名重建不改变旧对象身份。
  get/put 覆盖打开对象、目录、装载/映射及在途 I/O；最后释放可睡眠，失败无引用遗留。
- 按位置 I/O 接收内核缓冲、64位偏移、有界长度，返回真实字节数或负 errno。
  不修改调用者 OFD 偏移；追加的 EOF 选择与写入按同一对象串行，覆盖两个独立打开者。
- 不在后端锁内做用户拷贝。列明对象、卷、库缓存与块层的锁顺序、可睡眠条件及回调约束，
  接线前与公共层核对；后端同步使用已交付的锁原语，不假定存在 pthread。
- `disk_read/write` 完成返回0，失败可能已有前缀；适配层转换为库的实际合同，
  不能冒充文件字节计数。512字节 sector 与 ext4 块转换检查边界和溢出。
- 明确支持特性、clean 状态、journal 策略和拒绝行为。库声明的功能不自动成为内核支持项。
- mount/对象资源耗尽、ENOSPC、读写/flush 故障保留真实错误；不承诺尚未实现的事务回滚。

## 4. B0—B5 小步实施

### B0：固定版本、配置和块合同

1. 固定独立上游 C 版 lwext4 commit、源码校验和、许可、来源与本地改动清单。
2. 检查配置和实际依赖：编译器、标准头、allocator、锁、日志、缓存、journal；
   定义首批支持/拒绝表，未取证项目标为待核对。
3. 提供专用源码清单和离线编译入口，分别验证 RV/LA 编译及未解析依赖；
   未接入产品构建时只记独立编译，不计内核构建或功能通过。
4. 提交块回调、分配与同步需求给公共接口整合方；新源码目录须纳入最终快照/打包，
   此接线需求列入交接清单，不能只在个人目录编译成功。

交付：可追溯源码与配置、依赖清单、双架构独立编译证据、支持/拒绝矩阵。
完成门槛：可离线复现，无隐藏预编译依赖；上游版本和配置明确。

### B1：独立后端读写与目录

1. 建立专用私有镜像、文件/内存块适配和确定性故障注入入口。
2. 分片实现卷打开/关闭与只读查询 → 对象打开/关闭和定位读写 → 截断/扩展 → 目录/元数据。
3. 验证零长度、EOF、负值/溢出适配边界、短 I/O、洞/零区、容量上限、ENOSPC 和回收。
4. 验证长名、目录遍历、创建/删除、rename、软硬链接和时间字段，区分库能力与适配层能力。
5. 写入 4 MiB 文件及两份 8000 KiB 文件并存，按确定性内容逐字节或完整散列核对。

交付：独立后端模块、专用测试及输入生成方式、错误矩阵。
完成门槛：正常/错误路径与内容核验通过；host 结果不计 guest 块适配或 syscall 成绩。

### B2：对象保活与真实块适配

1. 实现挂载/对象引用；验证 open-unlink 后继续读写、查询，最后引用释放后回收。
   若库句柄不能保留被删除 inode，先补对象方案，不按旧路径重开或一律返回 busy。
2. 覆盖 rename/覆盖/名称复用后的旧对象身份；分配失败、重复关闭等路径无泄漏。
3. 交付 p3 容量、格式化参数、特性与几何需求；保留现有 p1/p2，官方盘只读。
   128 MiB 只是候选，按负载峰值核算后固定。
4. 等待公共 slice/minor、设备节点、镜像构建和 raw 写 busy 接口落地后，接入 B 的块回调。
5. 在 RV/LA 私有盘测试首尾/跨扇区/越界/只读/故障及重新挂载读回。

交付：对象引用实现、块适配、资源需求和真实设备专项证据。
完成门槛：独立对象语义与 guest 块适配分别验收；公共接口未交付时保留集成待验收状态。

### B3：为文件调用交付完整后端操作

B3 分成四个可独立审查的增量，每片提供接口说明、错误表和专用测试：

- **B3.1 定位 I/O 与追加/截断：** 完成内核缓冲读写、零填充、短完成；
  两打开者追加按同一对象串行；缩短再扩展不能暴露旧数据。明确洞写和容量边界。
- **B3.2 目录与链接：** 完成 lookup/create/unlink/rename/readdir、软硬链接和稳定目录引用；
  覆盖替换、非空目录、自身子树、NO_REPLACE 能力、链接循环所需信息及中途失败。
- **B3.3 元数据：** 提供真实 ino、size、blocks、nlink、mode、时间/精度及有效字段，
  转换库错误；不在库层填充 Linux 用户结构。查询/修改后重开核验持久内容。
- **B3.4 同步与关闭：** 后端缓存和必要元数据写回后调用设备 flush；
  失败保留一致、可诊断状态。提供 busy 对象/I/O 查询与卸载所需关闭能力。

B 交付具体调用示例、所有权/锁约束和公共接线补丁建议；等待接线后运行新后端消费者专项，
验证 Linux 调用所观察到的内容、大小、旧 fd 身份、偏移不变及错误传播。
公共 fd 表、路径路由、用户拷贝和 syscall 分派不纳入 B 的独立修改任务。

同步专测：使用可持久写的独立副本完成“写 → sync → 关闭客体 → 同副本重启 → 读回”。
现有 smoke 使用 snapshot，不能以两次普通 smoke 证明持久化；B 提供专用测试需求和用例，
公共运行入口由整合方接入。注入分配、第 N 次块写和 flush 故障；干净重启与掉电恢复分别记账。

完成门槛：后端接口和错误测试通过；接线后的双架构消费者及持久化结果另记。

### B4：为 exe/mmap 提供对象与页源保障

1. 先提供 exe 稳定 ReadAt 和对象 pin；按同一对象身份实现执行/装载与写打开、写入、
   截断、共享可写映射之间所需的互斥能力，供公共层返回 ETXTBSY。
2. 测试在先写打开、硬链接别名、多个打开对象、竞争和失败回滚；未验收能力不开放。
3. 为 PRIVATE 与 SHARED 分别提供页源/引用及所需写回能力，覆盖 close/unlink 后保活。
4. 提供映射期间截断拒绝所需的对象引用计数/状态；保持 EBUSY 合同。
   页表、TLB、用户内存并行与 VMA 发布/回滚由公共接口整合方交付。
5. 接线后配合验证文件/映射可见性、EOF、对象最终回收及错误路径；
   共享并发依赖已交付能力，不用多核串行执行冒充真正同时执行。

交付：执行写互斥、映射引用与页源后端、专项输入和集成证据。
完成门槛：后端能力与集成语义分别验证；PRIVATE 通过不能代表 SHARED 完成。

### B5：原文件负载支持与交接

1. 核对 iozone/lmbench/UnixBench 的容量、相对文件、目录、软链接和复制需求，
   提供可写目录能力及资源清单；运行入口与 namespace 路由作为外部依赖。
2. 在依赖满足后运行原负载的文件部分，核对内容、真实错误、子进程状态与资源回收；
   lmbench 复制后执行依赖 B4 接线，iozone 的共享内存/同步不足单列。
3. 不改原工作量或官方源盘；功能稳定后才测后端性能，固定环境和输入。
4. 向整合方交付源码身份、后端支持表、逐项结果和剩余问题，供全局回归与平台验收使用。

完成门槛：B 的交付可复现，负载文件问题有归因；不将后端完成写成整套负载或平台交付完成。

## 5. B 的验证与交接要求

使用固定 Docker `zhouzhouyi/os-contest:20260510`，记录实际镜像 ID、工具/QEMU、CPU/RAM、
源码/配置 SHA、输入盘 SHA、命令、日志、结果。长输出保存在 `logs/run/`。
独立 host 测试、双架构编译、guest 块适配、syscall 消费者及重启持久化分别记账。
每片先验证直接行为与失败路径；集成方汇总公共回归，B 提供所需证据和协助定位。

每次交接至少包含：

| 交接项 | B 应提供的内容 |
| --- | --- |
| API | 原型、真实调用示例、输入单位/上限、返回值及错误 |
| 所有权 | 谁持有/转移/释放引用、失败清理、是否可睡眠 |
| 同步 | 锁顺序、回调约束、追加/截断/同步的原子范围 |
| 资源 | 内存/缓存/句柄上限、磁盘特性、容量与 flush 要求 |
| 接线 | 需要哪些公共接口、对应依赖 commit、建议修改点 |
| 证据 | 源码/输入身份、执行命令、结果、日志、未验证项 |

遵守[贡献规范](../../contribute.md)，每个增量一个目的；必要实现/测试/合同一起交付。
不自动提交、合并或推送。首批实际实施从 B0 开始，后续按验收门槛推进，不承诺未评估工期。

## 6. 当前实施状态

| 阶段 | 状态 | 下一小步 |
| --- | --- | --- |
| B0 | 源码固定、校验清单、独立配置和 RV/LA 编译证据已交付；superblock 准入、512 KiB 有界 allocator、块回调、错误映射、特性/资源/块/锁合同通过独立专项；准入用例逐项覆盖允许的基线/EXTRA_ISIZE 与拒绝 journal、RECOVER、MMP、DIR_INDEX、EXT_ATTR、GDT_CSUM、DIR_NLINK、HUGE_FILE 和小 inode；后端对象通过 RV/LA 编译；待 A 评审与内核锁 init 接线，未链接内核 | A 完成接口评审和 allocator init 接线；产品内核链接仍是独立门槛 |
| B1 | private volume、fileops 和 namespace wrappers 已实现：文件创建/查找、删除/rename/链接/符号链接/readlink/遍历/目录删除和稳定目录句柄；stat/chmod/chown/time 可读写；host 测试覆盖 4 MiB 与两份 8000 KiB 文件、EOF 处短读返回实际字节数、真实写满卷得到 `-ENOSPC`、删除后重新分配 4 MiB、错误回收、flush 重试、设备注销失败后的重试卸载、重挂载、e2fsck 和 254/255 字节目录名边界；未接 guest slice/内核锁，未链接产品内核 | A 按 lookup/readlink 实现公共 symlink 逐分量解析；B 保持 pinned lwext4 `ext4_path_check` 的 254 字节组件上限并返回 `-ENAMETOOLONG`；mount lock 必须可重入，见 `volume.h` 与 README 锁接线说明 |
| B2 | 128 槽 generation+inode 对象表、open-unlink orphan rename/最终回收、exec pin 与 mapping range 引用已实现；批量孤儿回收使用循环；挂载时删除崩溃留下的 `.whu-orphan-*`；`slice`/`disk_bridge`/`volume_mount_disk`/`volume_busy` 与 `recursive_lock` 适配器已交付；host 用非递归 mutex + 适配器验证嵌套 mount lock；p3 与 RV/LA guest 挂载尚未接通 | A 经 `recursive_lock`（cookie=`proc_task_cookie`）调用 `volume_mount_disk()`；补 p3/minor/busy；再跑 guest p3 验收 |
| B3 | B3.1 定位 I/O、跨 handle append、零填充/截断、同步已实现；B3.2 namespace、稳定 dir handle/readdir、目录/文件 lookup、rename 替换和 `RENAME_NOREPLACE` 已实现；目标目录必须为空，文件/目录类型需一致，目录不能移动进自身后代，未知 flags 返回 `-EINVAL`，已打开目标对象先移入隐藏 orphan 名并在无打开句柄后回收；B3.3 按路径 `stat_path` 和按打开身份 `stat_open` 均返回真实 ino/size/blocks/nlink/mode/uid/gid 和秒/纳秒时间。`stat_open` 在 unlink 后直接读打开句柄对应 inode，扣除后端隐藏 orphan 链接数，因此仍报告调用者可见的 nlink；host 专项核对 orphan fd 的 inode、size、nlink=0。上游本地 inode API 从打开句柄读取 raw inode，避免重开可能已替换的路径。本地 `ext4_times_set_full` 持 inode transaction 写入 34-bit 秒和纳秒，验证 ext4 镜像跨卸载重挂后精确读回，越界纳秒在修改前拒绝；inode extra 不足时返回 `-ENOTSUP`。B3.4 sync 报告块写及 device flush 错误，recoverable write fault 与真实 ENOSPC/回收专项通过；append 仍由单 volume 锁串行。statfs 单位已写清：block counts 是 ext4 block 数，block_size 是字节数，files 是 inode 数。固定 Docker host suite、只读 e2fsck、RV/LA 后端独立编译通过 | A 把 statfs 字段映射到公共 ABI并安全计算字节统计；确认提交时间的策略由系统调用层决定；对象锁仅在需要并发时再细化 |
| B4 | 对象 exec pin、写打开计数、共享可写映射拒绝 exec、private/shared mapping range 引用、映射范围 truncate 检查、mapping page read 与 shared page writeback 已实现；mapping pin 保存 `ext4_file` 页源副本，页接口通过稳定 object 工作，不持有用户 fd；host image 验证页尾清零、EOF 外页返回 `-ENXIO`、PRIVATE 拒绝写回、fd 已完全关闭且路径已 unlink 后仍可读 PRIVATE 页/写回 SHARED 页、最后映射释放后回收 orphan；`whu_lwext4_object_key()` 给出挂载代次加 inode，供 A 组成 SHARED futex 键；exec loader、真正 VMA/page-cache dirty 状态、页表发布回滚和 guest 级 SIGBUS 仍未接通 | 对接 A 的 exec/VMA 生命周期接口，将页源错误转成 SIGBUS/终止规则，定义共享页 dirty 状态和回写触发点，再验证 guest 级 close/unlink/EOF/回滚 |
| B5 | 核对了两架构原始测试镜像内三套官方脚本及其相对路径/文件尺寸；新增 `scripts/lwext4-stage-benchmarks.py`，只读提取 `/musl` 非 LTP 文件，验证脚本依赖和 mode，恢复有身份记录的 `sort.src`，按 128 MiB/4096-byte block/256-byte inode/allowlist 特性生成独立 p3 ext4 镜像，并执行 `dumpe2fs` 几何/feature 检查和 `e2fsck -fn`。RV/LA 镜像及逐文件 receipt 已生成。三套原工作负载尚未运行：生成的 p3 尚未由 A 写入辅助盘 MBR、注册为 minor，也没有 `/musl`、`/tmp`、`/var/tmp` 公共 VFS 路由；lmbench 另有 96 进程档超过 `NPROC=64`。原盘缺失 `sort.src`，已按官方 `kdlucas/byte-unixbench` 仓库来源恢复，8546 bytes，SHA-256=`1feb22f7597b95f7e37f41c36bfe0b713f68cd37666b3125df01e01a875cdf81`，Git blob=`6a72fa84c746950dc2e55379286c035dbcdbb7af`；这不是从原盘提取，也不能证明缺失打包文件与参考 blob 逐字节相同 | A 将已生成的 p3 镜像布局并入辅助盘，保留 p1/p2 sector 范围，注册 p3 minor 与 raw-write busy lease，路由可写 `/musl`、`/tmp`、`/var/tmp`；B 在临时副本上按原脚本和原参数运行并记录输出、状态、数据及输入盘 hash；lmbench 96 进程档需先解决资源门槛，不能改参数 |

### LTP 文件用例交接（2026-11-27）

B 为 `ltp-full` 增加每用例前的 LTP 专属临时目录清理、`LTP_CASE_FILTER`，并让单项、批处理、全盘模式都把 p3 ext4 挂载到 `/tmp`。原 LoongArch musl `linkat02` 的 `/tmp` ENOSPC 得到消除，`linkat02` 与 `fallocate02` 随后都推进到框架创建目录时的 `chown(...,-1,0)` 失败。独立 lwext4 后端已支持 Linux uid/gid `-1` 保留语义，Docker host-image 专项通过；当前 guest 报 syscall 54 `ENOSYS`，说明公共 syscall/VFS 尚未调用后端。`chmod01`、`chown05` 在 syscall 53 `ENOSYS` 中止。p3 `/tmp` 后 28 项批处理的 TPASS/严格通过数与此前相同，全盘新环境扫描未运行。对应公共 fchownat/chmod 处理、身份/权限策略和接线属于 A；接线后 B 可复核可写 ext4 挂载下元数据真实读回及两架构日志。结果见 [LTP 状态与证据](../spec/official-test-status.md#2026-11-27-ltp-临时目录清理复核本地运行器修正非官方计分)。

B3 新增 `whu_lwext4_stat_open()` 以打开句柄携带的 inode 身份读取元数据。路径在 unlink/rename 后已消失或被复用时，不能用旧路径重新打开来实现 `fstat`；上游适配从 `ext4_file.mp` 和 `ext4_file.inode` 读取 raw inode，并把后端用于保活的隐藏链接从用户可见 nlink 中扣除。固定 Docker host-image 专项在 open-unlink 后核对同 inode、size=6、删除一个硬链接后 nlink=1、删除最后名字后 nlink=0，并通过 `e2fsck -fn`。日志 SHA-256=`80059b21182e93c598244d642c84eb44f32340a46ff3ba8989846c6f4308f909`；fstat 增量的 RV/LA 编译收据 SHA-256 分别为 `46bc0b7bf678ef6d21c627cc87e1467b6f6d692f6f00f774c80a07a78e06403a` 和 `c43f94604a2dc473a9926c3f2493579e54d93e87063b2b3d5187d5d8212bf2c6`。这不代表公共 fstat ABI 接线或 guest syscall 已完成。

B4 页源增量把 `whu_lwext4_mapping_page_read/writeback` 改为接收 object。host 测试现在在 `open_put()` 真正释放最后一个 fd 引用后 unlink 路径，再读取 PRIVATE 页及写回/读回 SHARED 页；日志仍记录在上述 host-validation.log。更新后的 RV/LA 后端编译收据 SHA-256 为 `1f51421db176a2e5aca8f173dce07e5389ada54b3201512110e839551d1b8a51` 和 `c9d0edb4ee32f0dd336237b44cd59f89740b1bf1f8bc07b654b627357a5788f8`。guest VMA/page-cache/PTE 生命周期尚未验收。

2026-11-18 B 侧收口：`whu_lwext4_orphan_recover()` 在成功挂载后删除崩溃留下的 `.whu-orphan-*`；`whu_lwext4_object_key()` 交付 SHARED futex 用的 `{mount_generation,inode}`；host 专项覆盖短读、object key 与 stale orphan 再挂载清理。固定 Docker 镜像 `zhouzhouyi/os-contest:20260510` 中执行 `scripts/test-lwext4-admission.sh`、`scripts/test-lwext4-host-image.sh` 及 RV/LA `scripts/lwext4-build.py`：admission/块适配/slice/disk_bridge/allocator 均 PASS；host 私有镜像 PASS，`e2fsck -fn` 五阶段通过；两架构各编译 21 个上游源文件。证据在 `logs/run/lwext4-b-finish-20261118/`，SHA-256：admission.log=`3ac396f75bb52a1a19f3f269dcd52f0e85274b7c18917d4008c76a13e0da535b`，host-image.log=`1377ccb1d7223916ebdd2deccc52a3286d8d49b6c28d6261ff2416e72fedee66`，riscv receipt=`72cf10718849998b8a1a7315542e9d6ff7f23b54736d5b0c0847e9cd2c827f6b`，loongarch receipt=`d0e70a6c455b1600e8aebf6035fa01f7092a318ad923665e41d22366d4d679da`。这不代表 guest p3、公共 VFS/syscall 或官方负载已通过。

2026-11-19 B 线轻量交接：新增 `recursive_lock` 适配器（非递归 base + owner cookie 深度）与 `whu_lwext4_volume_busy()`；host 用普通 pthread mutex 验证嵌套后跑完整私有镜像。固定 Docker 复验证据在 `logs/run/lwext4-b-handoff-20261119/`，SHA-256：admission.log=`3ac396f75bb52a1a19f3f269dcd52f0e85274b7c18917d4008c76a13e0da535b`，host-image.log=`3f629b995ff8ed74b179c671c525972af33caf060a97bd2ad2e19903512b3ede`，riscv receipt=`681895e42336ee5731e79204cf76f96deccedd65f6aa08570574dd3ece05acd3`，loongarch receipt=`8c328aeb9e58162313f8dbd568e5721b6c698bef4f43bf77cf5da36d859d341a`。仍未链接产品内核。

首片实现和复现证据见 [lwext4 说明](../../kernel/lwext4/README.md)。本片未修改公共 syscall/构建接线，
未计任何官方文件测试通过；B0 的独立支持/拒绝合同已有代码与专项验证，公共初始化接线和产品内核链接仍待 A 完成。

参考：[lwext4 上游](https://github.com/gkostka/lwext4)与
[Linux VFS 对象职责](https://www.kernel.org/doc/html/latest/filesystems/vfs.html)。
上游功能说明不代替固定版本源码核对或 WHU-OS 验收。

## 7. B0—B5 中文代码蓝图

这一节把阶段目标翻译成可以照着写的程序步骤。每个阶段的代码、输入、返回值、失败清理
和验收命令都写在仓库内；实现者不需要从另一项目复制代码，也不需要靠“能启动”猜文件语义。
框图是导航，后面的函数顺序和伪代码才是实施合同。

```mermaid
mindmap
  root((lwext4 可写后端))
    B0 固定接口
      upstream.json 固定提交与SHA
      admission.c 检查 superblock
      alloc.c 有界分配和OOM
      blockdev.c 512字节sector适配
      双架构独立编译
    B1 私有镜像
      volume.c 注册挂载同步卸载
      fileops.c 打开关闭定位读写
      host-image-test.c 内容和错误核对
      4MiB与两份8000KiB
    B2 身份与设备
      object.c mount加inode对象表
      get put与open-unlink保活
      设备slice几何边界
      RV LA私有guest盘重挂读回
    B3 文件操作
      ReadAt WriteAt与volume锁内原子append
      truncate扩展写零
      目录链接rename替换稳定句柄与readdir
      ino size blocks nlink mode owner times statfs
      fsync cache flush device flush
    B4 exec与映射
      exec pin与write-open互斥
      映射区间引用与truncate检查
      PRIVATE页源与COW交接
      SHARED dirty page与设备同步
      EOF截断和失败回滚
    B5 原始负载
      cwd相对路径容量盘点
      iozone lmbench UnixBench文件链
      原输入原工作量
      结果和依赖分别记账
    公共层由A接线
      VFS路径路由与fd OFD
      user copy和Linux ABI
      disk slice与VirtIO设备注册
      exec VMA和页表生命周期
```

### 7.1 源码文件和调用边界

| 文件 | 负责的代码 | 调用者得到什么 |
| --- | --- | --- |
| `kernel/lwext4/backend/admission.[ch]` | 解析已读入内核的 1024 字节 superblock，验证 revision、状态、feature masks、block/inode geometry、设备容量；inode size 必须容纳 pinned `struct ext4_inode` 并按 4 字节对齐 | `0` 和逻辑 block size，或正的 lwext4 errno；调用者不得在失败后继续 mount |
| `kernel/lwext4/backend/alloc.[ch]` | `whu_lwext4_allocator_init`、`ext4_user_malloc/calloc/realloc/free` | 512 KiB 固定 arena 内的 16-byte 对齐内存；单次最大 128 KiB；失败返回 null |
| `kernel/lwext4/backend/blockdev.[ch]` | 把 lwext4 物理 block 回调翻译成 WHU sector 回调，校验范围并转写 I/O 错误 | 上游 `ext4_blockdev`；所有 block ID/count 均为 512-byte sector |
| `kernel/lwext4/backend/disk_bridge.[ch]` 与 `volume_mount_disk()` | 将现有 `disk_capacity/readonly/read/write/flush(minor, byte_offset, byte_length)` 绑定为持久 sector ops，并在 volume 内保存 bridge/context | 供 A 的挂载路由直接传 disk minor；现有 public disk API 尚无 p3/raw-write busy 租约 |
| `kernel/lwext4/backend/slice.[ch]` | 以设备可写属性、物理 sector 数、slice 起点/长度初始化；先拒绝只读设备，再校验 volume-relative sector、换算物理 absolute sector并调用下层 sector ops | 传给 `volume_mount` 的回调仍以 slice-relative sector 为单位；slice/context 活到 unmount；若一个 minor 内还需分区，再由调用方显式叠加 slice |
| `kernel/lwext4/backend/volume.[ch]`（B1 新增） | 私有 volume 的 register、mount、cache flush、unmount、unregister 和反向失败回收 | 稳定 mount 实例及其块适配器；初版一次只 mount 一个可写 volume |
| `kernel/lwext4/backend/object.[ch]` | `(mount generation, inode)`共享对象表、open-unlink orphan 保活、exec pin、最多 16 种不同映射区间的引用记录 | 普通文件对象引用及映射区间引用；不以 fd 数字或路径名作为 inode 身份 |
| `kernel/lwext4/backend/fileops.[ch]` | `open/get/put/ReadAt/WriteAt/append/truncate/sync`，映射页读取和 SHARED dirty page 写回；所有读写使用内核 buffer | 字节数或负 Linux errno；不收用户地址、不动 OFD offset；页读取返回有效字节并清零 EOF 页尾，页起点位于 EOF 时返回 `-ENXIO`；写回限于 pin 的 SHARED writable 区间和文件 EOF |
| `kernel/lwext4/backend/namespace.[ch]` 与 `timestamp.[ch]` | public path 校验、create-file/lookup/mkdir/rmdir/unlink/rename+`RENAME_NOREPLACE`/link/symlink/readlink/稳定 dir open-read-close/readdir/stat/statfs/chmod/chown/set-times；stat 解码 ext4 extra-time epoch/nanoseconds，set-times 调用本地上游 inode transaction 扩展；替换时类型匹配、目标目录为空、目录不能进入自身后代；保留内部 orphan 路径供已打开目标对象使用 | 真实 ino/size/blocks/nlink/mode/owner、34-bit 秒/纳秒读取与写入及卷统计；inode extra 不足返回 `-ENOTSUP`，超出 ext4 时间编码范围返回 `-EINVAL`；路径组件最多 254 字节（上游解析器含结束符的扫描边界），更长时返回 `-ENAMETOOLONG`；不生成 Linux 用户 ABI struct |
| `kernel/lwext4/backend/object.[ch]`（B4 增量） | exec pin/解除、映射区间 pin/解除、deny-write 计数、截断区间检查和映射范围查询 | 映射引用保活 object；公共 VMA/PTE/page-cache 生命周期仍由后续接口接线 |
| `scripts/test-lwext4-*.c`、`scripts/test-lwext4-*.sh` | 可重建的内存设备、私有镜像和确定性错误场景 | 一条能由仓库脚本重跑的具体结果；不得用 F7LY 日志替代 |
| `scripts/lwext4-stage-benchmarks.py` | 从只读官方镜像提取 `/musl` 非 LTP 树、校验 `sort.src` 来源、生成 128 MiB allowlist p3 文件系统及逐文件 receipt | 给 A 一个可直接布局到第三分区的私有 ext4 镜像；不修改官方镜像或原 benchmark 脚本 |

尚未创建的完整页源模块仍是目标文件名，不表示已存在。已实现文件只按第 6 节和 README
状态表登记，不把蓝图误写成实现结果。

### 7.2 后端公共 C 接口草案

下列原型属于 B 的后端接口；还未实现的原型须由同一目录的头文件、实现和调用例一起提交。
返回约定固定为：mount/namespace 函数返回 `0` 或负 Linux errno；文件位置 I/O 返回非负字节数
或负 Linux errno；lwext4 原始回调内部返回其正 errno。

```c
struct whu_lwext4_volume;
struct whu_lwext4_object;
struct whu_lwext4_open;
struct whu_lwext4_dirent;
struct whu_lwext4_stat;
struct whu_lwext4_statfs;
struct whu_lwext4_sector_slice;

int whu_lwext4_sector_slice_init(struct whu_lwext4_sector_slice *,
    const struct whu_lwext4_sector_ops *, void *device_context,
    int device_writable, uint64_t device_sectors, uint64_t slice_start,
    uint64_t slice_sectors);
int whu_lwext4_path_validate(const struct whu_lwext4_volume *,
    const char *path); /* 0, -EINVAL, or -ENAMETOOLONG */

int whu_lwext4_volume_mount(struct whu_lwext4_volume *,
    const struct whu_lwext4_sector_ops *, void *device_context,
    uint64_t sector_count, const char *device_name, const char *mount_path,
    const struct whu_lwext4_sleep_lock_ops *, void *lock_context);
int whu_lwext4_volume_sync(struct whu_lwext4_volume *);
int whu_lwext4_volume_unmount(struct whu_lwext4_volume *);

int whu_lwext4_object_get(struct whu_lwext4_volume *, uint32_t inode,
    struct whu_lwext4_object **out);
int whu_lwext4_object_put(struct whu_lwext4_object *);
int whu_lwext4_object_exec_pin(struct whu_lwext4_object *);
int whu_lwext4_object_exec_unpin(struct whu_lwext4_object *);
int whu_lwext4_object_mapping_pin(struct whu_lwext4_object *, uint64_t offset,
    uint64_t length, int shared_writable);
int whu_lwext4_object_mapping_unpin(struct whu_lwext4_object *, uint64_t offset,
    uint64_t length, int shared_writable);
uint32_t whu_lwext4_object_inode(const struct whu_lwext4_object *);
uint64_t whu_lwext4_object_generation(const struct whu_lwext4_object *);

int whu_lwext4_open(struct whu_lwext4_volume *, const char *path,
    int lwext4_open_flags, struct whu_lwext4_open **out);
int whu_lwext4_open_get(struct whu_lwext4_open *);
int whu_lwext4_open_put(struct whu_lwext4_open *);
int whu_lwext4_mapping_pin(struct whu_lwext4_open *, uint64_t offset,
    uint64_t length, int shared_writable);
int64_t whu_lwext4_read_at(struct whu_lwext4_open *, uint64_t offset,
    void *kernel_buffer, size_t length);
int whu_lwext4_mapping_page_read(struct whu_lwext4_object *, uint64_t offset,
    void *kernel_page, size_t page_size, size_t *valid_bytes);
int64_t whu_lwext4_mapping_page_writeback(struct whu_lwext4_object *,
    uint64_t offset, const void *kernel_page, size_t page_size);
int64_t whu_lwext4_write_at(struct whu_lwext4_open *, uint64_t offset,
    const void *kernel_buffer, size_t length);
int64_t whu_lwext4_append(struct whu_lwext4_open *, const void *kernel_buffer,
    size_t length, uint64_t *start_offset);
int whu_lwext4_truncate(struct whu_lwext4_open *, uint64_t new_size);
int whu_lwext4_sync_open(struct whu_lwext4_open *, int data_only);
struct whu_lwext4_object *whu_lwext4_open_object(
    const struct whu_lwext4_open *);

int whu_lwext4_unlink(struct whu_lwext4_volume *, const char *path);
int whu_lwext4_create_file(struct whu_lwext4_volume *, const char *path,
    uint32_t mode);
int whu_lwext4_lookup(struct whu_lwext4_volume *, const char *path,
    uint32_t *inode, uint32_t *mode);
int whu_lwext4_mkdir(struct whu_lwext4_volume *, const char *path);
int whu_lwext4_rmdir(struct whu_lwext4_volume *, const char *path);
int whu_lwext4_rename(struct whu_lwext4_volume *, const char *old_path,
    const char *new_path);
int whu_lwext4_link(struct whu_lwext4_volume *, const char *old_path,
    const char *new_path);
int whu_lwext4_symlink(struct whu_lwext4_volume *, const char *target,
    const char *path);
int whu_lwext4_readlink(struct whu_lwext4_volume *, const char *path,
    char *kernel_buffer, size_t capacity, size_t *length);
int whu_lwext4_readdir(struct whu_lwext4_volume *, const char *path,
    uint64_t *cookie, struct whu_lwext4_dirent *entry);
int whu_lwext4_dir_open(struct whu_lwext4_volume *, const char *path,
    struct whu_lwext4_dir **out);
int whu_lwext4_dir_read(struct whu_lwext4_dir *, uint64_t *cookie,
    struct whu_lwext4_dirent *entry);
int whu_lwext4_dir_close(struct whu_lwext4_dir *);
int whu_lwext4_stat_path(struct whu_lwext4_volume *, const char *path,
    struct whu_lwext4_stat *stat);
int whu_lwext4_stat_open(struct whu_lwext4_open *,
    struct whu_lwext4_stat *stat);
int whu_lwext4_statfs(struct whu_lwext4_volume *,
    struct whu_lwext4_statfs *statfs);
int whu_lwext4_chmod(struct whu_lwext4_volume *, const char *path, uint32_t mode);
int whu_lwext4_chown(struct whu_lwext4_volume *, const char *path,
    uint32_t uid, uint32_t gid);
/* seconds <= (1<<34)-1; each nanoseconds value < 1,000,000,000. */
int whu_lwext4_set_times(struct whu_lwext4_volume *, const char *path,
    uint64_t atime_sec, uint32_t atime_nsec,
    uint64_t mtime_sec, uint32_t mtime_nsec,
    uint64_t ctime_sec, uint32_t ctime_nsec);
```

`namespace.c` 的 readdir cookie 是 lwext4 directory byte offset，不是 Linux dirent offset；wrapper 复制
inode/type/name 到后端 dirent，并隐藏保留 orphan prefix。`dir_open` 持有目录 inode 的共享对象引用和
volume open count，因此路径改名后旧目录句柄仍能读取；打开目录时 `rmdir` 返回 `-EBUSY`。公开路径必须位于挂载点路径分量内，拒绝
越过挂载根的 `..`。stat 当前通过公开 `ext4_raw_inode_fill` 读取 inode 副本；本项目准入拒绝
`HUGE_FILE`，因此 `blocks_count_lo` 是完整的 512 字节块数。路径查询使用 `stat_path`；fd 查询使用
`stat_open`，从正在打开的 inode 读取元数据，即使原名字已经 unlink、rename 或被新文件复用也不重查路径。
对于 open-unlink 的临时隐藏链接，`stat_open` 将磁盘链接数减一，报告用户目录树中实际可见的 nlink。字段有效位明确标记 ino/size/blocks/nlink/
mode/uid/gid/atime/mtime/ctime；时间保留 ext4 34-bit 秒 epoch 与纳秒。set-times 通过本地
`ext4_times_set_full` inode transaction 写入，inode extra 不足时返回 `-ENOTSUP`。statfs 已提供 ext4 block/inode 总数、可用数和
block size，调用者按 block size 转成 Linux ABI 单位。lookup/create-file 已有基础 wrapper。
`rename2` 当前支持 `RENAME_NOREPLACE`（后端常量 `1U`）；其它 flag 返回 `-EINVAL`。
替换操作先检查源/目标项和类型；目录目标必须为空，目录不允许移动到自身后代。若目标对象尚无 orphan
链接，目标旧 inode 先改名到隐藏 orphan 路径，再把源改名到目标；旧目标仍有打开引用时保留隐藏链接，最后一个句柄关闭后
回收。若目标对象已经因另一个硬链接的 unlink 保有 orphan 链接，则先移除当前被替换的目标硬链接，使用原
orphan 链接继续保活；源改名失败时从 orphan 路径重建目标硬链接，重建也失败则把恢复路径记录在对象上，
最后释放时把 orphan 链接改回目标路径。普通替换的第二步失败同样尝试恢复旧目标名；若恢复也失败，则把恢复目标记录在对象上，最后释放时再试。
这是两次 lwext4 rename 加补偿，不是文件系统事务，不承诺掉电原子性；当前 host suite 覆盖文件/空目录替换、
打开旧目标时的身份保留、NO_REPLACE、未知 flags、非空目录拒绝、最终 orphan 回收，以及 hardlink 两路径指向
同一 inode 时改名保留两个目录项均已用 host suite 验证。host suite 还对源项改名失败及目标恢复失败分别注入故障，
验证了直接恢复和延迟到最后对象引用释放时的恢复路径；这些是补偿逻辑验证，不代表 ext4 rename 具备事务或掉电原子性。

额外复核发现，目标文件已因另一个硬链接 unlink 而拥有 orphan 链接时，原替换路径会再次设置 orphan 状态并返回
`-EEXIST`。现在替换只移除本次被替换的 public hardlink，继续复用已记录 orphan 链接；源项移动失败时从该链接
重建旧目标名，测试分别覆盖替换成功、注入源移动失败后旧目标内容/名称保留，以及最后关闭句柄时 orphan 回收。
验收日志 `logs/run/lwext4-b3b4-20261118/rename-orphan/host-validation.log` SHA-256=`fa991c726181f45886ac9547ba3e0c59a93e9bd12a3cca6f97d66a32e642b68b`；
RV/LA receipts 分别为 `logs/run/lwext4-b3b4-20261118/rename-orphan/riscv/receipt.json`
（SHA-256=`25e79865b3c01b0a1ccf1f3b4b31233a525cd41949eb3d73e082d23bfb075a10`）与
`logs/run/lwext4-b3b4-20261118/rename-orphan/loongarch/receipt.json`
（SHA-256=`6e8ed2cfa108f64ca623c89a38e13a5edc9edf122c2090c05858ef0c957a2595`）。

每个 `open` 句柄保存自己的 `ext4_file`、read/write 权限和句柄引用数；成功打开时按
`{volume_generation,ext4_inode_number}` 从共享对象表取引用。对象表目前有 128 槽，由 volume sleep
lock 保护。volume 统计 open handle 和 distinct live object，任一非零就拒绝卸载。失败时按“关闭
`ext4_file` → detach open reference → put object → 释放 open 描述符”逆序回收。最后对象 put 可回收
orphan 路径，可能调用 lwext4，因此绝不能在 spinlock 内执行。当前 fileops append 由更粗粒度的
单-volume sleep lock 序列化，后续再移到 object lock。

锁分三层并按固定顺序获取：调用者/对象 sleep lock → lwext4 mount sleep lock → block-device
I/O sleep lock。传给 `ext4_mount_setup_locks()` 的 mount lock callback 必须可递归：同一执行
线程再次进入 mount lock 时只增加递归层数，只有最外层 unlock 才真正释放底层 sleep lock；
owner 标识使用当前 task/PCB，禁止用 CPU 编号代替，因为持锁期间会睡眠并迁移 CPU。初始化
递归状态的短临界区可用 spinlock，但不得在持有该 spinlock 时等待底层 sleep lock。host image
测试先用普通 pthread mutex 曾稳定停在嵌套锁路径，改为递归 mutex 后才可继续检验文件操作，
因此递归不是可选优化。对象表 spinlock 只保护查找、插入、引用数变化和状态快照；拿到 sleep lock 前
必须释放 spinlock。当前 128 槽 object table 不使用独立 table spinlock，volume sleep lock 同时
保护 table 和 lwext4 调用；只有将来增加并行度且提出清晰锁序后才可拆分。块回调不可重新进入文件后端。任何后端锁都不跨用户拷贝；用户复制由 A 在
后端调用之前/之后完成。第一版对同一 volume 用一把 sleep lock 串行所有 lwext4 操作，后续
只有在真实并行消费者需要时才拆分 cache 锁，不能先复制复杂读写锁再寻找用途。

### 7.3 B0：逐项实现算法

1. `scripts/lwext4-build.py` 先读取 `upstream.json`。对 `upstream/` 每个文件计算 SHA-256，
   与清单逐项比较；文件集合、源文件排序列表或 hash 任一不符即退出非零。随后每个架构编译
   清单中的 21 个 C 文件，`ld -r` 合成只可重定位对象，并把未解析符号集合和编译器版本写进
   receipt。最后分别编译 `backend/*.c`，receipt 收入所有后端源文件 hash。此命令不能接产品内核，
   因此只记录为独立对象编译。
2. `whu_lwext4_allocator_init()` 在所有 CPU 的内核锁服务可用后仅调用一次。返回 `0` 表示初始化，
   重复调用返回 `-1` 且不得改动已有块链表或 live allocation。首次调用初始化 arena 的唯一
   spinlock，并把整个 512 KiB 区域登记为一个空块。调用顺序必须写进 A 的 `main.c` 接线项；
   在初始化前 malloc 一律返回 null。
3. `ext4_user_malloc(n)` 对 `n==0`、`n>128 KiB`、`ALIGN_UP` 溢出返回 null；否则取得 allocator
   spinlock，按地址序找第一个够大的空块。剩余空间至少容纳一个对齐 header 和 16-byte payload
   时才拆块，写入 requested-size、capacity、next、used；否则整个空块交给调用者。释放时先验证
   pointer 恰好是本 arena 某个已分配块的起始地址，再标空并分别和相邻空块合并。无效指针/重复
   free 不触碰内存、不 panic。任何路径都不能在锁外修改 free list。
4. `ext4_user_calloc(count,size)` 在相乘前检查 `count > SIZE_MAX/size`；乘积为零或超过单次上限
   返回 null。成功时把乘积范围逐字节清零。`ext4_user_realloc` 先确认旧 pointer 属于已分配块，
   以旧 requested-size（不是对齐 capacity）复制 `min(old_requested,new_size)` 字节；新分配失败时
   保留旧 pointer 不动。
5. `whu_lwext4_admit_writable(sb,device_bytes,&bsize)` 把读取到的结构按 little-endian 取值。先将
   输出 bsize 清零，再按顺序拒绝空指针/小于 superblock 的设备、错误 magic、非 revision-1、非 clean
   state、orphan/error 计数非零、feature mask 越界、`log_block_size>2`、不匹配的 first-data-block、
   inode size 小于 `sizeof(struct ext4_inode)`、大于 block size 或不能被 4 整除、每组块/inode 为零、
   块乘法溢出或 volume bytes 大于设备容量。最小 inode size 来自 pinned `ext4_raw_inode_fill` 固定复制
   `struct ext4_inode` 的实际代码；拒绝较小 inode 可防止读到相邻 inode 字节。只有所有检查通过才写回 bsize。
   当前 helper 的 allowlist 是 `FILETYPE|EXTENTS` 和 `SPARSE_SUPER|LARGE_FILE|EXTRA_ISIZE`，Compat mask 为零；
   B1 私有镜像的真实 superblock 必须与它一致。
6. `whu_lwext4_blockdev_init()` 只接受 callbacks 非空、sector count 非零且 `sector_count*512`
   不溢出的设备。创建物理 block descriptor 时固定 `ph_bsize=512`、`ph_bcnt=sector_count`，并将
   context 放入 `p_user`。每个 read/write 回调先检查 device/buffer/adapter/callback，再检查
   `count!=0`、`first+count` 不溢出且不越过 `sector_count`；底层 callback 只以 0 表示全部完成，
   其它结果统一回 `EIO`。写 callback 失败时，用同一有效 buffer 和 sector range 立即重试一次，但仍向
   lwext4 返回 `EIO`，并在 adapter 记下写错误；若重试也失败，将至多 4 KiB 的那个失败 sector group
   保留在 adapter buffer。`volume_sync` 先重试保留组，再 flush lwext4 cache，随后检查 error latch；恢复的
   一次写错误仍报告 `-EIO`，下一次完整 cache/device flush 才成功。若 retry slot 中的组仍未恢复而新的
   block-write 请求到来，无法保留第二个组，fatal latch 阻止后续 sync 报成功并保持到 adapter 重初始化。这是针对 pinned
   `ext4_bcache_free` 忽略即时 `ext4_block_flush_buf` 错误返回的补偿。范围错误回 `EINVAL`。
   flush 单独调用 `ops->flush`，失败回 `EIO`，缺少 flush 回调回 `ENOTSUP`。
7. 错误翻译写成显式 switch：把 lwext4 `ENOENT/EEXIST/ENOMEM/EACCES/EPERM/EINVAL/ENOSPC/EROFS/
   ENOTDIR/EISDIR/ENOTEMPTY/EMLINK/ENOTSUP/EFBIG/ERANGE/EIO` 分别映射为对应负 Linux errno；default
   映射 `-EIO`。不得用 `return -library_error`，因为库与 Linux 的错误集合并不保证一致。

### 7.4 B1：私有镜像与逐项文件操作

1. `volume_mount` 先校验参数长度和当前状态必须为 EMPTY。设备 superblock 位于 byte offset
   1024，因此调用 sector callback 读取 sector 2、3 到局部 1024-byte 缓冲，再执行 admission。
   admission 失败时不调用 `ext4_device_register`，设备不可能被 lwext4 修改。
2. admission 成功后依次初始化 block adapter、register 固定的 device name、调用 `ext4_mount`，
   再调用 `ext4_mount_setup_locks`。每一步在 volume 里立即设置 acquired 标记。失败退出时按相反
   顺序只释放标记已置位的资源：已 mount 则先 sync/unmount，已 register 则 unregister，最后让
   调用者释放设备资源；原错误码保留，清理错误另存诊断字段。
3. 当前 `fileops` 收 lwext4 `O_*` flags；公共层以后把 Linux flags 转成这组常量。后端拒绝无效
   access mode 与只读 `O_TRUNC`，分配含一个 `ext4_file` 的 open handle，再以其 inode 号从
   `{volume generation,inode}` 对象表取得共享对象引用并增加 volume open 计数。路径 unlink 的
   open 保活由 namespace unlink 的隐藏 orphan 路径完成；所有后端路径入口都拒绝该保留前缀。
4. `ReadAt` 检查 kernel buffer、offset 加法溢出和 `len<=256 KiB`；零长度返回 0。为刷新可能过期
   的句柄大小，它复制 `ext4_file` 成临时 probe，从 offset 0 读至多 1 byte，让 lwext4 从 inode
   更新真实 fsize；再把原 handle 的 fpos 暂存、设成请求 offset、调用 `ext4_fread` 并恢复原位置。
   若 offset 大于等于刷新后的 EOF，不调用带有 `fsize-fpos` 无符号计算的上游实现，直接返回 0；
   若底层报错前已有字节，则返回真实短读字节数。
5. `WriteAt` 同样检查输入、`offset+len`、256 KiB 请求上限和 `min(volume_bytes, UINT32_MAX*bsize)`
   文件位置上限，并在 volume sleep lock 内刷新 fsize。offset 大于 EOF 时，从 EOF 到 offset 用
   固定 4 KiB 全零 kernel buffer 分块实际写入；每块检查 lwext4 error 与 wcnt。到目标后写调用者
   已复制到 kernel 的数据。底层返回部分字节时返回实际字节数；若尚无数据写入则返回负 errno。
   若非空请求由 lwext4 报成功但写入 0 字节，映射为 `-ENOSPC`；有正数部分完成则返回短字节数。
   该入口不更改 OFD offset，也不接收用户指针。
6. `append` 在同一 volume lock 内刷新 inode 大小、读取 EOF、将 handle fpos 设到 EOF 并执行写入，
   所以不同 open handle 对同一卷的 append 顺序串行；接口可返回本次起始 offset。显式 `WriteAt`
   仍按传入 offset 写，不暗中改成 append；非空请求零完成且 lwext4 无错误同样映射 `-ENOSPC`。
7. truncate 收到 `new_size<current_size` 时调用 `ext4_ftruncate`。若扩大，不能调用它后就回成功：
   当前上游对扩大只返回成功、不修改 inode。正确做法是从旧 EOF 开始实际写零直到 new_size，
   每次最多 4 KiB；部分失败保留真实已写前缀并返回对应错误。调用前保存 open file position，
   无论成功失败都恢复；对象的 cached size 只按已确认写入更新。
8. `volume_sync` 先取得 volume sleep lock，按 `ext4_cache_flush(mount_path)`、WHU device flush 顺序
   执行，任一步失败即返回映射后的 errno。`volume_unmount` 在同一锁中拒绝非零 open handle 计数，
   再执行上述 sync、`ext4_umount`、最终设备 flush 和 unregister；设备 flush 失败时保留
   UNMOUNTED_REGISTERED 状态，以便重试最后 flush/unregister；若 `ext4_device_unregister` 失败，置为
   UNREGISTER_FAILED，下一次 `volume_unmount` 只重试 unregister，成功后清空注册状态和单卷全局槽。
   mount 失败回收若 unregister 失败，也使用同一状态和重试入口，不丢弃仍注册的设备。
9. host image test 生成临时 raw image；只用配置了 allowlist 中 feature bits 的格式化参数。测试程序
   用确定性 `byte(seed,offset)` 数据流，不需大内存缓冲；顺序写 4 MiB 与两份 8000 KiB 文件，关闭、
   sync、unmount 后重新 mount 并核对内容。`fileops` 另在两个独立 handle 上验证刷新 EOF 后 append
   返回不同连续起始位置；验证洞全零、只读写拒绝、越容量返回 EFBIG、零长度返回 0、EOF 返回 0；
   活跃 handle 存在时 umount 返回 EBUSY；再以 256 KiB 请求循环写入独立填充文件，直到 public `WriteAt`
   将 lwext4 的零完成转换成 `-ENOSPC`；关闭并 unlink 填充文件、sync 后重新分配并核验 4 MiB 数据，
   证明错误和恢复路径均真实执行。open-unlink 后句柄继续读写，公开 readdir 不返回内部 orphan
   名，最后 handle put 删除该名字，单链接和多链接分别核验。truncate 先扩展、再收缩、再扩展，重挂后
   逐字节确认旧字节未复活。脚本最后对临时镜像运行只读 `e2fsck -fn`，源镜像从不传给写路径。

### 7.5 B2：对象引用、unlink 和真实 sector slice

1. 当前对象表是固定 128 个指针槽，初版只有一个可写 volume，因此不另设 table spinlock：所有
   查找、创建、引用数变化和删除都由 volume sleep lock 保护。匹配 key 为
   `{volume_generation,inode_number}`；generation 每次挂载递增，防止卸载后 volume struct 地址
   复用导致旧对象被新挂载命中。表满返回 `-EMFILE`，对象分配失败返回 `-ENOMEM`。
2. 每个 open handle 持一个 object 引用；dup/fork 对同一个 open handle 增加 handle ref，不重复增加
   object ref。exec、VMA、目录游标、路径临时使用、在途 I/O 后续各持明确引用。引用在 handle
   可见前取得；失败路径关闭 ext4_file 再 put object。最后 put 时若对象记录 orphan path，先实际
   `ext4_fremove`；成功后才从表摘除并释放 allocator 内存（若删除失败，保留一个内部 ref，卸载时
   reaper 重试并返回真实错误）。这些操作不能位于 spinlock 内。禁止按旧 path 重开对象。
3. `ext4_fremove` 会在最后 link 删除时 truncate 并释放 inode，不能直接对有引用对象调用。当前
   `whu_lwext4_unlink` 先打开路径取得 inode；若对象还有其它引用且尚无 orphan link，就在同一 volume
   锁内生成 `.whu-orphan-<generation>-<inode>-<serial>` 并把被删目录项 rename 到该名字，再把名字
   存进对象；若已有 orphan link，再删除额外 public hardlink。所有 public path API 拒绝该前缀，
   `readdir` 遇到此前缀就跳过。最后一个对象引用 put 调 `ext4_fremove(orphan_path)`；若失败保留一个
   internal reference，`volume_unmount` 再调用 orphan reaper，失败就返回真实错误并保持卷挂载。host
   已分别验证单 link 与 hardlink case：open handle 在 unlink 后可读写，公开 readdir 不显示保留名，
   最后引用释放后原始 readdir 查不到保留名。进程在隐藏名已经写入后消失时，下一次成功挂载会
   删除挂载根下残留的 `.whu-orphan-*` 文件和空目录；要恢复的公开名字只存在内存里，所以这里只删除、不改回旧名。
   superblock 仍是 dirty 的镜像继续由准入拒绝，这个清理不是 journal 回放。
4. `whu_lwext4_sector_slice_init(slice,device_ops,ctx,device_writable,device_sectors,start,count)` 已实现物理 slice
   适配，并要求 A 传入 `disk_readonly(minor)==0` 的可写属性；只读设备初始化返回 `EROFS`，拒绝在
   mount 后等首个写操作才暴露只读错误。初始化还要求 `start<=device_sectors` 且 `count<=device_sectors-start`；每次 read/write 先验证
   `relative<=slice_count` 与 `n<=slice_count-relative`，再计算 `absolute=start+relative` 并检查绝对范围
   仍在物理容量内，最后调用 `device_ops`。可写 slice 要求下层提供 flush，否则初始化返回 `ENOTSUP`；
   flush 成功后直接代理到物理设备。`disk_bridge.c` 再把 sector callback 转成 `disk_read/write(minor,byte_offset,buffer,byte_length)`；
   `disk_bridge_init` 先调用 `disk_capacity`、`disk_readonly`，拒绝查询错误、非512字节对齐和只读 minor。
   `whu_lwext4_volume_mount_disk` 将 bridge 存在 volume 内，使 ops/context 在 mount 生命周期内稳定。
   固定 Docker 内存盘专项验证相对 sector 到字节 offset/length 的转换、首尾和越界、只读/容量查询错误及 flush。
   start/end、slice 外访问、零 count、null buffer、越物理容量拒绝及 flush 代理。公共 `disk.h` 现有 API 不含 p3
   和 raw-write busy 租约；A 需补齐分区/忙碌策略并从挂载路径调用 `volume_mount_disk()`。接线后再验证 RV/LA guest p3
   首尾/跨扇区/只读/故障/重挂读回。host slice 证据不能替代 guest 证据。
5. 给 A 的设备需求写成具体参数：同一辅助盘 p1/p2 保持原 sector 起止不变；新增 p3 至少 128 MiB
   候选，但最终按 4MiB+2×8000KiB 数据、mkfs metadata、初始化程序及实际峰值重新核算；登记
   partition geometry、raw write 的忙碌占用规则、block device node/minor 和 QEMU 两架构设备挂载点。
   未收到这些接口时 host 后端仍可继续，guest block 项保持未完成。

### 7.6 B3：目录、元数据、append 和同步

1. 在 `namespace.c` 实现统一 `whu_lwext4_path_validate(volume,path)`，`fileops.open` 和所有接收路径的
   namespace 函数都先调用它。先拒绝空指针/空串、保留 orphan 名和不在 `mount_path` 分量之下的路径；再
   检查总长度小于 1024，按 `/` 分段拒绝 `..`，每段最多 254 字节，越长返回 `-ENAMETOOLONG`。固定
   上游 `ext4_path_check` 扫描 255 字节并需让结束符落在扫描范围内，所以 wrapper 必须挡住 255 字节
   组件，不能把它交给上游后将错误的 `ENOENT` 当成真实缺项。只对 open 的内部 orphan 路径保留
   `-ENOENT` 外部表现；其它 namespace 路径越界返回 `-EINVAL`。host image 用 254 字节名称创建、readdir
   原样读回、unlink，再断言 255 字节名称在进库前得到 `-ENAMETOOLONG`。
2. 当前 append 在 volume sleep lock 内刷新真实 EOF、设置 `fpos=EOF`、写入并恢复句柄位置，因此两个
   backend handle 不能选择同一 EOF；这会串行同一 volume 的所有 ext4 操作。后续若细化并发，先给
   object 增加可睡眠 inode lock，再让 append、truncate 和 inode I/O 使用它；fd/OFD 自身位置另由 A 保持。
3. `rename2` 已按 source/destination 直接目录项和类型实现 replace 与 `RENAME_NOREPLACE`。目录替换
   要求目标目录为空；目录不能移入自身后代；同 inode hardlink rename 返回成功。替换目标先进入隐藏
   orphan 路径以保留打开对象，再移动源项，最后一个目标句柄关闭时按目录项类型用 `ext4_fremove` 或
   `ext4_dir_rm` 回收。源项移动失败会尝试把目标旧名恢复；恢复失败时保存 restore path 供最后引用释放
   再试。host suite 验证正常文件/空目录替换、NO_REPLACE、未知 flags、非空目录拒绝、打开目标保活、
   源移动失败后恢复目标，以及补偿也失败时在最后目标引用释放后恢复目标名并清除 orphan。故障注入
   仅编入 host suite；lwext4 不提供此处可依赖的事务回滚保证。
4. readdir 的后端游标是目录对象引用加 lwext4 directory offset。每次只返回一个内核端 entry
   (`ino,type,name bytes,name length,next cookie`)；不生成 `linux_dirent64`。A 按 ABI 打包和拷贝，
   拷贝失败时公共 cursor 按其 syscall 契约决定回滚。
5. stat 后端返回 `ino,mode,size,blocks,nlink,uid,gid,atime,mtime,ctime` 及每字段有效位。上游没有
   值的字段标无效或采用已约定的保守值，不能填假链接数/时间。A 负责 user `stat/statx` 结构、字段
   mask 和 32/64 位对齐。
6. 当前 `sync_open(data_only)` 对 lwext4 cache 和设备执行 volume sync；lwext4 没有 data-only flush，
   因此 `fdatasync` 暂按完整 sync 执行。实现 inode lock 后，先让该对象写操作结束，再 flush 所需
   元数据/cache，最后执行设备 flush。write-through 模式不替代
   device flush。失败后保留脏块/错误可诊断，不清除 error 让下一次同步谎报成功。

### 7.7 B4：exec 与 mmap 对象语义

1. 已实现 `whu_lwext4_object_exec_pin(object)`：在 volume sleep lock 下检查 writable handle 和
   shared-writable mapping 均为零，增加对象引用与 `exec_refs`。写打开和 shared-writable mapping
   在 exec_refs>0 时返回 `-ETXTBSY`；对象以 `{generation,inode}` 匹配，因此 hardlink alias 共用拒绝状态。
   调用者先持有一个有效对象引用，再调用 pin；`exec_unpin` 同时减少 exec_refs 并释放 pin 引用。
2. 已实现 `whu_lwext4_mapping_pin(open,offset,length,shared_writable)`，验证映射权限后增加 object 引用，
   并在 object 中保存 `ext4_file` 页源副本。每个 object 最多记录 16 个不同区间，每个区间可有多个同参数
   引用；`mapping_unpin` 参数必须与 pin 相同。fd 关闭后，映射持有的 object 和页源仍有效；最后一个映射
   引用释放时清除页源并允许 orphan 回收。truncate 缩小时若新区间会切掉已记录范围，返回 `-EBUSY`；目前
   这个检查针对 private/shared mapping 一致执行。
3. `whu_lwext4_mapping_page_read(object,offset,kernel_page,page_size,&valid_bytes)` 要求范围被活动
   mapping pin 覆盖；从 object 保存的 `ext4_file` 副本读取文件数据，不要求 fd 仍打开，页尾超出 EOF 的部分清零，页起点大于等于 EOF
   返回 `-ENXIO` 供 A 按 VMA 合同生成 SIGBUS。PRIVATE 和 SHARED 均可读页；PRIVATE COW 由 A 处理，
   backend 不接收用户指针、不复制或修改用户页。
4. `whu_lwext4_mapping_page_writeback()` 只接受覆盖该页的 shared-writable mapping pin；它用 object
   保存的页源副本写回，只写文件 EOF 以内的字节，不因页尾零区扩展文件，也不改 OFD offset。A 在 dirty-page
   锁和页引用保护下提供内核 buffer；后端写回完成不等于持久化，只有后续 `fsync`/volume sync 的
   cache flush 和设备 flush 都成功才表示同步完成。host image 覆盖 PRIVATE 尾页清零、EOF 外返回、
   PRIVATE 写回拒绝，以及 SHARED 写回在 unlink/文件描述符 close 后仍可见；最后一个 mapping/open
   引用释放后 orphan 删除。
5. 当前接口提供文件页字节源和 SHARED 写回原语，不负责维护公共 page cache dirty bit、页锁、COW 页、
   SIGBUS 派发或 PTE。OOM、I/O 错误、权限变化或 VMA 建立失败时，A 回滚页表/VMA，backend 对称
   drop mapping ref；backend 不操作 PTE/TLB。多映射共享页的并发写回次序由公共 page-cache 层定义。
6. SHARED futex 的键由 `whu_lwext4_object_key()` 给出：`mount_generation` 每次成功挂载递增且不为 0，
   `inode` 是该代次内的 inode 号，再由 A 拼上字节偏移。等待期间必须持有对象引用（`object_get` 或已经
   持有的 open/exec/mapping 引用），不能保存 native inode 指针，也不能在卸载后继续使用旧键。
   同一代次里 inode 被释放并重新分配时，旧等待者若已 put，键可以合法指向新对象；所以 pin 必须覆盖整个等待。

### 7.8 B5：真实负载输入链

先从 RV 与 LA 官方盘只读读取原脚本及其文件目录项，保存盘 SHA、脚本 SHA、相对路径、程序大小，
再逐项找 cwd、shebang、临时绝对路径、复制/rename/symlink 和同步要求。2026-11-18 已核对
`images/oscomp-preliminary-riscv64.img`（SHA-256 `95973543db6b84a9a5e70f30da466ce292867aff5b689fb14c88dc9406e378b8`）与
`images/oscomp-preliminary-loongarch64.img`（SHA-256 `1aa79d03cf41e2a80ae4ed43771101c1e67ec8db41c3c20b77792fe6b1b85b50`）。两盘中的
`/musl/iozone_testcode.sh`（863 bytes）、`/musl/lmbench_testcode.sh`（1389 bytes）、
`/musl/unixbench_testcode.sh`（4689 bytes）逐文件 SHA 相同，依次为
`0ef595da41baaa5a7fd598f2210ebf70936802938ac1db6e933a2877245efa60`、
`4d499d05caf4b4ff865a8b1242c0cbf536a6f7963649c5f6333396291cd06708`、
`26447428518bad6952fec25a8d8e0bd72987b4eb2fb89f1ffdc449cbdab407c2`。原盘用 Docker `debugfs`
只读查看；没有复制、改写官方镜像或修改脚本。

进一步只读递归盘点发现，完整 `/musl` 有 3172 个普通文件，RV 文件字节合计 1,493,031,083，LA 为
1,608,894,131；主要占用来自与这三份脚本无关的 `/musl/ltp`，不能把整个目录复制进辅助盘。排除 LTP
后，RV 的 `/musl` 顶层运行文件与 `basic`、`lib` 等目录共 9,884 KiB，LA 共 11,156 KiB；这组保守 staging
集合包含三份原脚本和 suite 的相对程序/运行库，可放在可写 p3 的 `/musl`，不改变脚本 cwd 和相对名称。
UnixBench 原盘缺失的 `sort.src` 另加 8,546 bytes、有来源和 hash 的输入；`/tmp` 与 `/var/tmp` 仍由 A 映射
至同一可写 p3 的运行空间。官方根盘继续只读，staging 只读复制到 p3。递归目录、体积和缺失输入核对日志为
`logs/run/lwext4-b5-stage-20261118/inventory.log`，SHA-256=`86f495d5abb93853bdd18f38620b13238156ba575af1b90585fa1f72d7d97cfe`；原始官方镜像以只读方式挂入固定 Docker，递归提取只写到容器 `/tmp`。

按最大 UnixBench 文件及复制同时存在约 65,536,000 bytes（62.5 MiB），加上最大的完整非 LTP staging
集合 11,156 KiB、iozone 并行数据 4 MiB、lmbench 写入 1 MiB、`sort.src`、文件系统元数据和临时输出，B2
现在把 p3 需求固定为 128 MiB（262,144 sectors）。现有 p2 终点为 LBA 71,680，已按 1 MiB 对齐，因此
建议 p3 起始 LBA=71,680、sector 数=262,144、终点=333,824，辅助盘总计 333,824 sectors（163 MiB）；
MBR 类型建议 `0x83`。格式参数固定为 4096-byte block、256-byte inode，并使用 host image 已验收的 feature
allowlist：`FILETYPE|EXTENTS` 与 `SPARSE_SUPER|LARGE_FILE|EXTRA_ISIZE`，不启用 journal/xattr/index/64bit。
这给出了 B 的容量、边界和格式合同；p3 MBR 编码、minor 注册、raw-write busy 规则及 `mkaux.py` 更新仍属 A 的
公共实现职责。两架构独立 p3 ext4 镜像已生成并逐文件读回核对，但尚未并入辅助盘 MBR 或由 guest 挂载，不能记作 p3 集成验收通过。
生成命令为 `scripts/lwext4-stage-benchmarks.py --source-image <原始镜像> --sort-src logs/run/lwext4-b5-input-20261118/sort.src --output <新p3镜像>`；
命令在固定 Docker 镜像中运行，绝不覆盖 output 已存在的文件。RV/LA p3 镜像分别为
`logs/run/lwext4-b5-stage-20261118/images/riscv-p3.img`（SHA-256=`7a3dc53b2d1dd394ec8983b52a6a5ede3f83c361b86e8718a2075382231c4ae6`）和
`logs/run/lwext4-b5-stage-20261118/images/loongarch-p3.img`（SHA-256=`e0fa302e1ee5591fcec760f40f85d11084745b3d18a5a2e029502e2ff369fae8`）；各自旁边的 `.json` receipt 记录原盘 SHA、每个 staging 文件的 mode/长度/hash、sort.src 说明和生成镜像 hash。构建日志包含逐文件读回 SHA、superblock feature/几何核对和只读 `e2fsck -fn`，路径为
`logs/run/lwext4-b5-stage-20261118/stage-build-final.log`（SHA-256=`8f9b1c79546be696dc74048fdd4ad1e128a7c69574cdf7eb0f28c7e78714db6c`）；RV/LA receipt SHA-256 分别为
`016f8e9d557848dbf9173bf0468b0524b8f90b335fd657bfc4e15f8200425383` 与 `7cfb00d912d31db82af7ed95d409e005687819e93e1fadce2dbf8bb1c3b09169`。

| 原脚本 | 原样写入/执行链 | 对 B 与 A 的具体要求 |
| --- | --- | --- |
| iozone | cwd=`/musl`；`./busybox` 与 `./iozone` 相对执行。首项 `-a -r 1k -s 4m`；后七项各用 `-t 4`、`-s 1m`，访问模式分别 `0/1`、`0/2`、`0/3`、`0/5`、`6/7`、`9/10`、`11/12` | B 的容量基线至少包含首项4 MiB和并行项4×1 MiB；inode/file 生命周期和定位/向量 I/O完整。`-t 4` 是多进程，需 A 的进程共享同步；不能用四线程或少跑测试替代 |
| lmbench | cwd=`/musl`；`mkdir -p /var/tmp`、创建 `/var/tmp/lmbench`，`cp hello /tmp`；`lmdd ... of=/var/tmp/XXX move=1m fsync=1`，之后对该文件做 pagefault、512 KiB mmap/读带宽 | B 至少支持1 MiB写、sync、stat/open、文件映射和读；A 需把绝对路径 `/var/tmp`、`/tmp` 路由到可写区，并保留 `/musl` 可执行相对文件。脚本含96进程档，超过当前 `NPROC=64`，需单列资源门槛 |
| UnixBench | cwd=`/musl`；相对调用 `./busybox`、`./fstime`、`./multi.sh`、`./tst.sh`、`./looper` 与多种 benchmark ELF。文件档调用 `fstime -b 256/1024/4096 -m 500/2000/8000` 的写、读、复制 | `fstime` 明确把 `-m` 解释为 `max_blocks`；最大一份文件按 `4096×8000=32,768,000` bytes 预估，复制期间源/目标同时存在时至少约62.5 MiB，最终盘空间还要加上其他文件、并发临时文件、inode和ext4元数据。`multi.sh` 启动1/8/16个后台 `tst.sh`，各自读 `./sort.src` 并生成 `sort.$$`、`od.$$`、`grep.$$`、`wc.$$` 后删除。两架构原始 `/musl` 均无 `sort.src`；官方上游 `UnixBench/testdir/sort.src` 已定位并散列，临时副本可按该身份恢复，但须记录不能从原盘提取，也不能证明缺失原始打包文件与参考 blob 字节相同 |

当前辅助盘只有 native p1（LBA 2048、4000 sectors）和 FAT16 p2（LBA 6144、65536 sectors），总计71680 sectors（35 MiB），无 p3；现有 [mkaux.py](../../scripts/mkaux.py) 明确只生成这两个分区。现阶段 B 已核算空间下限、实现后端文件语义并定位 `sort.src` 官方套件来源，但不能在 p3/绝对路径路由未交付时宣称 B5 通过。待依赖满足，A 接可写运行目录和相对程序/绝对临时路径路由；B 在临时副本运行原脚本及原参数，并记录恢复输入来源、逐项原始输出、子进程状态、写后字节核对及盘 SHA。禁止改原 workload 参数；文件后端通过不能写成三套 benchmark 整体通过，进程共享/计时/信号缺口分别归因。

输入来源核查进一步确认：只读提取的原始 `multi.sh`（BYTE UNIX Benchmarks Release 3）逐次调用 `./tst.sh ./sort.src`；`tst.sh` 直接把该参数作为 stdin，生成排序/od/grep/wc 临时文件后删除，不含输入生成步骤。官方维护仓库 [kdlucas/byte-unixbench `UnixBench/testdir/sort.src`](https://github.com/kdlucas/byte-unixbench/blob/master/UnixBench/testdir/sort.src) 跟踪了这份 suite 输入；按其 UTF-8 文件字节保存到 `logs/run/lwext4-b5-input-20261118/sort.src` 后，长度为 8546 bytes，SHA-256 为 `1feb22f7597b95f7e37f41c36bfe0b713f68cd37666b3125df01e01a875cdf81`，Git blob SHA 为 `6a72fa84c746950dc2e55379286c035dbcdbb7af`。这定位了应随套件提供的文件及其准备责任，足以用有明示来源的副本恢复临时测试目录；由于两份原盘都缺文件，仍无法证明原打包输入与此版本逐字节相同。运行记录必须保留“恢复了已标识的官方 suite 输入”这一事实，不能伪称从原盘提取。

### 7.9 哪些代码由 A 实现，以及现在不能替 A 决定的事实

| A 负责的公共代码/接口 | B 需要交付的确定内容 | 为什么不能在 B 的私有后端内直接定案 |
| --- | --- | --- |
| `kernel/file.*`、`kernel/sysfile.c`、`kernel/linux_fs.c` | 上述 open/object/readAt/writeAt/truncate/metadata/sync 原型和错误映射；B 的 lookup 返回末级项类型，readlink 返回链接文本，path_validate 限制挂载根与组件长度 | 这些文件同时服务 native/FAT/只读 ext4；路由、OFD offset、flag 语义和 symlink 逐分量解析必须在统一 VFS 层决定。固定 lwext4 的 `ext4_fopen2` 不跟随 symlink，A 要用 lookup/readlink 解析并限制循环/越挂载根，再把最终普通文件路径交给 B open；B 不把路径文本当作已解析 |
| `kernel/linux_mount.*`、`kernel/defs.h`、`kernel/syscall.*` | volume mount/unmount 生命周期、设备名；`whu_lwext4_volume_busy()` 只读查询 open/live 引用 | mount flag、namespace 路径、用户 ABI 和卸载检查要引用公共 mount 表及 cwd/fd/exe/VMA 全部引用 |
| `kernel/disk.h`、`kernel/virtio_disk.c` | 现有 `disk_capacity/readonly/read/write/flush(minor,byte_offset,byte_length)` 已由 `disk_bridge.[ch]` 接入；A 仍需新增 p3 minor、解析/检查 p3 partition、raw-write busy lease，并从挂载路由调用 `volume_mount_disk()` | p3 是否保留及其 start/count 归 partition owner 决定；若 B 自己读取整盘或硬编码 p3，会覆盖 p1/p2 或绕过 busy 检查 |
| `kernel/Makefile`/根 `Makefile`、`scripts/mkaux.py` | 新目录、两架构对象依赖及私有 image/mkfs 参数 | 构建快照和 p1/p2 镜像生成是公共提交产物；只有 A 能保证所有 entrypoint 都纳入新文件且不更换官方盘身份 |
| `kernel/exec.c`、`kernel/linux_mmap.*`、VM/TLB 文件 | pin/unpin、deny-write、page source、shared writeback 和 truncate 查询接口 | exec replace、VMA/PTE 发布和失败回滚依赖整个公共生命周期；backend 不拥有页表，也不能判断映射是否已完全撤销 |
| 用户指针复制与 Linux stat/dirent ABI | kernel buffer、字段/entry、错误码及有效字段 | `copyin/copyout`、结构布局/对齐和返回值是 syscall ABI；后端收到用户地址会把错误处理和锁持有范围扩散到库内 |

这些是实现依赖而不是停工理由：没有公共接线时，B 继续完成 host image、对象单元语义和双架构后端目标编译；只有真实 guest sector slice 和 syscall consumer 结果等待对应 A 接口交付。

### 7.10 方案来源：F7LY 历史与 lwext4 本身分开看

| 来源 | 实际看到的内容 | 本计划采用/不采用的决定 |
| --- | --- | --- |
| F7LY `c0355859`（fs2 first）、`17881f52`（fs2 second） | 先导入 lwext4，再接入它自己的 VFS/file/inode 和 block adapter；第二片包含文件/目录对象操作代码 | 借鉴“库层、设备层、VFS 层分开验证”的顺序；不复制 C++ wrapper、EASTL 或目录结构，本项目固定上游 C commit 并自写 GNU11 adapter |
| F7LY `kernel/fs/vfs/vfs_ext4_blockdev_ext.cc` | 读取真实设备 capacity，使用 4096-byte physical block、8 个 512-byte sector/block 和 32 页 bounce buffer，block callback 完整转换后提交 | 学到容量要来自设备接口、分区边界要单独约束、DMA/bounce 容量要有上限。WHU 当前改用 512-byte physical callback，避免先引入多 sector 转换；未来改 4KiB 必须配首尾/unaligned 故障用例 |
| F7LY `vfs_ext4_ext.cc` 中的 `Ext4RecursiveFifoLock`/`extcachelock` | mount 锁处理递归和写者 ticket；bcache 有独立锁；这是其多线程 VFS 的专门实现 | 采纳同线程递归：`backend/recursive_lock.[ch]` 在非递归 base lock 上按 owner cookie 记 depth；host 用普通 pthread mutex 验证嵌套。A 接线时 cookie 用 `proc_task_cookie`，不改 `sleeplock.c`。暂不照搬 ticket/readers；第一版仍 volume 串行 |
| F7LY `c8657efc`/`edea12ba` 写回修复 | `vfs_sync_all()` 先 flush 所有打开文件对象的 visibility buffer，再 flush filesystem；shutdown 和 `sync/fsync/fdatasync` 走同步路径 | 采纳“上层 file buffer 与 ext4 bcache 是两层脏数据，必须按层刷”的诊断方法；WHU 仍要按自己的 file.c 判断是否有前置缓存，不能把 F7LY 层级直接假设为 WHU 实现 |
| F7LY `f1ee376f`“磁盘破坏”调试记录 | 调试时将 mount 改成 read-only、检查 superblock checksum 和块驱动传输；提交差异本身不能证明唯一根因 | 采纳在 disposable image 上逐层核查 superblock/sector/flush，并记录前后 hash；不把该提交解释为 WHU 已知 bug，也绝不拿源盘试写 |
| F7LY `tools/fs/f7ly_ext4_concurrency_test.c` 与 `scripts/run/ext4_concurrency_test.sh` | 4 workers × 16 次，每次 16 KiB 写、fsync、rename、read、unaligned pread、unlink；对临时副本运行 `e2fsck -fn`；配置 QEMU 8 vCPU/8 GiB | 将其拆成 WHU 自有、可读断言的并发测试场景；F7LY 的 PASS 日志只证明其自己的 image/kernel/日期，不计入本仓库验收 |
| 固定 lwext4 `58bcf89` 源码 | `ext4_fs_check_features` 忽略 `RECOVER/MMP`，未知 ro-compat 可能转成只读；writable init 标记 dirty；`ext4_fclose` 不持 inode 引用；truncate 不扩展；`ext4_fseek` 不 seek past EOF；cache 有 8 项并可被内部切换 write-back | 这些直接落实成 WHU admission reject-list、open-unlink 对象表、zero-fill truncate、ReadAt save/restore 和 cache→device flush 双阶段；每项有源码行/测试对应，不凭 API 名称假设语义 |
| 固定 lwext4 inode 时间字段与 API | on-disk inode 有 `atime_extra/mtime_extra/ctime_extra`，extra word 低 30 位保存纳秒、高 2 位保存秒 epoch；公开 `*_time_get/set` 只接受/返回 32-bit 秒，`ext4_raw_inode_fill` 给调用方的是 inode 副本，不是可安全修改并提交的引用 | 新增并审查 `ext4_times_set_full`：持 mount lock，通过 `ext4_trans_get_inode_ref` 获取 inode，在同一引用内写三组低秒/extra 字段并 dirty/put；要求 `extra_isize>=16`，输入秒不超过 `(1<<34)-1`、纳秒小于 1e9。它使用 lwext4 的 inode transaction 和缓存，但不提供 journal/power-loss 原子性；不直接写 raw inode 副本 |

2026-11-18 后续复核发现目录后代判断须按路径分量边界比较：`/whu/tree` 的目标 `/whu/treehouse`
是兄弟项，不是子树。实现已修正，并在 host 镜像专项同时覆盖兄弟前缀改名和 hardlink 两路径指向同 inode
时 rename 保留两个目录项及 nlink。之后 host 专项通过仅测试构建的 rename 故障注入，覆盖普通目标恢复和
延迟到最后对象引用释放时恢复目标。固定 Docker image 中 admission/slice/allocator 边界、host 镜像和双架构
独立编译均通过，证据分别保存于 `logs/run/lwext4-b3b4-20261118/followup-path-hardlink-20261118/` 与
`logs/run/lwext4-b3b4-20261118/followup-rename-faults-20261118/`；这些仍不代表 guest 或公共层验收。

统一 `whu_lwext4_path_validate` 后的复验增加 pinned lwext4 路径解析器边界：254 字节 basename 创建、readdir
读回和 unlink 成功，255 字节 basename 在进入 lwext4 前返回 `-ENAMETOOLONG`；内部 orphan open 仍为
`-ENOENT`。admission/slice/allocator、host 镜像与只读 `e2fsck -fn` 通过，RV/LA 后端独立编译通过。新日志和
收据位于 `logs/run/lwext4-b3b4-20261118/final-validation-20261118/`；此证据只覆盖后端和私有镜像。

2026-11-18 再复验了块写错误的保留缓冲路径。固定 Docker 镜像内 admission、512-byte adapter/slice、allocator、
private host image 与 `e2fsck -fn` 全部通过；host 故障用例验证首次错误可见、两次即时失败后由 sync 保留组并报告错误、
下一次完整同步恢复，以及保留组持续失败时新写被拒绝且 fatal latch 阻止 sync 报成功。它仍不证明 kernel link、
guest sector slice 或公共 syscall/VFS 行为。

同日完成 B1 的真实文件系统空间耗尽用例和时间/inode 边界后，再次用固定 Docker 镜像全量复验。host 私有镜像写满到后端报告
`-ENOSPC`，关闭并删除填充文件、同步，再写入并逐字节核对 4 MiB 文件；admission、adapter/slice、allocator、
host image、`e2fsck -fn` 与 RV/LA 独立编译均退出 0。时间解码检查覆盖 epoch 合成、纳秒和非法纳秒拒绝；
admission 拒绝小于 pinned inode 结构大小的 inode。最终私有镜像 initial/final SHA-256 为
`de56810677f04d3f343eecd998ff492d9ba90418b369e238f4c6b2a81c078d51` /
`78b88613be1ede214f0d7ccdd326526b79aaf613f8d69391ae9360b1beb216ca`；RV/LA receipt SHA-256 为
`5ac9419ae994a82f810b4c3f64870b39f09eca7bdddeae8cc25a7488c09ad53f` /
`d7dbde7723e78afb2d9ff48f0dcc5cd2e13945213830070fc6f81f40d346780f`。命令输出和 receipts 已保存到
`logs/run/lwext4-b3b4-20261118/final2-20261118/`。最初满盘观察到 `ext4_fwrite` 返回 EOK、wcnt 为零；
将该情形映射为 `-ENOSPC` 后，写满、释放、重新分配、重挂和只读 e2fsck 全部通过。

同日又把 `atime_extra`、`mtime_extra`、`ctime_extra` 写入私有 ext4 镜像，并在卸载后重新挂载，逐项核验
秒 epoch 与纳秒。首次运行发现测试夹具的 atime/mtime 十进制编码常量与预期纳秒不一致；按 ext4 的
`(epoch << 30) | nanoseconds` 重新计算后，三项持久化值均精确读回，`e2fsck -fn` 通过。修正后的完整复验中，
host 镜像、admission、512-byte adapter/slice、allocator，以及 RV/LA 各 21 个上游源文件和后端对象编译全部退出 0；
编译仍未链接产品内核。容器镜像缺少 `rg`，时间夹具诊断行改用 POSIX `grep -E`，没有增加宿主工具依赖。

随后补齐时间写入而非仅读回：`ext4_times_set_full()` 在 lwext4 mount lock 和 inode transaction 中一次写入
三组低秒/epoch/nanosecond 字段；wrapper 在取 inode 前拒绝非法纳秒和超过 ext4 34-bit 秒上限的输入。
固定 Docker host suite 已将秒值分别置于 epoch 1/2/3，纳秒设为 123456789/987654321/42，卸载重挂后精确读回；另核验 epoch 3 与最大合法纳秒可读回。
非法纳秒及超过 34-bit 秒上限都不改变原时间，`extra_isize=0` 返回 `-ENOTSUP` 且三组原时间不变，最后 `e2fsck -fn` 通过。
完整 admission/adapter/slice/allocator/host 和 RV/LA 独立编译日志在
`logs/run/lwext4-b3b4-20261118/time-set-full-boundary/full-validation.log`；架构 receipt SHA-256 分别为
`6c08afceff65843538650f3fb2076362a85f8ba720e15e7fa10c33e0d9819058` 与
`066cc18eb095a202acc5c0a46c819863843546f8d83726add21aa29109ea6c69`。追加明确 PASS 行的 host 验收日志在
`logs/run/lwext4-b3b4-20261118/time-set-final/host-validation.log`，SHA-256 为
`a9fe1d624bd44b2728245b46f39bda4d81ac02312e35da17287656af364db5a8`；该验证仍未覆盖产品内核接线、journal 或掉电原子性。

另外扩展 B0 准入测试，逐项确认 `DIR_INDEX`、`EXT_ATTR`、`GDT_CSUM`、`DIR_NLINK`、`HUGE_FILE`、`RECOVER` 和
`MMP` 各自在进入 writable mount 前被拒绝，且失败输出 block size 为零；已允许的 `FILETYPE|EXTENTS` 和
`SPARSE_SUPER|LARGE_FILE|EXTRA_ISIZE` 组合仍被接受。Docker 输出保存在
`logs/run/lwext4-b3b4-20261118/admission-profile/admission.log`，SHA-256 为
`c009700b2bdc7ea38dad0d438bebabd465c4d83887b5ff43ae9cdbe798e7ce4a`。这验证的是 helper 的策略边界，仍不等于 A 已把它接进产品挂载路径。

B2 设备适配复核增加“flush callback 必须存在”的初始化条件：block adapter 和 writable sector slice 对缺失 flush
返回 `ENOTSUP`，不能等到第一次 fsync 才发现设备不支持持久化确认。固定 Docker 镜像重跑 admission/adapter/slice/
allocator/host 私有镜像与 RV/LA 后端编译均通过，收据位于
`logs/run/lwext4-b3b4-20261118/flush-contract/`；RV/LA receipt SHA-256 为
`57e42027af47fd83402252977a3e742db5960c0d00956da8bf5961667544c031` 与
`89956465e0674475ba73c8ff20b11a6650ef0f460dda97b57378116c5c57ffc3`。这仍是独立回调合同，不证明公共设备驱动的 flush 语义。
专门打印缺失 flush 断言结果的 adapter 边界日志为
`logs/run/lwext4-b3b4-20261118/flush-contract/adapter-boundaries.log`，SHA-256 为
`5120b2cb61a83f891aea7c6f68534364d500c8c3846187b99cd9db66addd3845`。

检查当前 `kernel/disk.h` 后，确认公共设备层已经提供按 minor 查询 capacity/readonly、按 byte offset 执行 read/write、
以及设备 flush 的函数。本轮新增 `disk_bridge.[ch]` 和 `volume_mount_disk()`，B 不再要求 A 重复编写这些适配；
内存 stub 专项验证 sector 到 byte offset/length、容量边界、只读与错误传播。固定 Docker 中 admission/adapter/slice/
allocator 和 RV/LA backend 编译通过。加入 `DISK_SECTOR_SIZE == WHU_LWEXT4_SECTOR_SIZE` 编译期断言后再次验证，
最终收据位于 `logs/run/lwext4-b3b4-20261118/disk-bridge-static/`；RV/LA receipt SHA-256 为
`0a57db56af5ce70f2af5d83bfd23dfc373282a560a9bb7339334cfefd661c6b9` 与
`c13d610130f378b0ea3121f4098ef054e39ed400b0a1bef97f3bc2d63e708e9f`。
现有实现仍只暴露 whole disk、native p1、FAT p2，且分区解析固定两个主分区；因此真正的 p3/minor、
raw-write busy lease 与 mount syscall 路由仍需 A 完成，host bridge 测试不能替代 guest p3 读写。

随后将 host 私有镜像验收改为从 `whu_lwext4_volume_mount_disk(minor=7)` 进入，测试 stub 实现当前
`disk.h` 的容量、readonly、byte read/write 和 flush API；因此这条验收实际走过与内核一致的
`disk_bridge` 转换和 volume 持有关系，并覆盖卸载后重新 mount 的数据读回。固定 Docker 镜像中
`scripts/test-lwext4-host-image.sh` 通过，日志 `logs/run/lwext4-b3b4-20261118/minor-host-integration/host-validation.log`
SHA-256=`8773a570020f8aaf0909622b00ace79baef08bb965f20f3fd9f4323fe47d9c25`；随后含字节 API 边界断言的
`scripts/test-lwext4-admission.sh` 及 RV/LA 后端编译也通过，日志目录为
`logs/run/lwext4-b3b4-20261118/minor-bridge-final/`，RV receipt SHA-256=`4794d3c6ad1b9c4f891b45ccc28ce1c2237a2df2b629a04c6d21367c028a0116`，
LA receipt SHA-256=`b32a61bb92304181348bf32641855636eef054a631c9bcb2bf299da77eca40e6`。这些结果证明 B 侧适配的 host 端到端行为与两架构编译；
因为当前分区解析仍只有 p1/p2，它们不证明产品内核挂载或 RV/LA guest p3 行为。

代码复核补出卸载回收的一个可重试状态：文件系统已卸载但 `ext4_device_unregister()` 报错时，旧实现会把
卷留在 `UNREGISTER_FAILED`，但没有任何 API 可以释放注册项，永久占住单卷全局槽。现在 `volume_unmount()`
识别该状态并只重试注销；测试构建的一次性故障注入确认首次返回 `-EIO`、第二次卸载成功并清空卷状态。
同一入口也能回收 mount 失败后遗留的注册项。host 私有镜像脚本将该分支纳入卸载验收，仍不代表设备驱动
或产品挂载路径的故障行为。固定 Docker 镜像的 admission、host 私有镜像与只读 `e2fsck` 日志位于
`logs/run/lwext4-b3b4-20261118/unregister-retry/host-validation.log`，SHA-256=`1e609466433c2eada58f788a3565802545ba7586d26e2b86958ab80b64bf0a16`；
RV/LA 独立编译分别生成 21 个上游对象，receipt 为
`logs/run/lwext4-b3b4-20261118/unregister-retry/riscv/receipt.json`（SHA-256=`c3eab1d0c1e04d9a52ec3239702a3200d99539f64e449f883202fa1357961852`）和
`logs/run/lwext4-b3b4-20261118/unregister-retry/loongarch/receipt.json`（SHA-256=`a07568bac53a48af0ed4bf8151a70a6cc7902986f5e128f103a6d1b897614fdf`）。

随后将 `whu_lwext4_object_reap()` 中“释放一个对象后递归重扫对象表”改为循环；128 项表的最大回收批次
不再把批次数转成内核调用栈深度。host 用例先建立 128 个孤儿对象，再单次触发回收，确认对象计数回零且目录
不再含内部保留名；固定 Docker 验收日志 `logs/run/lwext4-b3b4-20261118/orphan-reap/host-validation.log`
SHA-256=`f09c5677008e340d44e80ed6b4888a0b25a408ab558b9945cc6e8f040f7b3a8a`。当前代码的 RV/LA receipts 分别为
`logs/run/lwext4-b3b4-20261118/orphan-reap/riscv/receipt.json`（SHA-256=`3072b9df89820d85a68c1a90cd9ef6a249da0f284eb24112aa983426728220ed`）和
`logs/run/lwext4-b3b4-20261118/orphan-reap/loongarch/receipt.json`（SHA-256=`4ac2d2e28aa873aca9982b8d46f0e477516c78cfbf3d112a54d3b47e4ae17ed5`）。

F7LY 的源文件和提交历史只用于解释“为什么安排这些代码步骤”。本目标的代码、镜像、hash、命令、输出和退出码必须来自 WHU 当前 worktree；任何 F7LY 测试记录不得填进本计划第 6 节的 WHU 结果栏。

### LTP 元数据 syscall 交接（2026-11-27）

B 的 LTP runner 已清理仅归属 LTP 的残留临时目录、支持 `LTP_CASE_FILTER`，并为 `/tmp` 挂载 p3 ext4。将 `/dev/shm` 软链接到 `/tmp` 的实验没有新增通过且不代表 tmpfs，已撤回。撤回后的双架构双 libc 定向复测中，`linkat02`/`fallocate02` 停在 `fchownat(54)`，`chmod01`/`chown05` 停在 `fchmodat(53)`，四组合均无新增 PASS。B 的 `whu_lwext4_chown()` 和 `whu_lwext4_chmod()` 已有 host-image 专项覆盖；A 需完成公共 syscall/VFS 接线后，B 再验证 guest 对 p3 的实际元数据读回和错误语义。证据见 [LTP 状态](../spec/official-test-status.md)。
