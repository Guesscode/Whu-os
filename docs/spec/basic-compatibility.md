# 双架构 basic 测试兼容性

本文记录官方初赛 basic 镜像在当前双架构内核上的逐项结果。完整环境与入口矩阵见
[双架构验收记录](firmware-dual-entry-validation.md)，镜像来源与只读核验见
[测试资源清单](test-inventory.md)。

## 运行方式

```sh
bash scripts/boot/docker-basic.sh riscv-qemu /path/to/oscomp-preliminary-riscv64.img
bash scripts/boot/docker-basic.sh loongarch-qemu /path/to/oscomp-preliminary-loongarch64.img
```

默认使用 `zhouzhouyi/os-contest:20260510`。WSL 可通过 `DOCKER_BIN` 指向
Docker Desktop 客户端；客户端不能 bind WSL 路径时，同时设置
`DOCKER_TEST_VOLUMES_FROM` 和 `DOCKER_TEST_IMAGE_DIR`，以只读方式共享已有
容器卷中的镜像。脚本比较宿主/容器及运行前后的 SHA-256。

`scripts/boot/basic.py` 为每项启动独立单核 QEMU，切换到测例目录后执行真实 ELF，
记录子进程状态和串口输出。已知程序还须满足输出验证；错误、超时、exec 失败或
缺少验证器均不计通过。`basic-compare.py` 按架构、libc 和测例身份核对已知通过项，
不能只比较总数。

## 当前结果

| 画像 | musl | glibc | 合计 |
| --- | --- | --- | --- |
| RISC-V | 27/32 | 27/32 | 54/64 |
| LoongArch | 27/32 | 27/32 | 54/64 |

两套均有 8 项非零退出、2 项未验证。每套 libc 的非零项是 mmap、mount、munmap、
openat；umount 虽退出 0，但没有可靠内容验证，因此仍不计通过。没有以假成功、
按测例名分支或降低断言消除这些差异。

日志根：

```text
logs/run/basic-docker-riscv-qemu-cbDQKcG4
logs/run/basic-docker-loongarch-qemu-0DDjB4jY
```

## 已实现的入口与 ABI

- 两套入口共享公共 C 内核、shell、可写 xv6 文件系统和受限只读 ext4。
- syscall 汇编、ELF machine/解释器、Linux 初始栈/auxv、标量 FP 和 LA libc
  statx 已按架构适配。Linux ELF 使用 64 KiB 栈加 guard；原生 xv6 栈不变。
- 官方盘根没有 ELF 请求的标准解释器路径。内核只对已知官方目录按架构精确映射
  loader，其他路径不套用该别名。
- `statx` 复用真实原生/ext4 元数据并检查 path/fd/flags/error，但不表示完整
  Linux 文件系统语义。

## 剩余限制

- 只读 ext4 与可写 xv6 层是受限联合视图，没有通用 copy-up、whiteout、完整符号
  链接、长可写文件名或 mount 语义。
- mmap 只支持受限私有匿名映射；clone 只接受不共享地址空间且带 SIGCHLD 的形式。
- 未支持 syscall 返回对应错误，不伪造成功。ext4 metadata checksum 尚未完整验证，
  当前只使用已核验的官方镜像。
- 54/64 只表示上述 basic 清单，不代表完整 Linux ABI、全部官方测例或实机支持。
