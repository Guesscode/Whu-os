# 原生文件系统名称与目录项契约

状态：阶段 1 名称支持已验收；阶段 6D 元数据格式 v3 已接入，当前验收见阶段6计划。设计见 [ADR 0007](../adr/0007-native-long-filenames.md)，
范围及验收见[阶段计划](../plans/stage-1-long-filenames.md)。

## 格式与边界

| 项目 | 阶段1之前 | 当前（阶段6D） |
| --- | --- | --- |
| 文件系统 magic | `0x10203040` | `0x10203042`，拒绝 v1 / v2 旧布局 |
| 单个名称分量 | 最多 14 字节 | 最多 62 字节 |
| 磁盘目录项 | 2 字节 inode + 14 字节名称，共 16 字节 | 2 + 62，共 64 字节 |
| 每个 1024 字节块的目录项 | 64 | 16 |
| 路径缓冲区 | `MAXPATH=128` | 保持 128，包含末尾 NUL |
| 原生超长名称 | 截断，可能命中另一个文件 | 拒绝，原生 syscall 返回 `-1` |
| Linux 可写层超长分量 | 返回 `-ENAMETOOLONG` | 保留拒绝规则，边界提高到 62 |

名称按字节计数，不解析 Unicode 字符。恰好 62 字节的目录项没有末尾 NUL；`ls`
按固定长度复制后补 NUL，`getdents64` 按实际长度输出带 NUL、8 字节对齐的 Linux 记录。
只读 ext4 名称保持自己的格式；有限联合视图的可写路径仍受本表约束。

`mkfs` 与内核共用 [fs.h](../../kernel/fs.h)，所有目录遍历按 `sizeof(struct dirent)`
步进。[fs.c](../../kernel/fs.c) 在日志恢复和目录访问之前检查 magic。现有构建根据
头文件、工具和用户程序内容生成新的 `fs-<hash>.img`；旧文件不会原地转换。

## 阶段6D持久属性格式

目录项仍64字节；dinode从v2的64字节升级为128字节。mode/time_valid在8/10偏移，size在12，
atime/mtime/ctime秒在16/24/32、纳秒在40/44/48，13个block指针从52开始；布局由fs.h静态断言固定。
FSMAGIC_V1=0x10203040、V2=0x10203041在日志恢复前拒绝，禁止按v3解释或原地转换。
mkfs采用确定性的mode0777、有效Epoch0，不借用宿主mtime；运行创建按Linux mode/umask022，
写入/截断更新真实mtime/ctime，显式utimens持久更新，读取noatime。RTC缺失不伪造时间。

FSSIZE仍2000个1024字节块、inode数200，inode区增加13块。专项`linux_filetest`验证OFD、
向量I/O、并发管道/创建、持久属性和namespace；显式`--persist-prepare`/`--persist-check`
必须在同一私有可写副本上跨两次启动运行，不能用关闭后重开代替重启持久证据。
旧格式脚本现分别测试V1/V2，源盘前后散列不变。当前源码证据见
[阶段6](../plans/stage-6-basic-and-busybox.md)，以下阶段1表格为历史快照，不代表v3验收。

## 回归与验收状态

计划覆盖：

- `usertests dirnames` / `usertests -q`：原生边界、嵌套目录、同前缀不同名和超长拒绝。
- `linux_names`：`openat` 的 62 / 63 字节边界、dirfd、`AT_FDCWD`、绝对路径、
  错误 fd / 非目录 fd、`O_EXCL`、内容隔离以及 `getdents64` 完整名称。
- `scripts/test-mkfs-atomic.sh <mkfs>`：长名边界、失败清理、不覆盖和并发原子发布。
- `python scripts/boot/native-fs-test.py --profile <profile> --logs <日志目录>`：
  在 Docker 构建后运行，复制新盘并仅改 magic，确认内核在目录访问前拒绝；原盘散列不变。
- 双架构官方 basic 和基础回归。

2026-11-13 使用 `zhouzhouyi/os-contest:20260510`（镜像 ID 见总体计划），在阶段 1
独立暂存树快照中完成以下验证，不依赖后续 VM 功能：

| 测试 | RISC-V | LoongArch |
| --- | --- | --- |
| 官方 basic | 56/64，新增 musl/glibc openat | 56/64，新增 musl/glibc openat |
| 原通过身份 | 54/54 保留 | 54/54 保留 |
| 四核用户回归 | linux_names、abi_test、linux_static、linux_dyn、fp_test、usertests -q 通过 | 同左 |
| mkfs | 长名边界、不覆盖及并发原子发布通过 | 同左 |
| 旧 magic 隔离副本 | 预期 panic，源盘散列不变 | 同左 |

容器内先运行 `make -j4 build PROFILE=<profile>`，然后运行上述
`test-mkfs-atomic.sh` 和 `native-fs-test.py`；用户回归使用
`python scripts/boot/smoke.py --profile <profile> --cpus 4 --commands
linux_names,abi_test,linux_static,linux_dyn,fp_test,'usertests -q' --logs <目录>`。
basic 使用 `bash scripts/boot/docker-basic.sh <profile> <对应官方盘>`。

日志均归入当前 worktree 的 `logs/run/stage1/`：

- `basic-docker-riscv-qemu-zmFk5Mz6`、`basic-docker-loongarch-qemu-1aOHpEum`：
  逐项结果、原通过对照和官方盘测试前后散列。
- `native-format/`：两画像构建、mkfs、格式拒绝和四核 smoke 日志。

basic 仍有每架构 6 项非零退出及 2 项验证失败，属于尚未完成的映射和挂载。
完整入口矩阵在最终集成后执行；本阶段结果不能外推完整 Linux 文件系统支持。
