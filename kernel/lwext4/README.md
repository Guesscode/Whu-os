# lwext4 独立源码与 B0 编译入口

状态：B0 独立后端、B1 private volume/fileops/namespace、B2 对象与块适配、B3 定位 I/O/namespace/元数据/同步、B4 对象 pin/页源/SHARED 写回原语与 `object_key` 已实现；
成功挂载时清理崩溃留下的 `.whu-orphan-*`。本地 B 后端还提供 `recursive_lock` 适配器和 `whu_lwext4_volume_busy()`。
P4公共层已在`kernel/ext4_rw.c`、Makefile和p3接线，并完成本批guest及平台回归，见
[挂载契约](../../docs/spec/mount-resources.md)与[P4 文件负载验收](../../docs/plans/iozone-public-integration.md)。
不能把下文历史host通过数当作新guest通过数，后端API不等于所有Linux对象语义均已开放。
后续安排见[A/B 验收计划](../../docs/plans/team-validation-roadmap.md)。

## 来源与本地修改范围

- 上游：<https://github.com/gkostka/lwext4>
- 固定提交：`58bcf89a121b72d4fb66334f1693d3b30e4cb9c5`。
- 导入 `src/`、`include/`、`LICENSE`、`README.md`，共52个文件，其中21个 C 文件；其余内容保留上游版本。
- 仅对 `include/ext4.h` 与 `src/ext4.c` 做可审查的 WHU 扩展：`ext4_times_set_full()` 以 inode 引用事务持久写入 ext4 epoch/nanosecond 字段；`ext4_raw_inode_fill_file()` 从现有打开句柄身份读取 raw inode，支持 open-unlink 后的 fstat 且不按可能已替换的路径重开。
- [upstream.json](upstream.json)记录每个文件 SHA-256、明确的本地修改原因和编译清单。
  不导入上游 Git 数据、工具链、测试盘、预编译产物或示例块设备。
- `src/ext4.c` 还确保长软链接目标写入失败时释放写回缓存层次，后端随后移除失败的目录项。
- 其他 WHU 声明头和编译配置在 `port/`，验证入口在
  [scripts/lwext4-build.py](../../scripts/lwext4-build.py)。

保留原文件的版权及许可全文。顶层 LICENSE 是 GPLv2 文本并说明逐文件许可优先；
`src/ext4_extent.c` 与 `src/ext4_xattr.c` 文件头明确为 GPLv2-or-later，其他文件保留各自声明，
不能把整个导入目录标成统一 BSD 许可。本文记录来源，不更改仓库其他代码的许可声明。

## 独立编译配置与运行合同

此配置用于暴露依赖和验证工具链。编译 journal/xattr/extents 不代表运行时开放这些功能。
目前只实现独立后端和 host 私有镜像路径，尚未链接产品内核，也未接真实 guest slice。
首批 superblock 准入策略及运行限制见 [RUNTIME-CONTRACT.md](RUNTIME-CONTRACT.md)；合同待 A 评审，
未实现的功能仍不可用。

