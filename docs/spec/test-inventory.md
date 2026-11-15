# 测试资源与执行清单

本文区分“磁盘中有什么”和“内核实际运行通过什么”。资源清单工具只读镜像，
不启动测例。服务器与本地测试集相同，当前各套件的最新通过情况统一维护在
[官方测试集最新状态表](official-test-status.md)；本页保留资源、来源及执行入口。
细节见[双架构验收](firmware-dual-entry-validation.md)和[basic兼容性](basic-compatibility.md)。

12 组官方测试的内容、原理、内核能力要求及开发优先级见
[官方测试要求分析](official-test-requirements.md)，其中包含 basic 32 项逐项说明。

## 清单工具

`scripts/inventory-image-cases.sh <镜像>` 使用 `debugfs` 只读提取 `/musl`、
`/glibc` 的 basic、LTP、libctest 和 BusyBox 候选，输出 libc、组别、序号与测例。
它不包含 lua、网络、lmbench、iozone、cyclictest 等全部组，不能作为总体覆盖率
分母。遇到 LTP 目录符号链接会拒绝继续，避免把不等价的枚举当成完整脚本行为。

`scripts/basic-image-inventory.sh <镜像>` 提取两套 basic 清单，检查 ELF 可读取、
记录 SHA-256 与解释器；需要 `debugfs`、`readelf`、`sha256sum`。它不执行程序，
也不验证解释器是否在盘内。

```sh
mkdir -p logs/run
./scripts/basic-image-inventory.sh images/oscomp-preliminary-riscv64.img \
  > logs/run/output_rv_basic_inventory.tsv
./scripts/inventory-image-cases.sh images/oscomp-preliminary-riscv64.img \
  > logs/run/output_rv_partial_inventory.tsv
```

## RISC-V 测试资源

- 工作镜像：`images/oscomp-preliminary-riscv64.img`。
- 已核验 SHA-256：
  `95973543db6b84a9a5e70f30da466ce292867aff5b689fb14c88dc9406e378b8`。
- `/musl`、`/glibc` 各含 32 项 basic；程序请求
  `/lib/ld-linux-riscv64-lp64d.so.1`。

## LoongArch 测试资源

项目沿用 `pre-2025` 测试源码和 `pre-20250615` 官方初赛磁盘：

- 源码：<https://github.com/oscomp/testsuits-for-oskernel/tree/pre-2025>，
  已核验提交 `8b58dd16d26d30f7c74d48d5832d870d3051b703`。
- 官方压缩包：
  <https://github.com/oscomp/testsuits-for-oskernel/releases/download/pre-20250615/sdcard-la.img.xz>。
- 工作副本：`images/oscomp-preliminary-loongarch64.img`。
- 基线副本：`images/bak/oscomp-preliminary-loongarch64.img`。
- 解压后大小：`4294967296` 字节（4 GiB）。

```text
sdcard-la.img.xz: 3cbeae1095d788cd8255e4929bcc6dace96dbe4999b6eaec003ae6fe2cdba42b
oscomp-preliminary-loongarch64.img: 1aa79d03cf41e2a80ae4ed43771101c1e67ec8db41c3c20b77792fe6b1b85b50
```

2026-11-08 的资源核验确认两份本地镜像散列一致，`e2fsck -fn` 通过；
`/musl`、`/glibc` 各有 12 个 `*_testcode.sh` 入口和 32 项 basic。抽查 ELF
为 LoongArch ELF64，解释器为 `/lib64/ld-linux-loongarch-lp64d.so.1`。
这些是资源完整性结果，不计入内核通过率。

只读核验命令：

```sh
sha256sum images/oscomp-preliminary-loongarch64.img \
  images/bak/oscomp-preliminary-loongarch64.img
e2fsck -fn images/oscomp-preliminary-loongarch64.img
./scripts/basic-image-inventory.sh images/oscomp-preliminary-loongarch64.img \
  > logs/run/output_la_basic_inventory.tsv
./scripts/inventory-image-cases.sh images/oscomp-preliminary-loongarch64.img \
  > logs/run/output_la_partial_inventory.tsv
```

需要 `e2fsprogs`、`binutils`，并让 `debugfs`、`e2fsck` 位于 `PATH`。
镜像被 Git 忽略，切换分支会保留本机文件，新克隆不会自带；缺失时应从官方 URL
下载并先后核对压缩包与解压镜像，不能覆盖已有磁盘或用其他年份镜像替代。

## 实际执行入口

