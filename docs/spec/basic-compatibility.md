# 双架构 basic 测试兼容性

本文记录官方初赛 basic 镜像在当前双架构内核上的逐项结果。完整环境与入口矩阵见
[双架构验收记录](firmware-dual-entry-validation.md)，镜像来源与只读核验见
[测试资源清单](test-inventory.md)。

阶段6已将真实FAT16挂载、文件/进程语义接入，两架构各64/64、每libc32/32通过；
当前完整执行入口要求每个请求项都passed，原60项基线仍仅作历史身份回归。
历史最终候选、独立/同次启动和平台证据见[阶段6验收与交接](../plans/stage-6-basic-and-busybox.md)；
后续exec修改后的最新回归以[状态表](official-test-status.md)及[阶段7](../plans/stage-7-lua-and-libctest-discovery.md)为准。
这表示当前固定官方盘的basic通过，不代表完整Linux文件系统或全部官方套件。

2026-11-14 合并平台修复后的提交模式验收、源码快照及本地判定与官方评分的已知差异，
见[整合验收](platform-submission.md#兼容性阶段整合验收2026-11-14)。下文阶段日志为历史证据，
阶段 0—4 的原始日志保留在 `/home/sevailen/whu-os-linux-compat/logs/run/`。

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

可加 `--shared` 在同一个单核 QEMU 和同一原生磁盘快照中顺序运行全部测例：

```sh
bash scripts/boot/docker-basic.sh riscv-qemu /path/to/oscomp-preliminary-riscv64.img --shared
bash scripts/boot/docker-basic.sh loongarch-qemu /path/to/oscomp-preliminary-loongarch64.img --shared
```

运行器为每项切分串口输出、匹配真实子进程状态并等到 shell 返回；超时后停止发送
后续命令并将其标为 `not-run`，避免混用输出。任何请求项未passed均使执行入口返回非零，
旧基线保留60项不能掩盖mount/umount等新增验收失败。此模式检查状态残留，
不代表多核同时执行测试。Docker basic / smoke 均记录镜像 ID 和实际源码散列。

## 入口阶段已归档结果

| 画像 | musl | glibc | 合计 |
| --- | --- | --- | --- |
| RISC-V | 27/32 | 27/32 | 54/64 |
| LoongArch | 27/32 | 27/32 | 54/64 |

两套均有 8 项非零退出、2 项未验证。每套 libc 的非零项是 mmap、mount、munmap、
openat。旧 umount 日志的前置 mount 返回 -38，程序跳过卸载并退出 0；因此不能
据其退出码认为卸载已实现。旧记录中因缺少验证器归为未验证。没有以假成功、
按测例名分支或降低断言消除这些差异。

这些运行的日志已从移除的 merge-prep worktree 归档到主工作区
`logs/archive/merge-prep-20261113/logs/run/`，下面是其下的目录名：

```text
basic-docker-riscv-qemu-cbDQKcG4
basic-docker-loongarch-qemu-0DDjB4jY
```

## 结果判定

在原有退出码检查之外，`basic_validate.py` 对文件映射与挂载检查以下证据：

| 测例 | 必须出现的成功证据 |
| --- | --- |
| mmap | 预期文件长度和实际映射内容，不能只出现开始 / 结束标记 |
| munmap | 文件长度、解除映射返回 0 及成功分支 |
| mount | 挂载返回 0、成功分支，以及随后的卸载返回 0 |
| umount | 前置挂载返回 0、卸载成功分支与返回 0 |

这四类证据必须位于对应测例的 START / END 区间内，不借用后续程序的输出。
断言失败、异常、未实现的必要调用或负返回不能因其他成功文本而忽略。
验证器只证明这些程序实际检查到的范围；例如内容读取不等于验证了完整 MAP_SHARED
一致性，挂载返回成功也不等于验证了所有忙卸载及引用回收路径。

阶段 0 用新验证器回放上述旧日志，两架构均保留 54 个原通过身份；8 个非零退出
不变，2 个 umount 从 `unverified` 变为 `validation-failed`。这是判定规则补齐后的
历史日志回放，**不是新一轮 Docker 或 QEMU 运行**，更不是内核功能回退。
执行方式与回归记录见[阶段 0 计划](../plans/stage-0-validation.md)，决策见
[ADR 0006](../adr/0006-linux-compatibility-validation.md)。

## 已实现的入口与 ABI

- 两套入口共享公共 C 内核、shell、可写 xv6 文件系统和受限只读 ext4。
- syscall 汇编、ELF machine/解释器、Linux 初始栈/auxv、标量 FP 和 LA libc
  statx 已按架构适配。Linux ELF 使用 64 KiB 栈加 guard；原生 xv6 栈不变。
- 官方盘根没有 ELF 请求的标准解释器路径。内核只对已知官方目录按架构精确映射
  loader，其他路径不套用该别名。
- `statx` 复用真实原生/ext4 元数据并检查 path/fd/flags/error，但不表示完整
  Linux 文件系统语义。

## 阶段 1 增量

2026-11-13 的独立阶段 1 Docker 验收：两架构各 56/64，musl / glibc 的 `openat`
新增通过，原 54 个通过身份全部保留。原生名称分量上限为 62 字节，路径仍受
`MAXPATH=128` 限制；盘格式变更与验证见[名称契约](native-filenames.md)。
这一结果不包含阶段 2 的内存映射实现。

## 阶段 2B 增量

同日最终候选的 Docker basic：两架构各 **60/64**，musl / glibc 各 30/32。
原 56 项保留，文件 mmap / munmap 新增通过；结果、命令和源码标识见
[映射契约](linux-memory-mapping.md)。基线已晋升为两架构各 60 个通过身份。
剩余 mount 非零退出、umount 跳过卸载导致验证失败，各涉及两套 libc；按照用户
选择保持现有测试环境，资源缺口见[挂载说明](mount-resources.md)。

同一候选的 `--shared` 两架构也各 60/64，按晋升后的 60 项基线再比较均无回退。
日志分别为 `logs/run/final/basic-docker-riscv-qemu-ezCXvkJX` 和
`logs/run/final/basic-docker-loongarch-qemu-DZN0rNmC`。

## 剩余限制

- 只读 ext4 与可写 xv6 层是受限联合视图，没有通用 copy-up、whiteout、完整符号
  链接、Linux 完整名称长度或 mount 语义。
- mmap 支持受限私有匿名映射和原生普通文件 PRIVATE / SHARED；尚不支持 ext4
  文件映射、msync、完整 EOF / SIGBUS 或映射中截断。clone 只接受不共享地址空间
  且带 SIGCHLD 的形式。
- 未支持 syscall 返回对应错误，不伪造成功。ext4 metadata checksum 尚未完整验证，
  当前只使用已核验的官方镜像。
- 上述 basic 数量只表示对应版本与清单，不代表完整 Linux ABI、全部官方测例或实机支持。
