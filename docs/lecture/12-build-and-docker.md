# 第 12 讲：源码怎样变成两套可运行内核

[课程目录](README.md) · [上一讲](11-floating-point-context.md) · [下一讲](13-validation-and-design-boundaries.md)

## 1. 编译、链接、启动、测试是四件事

编译器把 C/汇编变成目标文件，链接器把目标文件拼成 ELF 并确定地址。
QEMU 提供虚拟 CPU/设备并装载内核，测试再检查运行行为。
编译通过并不表示 QEMU 启动成功；启动成功也不表示用户程序和磁盘路径正确。

```mermaid
flowchart LR
    SRC["C / 汇编 / 头文件"] --> CC["交叉编译器"]
    CC --> O[".o 目标文件"]
    O --> LD["链接器 + .ld 地址布局"]
    LD --> ELF["kernel.elf"]
    ELF --> Q["相应架构 QEMU"]
    FS["原生盘 / 官方只读盘"] --> Q
    Q --> LOG["运行日志与测试结果"]
```

交叉编译的意思是：宿主电脑可以是 x86，编译出的却是 RV 或 LA 指令。
Docker 提供装好工具的环境，QEMU 才是运行目标机器的模拟器，二者职责不同。

## 2. 原来的文件为什么不能让两架构共用

原来对象文件、内核和用户程序主要生成在 `kernel/`、`user/` 等固定路径。
如果 RV 和 LA 都写 `kernel/proc.o`，第二次构建就可能覆盖第一次。
更危险的是构建工具错误复用旧对象，表面上没有重新编译，却混入另一架构内容。

当前 profile 是一份构建画像，指定目标架构、工具、源文件、链接布局和 QEMU 参数。

```text
mk/platform/riscv-qemu.mk     → build/riscv-qemu/...
mk/platform/loongarch-qemu.mk → build/loongarch-qemu/...
```

| 项目 | RV profile | LA profile |
| --- | --- | --- |
| 架构 | riscv | loongarch |
| CPU 容量 NCPU | 8 | 12 |
| 默认运行核数 | 3 | 4 |
| 默认 RAM | 128 MiB | 256 MiB |
| 固件/交接 | OpenSBI、S 态 | QEMU direct-ELF、PLV0 |
| 块传输 | MMIO VirtIO | PCI VirtIO |

默认值是当前配置，不是 Docker 镜像替内核自动发现的评测要求，也不是任意平台支持承诺。

## 3. Makefile 怎样选择唯一一套机器实现

当前 [Makefile](../../Makefile) 源码摘录：

```make
PROFILE ?= riscv-qemu
include mk/platform/$(PROFILE).mk
B := build/$(PROFILE)
KERNEL := $(B)/kernel.elf
LINKER := kernel/arch/$(ARCH)/kernel.ld
```

`PROFILE ?=` 是没显式指定时的默认值；`include` 读取对应画像。
画像登记 `ARCH_C/ARCH_S/DEVICE_C`，所以同名 `vt_notify` 只链接当前平台实现。
这也是前面反复说“编译期选择”的构建依据。

```text
build/riscv-qemu/kernel.elf
build/riscv-qemu/kernel/arch/riscv/start.o
build/riscv-qemu/user/_sh
build/riscv-qemu/run.conf

build/loongarch-qemu/kernel.elf
build/loongarch-qemu/kernel/arch/loongarch/start.o
build/loongarch-qemu/user/_sh
build/loongarch-qemu/run.conf
```

保留了部分旧 RV 目标的兼容入口，例如 `kernel/kernel` 指向新位置；
这不表示 LA 对象也重新回到公共目录。

## 4. IDE 里出现的 start.d 到底是什么

`.d` 是编译器生成的头文件依赖清单，告诉 Make：这个 `.o` 依赖哪些源文件/头文件。
它不是启动代码，也不应该手工修改。

教学示例，实际输出可能更多：

```make
build/riscv-qemu/kernel/arch/riscv/start.o: \
  kernel/arch/riscv/start.c kernel/arch.h kernel/boot/boot.h
```

改 `boot.h` 后，对应对象需要重建。汇编也生成依赖，因为汇编可能引用 context 偏移宏。
当前 kernel 与 user 配置戳记录编译器、版本、参数及构建规则输入，
防止切换 `PERF_DIAG` 等配置时复用错误对象。

## 5. 为什么文件系统镜像名带散列

用户程序放进原生 xv6 镜像后，QEMU 运行时从镜像读取它们。
若改了用户程序却仍挂载一张旧镜像，测试的可能不是你刚写的程序。

当前默认文件名为 `fs-<输入散列>.img`，散列输入包括用户程序、相关头、工具参数、
Makefile、README 和 mkfs 等。相同输入复用已有对应镜像，输入变化得到新名字。
`run.conf` 记录实际内核和镜像路径，运行器读取它，不自己猜文件名。