```sh
# 双架构构建、入口、多核、ABI/ELF/FP、usertests、故障及性能
bash scripts/firmware-entry-test.sh

# 指定画像冒烟
bash scripts/boot/docker-smoke.sh riscv-qemu --cpus 4 --bootargs boot.selftest=services
bash scripts/boot/docker-smoke.sh loongarch-qemu --cpus 4 --bootargs boot.selftest=services

# 官方 basic 逐项运行
bash scripts/boot/docker-basic.sh riscv-qemu images/oscomp-preliminary-riscv64.img
bash scripts/boot/docker-basic.sh loongarch-qemu images/oscomp-preliminary-loongarch64.img

# 同一单核客体中连续运行 basic
bash scripts/boot/docker-basic.sh riscv-qemu images/oscomp-preliminary-riscv64.img --shared
bash scripts/boot/docker-basic.sh loongarch-qemu images/oscomp-preliminary-loongarch64.img --shared

# 小型真实 BusyBox 探针，结果不是完整套件通过率
bash scripts/boot/docker-workloads.sh riscv-qemu images/oscomp-preliminary-riscv64.img
bash scripts/boot/docker-workloads.sh loongarch-qemu images/oscomp-preliminary-loongarch64.img
```

官方源盘只读挂入Docker；QEMU按各运行器使用readonly或snapshot保护，并核对前后散列。
原生文件系统使用独立QEMU snapshot。各架构/libc当前通过数、未运行项及对应源码快照以
[最新状态表](official-test-status.md)为准；本页不再维护另一份当前成绩。
长名和VM专项使用`linux_names`、`linux_vm`，后者覆盖
共享页、生命周期、失败写入、容量与 OOM 回滚。BusyBox 探针结果见
[负载契约](workload-probes.md)，不与 basic 数量混算。
阶段 5 增加 `linux_sparse`（高地址 ELF、空洞、OOM/exec、AT_RANDOM 生命周期）和
`linux_protect`（真实权限故障、拆分、共享写回、fork/exec/exit）。这两项需显式通过
smoke 的 `--commands` 选择；完整入口另增加 RFC 8439 向量并将 FDT 夹具扩为 37 项。
`linux_protect io-fail` 仅适用于归档注入补丁的私有快照。迁移证据来自诊断日志的
实际 CPU / generation / 故障链，不只依据 CPU 数。

2026-11-15 的阶段 5 候选完整入口 19/19，但固定 QEMU 9.2.1/10.0.2 的 LA NX
故障投递仍阻塞完整页保护专项；辅助 QEMU 的通过成绩单列于
[阶段 5 计划](../plans/stage-5-elf-and-page-protection.md)。新增两个标准 ELF fixture
不携带 DWARF，保持原生盘 FSSIZE=2000 且容纳原 writebig；没有改官方盘或测试断言。
磁盘中存在程序、清单工具成功、QEMU 进入 shell 和测试退出 0 都是不同证据，
报告时必须分别表述。


阶段7新增独立Lua入口`bash scripts/boot/docker-lua.sh <profile> <官方盘>`，它使用专门清单
而非上述basic inventory扫描器。`linux_lua`及`linux_execerrtest`仅显式TEST_PROGRAMS选装，
提交盘自动装Lua；FSSIZE仍2000，选装诊断盘不运行writebig，默认盘继续覆盖原生写满盘回归。
exec探针使用`linux_execerrtest errno/script/oom`三模式，clock5由`linux_clocktest`补充；
完整入口、两版平台与最新各套件结果见[状态表](official-test-status.md)。

阶段8新增`bash scripts/boot/docker-libctest.sh <profile> <官方盘>`，默认仅原static/dynamic
五项候选，保留原序号、runner协议和共同阻塞后的not-run，不等于全套107/110。
`linux_timedwaittest`为显式选装的无libc专项，原`linux_sigwaittest`仍只覆盖133；两者与
官方原runner分别计证据，实际命令和判定见[负载契约](workload-probes.md#阶段8普通信号等待与原libctest小集合)。
后续A+B增加选装`linux_rlimittest`及`linux_libctest`；默认libctest运行器使用后者准备/tmp、
真实解释器链接及查库环境，`--baseline`保留原basic_prep命令/空env，不自动补/tmp。
两新程序均不进入默认/提交NAMES，不挤占默认writebig；新环境和原空盘结果分别保留。
随后获批最小278增加选装`linux_randomtest`；同样不进默认/提交清单。raw随机专项、
原static/dynamic小集合及完整basic/BusyBox/Lua分别计证据，不相加为“全套测试通过率”。
