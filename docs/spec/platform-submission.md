# GitLab 平台提交契约

关联：[修复计划](../plans/platform-submission.md)、[ADR 0013](../adr/0013-platform-submission.md)。
外部依据见[官方平台提交要求原文与来源核对](official-platform-submission-requirements.md)，
其中区分官方指南、平台截图补充和实际运行参数。
本次目标是让平台真正加载内核、运行已支持测试和收到结果；不等于完整 Linux 兼容。

## 构建与交付

平台在仓库根目录执行 `make all`，离线构建四个文件：

| 文件 | 内容 | 平台用途 |
| --- | --- | --- |
| `kernel-rv` | RISC-V ELF64，machine=243 | RV `-kernel` |
| `kernel-la` | LoongArch ELF64，machine=258 | LA `-kernel` |
| `disk.img` | RV 原生 xv6 文件系统，含对应 init、runner、基础用户程序 | RV 第二块盘 x1 |
| `disk-la.img` | LA 原生 xv6 文件系统，含对应架构用户程序 | LA 第二块盘 x1 |

产物从 `build/submission/<profile>/` 导出；每次复制当前构建结果，不能靠旧同名文件。
源码无需 `.git` 或其他隐藏目录，不提交预编译二进制。`make build` 继续输出
`build/<profile>/` 的交互模式，进入 shell，保留已有开发测试入口。

LA 辅助盘名称按用户提供的平台示例使用 `disk-la.img`。重新提交时应在实际 QEMU
日志确认平台收集了第二块盘；不能只上传内核而遗漏构建生成的辅助盘。

## 磁盘和设备

提交模式：官方未分区 ext4 为 x0，自带原生盘为 x1。日常模式保持原生 x0、官方 x1。
通过编译期 `PLATFORM_SUBMISSION` 选择两个明确配置，不扫描猜测磁盘角色。
ext4 仍只读；其测试中需要写入的文件沿用现有原生后端规则，未提供通用 mount。

平台官方盘没有 `readonly=on`；驱动的“只读访问”不要求设备本身设置 RO feature，
只提交 IN 请求。可写原生驱动仍拒绝只读设备。RV 同时接受 MMIO 1/2：平台默认
legacy 通过 PFN 和连续队列定位，日常 modern 继续使用独立 desc/avail/used 地址。
LA 仍通过 PCI capability 配置队列。

## 自动执行

提交 init 打开控制台，启动 `contest`。runner 按 `pre-20250615` 官方磁盘中
`/{musl,glibc}/basic/run-all.sh` 的顺序执行各 32 项。每项通过既有 `basic_prep`
切换工作目录，再执行磁盘里的真实 ELF；不生成测试成功内容。

组标记与对应 `basic_testcode.sh` 一致，例如：

```text
#### OS COMP TEST GROUP START basic-musl ####
Testing brk :
contest: start /musl/basic/brk
（真实测试程序输出）
contest: end /musl/basic/brk exit=0
...
#### OS COMP TEST GROUP END basic-musl ####
```

随后运行 `basic-glibc`。`exit=0` 仅是子进程退出码，本地还检查用例内容；不能当作
测试一定通过。非零退出继续下一项；每项约 30 秒超时后停止本轮，明确剩余项未运行。
当前没有进程组 kill，因此不在未知残余后代仍运行时继续其他测试。
已知 basic 的正常路径会等待自己的子进程；runner 没有为任意未知测试提供通用的
后代进程隔离机制，也不据此自动扩大到其他套件。

init 在 runner 结束后 `sync()` 并调用原生 poweroff：RV 使用 SBI SRST，LA 使用
QEMU GED；只允许 PID 1。不支持的其他官方套件未运行，也不打印其成功标记。

## Docker 复现

```sh
bash scripts/boot/docker-submission.sh \
  /path/to/oscomp-preliminary-riscv64.img \
  /path/to/oscomp-preliminary-loongarch64.img
```

WSL 可设置 `DOCKER_BIN` 指向 Docker Desktop 客户端。无法直接 bind WSL 路径时，
使用现有运行器相同的 `DOCKER_TEST_VOLUMES_FROM` 和 `DOCKER_TEST_IMAGE_DIR`。
可选 `SUBMISSION_QEMU_VOLUME` 挂到 `/submission-qemu`；通过 `QEMU_RISCV`、
`QEMU_LOONGARCH` 指定其中的二进制，用于核对平台 QEMU 9.2.1。

脚本执行源码私有快照、无隐藏目录的 `make all`、增量构建、ELF/导出散列检查，
以平台单核/1 GiB、磁盘顺序、网络/RTC/默认 VirtIO 参数启动，无 stdin 注入。
只增加 `-snapshot` 保护原盘；底层设备仍表现为可写，避免掩盖 RO feature 差异。
检查自动分组、64 项顺序/真实输出/退出状态、自然关机、既有通过项和前后镜像散列。

平台文档的 LA 示例把 PCI 设备指定到 MMIO bus，与实际评测日志矛盾；复现采用实际
日志里的 `virtio-blk-pci,drive=xN`，不添加该无效 bus 参数。