| 项目 | 本片配置 / 结果 | 后续动作 |
| --- | --- | --- |
| 架构 | RV `rv64gc/lp64/medany`；LA `lp64s/mfpu=none/normal` | 产品接线仍须独立验收 |
| 编译 | GNU11、freestanding、无 libc 头/链接；GCC 自有 stdint/stddef/stdbool | 保留内核 ABI，不能换硬浮点 libc 头绕过问题 |
| 错误 / open flags | 正 lwext4 errno 显式转负 Linux errno；`fileops` 收 lwext4 `O_*` flags，验证 access mode | 公共层负责 Linux flags 转换与 ABI 参数验证 |
| 分配 | `backend/alloc.c` 提供 512 KiB arena、128 KiB 单次上限及 calloc/realloc/free；专项通过，尚未挂入内核 init | A 接线时调用 `whu_lwext4_allocator_init()`；单挂载约束见合同 |
| 日志 / 断言 | debug printf 关闭；断言保留且调用专用 noreturn 函数 | 提供真实失败处理，不使用空断言 |
| 缓存 | 库配置为8块；未接设备 | 测定内存上限与脏块、flush、错误传播 |
| journal / xattr / extents | 编译开启，运行时未接入 | 具体首批拒绝表和准入条件见 [RUNTIME-CONTRACT.md](RUNTIME-CONTRACT.md)；尚未实现 |
| 块回调 / 锁 | 512-byte sector adapter、slice、`disk_bridge`、`volume_mount_disk()` 已实现；`backend/recursive_lock.[ch]` 把非递归 base lock 包成同任务可重入；host 用普通 pthread mutex + 该适配器验证嵌套。内核 `sleeplock` 仍不可重入 | A 补 p3/raw-write busy；`acquiresleep`/`releasesleep` 经 `whu_lwext4_recursive_lock_*`，`owner_cookie=proc_task_cookie`，再交给 `volume_mount_disk()`；不要把 `acquiresleep` 原样传入 |
| 格式化 / MBR 源码 | 本片编译整个库以核对依赖，未注册运行入口 | 生产源码清单后续按真实消费者收敛，不替换公共盘解析 |

双架构合并可重定位对象的未解析符号相同：`ext4_user_malloc/calloc/free`、
`memcmp/memcpy/memmove/memset`、`qsort`、`strcmp/strcpy/strlen/strncmp/strncpy`、
`whu_lwext4_assert_fail`。编译脚本对该集合做严格检查，额外 libc 依赖会失败。
上游配置还映射 `ext4_user_realloc`，当前清单没有产生该外部引用；声明不代表已实现。
这些依赖都未用空实现满足；`ld -r` 仅消除库内部依赖，不是完整内核链接。

## 复现与本片证据

仅校验来源文件集合及 SHA（不需要 Docker）：

```sh
python3 scripts/lwext4-build.py
```

在固定镜像内，仓库为当前目录，输出指定一个尚不存在的目录：

```sh
python3 scripts/lwext4-build.py --arch riscv --output /tmp/lwext4-rv
python3 scripts/lwext4-build.py --arch loongarch --output /tmp/lwext4-la
```

不下载任何依赖；输出包含 build.log、undefined.txt、elf-header.txt、receipt.json、上游对象和
`backend-*.o` 后端对象。收据包含工具链版本、
精确编译命令、上游 commit、清单/配置/后端源码 SHA。后端对象仍未链接进内核。
最终产品接线须由公共整合方纳入构建、来源收据及所有快照入口；当前未改根 Makefile。

2026-11-17 上游导入片在 `zhouzhouyi/os-contest:20260510` 中实编译：
镜像 ID `sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`。
最终收据和输出见 `logs/run/lwext4-b0-20261117/final-riscv/` 与 `final-loongarch/`。
源码校验及其修改/缺失/额外文件拒绝检查另在临时副本验证；host/guest 文件读写均未运行。

