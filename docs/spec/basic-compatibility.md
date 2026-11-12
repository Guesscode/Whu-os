# 双架构 basic 测试兼容性（阶段结果）

当前 worktree：`/home/sevailen/whu-os-opensbi-dual-entry`。旧临时 worktree
及其日志已清除；本轮从恢复后的源码在 Docker 测试镜像中重新构建、执行。
最终统计、环境与日志以[双架构验收记录](firmware-dual-entry-validation.md)为准。

## 运行方式

推荐在测试镜像内部完成构建和执行，无需宿主交叉工具链或 QEMU：

```sh
bash scripts/boot/docker-basic.sh riscv-qemu /path/to/oscomp-preliminary-riscv64.img
bash scripts/boot/docker-basic.sh loongarch-qemu /path/to/oscomp-preliminary-loongarch64.img
bash scripts/boot/docker-smoke.sh loongarch-qemu --cpus 4 --bootargs boot.selftest=services
```

镜像默认 `zhouzhouyi/os-contest:20260510`，可通过 `F7LY_DEV_IMAGE` 指定。
WSL 可用 `DOCKER_BIN` 指向 Windows docker.exe。Docker 无法直接 bind
WSL 宿主路径时，同时指定已有测试盘来源容器与其内部目录，例如：

```sh
DOCKER_TEST_VOLUMES_FROM=image-source-container \
DOCKER_TEST_IMAGE_DIR=/evaluation/images \
bash scripts/boot/docker-basic.sh loongarch-qemu /path/to/oscomp-preliminary-loongarch64.img
```

这两个值必须对应实际已有的容器卷和目录。脚本以 `--volumes-from <容器>:ro`
共享该卷，按宿主镜像 basename 选盘；比较宿主和容器内文件的 SHA-256，
并检查测试前后哈希。官方盘只读打开，原生盘使用独立 QEMU 快照。

`scripts/basic-image-inventory.sh` 从只读镜像提取 run-all 清单；
`scripts/boot/basic.py` 为每项启动独立单核 QEMU，切换到测例目录后执行真实
ELF，记录子进程状态和完整串口输出。已知程序还必须满足具体输出校验，
错误、超时、无验证器或缺少证据都不计通过。uname 校验按架构选择。

Docker 官方盘包装要求完整 64 项、至少 54 项通过，且不能出现 timeout 或
exec-failed；筛选子集不代表完整覆盖率。具备本地工具链时可直接使用 basic.py
的 `--filter` 和 `--timeout`。旧 `scripts/basic-runner.py` 为兼容入口；
`basic-baseline.sh`、`basic-shared-runner.py` 的历史运行口径另行保留，不能
把单 VM 顺序运行与独立测例运行混为一组结果。

## 本轮重测状态（2026-11-10）

本轮 Docker 官方盘结果（LA 为 IRQ 修复后复测）：

| 画像 | musl | glibc | 合计 |
| --- | --- | --- | --- |
| RISC-V | 27/32 | 27/32 | 54/64 |
| LoongArch | 27/32 | 27/32 | 54/64 |

两套均有 8 项失败、2 项未验证。每套 libc 的失败为 mmap、mount、munmap、
openat；umount 即使退出 0，仍无可靠内容验证，不能计通过。

初轮之后的 LoongArch 压力测试暴露了 spurious IRQ 分类问题：ECODE=0
已经表示异步中断，设备却可能在进入 handler 后撤销 pending。现已改为用户/
内核 trap 使用单一 ESTAT 快照，允许 ECODE=0 的空 pending 安全返回；
同步异常则不能因同时存在 timer/IPI/外部 pending 而被设备分派吞掉。
services 自检覆盖这两个边界。修复后的 Docker 全套与 LA 12 核压力已通过，
LA 官方盘复测仍为 54/64；最终日志与哈希核对见
[验收记录](firmware-dual-entry-validation.md)。

## 历史基线

2026-10-30 的 RISC-V 独立单核基线为每套 27/32，合计 54/64（84.375%）。
单 VM 顺序运行每套 26/32，总计 52/64（81.25%）；pipe 输出交错未满足严格
校验，虽退出 0 仍不计通过。两套同名程序字节相同，分别运行不能证明不同
libc 实现都得到覆盖。

2026-11-09 的 OpenSBI 原型也曾记录 RISC-V 54/64，环境为宿主 QEMU
8.2.2/OpenSBI 1.3。此前临时 worktree 中的 `basic-opensbi-native-approved`
等日志已随清理消失；这些数值仅保留历史背景，不能替代本轮 Docker 证据。

## 实现与限制

- 两套入口共享公共 C 内核和 shell；syscall 汇编、ELF machine/解释器、标量
  FP 和 LA libc 的 statx 已适配。标准 Linux ELF 为 64 KiB 栈加 guard，原生
  xv6 栈大小不变。`statx` 复用真实文件元数据，不代表完整 Linux FS 语义。
- 官方盘根没有 ELF 请求的标准解释器路径；仅对官方 musl/glibc 路径中的
  程序，按架构精确映射到相应 glibc 目录的 loader，其余路径不做该映射。
- 只读 ext4 与可写 xv6 层为受限联合视图，尚无通用 copy-up、白化、符号
  链接、长可写文件名或完整 mount。原生可写层的修改不代表官方盘被写入。
- mmap 仅支持受限私有匿名映射；clone 只支持不共享地址空间且带 SIGCHLD
  的形式。未实现的 syscall 返回 ENOSYS，不能用假成功消除剩余差异。
- RV 频率来自 DTB，LA 来自 CPUCFG；墙钟分别使用 goldfish/LS7A RTC，
  不把所有平台写死为 10 MHz。QEMU 10.0.2 为本轮镜像内运行环境。
- ext4 metadata checksum 尚未完整验证，目前只使用可信测试镜像。
  `scripts/test-ext4-sparse.sh` 在临时副本上验证稀疏文件读取，不修改源镜像。