```text
源输入版本 A → fs-aaaaaaaaaaaa.img
源输入版本 B → fs-bbbbbbbbbbbb.img
```

这是教学文件名。它帮助避免误用旧盘，不是把当前可写文件系统的所有内容都做成不可变对象。
QEMU 快照等机制继续保护测试运行中的基盘。

比赛日志里，Python 先报 `hashlib` 缺少 `file_digest`，
随后 Make 报“无法识别展开库构建工具”。读这段日志要从第一条异常开始。
Make 在读取规则时就会运行 `build-unwind.py --tool-id`，让宿主 Python 给交叉编译器等工具计算摘要。
旧脚本读到第一个工具文件便抛出异常，Make 收到空的工具标识，于是停止。此时还没开始编译内核。

现在脚本每次读取 256 KiB，按文件顺序把每块交给同一个 SHA-256 对象，读到文件末尾才取摘要。
分块只限制一次读入的内存，文件内容和顺序都保留下来。我们用 Python 3.8.20 运行新脚本，用 Python 3.12
运行旧脚本，两套架构各自的工具标识都逐字相同。要单独复查 RV 的这一步，可在交叉工具链环境运行
`python3 user/runtime/build-unwind.py --tool-id --profile riscv-qemu`，正常会输出 64 个十六进制字符。

另一次提交通过了这一步，却在编译展开库时报 `AssertionError: (66, 128)`。展开库沿调用栈往回走时，
要根据编译器生成的 DWARF 信息找到上一帧保存的寄存器。这里的 66 是当前编译器报告的
`__LIBGCC_DWARF_FRAME_REGISTERS__`，128 是仓库所带 GCC 13.2 头文件里的 `FIRST_PSEUDO_REGISTER`。
旧脚本假设每种工具链都会给向量寄存器字节数（VLENB）预留一列，于是要求前者等于后者加一。