### QEMU 9.2.1 工具来源

现有 Docker 镜像内 QEMU 为 10.0.2；为验证用户提供的平台版本，在相同基础镜像的
独立工具容器内从 <https://download.qemu.org/qemu-9.2.1.tar.xz> 构建 9.2.1。
源包 SHA-256：`72874fe9c395ced0c7fd7c22c43744072697f7ee1926a72237bd81784b2faf62`。
仅工具构建容器安装 `ninja-build`、`libslirp-dev`，没有改动原测试镜像。

```sh
./configure --prefix=/qemu-9.2.1 \
  --target-list=riscv64-softmmu,loongarch64-softmmu \
  --disable-docs --disable-werror --disable-guest-agent \
  --disable-tools --disable-capstone --enable-slirp
make -j8
make install
```

安装目录位于持久 Docker 卷 `whu-qemu-9-2-1`。该卷只读挂入原测试镜像；已检查
两种二进制的动态库无缺失、固件可加载。复现环境变量为：

```sh
export SUBMISSION_QEMU_VOLUME=whu-qemu-9-2-1
export QEMU_RISCV=/submission-qemu/bin/qemu-system-riscv64
export QEMU_LOONGARCH=/submission-qemu/bin/qemu-system-loongarch64
```

卷内 `BUILD-RECORD.txt`、`build-logs/`、`binaries.sha256` 保存构建依据。
RV/LA 二进制散列分别为：

```text
21636c04ee2c84ffaaff2b3be8ce083e1f26bd2ee68e762202c1aa280dcc4e25
8942b2e0de8b16c533955d21e20bf5d65ba8910040937514f293a0f6a6c4901e
```

这验证给定 QEMU 版本和启动命令；平台完整 QEMU 构建参数与实际测试盘散列尚未提供，
不能声称工具二进制和测试内容与服务器逐字节一致。内核提交本身不依赖该工具卷。

## 平台修复独立验收（2026-11-14，合并前）

本节为 `7da9ccc` 的历史基线：基于主目录 `6861f0b` 修复，当时未合入
Linux 兼容性 worktree 的阶段 0—4。合并后的状态和新验收见下节。
被测源文件散列、实际 QEMU 命令、产物散列和输出分别保存在每轮日志中；
不以历史测试结果替代本次复现。

Docker 基础镜像 `zhouzhouyi/os-contest:20260510`，ID：
`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`。
两版本 RV 使用的默认 OpenSBI 均为 1.5.1。

| QEMU | 架构 | 提交配置 | basic 结果 | 流程结果 |
| --- | --- | --- | --- | --- |
| 9.2.1 | RISC-V | 单核、1 GiB、默认 legacy MMIO | 54/64；8 非零、2 未验证 | 自动启动、分组、串行执行、关机通过 |
| 9.2.1 | LoongArch | 单核、1 GiB、PCI | 54/64；8 非零、2 未验证 | 自动启动、分组、串行执行、关机通过 |
| 10.0.2 | RISC-V | 单核、1 GiB、默认 legacy MMIO | 54/64；8 非零、2 未验证 | 自动启动、分组、串行执行、关机通过 |
| 10.0.2 | LoongArch | 单核、1 GiB、PCI | 54/64；8 非零、2 未验证 | 自动启动、分组、串行执行、关机通过 |

两套 libc 各 27/32 通过。非零退出仍是 `mmap`、`mount`、`munmap`、`openat`；
`umount` 虽退出 0，但缺少可靠验证，仍不算通过。每个架构原来的 54 个通过项
均逐项保留，没有删项、更换测试盘或放宽断言。其他官方测试组未执行。

两轮均验证源码快照离线 `make all`、四个旧产物被正确替换、重复构建导出一致，
并核对容器与宿主的官方盘前后散列不变。日志：

```text
QEMU 9.2.1:  logs/run/submission-docker-ET7UpbPn/
QEMU 10.0.2: logs/run/submission-docker-bL24DQCm/
```

另执行 `bash scripts/firmware-entry-test.sh`，原交互模式完整入口回归 **18/18**：
双架构构建与二进制契约、25 个 FDT fixtures、RV 1/3/8 核 auto/SBI、LA 1/4/12 核、
ABI/ELF/FP、两架构 `usertests -q`、27 个故障/电源检查、性能采样均通过。
其中 `abi_test` 新增非 PID 1 调用 poweroff 必须失败的断言。

```text
logs/run/firmware-validation-Kr5lumKU/firmware-full-p4avyu58/
```

这里的 18/18 是入口回归分组数，不是官方全部套件通过率；54/64 是指定官方盘的
basic 语义验证结果，也不预告 GitLab 的实际分数。GitLab 需拉取包含修复的源码分支，
重新执行 `make all`，并在运行命令中包含生成的第二块辅助盘后再次评测。

## 兼容性阶段整合验收（2026-11-14）

