# 官方平台提交要求：来源摘录与当前平台核对

核验日期：**2026-11-14（Asia/Shanghai）**。

本文保存 WHU-OS 当前评测所依据的外部提交契约，放在 `docs/spec/`；它不是阶段
实施计划，也不把平台要求写成内核已经实现的能力。项目的构建、运行方式与验收结果
见[平台提交契约](platform-submission.md)。
面向 AI 开发的执行约束见 [agent.md 第 6.1 节](../../agent.md#61-平台提交约束)。

## 1. 来源与适用范围

| 来源 | 固定依据 | 本文用途 |
| --- | --- | --- |
| 官方 `oscomp/testsuits-for-oskernel` README | `pre-2025`，提交 `8b58dd16d26d30f7c74d48d5832d870d3051b703`，README 第 18—118 行 | 保存“赛题评测指南”的正文、启动命令与工具版本 |
| 用户此前提供的平台提交要求截图 | 本次无法重新取得原图；沿用已核对的截图内容记录 | 补充隐藏文件过滤、第三方源码构建要求；仅作整理，不冒充逐字引文 |
| 《2026 年全国大学生计算机系统能力大赛操作系统设计赛中西部与华南区域赛技术方案》 | 下载文件名 `2026--20261010.pdf2026年操作系统设计赛技术方案-中西部与华南区域赛-20261010.pdf`，第 2—3 页 | 补充最终参赛工程、文档、Docker、AI 使用说明、视频和开源要求 |
| 用户提供的最新平台运行日志 | 评测开始于 2026-11-14 21:21:07 +08；`Riscv输出 (1).txt`、`LoongArch输出 (1).txt` | 核对服务器本次实际启动参数，区分文档示例与运行事实 |

官方 README 的[固定版本链接](https://github.com/oscomp/testsuits-for-oskernel/blob/8b58dd16d26d30f7c74d48d5832d870d3051b703/README.md#赛题评测指南)
用于追溯，不能只引用会随时间变化的默认分支。
官方仓库当前默认分支为 `final-2026`，属于不同阶段；不能因为它更新，就自动将
WHU-OS 当前已核验的初赛盘、测试清单和支持范围替换成该分支的内容。
该分支的[固定版本 README](https://github.com/oscomp/testsuits-for-oskernel/blob/b5ec6ef8497e1818cbdec3b54bb722f036e57972/README.md)
标题为“2026年全国大学生OS比赛--内核赛道--线上决赛测例”，内容包括 CAgent 与 BuildStorm，属于决赛阶段。
本文所称“当前要求”指上述已取得来源及本次平台实例，未声称覆盖平台所有未来更新。

## 2. 官方 README 原文：赛题评测指南

以下保留固定版本 README 的正文与 QEMU 命令。原文中的名称、占位符及命令疑点
均未悄悄改写；实际运行差异另见第 5 节。最后的版本长输出在第 3 节作表格摘录。

### 赛题评测指南

当完成操作系统开发后，可在[大赛平台](http://course.educg.net)进行提交评测。

本次大赛的初赛阶段评测使用QEMU虚拟环境，提交的项目根目录中必须包含一个Makefile文件，评测时会自动在您的项目中执行make all命令，您应该在Makefile中的all目标对操作系统进行编译，并生成ELF格式的kernel-rv和kernel-la两个文件，作为您操作系统的内核。除此之外，如果您的系统需要一些辅助文件（如rootfs等），在编译时还可以生成disk.img镜像文件，会在运行qemu时一同挂载，disk.img是可选的。

同时QEMU启动时还会使用-drive file参数挂载磁盘镜像，磁盘镜像为EXT4文件系统，没有分区表。在磁盘镜像的根目录里包含若干个预先编译好的ELF可执行文件和测试脚本（以下简称测试点），测试脚本命名格式为xxxxx_testcode.sh。您的操作系统在启动后需要主动扫描磁盘，并依次运行其中每一个测试点，将其运行结果输出到屏幕上，评测系统会根据您操作系统的屏幕输出内容进行评分。

您可以根据操作系统的完成度自由选择跳过其中若干个测试点，未被运行的测试点将不计分。若您没有选择通过脚本运行测试点，那么也需要按照脚本的格式输出测试点前后的提示信息，如“#### OS COMP TEST GROUP START basic ####”等，否则会影响评分。

测试点的执行顺序与评分无关，多个测试点只能串行运行，不可同时运行多个测试点。具体测试点的数量、内容以及编译方式将在赛题公布时同步发布。

当您的操作系统执行完所有测试点后，应该主动调用关机命令，评测机会在检测到QEMU进程退出或达到最长限制时间后进行打分。

运行Riscv QEMU的完整命令如下所示，其中os_file为您生产的kernel-rv文件；fs为包含测试点的磁盘镜像；disk.img为您仓库编译时生成的磁盘镜像文件，若没有生成此文件则运行时命令不包含disk.img。

```text
qemu-system-riscv64 -machine virt -kernel {os_file} -m {mem} -nographic -smp {smp} -bios default -drive file={fs},if=none,format=raw,id=x0 \
                    -device virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0 -no-reboot -device virtio-net-device,netdev=net -netdev user,id=net \
                    -rtc base=utc \
                    -drive file=disk.img,if=none,format=raw,id=x1 -device virtio-blk-device,drive=x1,bus=virtio-mmio-bus.1
```

运行Loong Arch QEMU的完整命令如下所示，各部分含义与Riscv相同。

```text
qemu-system-loongarch64 -kernel {os_file} -m {mem} -nographic -smp {smp} -drive file={fs},if=none,format=raw,id=x0  \
                        -device virtio-blk-pci,drive=x0,bus=virtio-mmio-bus.0 -no-reboot  -device virtio-net-pci,netdev=net0 \
                        -netdev user,id=net0,hostfwd=tcp::5555-:5555,hostfwd=udp::5555-:5555  \
                        -rtc base=utc \
                        -drive file=disk-la.img,if=none,format=raw,id=x1 -device virtio-blk-pci,drive=x1,bus=virtio-mmio-bus.1
```

比赛评测时的编译和运行工作均在Docker容器中运行，可在此链接中查看[Dockerfile](https://gitlab.educg.net/wangmingjian/os-contest-2024-image/)。其中安装的QEMU和工具链版本如下所示：

## 3. 原文工具版本摘录

下表摘录上述固定版本 README 的命令输出，不是对服务器当前安装版本的重新查询，
也不是要求内核同时使用所有这些编译器。

| 工具 | README 记录的版本 |
| --- | --- |
| `qemu-system-riscv64` | 9.2.1 |
| `qemu-system-loongarch64` | 9.2.1 |
| `riscv64-buildroot-linux-musl-gcc` | 10.2.0，Buildroot 2020.08-14-ge5a2a90 |
| `riscv64-linux-gcc` | 10.2.0，Buildroot 2020.08-14-ge5a2a90 |
| `riscv64-unknown-elf-gcc` | 8.2.0 |
| `riscv64-linux-gnu-gcc` | 11.4.0，Ubuntu 11.4.0-1ubuntu1~22.04 |
| `riscv64-linux-musl-gcc` | 11.2.1 20211120 |
| `loongarch64-linux-gnu-gcc` | 13.2.0 |
| `loongarch64-linux-musl-gcc` | 13.2.0 |
| `cargo` | 1.86.0-nightly，088d49608，2025-01-10 |

原文列出的 Rust toolchain 为 `stable-x86_64-unknown-linux-gnu`、
`nightly-2024-02-03-x86_64-unknown-linux-gnu`、
`nightly-2025-01-18-x86_64-unknown-linux-gnu`，最后一项为当时默认值。
已安装 target 为 `loongarch64-unknown-linux-gnu`、`loongarch64-unknown-none`、
`riscv64gc-unknown-none-elf`、`riscv64imac-unknown-none-elf` 和 `x86_64-unknown-linux-gnu`。

WHU-OS 既有 Docker 镜像的 QEMU 为 10.0.2，并另外验证了 9.2.1；实际镜像 ID、
工具来源和验证边界见[平台提交契约](platform-submission.md)。

## 4. 平台截图补充：整理记录，非逐字引文

此前用户提供的平台截图还明确包含以下两项；固定版本 README 中没有这两段，
本次也未重新取得截图原图，因此将它们单列，不标作 README 原文：

1. 平台获取提交代码时会过滤隐藏文件和隐藏目录。构建不能依赖 `.git` 或其他
   被过滤的目录中才存在的必需文件；需要的内容应由有效源码和构建步骤提供。
2. 第三方依赖需要提供源码，并与操作系统一起构建；不能以提交预编译第三方
   二进制替代源码构建。该要求与 `make all` 现场生成内核 ELF、辅助磁盘并不冲突。

后续若取得平台页面文本或截图原件，应补充其固定来源并逐条核对，不根据本节
整理自行扩大规则。

## 5. 最新平台日志中的实际参数

本节记录 **2026-11-14 21:21:07 +08** 开始的那次评测，属于运行事实，
不替换第 2 节的官方原文。以下仅将日志中的单行命令排成多行，参数顺序保留。

RISC-V：

```sh
qemu-system-riscv64 -machine virt -kernel kernel-rv -m 1G -nographic -smp 1 -bios default \
  -drive file=sdcard-rv.img,if=none,format=raw,id=x0 \
  -device virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0 -no-reboot \
  -device virtio-net-device,netdev=net -netdev user,id=net -rtc base=utc \
  -drive file=disk-rv.img,if=none,format=raw,id=x1 \
  -device virtio-blk-device,drive=x1,bus=virtio-mmio-bus.1
```

LoongArch：

```sh
qemu-system-loongarch64 -kernel kernel-la -m 1G -nographic -smp 1 \
  -drive file=sdcard-la.img,if=none,format=raw,id=x0 \
  -device virtio-blk-pci,drive=x0 -no-reboot \
  -device virtio-net-pci,netdev=net0 -netdev user,id=net0 -rtc base=utc \
  -drive file=disk-la.img,if=none,format=raw,id=x1 \
  -device virtio-blk-pci,drive=x1
```

| 项目 | 原文与本次日志的区别 | 使用时的判断 |
| --- | --- | --- |
| CPU / 内存 | 原文 `{smp}` / `{mem}`；本次为单核 / 1 GiB | 本次复现用实际值，不推断平台永远固定为该值 |
| 官方盘和辅助盘 | 两者均为官方盘 x0、辅助盘 x1 | 内核应按对应提交配置接入 |
| RV 辅助盘名称 | 原文 `disk.img`；本次运行命令为 `disk-rv.img` | 记录差异；日志不提供平台收集/改名步骤，不能仅凭名称断言其内部流程 |
| LA PCI bus | 原文把 `virtio-blk-pci` 指向 `virtio-mmio-bus.*`；实际没有该参数 | 原示例存在 PCI/MMIO 总线不匹配；复现使用实际 PCI 命令 |
| LA 网络转发 | 原文有 TCP/UDP 5555 hostfwd；本次没有 | 当前基本提交复现不擅自增加转发参数 |
| 官方盘设备只读标志 | 本次没有 `readonly=on` | 软件只读后端不能要求设备一定宣告只读能力；本地测试仍需保护源盘 |
| RV VirtIO 模式 | 本次未设置 `virtio-mmio.force-legacy=false` | 不能把本地强制 modern 的命令当成平台默认命令 |
| QEMU 版本 | 运行日志没有 `--version` 输出 | 不仅凭启动输出声称已取得服务器完整版本和构建配置 |

最新两份日志的 SHA-256，供后续核对来源：

```text
Riscv输出 (1).txt:
4b1a957ef8118f1f3fab9938a44f6c4b7fcb56fe5fbe72bc1db592174325703e
LoongArch输出 (1).txt:
723f86b3579c36d23eb3992bf2b1daa878323acc2fb165d612c4a8dbbf65e754
```

原文中的 `basic` 是分组格式示例，不表示所有脚本都使用这个组名。当前测试盘的
两套 basic 脚本实际使用 `basic-musl` 和 `basic-glibc`，应以对应脚本为准。
日志中的成功提示、退出码和官方断言得分也不是同一概念；实现不能伪造成功输出。

## 6. 2026 区域赛技术方案中的最终交付条款

来源为第 1 节列出的技术方案 PDF；其文件 SHA-256 为：

```text
e57af507f7185d260efd669550bbad6c5108296e02f384c58fc0a58fedc8390f
```

该 PDF 的官网地址为 <https://os.xtnl.org.cn/>。以下按条款整理，属于最终参赛交付
要求，不能替代前述平台启动接口；PDF 本身没有修改 `make all`、ELF 文件名或
QEMU 参数。

| 条款位置 | 要求摘要 |
| --- | --- |
| 第 2 页 §3.1.1(1) | 提交完整 OS 工程，包括全部源代码及注释、辅助编译文件、能正确构建内核的 Docker 文件等，并在自动测试平台具有测试记录和有效成绩 |
| 第 2 页 §3.1.1(2) | 提供操作系统设计与分析文档，说明设计思路、实现重点、遇到的问题及解决办法、AI 工具使用等 |
| 同上，AI 说明 | 至少包含 AI 工具名称与版本、具体使用目的和环节、主要提示词或交互方式 |
| 第 2 页 §3.1.1(3) | 演示视频上传百度网盘，分享链接放入仓库 README |
| 第 2—3 页 §3.2 | 使用第三方库、模块、IP 或借鉴源码时，在设计文档和源码头部注明，并遵循法律法规与开源协议；成绩公布后代码、文档、视频等开发资料对外公开 |
| 第 3 页 §4.2 | 提供与本地开发环境一致的 Docker 配置文件，以保证自动评测构建环境一致 |

其中 §3.1.1(1) 对评测记录的原句为：

> 并在自动测试平台中至少有一次完整通过功能与性能测试的记录和有效成绩。

保留这一原句，不将已有某轮 basic 分数或本地入口测试自动解释为已经满足全部
参赛验收条件。《20261023-环境搭建手册》和《操作系统训练营新生希冀平台指南》
是课程环境资料，本文件没有把其中的上机步骤加入竞赛提交要求。
