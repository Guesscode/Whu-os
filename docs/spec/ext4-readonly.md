# 初赛 ext4 只读接入契约

本文保留初始只读切片的资源与验证记录。当前双架构设备接入以
[固件契约](boot-firmware-contract.md)和[平台提交契约](platform-submission.md)为准：
日常模式官方盘为第二盘，提交模式为第一盘；软件只读不要求设备必须声明 RO feature。

## 已验证的镜像事实

本地输入为 `/home/beckham/Projects/Kernel_Competition/Whu-os/images/oscomp-preliminary-riscv64.img`，
直接是 ext4 文件系统而非分区表；实际接入仍须验证 superblock，不凭路径猜格式。
通过宿主机只读工具检查，当前镜像 block size 4096、inode size 256、group
描述符 64 字节；特性包含 `extent`、`64bit`、`flex_bg`、`dir_index`、
`filetype`、`metadata_csum` 和 `has_journal`，状态 clean。根目录包含
`musl`、`glibc`，例如 `/musl/date.lua` 为常规文件。

## 当前可用入口

```sh
XV6_EXT4_IMAGE=/home/beckham/Projects/Kernel_Competition/Whu-os/images/oscomp-preliminary-riscv64.img \
  ./scripts/xv6-baseline.sh
```

运行器将输入文件只读绑定到容器 `/oscomp/disk.img`，QEMU 把它以
`readonly=on` 连接到 `virtio-mmio-bus.1`；`bus.0` 仍为临时 xv6 盘。
不传 `XV6_EXT4_IMAGE` 时不附加第二盘。基线只验证 xv6 原生 `opentest`。
内核在首进程上下文从第二盘读取 superblock、根目录中的 `musl` 与 `glibc`，
并读取 `/musl/date.lua`。日志中的 `ext4-ro: geometry` 只验证几何；必须另外
检查目录和文件结果。

`kernel/ext4_ro.c` 的 superblock 几何解析器不依赖块驱动，接受只读回调和
设备容量；当前只接受 4 KiB、extent 及受支持 incompat 位，拒绝脏状态或
待 journal recovery。几何解析校验 superblock checksum，但不校验其他
元数据，不得将其成功当成完整挂载验证。宿主机测试使用 `O_RDONLY`：

```sh
mkdir -p logs/tmp
exe=$(mktemp "$PWD/logs/tmp/ext4-geometry.XXXXXX")
cc -std=c11 -Wall -Wextra -Werror -I. scripts/ext4-geometry-test.c kernel/ext4_ro.c -o "$exe"
"$exe" /home/beckham/Projects/Kernel_Competition/Whu-os/images/oscomp-preliminary-riscv64.img
```

## 当前块层边界

`virtio_ro` 是独立于原生盘和 `bread` 的第二设备后端，仅暴露内核只读字节
接口，检查容量和溢出，按 MMIO 1/2 或 PCI transport 协商实际支持的特性；
不提供写入口。采用单队列与休眠锁串行请求，关闭队列中断，在进程上下文
有界轮询并主动让出 CPU；检查完成序号、描述符 ID、状态和设备写入长度
（512 字节数据加 1 字节状态），错误或超时使设备下线并返回错误。调用失败时
接收缓冲区可能含部分数据，调用方必须丢弃。
当前超时依赖 QEMU virt 的 10 MHz timebase，尚未适配其他机器。

缺盘不影响 xv6；真实初赛盘、坏 superblock 和缺盘已进行启动单测。通过
`XV6_EXT4_IMAGE=<镜像路径> ./scripts/xv6-ro-fault-test.sh` 在容器临时副本
注入短完成、错误 ID 和错误状态，验证错误传播、设备下线和拒绝重试；故障
注入不能复用普通构建产物。仍需测试设备超时、并发读取和原生盘同时访问；
今后若使用中断方式，
须正确映射 PLIC IRQ，不能混淆设备号和 IRQ。

## 当前 ext4 边界

只读解析器不调用 xv6 的 `namei` 或 `bwrite`，按 superblock 几何处理 64 位
group 元数据和 extent 树。支持路径查找、目录枚举、普通文件读取、EOF，
空洞及未写 extent 按零读取；对 inline data、加密以及未知 ro-compat 特性
明确拒绝。目录项长度、对齐、inode、名字长度、extent 节点和磁盘块范围会
做部分校验。Linux 文件访问和 exec 已接入该读取器，但不是完整 VFS。尾随
斜杠和中间路径分量在读取器中要求目录；Linux 路径规范化尚有语义限制。
调用失败时输出可能包含已读取的前缀，调用者须检查返回码。

本镜像带 metadata checksum：superblock 和组描述符已校验，但 inode、目录
及 extent 元数据校验尚未完整实现。当前 exec 使用这些未完整校验的元数据，
**只适用于可信测试镜像，不适用于不可信或损坏镜像**；这尚未满足
`docs/spec/ext4-metadata-checksum.md` 所述的安全门禁。只读不等于可以忽略待恢复日志：遇到
需要 journal recovery 的镜像应拒绝，不进行重放。块缓存引用和锁不能跨
回调/错误路径泄漏。

## 后续验收

1. 显示第二块盘及容量，读 superblock，确认没有提交写请求；测试缺盘、
   块边界、I/O 错误及两个盘同时工作。
2. 已从内核查找根目录的 `musl`、`glibc` 并读取 `/musl/date.lua`，执行
   `XV6_EXT4_IMAGE=<镜像路径> ./scripts/xv6-ext4-file-test.sh` 与 `debugfs`
   逐字节比较并检查镜像哈希。宿主接口测试覆盖 EOF、目录和 extent 损坏及
   I/O 错误；仍需覆盖跨块文件、所有目录项及更多损坏元数据。
3. 运行 xv6 原生单测，不把它当作完整回归；记录日志和测试范围。
4. 前后对原始评测镜像校验哈希，确认完全不变；后续访问官方测试还需另行
   设计用户态路径与 Linux ABI，不能把这个切片当作官方测试通过。

## 阶段6D链接与路径补充

`ext4_ro_readlink`只读取最终link，不follow、不补NUL；支持无data-block的60字节以内
fast link和现有extent-backed长link，拒绝EA_INODE/inline/encrypted等未支持格式。
Linux公共逐分量walker负责相对/绝对target与40次follow限制，read-only reader保持明确错误。
缺少可选官方盘是namespace miss；transport曾存在后初始化/读取失败仍为EIO，不把下层故障
当成可创建同名上层的依据。现有trusted-image及未完整checksum边界不变。

阶段6为已实测的重复目录读取添加最多64页（256KiB）read-through LRU，唯一ro owner锁
串行访问，只有整页有效字节完全读取成功才发布；末尾短页遵守capacity，I/O失败清所有valid
并保持设备下线状态，ENOMEM回退未缓存读取。实际分配并保留的数据页可由cache_pages查询，
不把请求次数或命中当作文件访问语义。缓存只适用于本契约的永久只读源，不对可写镜像复用。
同源RV/musl单find对照及整体验收分别见阶段6计划，未据此承诺所有架构/负载加速。