在实际测试的 GCC 12.3 上，展开列按寄存器号直接索引。GCC 13.3 则把 VLENB 的 DWARF 编号映射到第 129 列，
在需要时读取寄存器值。两种映射必须与编译器的表大小配套。脚本现在用编译器报告的布局选择映射和读取函数，
并把选择写入 `build-record.json` 的 `unwind_columns`。线程取消会沿栈调用清理函数，因此可以用它检验
生成的库能否真正回溯到调用者。[GCC 12 的寄存器定义](https://raw.githubusercontent.com/gcc-mirror/gcc/releases/gcc-12.2.0/gcc/config/riscv/riscv.h) · [项目固定的 GCC 13 定义](../../user/runtime/gcc-unwind/source/gcc/config/riscv/riscv.h)

`mkfs.c` 改为取路径 basename：`build/loongarch-qemu/user/_sh` 最后取 `_sh`，
再沿用已有用户文件命名处理。否则旧代码只会去掉开头的 `user/`，无法接受新目录。

## 6. clean 为什么不等于删掉所有东西

当前 `make clean` 清理选定 profile 的对象、依赖、内核和配置戳，保留镜像、用户可执行文件和日志。
磁盘可能承载有价值的数据，不能把“清编译缓存”误当作“覆盖测试资源”。
mkfs 的排他创建等已有安全语义保留，不能把镜像哈希命名误解成首次引入磁盘保护。

教学例子：切换诊断开关，应重建受影响内核；不应该因此把官方 4 GiB 测试盘格式化。
测试脚本还应保证用户目标、配置和真正挂载镜像一致。

## 7. Docker 运行器如何隔离测试

```mermaid
flowchart TD
    H["宿主 worktree 的源码"] --> T["流式打包：排除旧 .o/.d 和产物"]
    T --> C["指定 Docker 镜像里的私有目录"]
    C --> B["用镜像工具链重新构建"]
    B --> Q["运行 QEMU"]
    R["官方盘：只读来源"] --> Q
    Q --> L["结果/原日志/镜像 ID/源码散列带回宿主"]
```

完整验证包装复制源码到容器私有目录，避免宿主旧对象和不同工具版本混入结果。
Docker 客户端可通过 `DOCKER_BIN` 指定 WSL 的 Windows `docker.exe`。
官方盘可只读 bind 或共享已有容器卷，宿主无需再装交叉工具链。

并不是所有名为 `docker-*.sh` 的脚本都提供同一层隔离：
`docker-build.sh` 主要转发构建命令；完整源码快照回归由 `firmware-entry-test.sh` 等提供。

## 8. 常用命令要知道在做什么

以下是使用示例，写讲义时没有执行这些命令：

```sh
# 在已具备镜像工具链的容器内：
make build PROFILE=riscv-qemu
make build PROFILE=loongarch-qemu
# 平台交付：独立构建并导出 kernel-rv/kernel-la 与各自辅助盘。
make all

# 在宿主 worktree，用统一镜像执行入口回归：
bash scripts/firmware-entry-test.sh

# 只做指定画像冒烟，参数由现有运行器接收：
bash scripts/boot/docker-smoke.sh riscv-qemu --commands abi_test,linux_static,linux_dyn,fp_test
```

WSL 如果默认 `docker` 不可用，要先按本机情况设置 `DOCKER_BIN`；
官方 basic 还需要对应架构的测试盘，详细命令见下一讲。
每个测试的结果应绑定实际源码和镜像 ID，不能凭“用了同一个 tag”认定版本没变。

上述目录说明对应日常 `make build`。平台 `make all` 另用
`build/submission/<profile>/`，其中init会自动运行basic→BusyBox→Lua→完整libctest后关机，不能混用
日常磁盘顺序；具体要求见[平台提交契约](../spec/platform-submission.md)。

## 9. 脚本变化也要看语义

旧 `basic-runner.py` 变成 profile-aware runner 的兼容入口，避免维护两套逻辑。
`basic_validate.py` 的 uname 校验按架构选择，而不是允许任意输出就算通过。

`build-matrix.sh` 改调用双画像 build-check，检查构建隔离、增量和配置往返；
它不再输出旧逐目标 `pass_percent`，也不再顺带覆盖旧脚本的两项宿主 ext4 编译。
所以新矩阵并不自动包含所有旧专项。
`check-qemu-version` 目前仅打印版本，不是强制最低版本的门禁。

相关源文件：[Makefile](../../Makefile)、[build-check.py](../../scripts/boot/build-check.py)、
[docker-basic.sh](../../scripts/boot/docker-basic.sh)、[mkfs.c](../../mkfs/mkfs.c)。
设计映射见 [固件与启动契约](../spec/boot-firmware-contract.md)。

## 10. 为什么还有一些看起来不起眼的文件修改

`.gitignore` 增加 Python 的 `__pycache__/` 和 `*.py[cod]`，防止测试解释器生成的缓存进入源码提交。
忽略生成物不等于忽略测试脚本，也不会令测试自动通过。

`docker-run.sh` 接受两套 profile，快照要带上新增的 `mk/` 和必要脚本，否则容器里找不到画像。
`docker-build.sh` 支持 `DOCKER_BIN` 是宿主工具路径适配，不是在内核中增加 Windows 专用逻辑。

`xv6-ro-build-switch-test.sh` 把原 `kernel/ext4_probe.o` 检查位置改为
`build/riscv-qemu/kernel/ext4_probe.o`，继续检查故障注入开关切换是否残留。
文件路径改对只说明脚本能指向新产物；当前验收未把这个专项单独列为通过项。

## 11. 从上游脚本到客体里的一次测量

以 lmbench 为例，`testsuits/current/source/scripts/lmbench/lmbench_testcode.sh` 给出的第一条命令是 `./lmbench_all lat_syscall -P 1 null`。选 RISC-V 盘时，`/musl/lmbench_all` 和 `/glibc/lmbench_all` 是盘里的两个可执行文件。宿主 Docker 提供编译器和 QEMU，QEMU 启动当前项目的内核，客体再从只读测试盘取程序。复现一次结果要同时记录内核提交、测试盘摘要、libc 和串口输出。

可以先用一个用例检查这条路径：

```sh
bash scripts/boot/setup-test-environment.sh
bash scripts/boot/docker-smoke.sh riscv-qemu --cpus 1 --memory 1G \
  --disk testsuits/current/images/sdcard-rv.img \
  --commands 'linux_run /musl/lmbench_all lat_syscall -P 1 null'
```

`linux_run` 报告子进程退出状态。要判断 lmbench 是否产出了评分输入，还要在同一轮的 `guest/guest.log` 里找到带数值和单位的 `Simple syscall` 行。LTP 则应核对原程序的结果行，例如 `getpid01` 的 `TPASS`。只看到可执行文件，或者只看到退出码 0，都不足以记录一次通过。版本选择与归档位置见[测试资源清单](../spec/test-inventory.md)。

在 `58befd5` 的八次独立启动中，两种架构、两种 libc 都复现了相同现象。读 lmbench 源码可以看到，`lat_syscall.c` 的 `null` 分支在测量后调用 `micro()`；`lib_timing.c` 的 `micro()` 遇到零耗时会直接返回，否则向计时输出流（默认 stderr）写一行。要定位本轮的缺行，仍需核对实际计时值和 stderr 去向。LTP 的串口给出了更明确的执行位置：测试框架创建临时目录后调用 `chown`，系统调用 54 返回 `ENOSYS`，框架随即以 `TBROK` 退出。此时 `getpid01` 还没执行到检查进程号的断言。

## 如何对照平台分数和本地场景数

扩展入口为 lmbench 单独启动一个带快照的客体，将辅助盘的可写 ext4 分区 `/dev/vda3` 挂到 `/var/tmp`。原脚本会在这里写 1 MiB 文件并测试文件映射。直接在 xv6 原生文件系统上创建同名目录，单文件大小和可用块数都可能先限制测量。串口记录了挂载命令、退出码和每个已输出的测量值。

运行 `scripts/docker-run-plus.sh` 后，先看本轮实际用的源码快照、镜像和运行入口，再读分数。例如四组 iPerf 各跑六个场景，本地可以完成 24 个场景，线上回执仍可能写成 16 分。前者数的是完成的场景，后者来自平台评分。对照时逐架构、逐 libc 把原始串口交给对应版本的评分器，保留没有匹配输出的指标。LTP 专项诊断单独记录通过提示和退出状态。正式参考分来自完整的提交入口串口，用该轮归档的命令清单核对每项开始和退出。使用方法见[测试资源清单](../spec/test-inventory.md)。

正式提交的 LTP 路径分三步。`Makefile` 把启动器打包进辅助盘，`contest.c` 选择 libc、安排运行顺序和整组限时，`linux_ltp.c` 决定启动哪条命令。以 `execve05` 为例，盘上的 `runtest/syscalls` 写着 `execve05 execve05 -i 5 -n 32`。第一列是写入日志的测例标签，后面是程序名和原始参数。

直接运行 `ltp/testcases/bin/` 下所有文件时，`cpuctl_fj_cpu-hog` 会一直等待父测试发来的 `SIGUSR1`。RISC-V 的两套 libc 都复现过这次等待。现在启动器调度审核过的 `runtest` 命令，并分别限制每项时间。超时后要确认这一项派生的进程已释放资源，下一项才能开始。完整规则见[提交契约](../spec/platform-submission.md#ltp)。

新 LTP 框架把通过数写在文件映射的共享结果区。测试准备时先创建文件、设置权限和映射共享页，随后创建子进程并通过 `setpgid` 给它独立的进程组。`getuid01` 越过这些步骤后才检查 `getuid()`，父进程最后用真实计数打印 `Summary:`。公开评分器从这里读 `passed`。见[重放记录](../spec/official-test-status.md#ltp-公开评分器重放)。

部分用例还需要先读客体内核的状态。`getuid03` 读取 `/proc/self/status` 的 `Uid`，然后与 `getuid()` 的返回值比较。`getpid01` 先从 `/proc/sys/kernel/pid_max` 读取实际分配上限，再创建子进程检查分配到的进程号。用 `PLUS_JUDGES` 运行 `docker-run-plus.sh both platform` 时，脚本先核对正式提交串口的用例顺序、退出码和结束标记，再显示每个架构和 libc 的本地参考分。诊断模式的原生 `Summary:`、退出码和超时仍保存在逐项记录里。

固定清单回归中，四组 `getpid01` 都从内核读到上限，完成 100 次子进程检查并自行打印 `passed 100`。公开评分器从这四份汇总各读出 100 分。97 项对照的四组总分从 0 增至 1349，40 次没有退出记录的超时单独列出。逐组结果见[测试状态](../spec/official-test-status.md#ltp-新框架初始化回归)。

11 月 28 日的线上提交执行了 32 条命令，其中新加入的 `getpid01`、`getppid01` 和 `wait01` 都产生了可计分输出。后续候选在保留这 32 条的基础上，加入 137 条盘内普通 syscall 命令。启动器仍按 `runtest/syscalls` 的顺序执行，并将真实退出码随测试输出写入串口。候选结果要从同一个正式入口核对。

`linkat02` 会先请求 300 MiB 的测试设备映像。在 128 MiB 临时卷上，内核可以直接确认这次预分配不可能成功。RISC-V 定向复测中，两套 libc 都保留了原程序收到的 `ENOSPC` 和非零退出码。`gettimeofday02` 则有实际的十秒检查窗口，启动器需要给它充分的运行时间。两项的串口与分支状态见[测试状态](../spec/official-test-status.md#ltp-新框架初始化回归)。

在同一对官方盘上复跑，32 项基线四组各得 103 分。正式清单扩到 169 项后，原有 32 项的分数逐项保持，新增 137 项合计贡献 1192 分，四组达到 1604 分。比如新增的 `chmod01` 每组打印 32 次通过，四组合计 128 分。四次单项超时均完成回收，后续用例继续跑到结束标记。对照两轮时，先逐项核验重合用例，再统计新增项，才能知道涨分来自哪里。[正式复测与逐组得分](../spec/official-test-status.md#ltp-新框架初始化回归)
