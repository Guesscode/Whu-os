# 原生辅助盘、FAT、可写ext4与挂载契约

阶段6F当前源码采用真实MBR辅助盘；运行证据与最终候选状态见
[阶段6计划](../plans/README.md)。本页替代“只能保留60/64”的旧资源现状，
不追改阶段3/5历史成绩。决策见[兼容性决策](../adr/0006-linux-compatibility.md)。

## 资源和设备身份

官方盘仍为无分区表的可信只读ext4。日常画像官方为x1、辅助为x0；提交画像官方x0、辅助x1。
设备角色到transport的映射由现有platform定义，不增加第三设备或修改官方盘。辅助角色在用户态
登记为逻辑vda，minor0整盘、1原生、2FAT、3可写ext4，major4；这不是Linux按物理枚举编号的承诺。
`/dev/vda*`为实际块inode，路径别名不会改变同一major/minor对应的容量与边界。

| 项目 | 构建选择 |
| --- | --- |
| 整辅助盘 | 512字节sector、MBR、333824 sectors，共163MiB |
| p1 | type0x7f、start2048、count4000；完整2000×1024字节原生v3 |
| p2 | type0x0e、start6144、count65536；32MiB FAT16 |
| p3 | type0x83、start71680、count262144；128MiB、4KiB block的受限ext4 |
| FAT参数 | sector512、cluster4 sectors、reserved1、root512 entries、2 FAT、hidden6144 |
| 确定性 | volume-id57485532、label WHU_FAT16、mkfs.fat --invariant |

`mkfs/mkfs.c`先排他生成NATIVE_FS_IMAGE，`scripts/mkaux.py`验证native header几何、用固定
Docker dosfstools生成p2、e2fsprogs生成p3，经只读fsck与准入检查后合成，并以同文件系统link排他原子发布FS_IMAGE。
旧镜像不转换、不覆盖。FS_KEY含源码、程序选择及formatter binary身份；run.conf同时记录两种
产物。QEMU和提交导出使用完整FS_IMAGE，raw native只作分区构建/独立校验输入。

`disk_partitions_init`在首次fsinit前的进程上下文验证MBR签名、三个primary类型、容量/重叠/
溢出及p1完整容量；共享唯一native transport/queue/IRQ，不重开根设备。原生buffer IO加p1
偏移，保留既有致命IO约定；新disk_read/write byte接口检查真实slice边界，返回准确错误，
跨sector写不承诺整体回滚。read-only策略来自transport。用户raw whole/native写因根已使用返回
EBUSY；FAT挂载验证/发布及active期间与raw写串行，不能通过旧raw fd改写在用FAT。
新p3还在块IO锁下claim/release租约，raw写本身复核租约，挂载前打开的fd同样不能改写活跃p3。
旧两分区盘可读，缺p3时其minor返回ENODEV；新构建不覆盖或转换旧盘。

## FAT16 与生命周期

`fat16.c/.h`支持受校验BPB、真实两FAT、8.3 ASCII casefold、文件/目录创建、遍历、读写、洞补零、
截断、删除、真实簇分配统计和同步错误。目录项保存DOS日期，提供可表示的UTC时间及有效位；
不伪造ctime。root目录使用其真实固定区，目录数据簇计入st_blocks。IO故障使后端停止继续使用，
不把部分数据计作整次成功。没有journal或断电一致性保证。

当前不支持LFN创建/删除、FAT rename/symlink、FAT mmap/exec；长名不截断成别名，未支持操作
明确返回错误。可读取盘上真实8.3 alias，遇关联LFN删除拒绝，防留下孤儿记录。不是任意vfat实现。

mount(40)接受实际FAT块slice、真实目录、type=vfat、flags0或MS_RDONLY；data非NULL等未支持
参数拒绝。目标可以来自只读lower，先验证其目录身份再逐层短事务建立native覆盖引用。
发布后所有Linux逐分量lookup路由到FAT，covered miss不回退原生或ext4。不同后端rename拒绝。

