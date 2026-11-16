# 从零理解双架构内核改动

这组讲义面向第一次接触内核入口的读者。这里不要求你先懂操作系统课程，也不要求
先读完汇编；先看问题、图和例子，再顺着链接看代码即可。第 01—14 讲比较 Git 提交
`c2f2dc8` 中的单 RISC-V 内核与双架构入口实现；第 15 讲另有其历史教学基线。
第 16—20 讲接续 Linux 兼容性阶段 0—10，结合历史问题与当前源码解释真实接口。
第 21 讲解释后续目标的动机与接线，不表示目标已经实现。
早期讲义里的“尚未支持”应按该讲版本理解，最新能力和成绩查[状态表](../spec/official-test-status.md)。

## 先回答：到底改了什么

原来，内核只能在一类 RISC-V 虚拟机器上运行，自己负责最底层的 M 态准备。
现在，RISC-V 把这部分交给 OpenSBI，并且公共内核还能配合另一套 LoongArch 机器接口运行。

“加一个入口文件”只解决第一条指令怎么执行。要真正运行 shell、读磁盘、启动程序，
还要让寄存器、页表、中断、磁盘和用户程序遵守对应机器的规则。因此改动会遍及多个模块。

![原来与现在的启动路径](assets/boot-before-after.svg)

它不是把原来的操作系统推倒重写。进程调度、睡眠锁算法、xv6 文件系统、只读 ext4、
部分 Linux 系统调用以及 RV 静态/动态 ELF 支持原先已经存在。
本次对部分机制做架构隔离，对部分边界做补全，并新增 LA 端口和验证工具。

## 按这个顺序阅读

| 讲义 | 先解决的问题 |
| --- | --- |
| [01 固件与特权级](01-firmware-and-privilege.md) | M 态是谁的工作？OpenSBI 到底替内核做什么？ |
| [02 架构分层与头文件](02-architecture-and-headers.md) | 为什么大量文件只把 `riscv.h` 改成 `arch.h`？与 HAL 有何关系？ |
| [03 入口、栈与 BSS](03-entry-stack-and-bss.md) | 为什么先建栈再进 C？清 BSS 为什么不能清到栈？ |
| [04 多核启动](04-smp-and-publication.md) | 为什么主核不一定是 0？两个发布门如何防止乱序启动？ |
| [05 硬件资源与物理页](05-fdt-and-physical-pages.md) | DTB 是什么？为什么不能把所有内存交给分配器？ |
| [06 虚拟内存与页表](06-virtual-memory-and-page-tables.md) | PA、VA、KVA 有何区别？三层和四层页表怎样共用代码？ |
| [07 TLB、同步与锁](07-tlb-reclamation-and-locks.md) | 删除页表项后为什么还不能马上释放物理页？ |
| [08 中断与时间](08-interrupts-and-time.md) | 中断如何找到驱动？时钟频率、ticks 和日期是什么关系？ |
| [09 磁盘与 DMA](09-virtio-and-dma.md) | 为什么同一个磁盘队列需要 RV/LA 两套传输实现？ |
| [10 用户程序与 Linux ABI](10-elf-syscalls-and-statx.md) | ELF、系统调用、动态解释器和 statx 为什么都要改？ |
| [11 浮点上下文](11-floating-point-context.md) | 切换进程时只保存普通寄存器为什么不够？ |
| [12 构建与 Docker](12-build-and-docker.md) | 为什么要分 profile？`.d` 是什么？Docker 到底提供了什么？ |
| [13 测试、性能与边界](13-validation-and-design-boundaries.md) | 各类测试分别说明什么？哪些复杂性可以去掉？ |
| [14 逐文件导读](14-file-by-file-guide.md) | 每类修改应从哪一讲和哪个文件开始理解？ |
| [15 从机器启动到 scheduler](15-from-hardware-to-scheduler.md) | 对照 RV，逐步理解 LA 入口、主次核联动与第一次进程切换 |
| [16 Linux 兼容性路线与阶段 0—4](16-linux-compatibility-roadmap.md) | 为什么先修判定、长名和映射？调查完成与功能实现有什么区别？ |
| [17 稀疏 ELF、随机初始栈与页保护](17-sparse-elf-and-page-protection.md) | 4.5 GiB 虚拟地址怎样装入有限 RAM？mprotect 为什么还要处理写回和 TLB？ |
| [18 basic 与完整 BusyBox](18-basic-and-busybox.md) | 一个 shell 命令怎样依赖 fd、进程、信号、文件、时间、设备和真实挂载？ |
| [19 Lua、exec 与测试证据](19-lua-exec-and-test-evidence.md) | 为什么单项能跑而原脚本失败？错误号、shebang 和真实时钟怎样影响结果？ |
| [20 libctest、线上反馈与完整提交](20-libctest-and-online-feedback.md) | 信号/随机/映射/文件身份如何接通原runner？怎样测热点并如实解释完整成绩？ |
| [21 libctest、futex 与 lwext4](21-libctest-futex-and-lwext4.md) | pread/rename 做什么？为何共享 VMA 与 clone 先于 futex？如何把 lwext4 接入真实磁盘与 Linux 接口？ |

