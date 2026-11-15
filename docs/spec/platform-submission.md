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
| `disk.img` | RV 35MiB MBR辅助盘：原生v3 p1含用户程序，真实FAT16 p2 | RV 第二块盘 x1 |
| `disk-la.img` | LA同布局辅助盘，含对应架构用户程序 | LA 第二块盘 x1 |

产物从 `build/submission/<profile>/` 导出；每次复制当前构建结果，不能靠旧同名文件。
源码无需 `.git` 或其他隐藏目录，不提交预编译二进制。`make build` 继续输出
`build/<profile>/` 的交互模式，进入 shell，保留已有开发测试入口。

LA 辅助盘名称按用户提供的平台示例使用 `disk-la.img`。重新提交时应在实际 QEMU
日志确认平台收集了第二块盘；不能只上传内核而遗漏构建生成的辅助盘。

## 磁盘和设备

提交模式：官方未分区 ext4 为 x0，自带原生盘为 x1。日常模式保持原生 x0、官方 x1。
通过编译期 `PLATFORM_SUBMISSION` 选择两个明确配置，不扫描猜测磁盘角色。
ext4仍只读；写入沿用原生upper，另提供受限真实FAT16 mount。辅助盘分区和逻辑设备身份见
[挂载契约](mount-resources.md)，不能把默认/dev/vda2当成字符串别名或虚构设备。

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

随后运行`basic-glibc`，再由`linux_suite musl/glibc`依次执行两份盘内原样BusyBox脚本；
本组cwd/PATH和真实ls/sleep链接安装由用户启动器负责，脚本自己打印busybox-libc组标记。
每组240秒watchdog，原shell退出码与自有false/追加/后台/回收专项分别输出。
随后由`linux_lua musl/glibc`运行原样Lua九项脚本及独立补充语义，每组180秒watchdog；
/bin/busybox普通链接由启动器按libc创建/核对/回收，原盘及脚本不改。
`exit=0` 仅是子进程退出码，本地还检查用例内容；不能当作
测试一定通过。非零退出继续下一项；basic每项约30秒超时后停止本轮，明确剩余项未运行。
当前没有进程组kill，任何组超时即终止本轮并关机，不在未知残余后代仍运行时继续测试。
已知 basic 的正常路径会等待自己的子进程；runner 没有为任意未知测试提供通用的
后代进程隔离机制，也不据此自动扩大到其他套件。

init 在 runner 结束后 `sync()` 并调用原生 poweroff：RV 使用 SBI SRST，LA 使用
QEMU GED；只允许 PID 1。basic、BusyBox、Lua之外的官方套件未在提交入口运行，
也不打印其成功标记。最终汇总为`contest: complete basic=64 busybox-groups=2 lua-groups=2 nonzero=0`。

### 提交模式的 syscall 诊断

`PLATFORM_SUBMISSION` 构建不打印未实现 Linux syscall 的通用诊断，避免动态装载器
调用在真实测例正文中插入额外行；交互构建仍保留该诊断。分派和错误语义不变：
未实现调用一律返回 `-38`（ENOSYS），不按测例名称、路径或 syscall 号码选择静默。
测例自身输出、runner 退出状态以及内核故障诊断保持原有路径。

提交验收还须检查 `execve` 的有序正文，而不能只依赖本地 basic 验证器搜索成功文本。
该检查对应已核对版本的官方断言，不表示执行了服务器完整评分流程或获得新平台分数。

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

本地 **60/64 不等于平台断言分数**。该次整合验收时，`execve` 正确执行后，内核的未实现
syscall 诊断插入其输出；官方 `basic/user/src/oscomp/execve_test.py` 要求正文前两行
精确匹配，因此旧平台日志该项仅得 1/3，而本地验证器按成功内容判为通过。
这次合并没有修改该诊断或官方评分适配，没有推送远端，也没有取得合并后的新平台分数。

## execve 输出适配验收（2026-11-14）