OFD持mount引用，dup/fork共享OFD；cwd另持引用，fork/exit/chdir转移。卸载在namespace和mount锁
下再次检查refs，打开文件/目录、cwd、进行中的lookup导致EBUSY；所有写同步完成，无后台dirty
cache，故障状态卸载失败保留route。成功撤销后恢复covered目录。
当前没有deleted-FAT-inode缓存，打开对象删除EBUSY；cwd以真实目录项身份检查，大小写别名
不能绕过busy。覆盖已有native fd/cwd的目录也EBUSY，这是现有路径缓存模型的明确限制。
Native ABI仍只操作原生inode文件系统，遇虚拟proc/FAT/可写ext4覆盖路径拒绝，不能写入隐藏covered目录。

`/proc/mounts`来自真实root/proc/FAT/可写ext4登记，空白/反斜杠按octal转义，不把musl/glibc伪造成独立mount。
statfs/fstatfs为LP64 120字节：root有限union报告真实upper native可写容量/bitmap/inode余量，
proc无持久block空间，FAT统计实际data cluster；不把官方ext4容量当可写容量。

## P4可写ext4初批公共合同

`ext4_rw.c`只消费固定B后端及其明确能力，来源、许可和格式准入沿用
[lwext4说明](../../kernel/lwext4/README.md)。本批产品构建校验上游清单，库运行时使用独立size_t
符号，避免与xv6的uint字符串函数混淆；分配仍限B的512KiB arena/128KiB单次。
mount只接真实p3和已存在的native目录、type=ext4、flags=0、data=NULL；
不接受任意盘、readonly/remount或未知特性。官方源盘保持只读，设备数量与角色不变。

普通文件提供内核缓冲定位读写、append、截断、sync和真实元数据；公共层逐页copyin/out，
短IO返回已完成前缀。O_WRONLY在公共层拒绝read；私有B handle保留刷新fsize所需的内部读取能力。
辅助盘 p3 的块驱动在 I/O 锁内将对齐的连续完整扇区合并为最长 4 KiB 的请求，
使用页对齐缓冲。首尾部分扇区沿用读改写，设备完成状态、分区边界、租约和 FLUSH 语义照常检查。
4 KiB ext4 卷在挂载标记完成设备 FLUSH 后启用有界写回。普通非追加写在卷锁内将数据及分配元数据
送入同一个块层窗口，最多保留 64 个 4 KiB 脏块。驱动按扇区标记更新，在空间压力、同步写
或显式同步时提交相邻脏扇区，每次最多 64 KiB。首 4 KiB 和受映射大小约束的写走同步路径。
持有块 I/O 锁时，p3 和整盘别名的读取均可看见窗口内最新扇区。部分提交失败后保留整个窗口，
供后续以同一数据重试。挂载时的设备 FLUSH 失败则使用同步路径。

普通缓冲写的介质错误可以在窗口排空或后续 `fsync` 时报告。文件 `fsync` 依次刷新 lwext4
缓存、排空扇区窗口并等待设备 FLUSH。卸载完成该同步后提交 clean superblock 和最终 FLUSH。
提交卸载状态失败时保留租约，卷进入卸载中状态。原挂载点上的操作返回 `EIO`，重复卸载先
重试适配器保留的写请求，再完成卸载并释放租约。无日志 p3 继续拒绝脏卷，断电原子性不在支持范围。

open-unlink沿用B对象引用，名字消失后旧fd仍有效，最后关闭才释放对象。
目录支持真实创建/遍历/改名，cwd和打开引用阻止卸载。P4初批未开放exec/mmap；IO-ENTRY已接exec pin与PRIVATE/真实EOF洞并完成规定回归，SHARED仍拒绝，见[映射合同](linux-memory-mapping.md)。
若底层写失败被库转换为零进度/ENOSPC，公共适配读取后端保留的写错误并返回EIO；
正数短写仍保留已完成前缀，未报告的设备错误由后续sync传播。最后close先摘fd，
即使释放过程报错也不恢复失效fd；重复close返回EBADF。

