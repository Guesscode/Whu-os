# 当前挂载资源与支持边界

状态：2026-11-13 只读核验；用户已选择保持现有环境，挂载 syscall 尚未实现。

| 项目 | 已核实内容 |
| --- | --- |
| 两架构官方盘 | 大小各 4294967296 字节；无 MBR / GPT 分区表，整盘 ext4 |
| 头部证据 | 首 512 字节全零；MBR 签名 0000；GPT 签名空；偏移 1080 魔数 53ef |
| 官方制盘方式 | testsuits-for-oskernel 的 pre-2025 README 声明无分区，Makefile 对整盘执行 mkfs.ext4 |
| 盘内实际 ELF | 两架构、两套 libc 的 mount/umount 含 `/dev/vda2`、`vfat`、`./mnt` |
| 盘内运行脚本 | `/{musl,glibc}/basic/run-all.sh` 无参数运行 mount/umount |
| 挂点 | `/{musl,glibc}/basic/mnt` 存在；不代表目标设备存在 |
| QEMU 磁盘 | x0 可写 xv6 整盘，x1 只读官方 ext4 整盘；没有额外 FAT 盘 |
| 内核后端 | 原生文件系统和受限只读 ext4；没有 FAT、通用块设备节点与分区解析 |

官方盘的散列与来源见[测试资源清单](test-inventory.md)。挂载参数不是猜测自参考源码，
已核对盘内实际 ELF 和脚本；`/dev` 在两盘中不存在，且当前内核没有创建相关块设备命名。

代码映射：`scripts/boot/smoke.py` 的 `command()` 连接磁盘；
`kernel/virtio_disk.c` 使用索引 0，`kernel/virtio_ro.c` 使用索引 1；
RISC-V `kernel/platform/riscv/qemu/virtio.c` 当前仅接受两个设备索引。
`kernel/linux_fs.c` 直接打开只读 ext4 后端，没有通用挂载路由。

不能以“换一个类型字符串”或“返回 0”补齐上述缺口。新增测试资源时须保存实际分区
布局、格式、QEMU 参数和测试前后散列，并分别报告原官方环境与自有资源结果。

决策见[ADR 0010](../adr/0010-mount-resource-boundary.md)，后续步骤见
[阶段 3 计划](../plans/stage-3-mount-prerequisites.md)。