2026-11-18 同一固定镜像中，`scripts/lwext4-build.py --arch riscv/loongarch`
各编译了 21 个上游源文件及 admission、allocator、blockdev、errno、volume 后端对象；两架构均退出 0，
未解析的上游运行时依赖集合保持不变。可复现的收据位于本机临时目录
`/tmp/lwext4-final-20261118/riscv/receipt.json` 与
`/tmp/lwext4-final-20261118/loongarch/receipt.json`；收据 SHA-256 分别为
`376b31b6fe39ccce38c8d180c90bf311d53630329895e6c5cc590565aadc6024` /
`dacbf32cfcefbb2400392b96960642b7257db51f1143aa279fd8169d76a5ea71`。此项只证明独立目标编译，不证明内核链接或运行。
limited writable admission helper、512-byte sector block adapter、有界分配器和 private-volume
生命周期及 fileops 已实现。namespace 提供 create-file/lookup、mkdir/rmdir/unlink/rename replacement/link/symlink/readlink、
稳定目录 open/read/close、readdir、stat/statfs/chmod/chown/set-times；`stat_path` 可读取文件和目录，`stat_open` 按打开 inode 身份读取 metadata（包括 unlink 后），用 inode 副本填真实
nlink 与 512-byte blocks，时间按 ext4 extra 字段读写 34-bit 秒和纳秒。时间写入使用上游目录中记录的本地扩展，要求 inode 预留 16 extra bytes；
超出 ext4 34-bit 秒或纳秒范围的输入在取得 inode 前拒绝。目录 handle 在目录 rename 后仍按原 inode 遍历；handle 存活时拒绝 rmdir。
对象表提供 open-unlink、exec pin/deny-write 和 mapping range 引用/截断范围检查。fileops 提供
mapping page read：验证 mapping pin、读 EOF 内数据并将最后一页尾部清零，EOF 外页起点返回 `-ENXIO`；
shared page writeback 验证 shared-writable pin 与可写 handle，只写回文件 EOF 内的字节且不改 OFD offset。
测试在映射引用持有时关闭用户句柄并 unlink，仍可读取 PRIVATE 页或写回 SHARED 页；最后引用释放后删除 orphan。
它们仍是独立 backend，
没有产品内核接线。最近固定 Docker 运行 `scripts/test-lwext4-admission.sh` 与
`scripts/test-lwext4-host-image.sh` 通过；host suite 覆盖 4 MiB 与两份 8000 KiB 文件、目录/链接/基础 rename、
stat/statfs 持久属性、不同 handle append EOF 串行、旧句柄大小刷新、洞零填充、open-unlink、readdir 隐藏
orphan、recoverable block-write failure/error report/sync retry、flush 失败后重试、busy unmount、exec pin/写拒绝、共享可写映射拒绝 exec、private 映射 pin 与
截断范围拒绝、目录改名后稳定 handle 继续遍历、打开目录拒绝 rmdir、卸载重挂载和 `e2fsck -fn`。
rename 专项还覆盖了“目标文件此前已有 open-unlink orphan 链接”时的替换成功和源改名失败恢复。
host suite 不证明 guest slice、Linux ABI、真实 exe/VMA 页源/写回，也不证明 symlink 路径 follow、
内核链接。私有镜像当前通过 `whu_lwext4_volume_mount_disk(minor=7)` 挂载，测试 stub 实现公开
`disk.h` byte API，因此真实执行了 minor 容量/只读查询、sector 到 byte offset 转换、设备读写和 flush；
卸载后再次走该入口 mount 并读回数据。卸载测试还注入一次设备注销失败，确认后端保留可重试状态，
第二次 `volume_unmount()` 成功释放注册项。对象表专项还同时建立128个孤儿对象并一次回收，验证回收循环
不会按对象数增加调用栈。仅测试构建的 rename fault hook 已覆盖目标回滚及延迟恢复；
hook 不进入后端架构目标。
满盘专项覆盖 lwext4 成功返回但零字节完成时转换为 `-ENOSPC`、unlink 后恢复 4 MiB 分配和内容核对。
短读专项核对：写 4 字节后从偏移 2 读取，返回 2 且不改动缓冲尾；读到 EOF 返回 0。
`whu_lwext4_object_key()` 返回 `{mount_generation,inode}`，host 核对 generation 与当前 volume 一致且不为 0，供 A 组成 SHARED futex 键。
挂载路径在 `volume_mount` 成功后调用 `whu_lwext4_orphan_recover()`：用上游 rename 留下隐藏文件与空目录后卸载再挂载，公开路径与 raw readdir 都看不到残留名。
固定 Docker 复验命令与收据：`logs/run/lwext4-b-finish-20261118/`；交接增量在
`logs/run/lwext4-b-handoff-20261119/`（含 recursive_lock / volume_busy），hashes 见同目录 `hashes.txt`。

**2026-11-26 当前工作区 host 镜像复核：** `scripts/test-lwext4-host-image.sh` 通过；覆盖 namespace、
metadata（含 chmod/chown/set-times）、I/O、对象生命周期、映射范围、同步/重挂载、递归挂载锁及时间戳边界，
最终 `e2fsck -fn` 检查通过。运行源码含未提交工作区改动，文件级 SHA-256 与原始输出保存在
`logs/run/lwext4-host-ltp-blocker-20261126/`。这只验证可写 ext4 后端，不覆盖 guest 根目录的公共 syscall；
本轮 LTP `chmod(...,0666)` 失败没有经过该后端。