第一次阅读建议只顺着 01→04，弄明白“机器怎样走到 `kernel_main()`”；
第二次读 05→09，理解“内核怎样安全地使用机器”；最后读用户态和测试。
你正在看的 `sleeplock.c` 可先跳到第 02 讲；`vm.c` 建议按 05→06→07 顺序读。

想先看一条完整启动路线，或已经熟悉 RV、希望重点理解 LA，可以先读第 15 讲。
该讲以主工作区 `cbfd840` 为基准，连接硬件交接、entry/start、多核启动门、scheduler
及首次进入 `/init` 的实际代码路径。

若你正在理解兼容性工作，建议按 **16→17→18→19→20→21** 阅读；前四讲解释阶段0—7，
第20讲接续阶段8—10的普通信号等待、随机域、线上热点、glibc映射、真实exe和完整libctest；
第21讲解释后续线程、futex与可写文件系统的目标和依赖。
例如第17讲最初拒绝NONE、第19讲阶段7缺proc exe都属于历史，当前实现及后果在第20讲说明。

后续工作位置为主目录`/home/sevailen/whu-os`。完成内容看[统一阶段总结](../plans/README.md)，
当前成绩看[唯一状态表](../spec/official-test-status.md)，新功能范围看[下一步计划](../plans/next-stage-linux-compatibility.md)。
讲义中的历史数字不随着新一轮测评自动变成当前成绩，也不把源代码说明当作实测。

查公共接口具体执行哪种机器操作，可直接看 [双架构接口与指令映射表](../spec/architecture-instruction-map.md)。

## 看代码前，先认识这几个词

| 词 | 在这里的意思 |
| --- | --- |
| 架构 / ISA | CPU 能执行哪些指令、有哪些寄存器，例如 RISC-V、LoongArch |
| 平台 | CPU 搭配了哪些设备，设备接在哪里，例如 QEMU virt 的 UART、IRQ、磁盘 |
| 固件 | 比内核更早运行、负责机器初始准备的软件；RV 本次使用 OpenSBI |
| 内核态 / 用户态 | CPU 对代码权限的区分；普通应用受限，内核管理资源 |
| 寄存器 | CPU 中少量快速存储位置；`sp` 存栈指针，`a0` 等用于传参 |
| RAM / 物理内存 | 机器真正提供的可读写存储范围，不包含“凭空假设”的地址 |
| 页 / PTE | 本内核通常按 4096 字节管理内存；PTE 是说明一页如何映射的页表项 |
| 中断 / 异常 | 设备或定时器异步通知 / 当前指令引起的事件；系统调用也是受控入口 |
| ABI | 二进制间的约定，包括寄存器传参、栈、结构体布局和系统调用号 |
| 回归测试 | 修改后重新检查已有行为，确认没有把原先能用的东西弄坏 |

不必背这些定义。后面每讲都会在第一次使用时再用具体场景解释。

## 如何使用图和例子

- SVG 图片可直接在 Markdown 预览中显示；流程图还提供 Mermaid 版本，方便对照调用顺序。
- 标为“源码摘录”的代码来自当前文件或明确标出的原提交；省略片段会注明。
- 标为“教学伪代码/假设”的例子用来说明原理，不表示仓库中真有同名函数或那组地址。
- 学习代码可以阅读和演算，不需要手工修改内核来“试试”；复现已有测试的命令在第 12、13 讲。

所有解释围绕原内核与最终实现，不把方案迭代过程混入当前契约。