整合来源为平台分支 `7da9ccc` 与兼容性分支 `0580677`，开发目录固定为
`/home/sevailen/whu-os-platform-submit`，实际分支 `fix/platform-submission`。
保留两侧提交历史；原兼容性 worktree、其未提交文档及日志均未删除或覆盖。
后续阶段与草案状态见[计划索引](../plans/README.md)。

合并同时保留独立 `SUBMISSION` 构建、自动 runner、PID 1 关机，以及长文件名、
VMA、文件 PRIVATE / SHARED 映射和 munmap。Makefile 同时收录提交运行器与
兼容性测试程序，并保留 Linux 测试 ELF 的专用构建规则。
原生文件名上限现为 62 字节，FS magic 为 `0x10203041`；两架构辅助盘均由源码
重新生成，不沿用原来的 v1 盘。

本轮仍使用上文同一 Docker 基础镜像 ID。所有构建、启动、校验器测试均在隔离
容器中执行；源码清单随各轮日志保存。测试过的源码散列与整合工作区核对一致。

| 本轮验证 | 配置与结果 |
| --- | --- |
| 平台无交互提交，QEMU 9.2.1 | 两架构各 1 核 / 1 GiB；各 60/64，2 非零、2 验证失败；60 项基线全部保留，自动运行 / 关机和镜像散列检查通过 |
| 平台无交互提交，QEMU 10.0.2 | 两架构各 1 核 / 1 GiB；各 60/64，2 非零、2 验证失败；60 项基线全部保留，自动运行 / 关机和镜像散列检查通过 |
| 完整入口矩阵，QEMU 10.0.2 | 18/18；包括 RV 1/3/8 核 auto/SBI、LA 1/4/12 核、非零主核覆盖、两架构 usertests、故障 / 电源及性能采样 |
| 两架构四核专项，QEMU 10.0.2 | services 启动；`linux_names`、`linux_vm`、`abi_test`、`linux_static`、`linux_dyn`、`fp_test` 各 6/6 |
| basic 输出验证器 | `scripts/test-basic-validate.py`，12/12 |
| mkfs 与旧格式拒绝 | mkfs 原子性通过；两架构新盘格式核验通过，私有副本改为 v1 后均按预期拒绝，源盘散列不变 |

完整入口矩阵不覆盖 `linux_names` / `linux_vm`，所以另外运行四核专项。
本轮没有重新运行独立启动的 `docker-basic.sh` 或 BusyBox 探针；提交模式覆盖
同一次启动中串行运行的全部 64 个 basic 程序，历史探针结果仍按原阶段记录。
性能采样仅作既有脚本回归，不据此宣称合并提升了运行速度。

可复现入口（官方盘只读；下面的卷设置对应本机现有 Docker Desktop 容器）：

```sh
export DOCKER_TEST_VOLUMES_FROM=suspicious_elion
export DOCKER_TEST_IMAGE_DIR=/workspaces/whu-os/images
SUBMISSION_QEMU_VOLUME=whu-qemu-9-2-1 \
QEMU_RISCV=/submission-qemu/bin/qemu-system-riscv64 \
QEMU_LOONGARCH=/submission-qemu/bin/qemu-system-loongarch64 \
bash scripts/boot/docker-submission.sh \
  /home/sevailen/whu-os/images/oscomp-preliminary-riscv64.img \
  /home/sevailen/whu-os/images/oscomp-preliminary-loongarch64.img
# 去掉三个 QEMU 版本环境变量，同一入口使用镜像内 10.0.2。
bash scripts/firmware-entry-test.sh
bash scripts/boot/docker-smoke.sh riscv-qemu --cpus 4 --bootargs boot.selftest=services \
  --commands linux_names,linux_vm,abi_test,linux_static,linux_dyn,fp_test
bash scripts/boot/docker-smoke.sh loongarch-qemu --cpus 4 --bootargs boot.selftest=services \
  --commands linux_names,linux_vm,abi_test,linux_static,linux_dyn,fp_test
```

本轮日志均在当前整合 worktree 内：

```text
logs/run/submission-docker-uqGbNt6Y/                     # 9.2.1
logs/run/submission-docker-HXAIY6Gg/                     # 10.0.2
logs/run/firmware-validation-4sbMg3l4/firmware-full-idrt6yyx/
logs/run/smoke-docker-riscv-qemu-3jAWb3as/
logs/run/smoke-docker-loongarch-qemu-jhC8aytE/
logs/run/merge-fs-validation-AYVP9kKd/                    # 含 run.sh 和 commands.txt
```

剩余四项是两套 libc 的 mount 非零退出、umount 因前置挂载失败而验证失败。
挂载仍按用户决定暂缓。阶段 4 是负载调查完成，阶段 5 草案继续保留为未实施。

本地 **60/64 不等于平台断言分数**。已知 `execve` 正确执行后，内核的未实现
syscall 诊断插入其输出；官方 `basic/user/src/oscomp/execve_test.py` 要求正文前两行
精确匹配，因此旧平台日志该项仅得 1/3，而本地验证器按成功内容判为通过。
这次合并没有修改该诊断或官方评分适配，没有推送远端，也没有取得合并后的新平台分数。
