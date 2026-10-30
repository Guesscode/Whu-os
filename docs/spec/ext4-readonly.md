# 初赛 ext4 只读接入契约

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
内核在首进程上下文从第二盘读取并解析 superblock；日志中的 `ext4-ro:
geometry` 只验证几何，**不能据此声称 ext4 目录或文件读取成功**。

`kernel/ext4_ro.c` 的 superblock 几何解析器不依赖块驱动，接受只读回调和
设备容量；当前只接受 4 KiB、extent 及受支持 incompat 位，拒绝脏状态或
待 journal recovery。它尚未验证 metadata checksum、其他元数据或文件内容，
不得将解析成功当成挂载成功。宿主机测试使用 `O_RDONLY`：

```sh
mkdir -p logs/tmp
exe=$(mktemp "$PWD/logs/tmp/ext4-geometry.XXXXXX")
cc -std=c11 -Wall -Wextra -Werror -I. scripts/ext4-geometry-test.c kernel/ext4_ro.c -o "$exe"
"$exe" /home/beckham/Projects/Kernel_Competition/Whu-os/images/oscomp-preliminary-riscv64.img
```

## 当前块层边界

`virtio_ro` 是独立于原生盘和 `bread` 的第二设备后端，仅暴露内核只读字节
接口，检查容量和溢出并通过 MMIO selector 协商 RO 及 VERSION_1 特性；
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

## 拟实现的 ext4 边界

只读解析器使用清晰的设备读取接口和固定大小缓冲区，不调用 xv6 的
`namei` 或 `bwrite`。以 ext4 superblock 的字节偏移、block size、inode
大小和 group descriptor size 为准；64 位 group 元数据和 extent 树均须
处理。支持根目录枚举、按路径查 inode、按文件偏移读取及 EOF；不支持的
格式和能力返回错误。目录项的长度、对齐、inode 和名字长度必须校验；
extent 节点、磁盘块范围、文件长度和算术溢出必须验证。

本镜像带 metadata checksum：实现前需确定校验策略并测试损坏元数据，不能
在未校验时宣称完整 ext4 校验支持。只读不等于可以忽略待恢复日志：遇到
需要 journal recovery 的镜像应拒绝，不进行重放。块缓存引用和锁不能跨
回调/错误路径泄漏。

## 后续验收

1. 显示第二块盘及容量，读 superblock，确认没有提交写请求；测试缺盘、
   块边界、I/O 错误及两个盘同时工作。
2. 从内核枚举根目录并读取 `/musl/date.lua`；与 `debugfs` 的字节结果比较，
   同时覆盖 `/glibc`、跨块文件、EOF、损坏元数据和未知特性。
3. 运行 xv6 原生单测，不把它当作完整回归；记录日志和测试范围。
4. 前后对原始评测镜像校验哈希，确认完全不变；后续访问官方测试还需另行
   设计用户态路径与 Linux ABI，不能把这个切片当作官方测试通过。