后续同日复核增加了 Linux `chown` 的 `(uid_t)-1` / `(gid_t)-1` 保留语义：分别只更新 gid、只更新 uid、两个字段均保留，并恢复原属主供后续断言。专项在未修改、哈希校验通过的 vendored lwext4 上再次通过，源文件 hash 和输出见 `logs/run/lwext4-chown-sentinel-pinned-20261126/`。此修正只对实际路由到可写 lwext4 的路径生效。

2026-11-18 增加 `whu_lwext4_stat_open()`：它从仍打开的 `ext4_file` inode 读取 raw inode，不依赖原路径，
并在对象持有隐藏 orphan 链接时将其从对外 nlink 中扣除。host-image 专项已在 open-unlink 状态核对
原 inode、size=6、删除一个硬链接后 nlink=1、删除最后名字后 nlink=0；完整日志在 `logs/run/lwext4-stat-open-20261118/host/host-validation.log`
（SHA-256=`80059b21182e93c598244d642c84eb44f32340a46ff3ba8989846c6f4308f909`）。更新后 RV/LA 后端独立编译
收据分别在 `logs/run/lwext4-stat-open-20261118/riscv/receipt.json` 与
`logs/run/lwext4-stat-open-20261118/loongarch/receipt.json`，SHA-256 分别为
`46bc0b7bf678ef6d21c627cc87e1467b6f6d692f6f00f774c80a07a78e06403a` 与
`c43f94604a2dc473a9926c3f2493579e54d93e87063b2b3d5187d5d8212bf2c6`。该 API 仍未接入公共 fstat ABI。

同一 host-image 专项还校正了 B4 页源的生命周期：`whu_lwext4_mapping_pin(open, ...)` 在对象上保存
`ext4_file` 副本，页读取与 SHARED 写回改为接收映射持有的 object，因此用户 fd 完整关闭后仍可从稳定 inode
读取/写回；最后一次 `mapping_unpin` 清掉页源，释放 orphan。PRIVATE 和 SHARED 用例现在均在 close fd、unlink
路径之后访问页面。更新后的同一份日志 SHA-256=`80059b21182e93c598244d642c84eb44f32340a46ff3ba8989846c6f4308f909`。

B5 输入盘准备由 [lwext4-stage-benchmarks.py](../../scripts/lwext4-stage-benchmarks.py) 实现：它对官方盘只执行
`debugfs` 读取，排除占用约 1.4–1.5 GiB 的 `/musl/ltp`，保留目标三套脚本所需的其余 `/musl` 文件和 mode，
按 hash 恢复原盘缺少的官方 `sort.src`，然后生成 128 MiB、4096-byte block、256-byte inode 的 ext4 p3 镜像。
脚本核对 feature allowlist、p3 几何、所有 staged 文件从镜像读回后的长度/SHA，并运行 `e2fsck -fn`；输出带有
逐文件 `.json` receipt。RV 与 LA 的镜像位于 `logs/run/lwext4-b5-stage-20261118/images/`。它们尚未并入
辅助盘 MBR，也未由 guest 挂载；A 仍需接 p3 minor、busy lease 及 `/musl`、`/tmp`、`/var/tmp` 路由，之后才能运行
原脚本。

块故障专项复核发现并补偿了固定 lwext4 `ext4_bcache_free()` 即时写回分支忽略
`ext4_block_flush_buf()` 返回值的行为。sector adapter 在仍持有原写入 buffer 时重试同一区间一次，始终把
该失败记在 adapter；volume sync 会把可恢复的一次错误报告给调用者后再允许下一次 sync 成功。若重试也失败，
若即时重试也失败，适配器最多保留一个 4 KiB sector group，sync 再尝试一次；错误会向调用方报告一次，
后续完整 flush 可恢复成功。只有这个保留组仍不可写且新的写请求到来、适配器无法再保存第二组数据时，
才锁存 fatal 错误并保持到重新初始化。host suite 覆盖可恢复的写错误、两次立即失败后的 sync 恢复，以及
保留槽仍未恢复时拒绝新写并保持 fatal；镜像经 `e2fsck -fn` 检查。

