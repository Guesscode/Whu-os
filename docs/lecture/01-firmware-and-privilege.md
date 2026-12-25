# 第 01 讲：CPU 上电后，谁先运行

[课程目录](README.md) · [下一讲：架构分层](02-architecture-and-headers.md)

## 1. 先从“程序不能直接控制一切”讲起

你在 shell 里执行 `ls`，它能读取目录，却不能随意修改另一个进程的页表。
这是因为 CPU 有不同权限等级。程序正在执行哪一种指令，并不决定权限；
CPU 当前的特权状态才决定哪些操作被允许。

RISC-V 常见三层：U 态运行用户程序，S 态运行操作系统，M 态拥有更底层的机器控制权限。
例如修改异常委派、物理内存保护 PMP 等机器配置，需要 M 态权限。
CSR 是控制与状态寄存器，不是普通的内存变量；名字以 `m` 开头的许多 CSR 属于 M 态。

```mermaid
flowchart TD
    U["U 态：ls、shell 等用户程序"] -->|系统调用| S["S 态：进程、页表、文件系统"]
    S -->|需要固件服务时调用 SBI| M["M 态：OpenSBI 管理机器服务"]
    M --> H["CPU / 中断与机器资源"]
```

这个图表示权限和调用关系，不表示每条普通内核指令都必须经过 OpenSBI。
S 态仍直接运行调度、页表算法和驱动；只有特定固件服务需要请求 M 态。

## 2. 原来：内核先给自己做机器准备

原 Makefile 指定 `-bios none`，表示这里不让 QEMU 加载默认 OpenSBI 固件。
内核从 `0x80000000` 的 M 态入口开始，建栈，然后执行原 `kernel/start.c`。

原源码摘录，可用 `git show c2f2dc8:kernel/start.c` 查看：

```c
w_mepc((uint64)main);
w_medeleg(0xffff);
w_mideleg(0xffff);
w_pmpaddr0(0x3fffffffffffffull);
w_pmpcfg0(0xf);
asm volatile("mret");
```

这几行不是连在一起的完整函数，省略了其他准备步骤。逐行理解：

1. `mepc` 指定之后切换特权级时从哪里继续执行，这里是 `main`。
2. `medeleg/mideleg` 设置哪些异常、中断交给 S 态。
3. PMP 设置物理内存访问保护规则，让 S 态能访问相应区域。
4. 前面设置好目标特权级后，`mret` 从 M 态交到 S 态。

所以原内核本来就不是“一直在 M 态跑全部操作系统”。它先在 M 态准备，再到 S 态运行。

## 3. 现在：OpenSBI 做 M 态，内核从 S 态接手

RV profile 使用 `-bios default`。在已测 Docker/QEMU 中，这会加载 OpenSBI。
内核改链接到 `0x80200000`，避开本平台为固件保留的低地址区域。

![两种启动路径对照](assets/boot-before-after.svg)

现在 [RV start.c](../../kernel/arch/riscv/start.c) 的核心源码是：

```c
w_sie(0);
w_satp(0);
arch_tlb_flush_local_all();
w_stvec((uint64)boot_early_vector);
w_sstatus(r_sstatus()|SSTATUS_FS);
```

它准备 S 态本地状态：先停用中断源、准备地址翻译状态、安装早期异常入口、使浮点状态可用。
它没有重新写 PMP，也没有用 `mret` 再做一次 M→S 切换。
这些机器权限已经由固件按交接约定准备，S 态也不能随便代替固件写 M 态寄存器。

| 问题 | 原来 | 现在 |
| --- | --- | --- |
| 最底层准备由谁做？ | 内核自己的 M 态 `start` | OpenSBI |
| 内核 RV 入口是什么权限？ | M 态 | S 态 |
| 内核最终的普通运行权限？ | S 态 | S 态 |
| 起始地址 | `0x80000000` | `0x80200000` |
| 次核如何启动？ | 原入口下各核进入，再等共享标志 | 主核通过 SBI HSM 请求次核从专用入口启动 |

## 4. SBI 是“内核找固件办事”的接口

OpenSBI 是实现固件的软件；SBI 是 S 态与固件之间的接口约定。
可以把它理解成一张固定格式的申请单：服务类别、具体操作、参数、错误和返回值。

[sbi.h](../../kernel/arch/riscv/sbi.h) 中有：

```c
struct sbiret { long error; uint64 value; };
```

`error` 用有符号整数，是因为失败通常用负数表示。忽略错误就像寄出申请后不管是否被拒绝，
仍声称事情已经做完。当前封装会保留错误，调用者据此决定失败或停机诊断。

例如当前 [sbi.c](../../kernel/arch/riscv/sbi.c) 中的真实调用：

```c
long sbi_set_timer(uint64 t)
{ return firmware_caps.flags&FW_TIME?sbi_ecall(SBI_TIME,0,t,0,0,0,0,0).error:-2; }
```

入门阅读时只抓住三点：TIME 服务存在吗？把截止时刻 `t` 交给固件了吗？返回错误是什么？
`ecall` 是受控进入更高权限处理程序的指令。用户到内核也可能使用 `ecall`，
但用户 syscall 与内核 SBI 的调用层级、编号约定和处理者不同，不能混为同一套接口。

| 服务 | 用实际问题理解 |
| --- | --- |
| BASE | 固件支持哪些能力？ |
| TIME | 请为这个 CPU 设置定时器 |
| IPI | 请通知另一个 CPU |
| RFENCE | 请让指定 CPU 完成翻译/指令缓存同步 |
| HSM start/status | 请启动次核，或查询它的状态 |
| SRST | 请关闭或重启这个 QEMU 客体 |

## 5. LoongArch 不使用 RISC-V 的 M/S 态模型

新增 LA 端口有自己的 PLV 特权级和 DMW 地址机制。当前从 QEMU direct-ELF 入口在 PLV0 运行内核，
用户程序在 PLV3 运行。它不是“再装一个 OpenSBI 就能执行 RV 内核”。

两套入口只在职责上相似：建立本地环境、接收固件/虚拟机参数、交给公共内核。
它们使用的机器指令、寄存器和唤醒次核的办法不同。

## 6. 用一个启动例子把过程串起来

假设启动 RV 3 核机器，OpenSBI 选中 hart 1。hart 是 RISC-V 对硬件执行线程的称呼，
在当前配置里可先当作“CPU 编号”理解：

```text
OpenSBI 做 M 态准备
    ↓ a0=1，a1=DTB 物理地址
RV entry：给 CPU 1 建栈
    ↓
RV start：准备 S 态本地状态
    ↓
boot_primary：保存主核 ID=1，解析资源
    ↓
kernel_main：初始化公共内核，再请求启动 CPU 0、2
```

改动效果是职责边界变清晰，并适配已确认的固件环境。
这本身不证明整个内核运行更快；SBI 调用也有成本，定时器的直接路径会在第 08 讲解释。

## 7. 回到源码与验证

先读 [RV entry/start](../../kernel/arch/riscv/start.c)，再读 [SBI 封装](../../kernel/arch/riscv/sbi.c)
和 [RV profile](../../mk/platform/riscv-qemu.mk)。原文件通过 Git 基线读取。
相关契约见 [启动契约](../spec/boot-firmware-contract.md)，
验证入口为 [binary-check.py](../../scripts/boot/binary-check.py) 和 [smoke.py](../../scripts/boot/smoke.py)。
前者会检查最终 RV 二进制没有原 M 态配置/`mret`，后者检查能否真正到达内核与用户态。
