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

以下命令是可用入口，不是已通过声明。每次先核对脚本参数、源码快照、镜像 ID、
实际 QEMU/CPU/RAM、官方盘 SHA 与私有日志/可写盘隔离。

```sh
# 双架构入口、多核、ABI/ELF/FP、原生压力、故障与既有性能回归
bash scripts/firmware-entry-test.sh

# 指定画像冒烟；linux_sparse/linux_protect 等由 --commands 显式选择
bash scripts/boot/docker-smoke.sh riscv-qemu --cpus 4 --bootargs boot.selftest=services
bash scripts/boot/docker-smoke.sh loongarch-qemu --cpus 4 --bootargs boot.selftest=services

# 官方 basic；追加 --shared 可检查同一单核客体中的连续执行
bash scripts/boot/docker-basic.sh riscv-qemu images/oscomp-preliminary-riscv64.img
bash scripts/boot/docker-basic.sh loongarch-qemu images/oscomp-preliminary-loongarch64.img

# basic 的 mount/umount 四例专项；只看评分面证据，不要求挂载后访问挂点内文件
bash scripts/xv6-mount-umount-test.sh images/oscomp-preliminary-riscv64.img

# 原 BusyBox/Lua 脚本；另一架构使用对应 profile 和官方盘
bash scripts/boot/docker-busybox.sh riscv-qemu images/oscomp-preliminary-riscv64.img
bash scripts/boot/docker-lua.sh riscv-qemu images/oscomp-preliminary-riscv64.img

# 完整原 libctest：static107 + dynamic110，保留每项原 5 秒限制
bash scripts/boot/docker-libctest.sh riscv-qemu images/oscomp-preliminary-riscv64.img --full
bash scripts/boot/docker-libctest.sh loongarch-qemu images/oscomp-preliminary-loongarch64.img --full

# 从源码构建导出，按提交磁盘顺序无输入串行执行并关机
bash scripts/boot/docker-submission.sh images/oscomp-preliminary-riscv64.img images/oscomp-preliminary-loongarch64.img
```

`docker-libctest.sh` 不加 `--full` 仍只运行原清单中的 argv/clock_gettime/env/fdopen/string
五项；`--baseline` 保留 basic_prep 的空环境调用，不准备 /tmp。
当前默认 launcher `linux_libctest` 准备真实 /tmp、同 libc 的解释器链接与 glibc 查库环境；
`--full` 通过同 libc 的真实 BusyBox ash 运行原脚本，要求同时执行 static/dynamic。
脚本、runner、原 case 超时和断言不改，真实 FAIL 会使严格 host 验收非零。
启动器/原 shell 退出与测试自身 Pass!/FAIL 分别判断，细节见[负载契约](workload-probes.md)。

`docker-workloads.sh <profile> <官方盘>` 仅运行 true/false/echo/basename 小探针，
不能代替完整 BusyBox。Lua 与 libctest 有各自清单，不由 basic inventory 推导。
完整平台的 basic→BusyBox→Lua→libctest 顺序、组标记和总预算见[提交契约](platform-submission.md)；
接入完整清单不等于全部通过。

## 项目专项与覆盖边界

- `linux_names`、`linux_vm` 检查长名及映射/共享页/生命周期/容量和 OOM 回滚。
- `linux_sparse` 检查高地址 ELF、空洞、OOM/exec 和 AT_RANDOM；`linux_protect` 检查
  权限故障、拆分、共享写回和回收，`linux_protect mapping` 另覆盖 NONE/FIXED/ext4/EOF。
  `linux_protect io-fail` 仅适用归档了注入补丁的私有快照，不是产品接口。
- 普通信号 133 的 `linux_sigwaittest` 与 137 的 `linux_timedwaittest` 分别选装；
  不因前者名字含 sigwait 就推定已覆盖 137。`linux_rlimittest`、`linux_randomtest`、
  `linux_exe/linux_exetest`、`linux_pread/linux_preadtest` 等也须按 Makefile 选装。
- 日常构建中的 `linux_lua`、`linux_libctest` 需要 TEST_PROGRAMS；SUBMISSION 自动安装
  两者及 contest。`linux_rlimittest`、`linux_randomtest` 等专项不因此进入提交 NAMES。
- 默认原生分区保持 FSSIZE=2000；选装/提交盘与默认盘的实际占块分别核对。
  默认盘保留原 writebig 回归，不能在增加诊断文件后借旧余量声明容量足够。
- 完整入口包含 RFC 8439 向量及 37 个 FDT 夹具。固定 QEMU 9.2.1/10.0.2 的 LA NX
  故障投递限制仍存在，辅助 QEMU 的通过单列；迁移须有实际 CPU/generation/故障链证据，
  不能仅凭多 CPU 或 yield 宣称已测跨核迁移。

官方源盘只读挂入 Docker，QEMU 使用各脚本的 readonly/snapshot 保护，运行前后核对 SHA；
原生可写盘使用独立 snapshot/副本。所有专项、故障注入、性能采样与官方原测例分开记录，
不相加为总体通过率；最新成绩、源码身份和未覆盖项只维护在[状态表](official-test-status.md)。