2026-11-18 B1 fileops 复核收据见 `logs/run/lwext4-b1-20261118/`；它记录 private image 初始/最终
SHA-256、固定容器环境与检查输出。固定 image ID 为
`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`，容器可见 16 CPU/30 GiB RAM，
RISC-V 与 LoongArch GCC 均为 13.2.0。对应当前 fileops 源码的双架构 receipt 位于
`/tmp/lwext4-goal-rv-20261118/build6/receipt.json` 和
`/tmp/lwext4-goal-la-20261118/build6/receipt.json`（SHA-256 分别为
`5f60cb8abe918bb359bbcb886408b47d76de13424061002f13e74fe61d132c4e`、
`1f95e59eaaf97e8955d31ded8c7cee21d299a3d95a035b2b7cb618ed6d1eb36a`）；它们证明编译，不证明产品内核链接。
fileops 请求上限为 256 KiB；每文件结束位置上限为 volume 容量与 lwext4 32-bit block index 上限中的较小值。
ReadAt 在设置目标偏移前用临时 ext4 handle 刷新真实 fsize，避免上游 `fsize-fpos` 无符号下溢；append
在当前单 volume sleep lock 内串行，待 B2 共享 inode object lock 后再缩小锁范围。
本次私有镜像 initial/final SHA-256 为
`39762790340fe9c8965c9627dea239d18af1ad11f9aafab9d84a394605e6d1ba` /
`2174ad7ac5b0227acdd7cb66307d93a74d756c6cf95915fd598036abef575814`；完整测试输出和环境记录在
`logs/run/lwext4-b1-20261118/`。
`backend/object.c` 按 `{volume generation,inode}` 维护固定 128 槽共享对象表；host 测试覆盖 hardlink/rename
alias identity、重复 get/put、槽位耗尽返回 `-EMFILE` 和最后引用释放。

2026-11-18 最新复验在固定镜像 `zhouzhouyi/os-contest:20260510` 中执行 admission、block adapter/slice、
allocator、host image、只读 `e2fsck -fn` 和 RV/LA 独立编译，均退出 0。host suite 写满 160 MiB private
volume，观察 `WriteAt` 返回 `-ENOSPC`；删除填充文件后重分配并逐字节核对 4 MiB，再 sync。inode 准入边界、
ext4 时间 epoch/nanosecond 编解码边界也已覆盖。镜像 initial/final SHA-256 为
`de56810677f04d3f343eecd998ff492d9ba90418b369e238f4c6b2a81c078d51` /
`78b88613be1ede214f0d7ccdd326526b79aaf613f8d69391ae9360b1beb216ca`，e2fsck 五个检查阶段通过。RV/LA
最新 `receipt.json` SHA-256 为 `5ac9419ae994a82f810b4c3f64870b39f09eca7bdddeae8cc25a7488c09ad53f` /
`d7dbde7723e78afb2d9ff48f0dcc5cd2e13945213830070fc6f81f40d346780f`；完整输出在
`logs/run/lwext4-b3b4-20261118/final2-20261118/full-validation.log`，架构收据在同目录 `riscv/`、
`loongarch/`。
双架构仍只证明独立目标编译；内核锁 init、真实 slice/minor、symlink 路径语义与
exec loader/公共 VMA/page-cache 接线仍是明示缺口。

