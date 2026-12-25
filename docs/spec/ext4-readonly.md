# 官方测试盘的 ext4 只读契约

实现为 `kernel/ext4_ro.c`、`ext4_read.c` 和 `virtio_ro.c`。Linux 文件访问、exec 和
ext4 PRIVATE及官方只读源的只读SHARED映射已消费该读取器；这不是完整VFS、可写ext4或不可信镜像执行门禁。
实际资源路径/来源/SHA 以[资源清单](test-inventory.md)为准，实测结果见[状态表](official-test-status.md)。

## 资源与特性

官方盘为无分区表的裸 ext4。已核验输入使用 4 KiB block、256 字节 inode、64 字节
group descriptor，包含 extent、64bit、flex_bg、dir_index、filetype、metadata_csum
和 has_journal，状态 clean；根目录有 musl/glibc。实际打开仍检查 superblock，
不能仅凭文件名推断格式或用另一个年份/架构的盘替代。

几何解析器接受只读回调和设备容量，检查长度、范围、块数与特性位；仅接收受支持的
4 KiB extent 格式，要求 metadata_csum、已知 checksum 算法和 clean 状态，拒绝未知
incompat、待 journal recovery 等不支持输入。只读访问不重放日志，也不写回官方盘。

## 块层与缓存

日常画像官方盘为 x1、自有辅助盘为 x0；提交画像官方盘为 x0、辅助盘为 x1。
设备角色由[平台契约](platform-submission.md)确定，不以固定物理编号推断 Linux 设备名。
RV 适配真实 MMIO version 1/2，LA 走 PCI transport；软件只读不要求设备宣告 RO feature。

`virtio_ro` 与原生盘队列分离，只提供有容量/溢出检查的只读字节接口。单个 sleeplock
串行请求，关闭该队列中断，在进程上下文先按真实 `clock_frequency()` 短轮询最多 1 ms，
之后主动 yield，单请求以 2 秒真实期限判定超时。短轮询减少 CPU 忙碌时等待一个调度时间片的机会。
检查完成序号、描述符 ID、设备状态及设备实际写入的长度。成功须报告请求的数据长度再加 1 字节状态。
如果完成项结构有效，设备返回的 IOERR 或 UNSUPP 只使当前读失败。驱动消费该完成项，
继续使用队列，缓存只发布完整读成功的块。完成项损坏，或到达 2 秒期限并复查仍未完成时，
驱动将设备下线并使缓存块失效。首次读错和任何导致下线的故障会记录扇区、请求长度、
队列索引、完成项、设备状态及耗时。调用失败时缓冲可能含前缀，调用者必须检查返回码。

只读缓存以 4 KiB 为一页，按块号分组，每组 8 路，组内按最近使用时间替换。设备初始化时从
8 组起，按 2 的幂扩大到最多 128 组。每次扩大要求受管理物理页数至少是新缓存页数的 128 倍。
因此小内存客体保留 64 页的容量，1 GiB 提交客体上限为 1024 页（4 MiB）。各数据页按需分配，
查找、填充、发布和失效仍由同一只读 owner 锁保护。[UnixBench 实测](official-test-status.md#unixbench-p3-wakeup)

缓存未命中时，
将 4 KiB 合为一次连续扇区读，经现有 DMA 缓冲页填充后再发布缓存。设备末页以真实剩余扇区为界，
缓存页分配失败时通过同一请求路径读取所需的单个扇区。
保留的数据页计入 Buffers，缓存只适用于固定、永久只读源，不承担可写 FAT 的一致性。
只读挂载不能阻止宿主其他进程修改底层文件；运行验收须保护原盘并核对前后散列。
未来允许设备更换时，卷、inode 和缓存必须绑定快照/设备代际，不能沿用旧校验结果。

## 文件、路径与生命周期

读取器按真实几何处理 group、inode、extent 树、目录项和磁盘范围，支持路径查找、
目录枚举、普通文件、EOF、稀疏/未写 extent 的零读取。拒绝不支持的 inline、加密、压缩等
格式；不通过截断或忽略未知结构生成成功对象。尾随斜杠与中间分量必须是目录。

`ext4_ro_readlink` 只读最终链接，不 follow、不补 NUL；支持无外部 xattr/data-block
解释歧义的 fast link 和现有 extent-backed 长链接。公共 namespace walker 负责
相对/绝对目标与最多 40 次 follow；FAT/proc/upper/lower 的路由不是读取器内部的 VFS。
缺少可选官方盘可作为 namespace miss；设备曾存在后发生初始化或读取失败仍为 EIO，
不能据此创建 upper 同名对象来掩盖下层故障。

exec 与文件映射必须持有真实文件身份并传播读取失败；映射不通过路径字符串重新打开文件，
不修改共享fd偏移，也不向官方盘写回。LM2-R增加NONE/R/RX的真实SHARED：
按固定卷、inode和页偏移共享帧，独立128页表持文件身份及映射页引用；写映射/升W仍拒绝。
该文件共享表计入Cached，与上节计入Buffers的磁盘块缓存分开，不能用块缓存替代真实PTE共享。
PRIVATE及只读SHARED的EOF、fork/exec、回滚和回收边界详见
[ELF](linux-dynamic-elf.md)与[映射](linux-memory-mapping.md)。

## 元数据校验的真实边界

当前 CRC32C 已验证 superblock 和所访问的完整 group descriptor，使用其真实 UUID、
group 编号、覆盖长度和校验字段规则。inode、目录块及外部 extent 节点的 checksum
仍未完整验证。结构/范围检查、文件内容与宿主相同或整盘散列匹配，都不等于完整元数据校验。
**当前 exec 仍消费这些未完整校验的元数据，只适用于可信测试镜像，不支持不可信或损坏镜像。**

后续扩大到不可信输入前，需要单独批准并完成以下门禁；本次文档归并未实现它：

1. 按真实 ext4 特性补齐 inode、目录块和外部 extent checksum，在消费结构前完成校验；
   明确支持或拒绝 metadata_csum_seed、inode/descriptor 大小及算法，不用普通 CRC32 替代 CRC32C。
2. 将校验状态绑定卷/对象/稳定设备，执行加载器只接收全部所需元数据校验成功的对象；
   缺失校验、校验失败、I/O、设备变化或未知格式均拒绝，不回退未校验执行。
   若普通枚举/读取另允许未校验数据，接口必须明确区分，不能包装成已验证执行对象。
3. 使用独立镜像副本做 superblock、group、inode、目录、外部 extent 和 checksum 字段
   单点损坏及截断、I/O/脏日志/缓存失效/并发验证，保留独立向量和正反例；源盘前后 SHA 不变。

checksum 用于发现损坏，不是数字签名、来源认证或文件内容的防篡改保证。
攻击者能同时修改元数据和校验值时，仍可制造一致文件系统。

## 验证入口

资源校验、当前 Docker/官方盘运行方式见[资源清单](test-inventory.md)。现有
`scripts/ext4-geometry-test.c`、`ext4-reader-test.c`、`ext4-sparse-test.c` 可检查解析与错误边界，
`scripts/xv6-ro-fault-test.sh` 在私有构建中注入短完成、错误 ID 和保留状态值。
QEMU `blkdebug` 可在指定扇区验证设备实际返回的 IOERR、后续读与重新读取失败块。
每次实际命令、源/工具/盘散列和结果须独立记录。