可写 ext4 支持创建、读取、删除和重命名软链接，最终链接可用 `AT_SYMLINK_NOFOLLOW` 查看真实元数据。
路径解析按链接所在目录解释相对目标，也允许绝对目标跨挂载。已有目录项上的创建返回 `EEXIST`，
删除或重命名操作链接自身。P4/libcbench不复制测试树；IO-ENTRY仅在snapshot中复制原iozone及必要原资源到独占p3，
保持原字节/cwd/argv，详见[iozone计划](../plans/iozone-public-integration.md)。未替换官方源盘程序。
递归挂载锁由sleeplock的task cookie和深度组成；namespace→mount→后端/块锁，
OFD位置锁包住完整用户IO。没有PT锁跨磁盘IO。卸载同步失败保留租约和失败路由，不能回退下层。
本节描述当前编码合同；guest专项、冷重启和完整平台的完成状态见P4计划及唯一测试表。

## 验证

官方mount/umount仍以盘内默认`/dev/vda2`、`vfat`、`./mnt`执行；lower中的basic/mnt存在，
单独启动首次mount也必须成功，不能依赖先运行openat后物化目录。官方脚本、设备数量/顺序和源盘
不改。验证原程序输出/退出与参考评分行序，不用umount程序最后exit0代替前置mount成功。

这两个用例的源设备不是官方评测盘：官方盘无分区表、文件系统是ext4，既没有`vda2`也不是
vfat，程序里的`mount(40)`由WHU的真实辅助盘FAT slice提供。官方盘本身仍以
只读ext4后端挂到根下，作用只是让`basic_run`能够exec盘内的`basic/mount`、`basic/umount`，
与用例内部的这次挂载是两件独立的事。

`scripts/xv6-mount-umount-test.sh <官方 ext4 镜像> [画像]`是这两项的专项入口。它按lower盘
`run-all.sh`的身份只取musl/glibc的`mount`、`umount`四行，默认在同一台单核客体、同一个
原生盘快照里按mount→umount→mount→umount顺序执行，因此第二次mount仍返回0也说明上一次
卸载没有留下挂载路由或引用；`MOUNT_ISOLATED=1`改为每例独立VM，只核对单例证据。判定面
包含原basic验证器与脚本复核：用例退出0，本项START/END区间内出现`mount return: 0`，mount
用例另需`mount successfully`与`umount return: 0`，umount用例另需`umount success.`与`return: 0`。它不要求挂载后
访问`./mnt`内的任何文件，因此这些评分行不能单独证明后端文件语义；WHU仍使用真实p2 FAT16，
不以模拟返回成功替代挂载。脚本先确认镜像内
`/<libc>/basic/mnt`目录与四行清单齐全，失败时把负返回值翻成排查方向（-38 syscall未接线、
-2缺节点或挂点、-19 type非vfat、-22设备参数不符、-16引用/路由未释放、-30只读设备、
-28无法建立覆盖目录），运行前后比对官方盘SHA-256并在不一致时失败。该脚本是单项回归，
不替代`docker-basic.sh`的完整32项，也不替代`linux_mounttest`对忙卸载、引用和FAT边界
的真实诊断。

`linux_mounttest`在独立诊断盘安装，覆盖块边界、RW/readdir/补零/append、fd/cwd/fork refs、
RO与重挂持久性、covered恢复、准确错误与FAT mmap拒绝；`linux_devtest`验证节点的实际语义。
用`SMOKE_TEST_PROGRAMS='linux_devtest linux_mounttest' scripts/boot/docker-smoke.sh ...`选择，
这些新增诊断不与原有writebig共享容量盘；默认所有既有回归仍保留。完整阶段证据另列在plan。

有限union仍保留下层stat的st_dev=2以避免与native inode编号碰撞，而mount表只登记统一root；
因此BusyBox无参df枚举root正常，显式`df /musl/busybox`等纯lower文件路径尚不能保证按st_dev
找到挂点。未伪造每libc挂载，也未在本轮扩展完整统一VFS inode身份。