本节为上述整合后的独立续修，用户选定只处理诊断输出干扰。源码和本地验收均完成；
工作树 `/home/sevailen/whu-os-platform-submit`，分支 `fix/platform-submission`，
基点 `945cef824cc5a15f52846d2f192a3995bfa37b65` 加本轮未提交修改。
没有提交、合并或推送，尚无该修复的服务器评测结果。

### 行位置依据与修复

只读核对官方参考仓库 `pre-2025 / 8b58dd16d26d30f7c74d48d5832d870d3051b703`：
[test_runner.py](https://github.com/oscomp/testsuits-for-oskernel/blob/8b58dd16d26d30f7c74d48d5832d870d3051b703/basic/user/src/oscomp/test_runner.py)
在 START / END 之间收集非空行，保留其余空白及诊断；
[execve_test.py](https://github.com/oscomp/testsuits-for-oskernel/blob/8b58dd16d26d30f7c74d48d5832d870d3051b703/basic/user/src/oscomp/execve_test.py)
依次断言正文至少两行、第一行精确为 `  I am test_echo.`（两个前导空格）、
第二行为 `execve success.`。首个失败即停止，诊断插入会使其仅通过 1/3。

`kernel/syscall.c` 复用提交宏关闭通用 Linux 未实现调用诊断，错误返回不变。
`scripts/boot/submission.py` 独立检查上述输出顺序，失败进入提交摘要的 `errors`
并使运行器退出失败；原 `basic_validate.py` 语义判断及 60 项身份基线未更改。
`scripts/test-basic-validate.py` 增加四组回归，覆盖换行、空行、前导/尾随空白、
诊断插入、顺序和缺失边界，证明语义通过不能掩盖输出格式失败。

### 本轮实际验证

使用 `zhouzhouyi/os-contest:20260510`，实际 ID 为
`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`。
两版 QEMU 沿用前述已核对工具；官方源盘只读挂入容器，QEMU 使用 snapshot。

| 检查 | 配置与结果 |
| --- | --- |
| 提交端到端，QEMU 10.0.2 / 9.2.1 | 各自覆盖 RV / LA，单核、1 GiB；双架构源码构建、导出替换与重复构建、无输入串行运行和自动关机均通过 |
| basic 身份回归 | 两版 QEMU 的两架构均为 60/64，2 非零、2 验证失败；每架构原 60 项身份全部保留，两 libc 的 execve 行位置检查通过 |
| 原版官方评分器复算 | 容器内运行只读参考仓库的原 `test_runner.py`；旧 8 份 execve 日志均 1/3，新 8 份均 3/3；新提交检查也分别拒绝旧日志、接受新日志 |
| 交互模式 ABI | QEMU 10.0.2，RV 三核 / 128 MiB、LA 三核 / 256 MiB；两架构 `abi_test,linux_p0` 均通过，未知 syscall 诊断仍输出，探针检查 ENOSYS 返回 |
| 验证器 | Docker 隔离 venv 内 16/16，通过原有 12 组及新增 4 组 |
| 源码与磁盘 | 四轮运行各自 181 项源码散列与当前源码一致；两次提交运行的宿主/容器源盘前后散列一致，未改官方程序或镜像 |

挂载仍暂缓：两套 libc 的 mount / umount 前置挂载仍返回 `-38`，四项不计通过。
官方评分复算仅证明所引版本的 execve 三条断言，不代表平台总分或新 syscall 能力。
本轮没有重跑完整入口矩阵、独立启动 basic 或 BusyBox；没有将历史结果算作本轮测试。

实际执行入口（本机 Docker 可直接只读 bind 官方盘，无需历史容器卷设置）：

```sh
bash scripts/boot/docker-submission.sh /home/sevailen/whu-os/images/oscomp-preliminary-riscv64.img /home/sevailen/whu-os/images/oscomp-preliminary-loongarch64.img
SUBMISSION_QEMU_VOLUME=whu-qemu-9-2-1 QEMU_RISCV=/submission-qemu/bin/qemu-system-riscv64 QEMU_LOONGARCH=/submission-qemu/bin/qemu-system-loongarch64 \
  bash scripts/boot/docker-submission.sh /home/sevailen/whu-os/images/oscomp-preliminary-riscv64.img /home/sevailen/whu-os/images/oscomp-preliminary-loongarch64.img
bash scripts/boot/docker-smoke.sh riscv-qemu --commands abi_test,linux_p0
bash scripts/boot/docker-smoke.sh loongarch-qemu --commands abi_test,linux_p0
```

证据保存在本工作树，不纳入 Git：

```text
logs/run/submission-docker-8Ncn2hs6/       # QEMU 10.0.2
logs/run/submission-docker-enHHIocy/       # QEMU 9.2.1
logs/run/smoke-docker-riscv-qemu-cybXlBRY/
logs/run/smoke-docker-loongarch-qemu-SSJE3Ufg/
logs/run/execve-output-TwiVcpWB/           # commands.txt、validator.log、原版评分对比
```

各运行目录含 `source.sha256`、实际 QEMU 命令及输出；最后一处另含 `source-base.txt`、
实现/测试的 `source.patch`、`changed-source.sha256`、`source-check.json`、
`official-comparison.json` 与参考评分器散列，绑定本轮含未提交修改的实际源码和评分输入。

## 阶段6实现与验收

阶段6源码自动运行basic与完整BusyBox，当时未提交、合并或推送。先前章节的v2 raw盘、60项等
均为对应历史快照；当前aux是v3原生+FAT16 MBR盘，具体证据见
[阶段6](../plans/stage-6-basic-and-busybox.md)。最终同一冻结快照已通过QEMU9.2.1与10.0.2平台链：
两架构各64/64 basic、两组各55/55 BusyBox及补充语义、无输入关机和前后磁盘散列核对。
完整入口19/19，具体快照、命令和证据路径见阶段6第11节；上述历史章节不追改。

平台验证保留原execve精确前两行护栏；basic仍逐身份验证32×2，BusyBox按55×2发生次数
及补充语义检查。还全局检查每一个testcase/launcher专属token均落在唯一完整BusyBox片段，
片段外记录或重复不会被提取过滤。辅助盘独立校验MBR/p1容量与v3/FAT几何，导出hash必须
与本次FS_IMAGE一致。输入官方盘前后hash、离线隐藏文件过滤、重复make all一致性、
实际平台两设备及无输入关机均按既有脚本验收。

完整脚本wrapper不暴露每项原始exit，未捕获码仍null；false=1等来自明确的独立补充调用，
不能倒填原项。固定参考BusyBox scorer与盘清单不同，实际服务器scorer版本未知；
本地通过不等于官方满分或所有参赛条件完成。


## 阶段7的Lua接入

当前提交入口按套件顺序执行basic两组、BusyBox两组、Lua两组，保留原libc后缀和脚本输出。
Lua运行和补充检查契约见[负载文档](workload-probes.md#阶段7的完整lua链)。平台host为
每个testcase/linux-suite/linux-lua token检查唯一且类型/libc正确的所属body；全局核对六组
和所有contest边界顺序、精确汇总，额外前缀/畸形标记也不能被正则提取过滤。
原execve前两行护栏、BusyBox专用护栏和原22项host测试保持；现basic34、BusyBox26、Lua17
项host测试通过，证据`logs/run/stage7-platform-host-igsvchem/verification.final.json`。
两版QEMU最终实测与同源快照见[阶段7](../plans/stage-7-lua-and-libctest-discovery.md)，
最新结果统一见[状态表](official-test-status.md)。本地结果不代替服务器回执。


阶段7最终同一227输入冻结已通过QEMU9.2.1/10.0.2双架构平台：每架构basic64、BusyBox两组
各55条、Lua两组各9条及全部补充，原shell/launcher均0，无输入关机、源盘前后hash相同。
原Lua评分器重放八组各9/9/9；BusyBox参考八组仍54/54/55（缺原盘不存在的kill10），
execve各3/3、mount/umount各5/5。原始正文和评分器不改，服务器回执未录入。
最终索引`logs/run/stage7-final-acceptance-vtz0dy59/verification.json`，完整执行和参考计分分别记录。