2026-11-18 rename replacement、目录 lookup 与 mapping page I/O 增量使用固定 Docker image 重新验证。host 私有镜像覆盖已打开目标文件被替换后
旧句柄仍读旧内容、新路径读到源文件内容、最后句柄关闭后 orphan 删除；覆盖空目录替换、旧目录句柄保持
旧 inode、`RENAME_NOREPLACE`、未知 flag 返回 `-EINVAL`、非空目标目录拒绝和替换目录最终回收。
host suite 结束后 `e2fsck -fn` 五个阶段通过。admission、512-byte block adapter+slice adapter、allocator 的边界用例均通过。
私有镜像 initial/final SHA-256：
`cdef1eddc029be63a02061b417bb91cfd290c2e7eca0b7a75ec200531bc006b9` /
`e5f0eca0a5529f07fcb3e27988363e91011dea4accb2fb337ffaa2410746aebe`。
host 与边界测试日志、双架构 build outputs 位于 `logs/run/lwext4-b3b4-20261118/`；Docker image ID 为
`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`。最终 RV/LA receipt SHA-256：
`cc1ba25747015246c71bc87fd4ef3d87ece389986bd8934cce9899c15a846fad` /
`bc04d0a0914ca71355708f790585e25e12cc1e9ecfcecd23e57943418da0ad6f`；编译证据不代表产品内核链接。
公共 VFS 的 symlink 逐分量解析、内核链接、真实 guest slice/minor、
公共 exec/VMA/page-cache 接线仍待实施或集成验收。B4 host 验证确认 EOF 页尾清零、EOF 外页返回
`-ENXIO`、PRIVATE 页写回拒绝、SHARED 页写回在 descriptor close 与 unlink 后仍可见，且 PRIVATE/SHARED
最后引用释放都会删除 orphan；该原语不管理公共 dirty bit、PTE/COW 或 SIGBUS 派发。

2026-11-18 完成 B3 时间写入精度：本地 lwext4 扩展 `ext4_times_set_full()` 在 mount lock 和 inode transaction
内更新 atime/mtime/ctime 的低秒及 extra word。Docker host 镜像将秒值写入 epoch 1/2/3、纳秒写入
123456789/987654321/42，卸载重挂后精确读回；epoch 3 下最大纳秒也精确读回；非法纳秒保持原 inode 时间；`extra_isize=0` 返回 `-ENOTSUP`
且不改三组时间；超过 34-bit 秒上限也返回 `-EINVAL` 且不改时间。admission、sector adapter/slice、allocator、host image、只读 `e2fsck -fn`、RV/LA 21 个源文件
及 backend 编译均通过。日志在 `logs/run/lwext4-b3b4-20261118/time-set-full-boundary/` 和
`logs/run/lwext4-b3b4-20261118/time-set-final/`。该扩展依赖 inode extra 区至少 16 字节，秒最大值为
`(1<<34)-1`；使用上游 inode transaction/cache，不提供 journal 或掉电原子性，也未链接产品内核。

同日补齐目录 `stat_path`：文件 open 返回 `ENOENT`/`EISDIR` 时用目录 handle读取 inode/size，nlink 和 blocks
来自 raw inode 副本，mode、uid/gid、时间通过 lwext4 path getters 读取。host assertion 对目录 inode、类型及
INO/SIZE/MODE/NLINK/BLOCKS 有效位逐项检查。

B2 slice adapter 还不是 guest slice：后端纯内存专项验证它能把相对 sector 限定到传入 slice，并映射至
物理盘起点/终点；只读设备在初始化时返回 `EROFS`。A 仍需把 `disk.h` 的 minor、设备容量、只读与 raw-write
互斥接口接到此 adapter，再运行两架构 guest p3 专项。

B5 原始输入盘只读审计已经完成：两架构盘分别 SHA-256 为
`95973543db6b84a9a5e70f30da466ce292867aff5b689fb14c88dc9406e378b8` 与
`1aa79d03cf41e2a80ae4ed43771101c1e67ec8db41c3c20b77792fe6b1b85b50`。三套官方脚本 RV/LA 内容相同，文件
身份与每条调用、容量推算记录在[实施计划 §7.8](https://github.com/sevailen/Whu-os/blob/5bd0604392247698a649c4f132ba6460e9f3b70d/docs/plans/filesystem-syscall-development.md#78-b5真实负载输入链)。
审计确认两个镜像中的 `/musl/sort.src` 均不存在。原始 BYTE Unix Benchmarks `multi.sh` 把
`./sort.src` 传给 `tst.sh`，后者只读该输入。该文件后来按官方 `kdlucas/byte-unixbench` 仓库的
Git blob `6a72fa84c746950dc2e55379286c035dbcdbb7af` 恢复进 staging 镜像，没有改官方盘。
p3 和公共路由仍未接入，三套官方负载仍未运行。

2026-11-18 follow-up 修正目录 rename 的路径分量边界判断：`/whu/tree` 可改名为兄弟项
`/whu/treehouse`，移入自身子树仍被拒绝。host image 检查覆盖该前缀场景和 hardlink 两路径指向同一 inode
时 rename 保留两个目录项及 link count。固定 Docker image 中 admission/slice/allocator 边界、host image
专项与 RV/LA 独立编译通过；`e2fsck -fn` 五阶段通过。日志和收据位于
`logs/run/lwext4-b3b4-20261118/followup-path-hardlink-20261118/`。receipt SHA-256：RV
`dfd6941c3fa16ecb497ece5b25cdd767bcc7c63721b858efe271a5bc8cc3486e`，LA
`cadced6fee56c7bedf027756b23e8f083d9397b69a218708d35ec1394725e538`。该结果只证明私有后端与私有镜像，
不代表 guest p3 或公共 VFS 已接线。

同日继续完成 rename 补偿故障用例。仅 host test 编译启用的注入点分别令源目录项改名失败，以及令源改名和
目标恢复都失败；第一种情形确认目标仍在原名，第二种确认最后一个旧目标句柄关闭时恢复目标名并清理
orphan。故障注入宏不参与 RV/LA 后端构建。固定 Docker image 中边界、host image、只读 `e2fsck -fn` 和
双架构编译均通过；完整日志和收据在
`logs/run/lwext4-b3b4-20261118/followup-rename-faults-20261118/`。receipt SHA-256：RV
`104b4a4fc7b18ddbf479213cd63077c9fd0842e2587c69456db137fc1c325199`，LA
`5c9554716f6648bf90973f8d76773fd34f00821eb96052c3d562262eb60c9a04`。

符号链接边界已按上游调用实际行为确认：`whu_lwext4_lookup` 能返回末级 symlink 类型，
`whu_lwext4_readlink` 能返回链接文本；固定 lwext4 的 `ext4_fopen2` 对 symlink 路径返回 `ENOENT`，不会替 WHU
做路径解析。因此跟随链接由公共 VFS 使用 lookup/readlink 逐分量完成，并负责限制循环和挂载根；B 后端只接收
解析后的最终文件路径。host 后端直接 `open(symlink_path)` 不属于已支持语义。

路径验证现在对所有 namespace 入口和文件 open 共用 `whu_lwext4_path_validate`：路径必须位于 mount root
分量内，拒绝越界 `..` 与内部 orphan 名，并在进入 lwext4 前拒绝超过 254 字节的单个组件。原因是固定上游
`ext4_path_check` 的 255 字节扫描还要容纳结束符；255 字节 basename 会被解析为查找失败。host image 检查
254 字节名称可创建、readdir 往返并删除，255 字节名称返回 `-ENAMETOOLONG`；内部 orphan open 仍返回
`-ENOENT`。

加入统一路径校验后的完整复验在固定 Docker image 中通过：admission/slice/allocator 边界、host 私有镜像、
只读 `e2fsck -fn` 五阶段及 RV/LA 各 21 个上游源文件和 backend 独立编译。复验日志与 build receipts 位于
`logs/run/lwext4-b3b4-20261118/final-validation-20261118/`。receipt SHA-256：RV
`56ca85ae0d58326d175bc840d34710aa2d4cff9f61107d24002fe77c859b5ffb`，LA
`fcae098767553d1a7c593bef45f5a2596bcda48ade9e61287c95cbd1b0c37f7c`。上游路径限制属于当前后端公开合同，
不宣称 ext4 的完整 255 字节名称支持。
