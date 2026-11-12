# 第 02 讲：为什么一行头文件也值得修改

[课程目录](README.md) · [上一讲](01-firmware-and-privilege.md) · [下一讲](03-entry-stack-and-bss.md)

## 1. 先把“做什么”和“机器怎么做”分开

睡眠锁需要让一个进程等资源，文件系统需要读一个磁盘块。这些需求在 RV 和 LA 上都存在。
但“关闭当前 CPU 的中断”“写页表根寄存器”要用不同的指令。

如果在每个文件里都写两份机器代码，修改一次公共算法就要到处对照。
本次选择保留公共算法，把机器差异集中到架构和平台模块。

```mermaid
flowchart TD
    C["公共算法：锁、进程、文件系统、页表遍历"] --> A["arch.h：编译时选择"]
    A --> R["RV cpu.h：RV 寄存器和指令"]
    A --> L["LA cpu.h：LA 寄存器和指令"]
    C --> D["公共 IRQ / 磁盘队列接口"]
    D --> P["QEMU 平台：控制器、MMIO / PCI"]
```

架构关心 CPU 指令规则；平台关心设备怎样接在这台机器上。
例如 RV `sfence.vma` 是架构机制，QEMU virt 的 UART 在哪个地址是平台信息。

## 2. 原来：公共文件直接认识 RISC-V

以你正在看的 `kernel/sleeplock.c` 为例，原来包含：

```c
#include "riscv.h"
```

头文件里的机器指令只适合 RV。哪怕睡眠锁的主体都是普通 C，这种依赖也会让 LA 编译受到阻碍。
现在改为：

```c
#include "arch.h"
```

[arch.h](../../kernel/arch.h) 中的真实选择逻辑：

```c
#if defined(__riscv)
#include "arch/riscv/cpu.h"
#elif defined(__loongarch__)
#include "arch/loongarch/cpu.h"
#else
#error Unsupported kernel architecture
#endif
```

`__riscv` 等是编译器针对目标机器定义的标记。`#if` 在编译前处理：
生成 RV 程序时选择 RV 代码，生成 LA 程序时选择 LA 代码。
运行中的每一次加锁都不需要再执行一次“你是什么 CPU”的分支。

教学例子，以下不是仓库原函数：

```c
// 公共调用者只知道需要关闭中断。
int old = arch_irq_save();

// 编译为 RV：相应内联函数使用 RV CSR 指令。
// 编译为 LA：相应内联函数使用 LA CSR 指令。
```

## 3. 睡眠锁算法真的没变

当前 [sleeplock.c](../../kernel/sleeplock.c) 的源码摘录：

```c
acquire(&lk->lk);
while (lk->locked) {
  sleep_prepare(lk);
  release(&lk->lk);
  sleep();
  acquire(&lk->lk);
}
lk->locked = 1;
lk->pid = myproc()->pid;
release(&lk->lk);
```

假设进程 A 正在读一个磁盘块，拿着睡眠锁；进程 B 也想读写同一个对象：

1. B 先拿内部短时自旋锁，安全检查 `locked`。
2. 发现锁被 A 占用，登记等待，放开内部自旋锁，让出 CPU。
3. A 做完后解除占用并唤醒等待者。
4. B 醒来重新检查，条件满足才取得睡眠锁。

“醒来后重新检查”用的是 `while`，因为醒来不意味着一定轮到自己。
**这些步骤原来就有，本次没有重写。`sleeplock.h` 也没有变化。**

反过来，`spinlock.c` 除换头文件，还加入等待时处理同步请求的逻辑，因此它有真实行为变化。
第 07 讲会解释为什么不能把所有“一行改动”都当成格式调整。

## 4. 三个目录怎样分工

| 位置                             | 最直观的问题                   | 例子                                       |
| -------------------------------- | ------------------------------ | ------------------------------------------ |
| `kernel/arch/<arch>/`          | 这类 CPU 用什么指令和寄存器？  | trapframe、汇编入口、页表编码、SBI         |
| `kernel/platform/<arch>/qemu/` | 这台 QEMU 的设备怎样接线？     | LA PCI、IRQ 路由、RV MMIO transport        |
| `kernel/boot/`                 | 两种机器都需要怎样组织初始化？ | 解析资源、等待次核、维护公共时钟、同步服务 |

`boot/` 不是所有代码只运行一次的意思。里面的时钟和同步函数在系统运行后仍会调用，
不能因为名字是 boot 就把整个目录占的内存释放掉。

当前也没有做到完全严格的分层：`boot/vm.c` 仍含 RV/LA 同步分支；
RV `sbi.c` 同时放固件封装和 CPU 服务；LA 平台 `boot.c` 集中了命令行、timer、IPI、电源服务。
理解真实调用比根据目录名猜测更可靠。

## 5. 和 F7LY 的独立 HAL 有什么区别

HAL 是 Hardware Abstraction Layer，意为硬件抽象层：给公共内核提供稳定接口，隐藏机器差异。
F7LY 把许多这类接口集中在独立 `hal/` 目录；当前通过 `arch.h` 和直接调用提供较轻的边界。

```text
F7LY 的常见组织：公共内核 → hal 接口 → 架构 / 平台实现
当前的主要组织：公共内核 → arch.h / 小接口 → 架构 / 平台实现
```

这里没有在当前内核中新增独立 `hal/`。保留 xv6 的短小直接调用风格，
同时让公共名称表达操作：`arch_tlb_flush_local_all()` 是本地全量 TLB 失效，
`irq_init()`、`platform_irq_*()` 是公共 / 平台 IRQ 操作。
RV 后端仍使用真实的 `sfence.vma` 和 PLIC，LA 后端则使用 `invtlb` 和 ExtIOI / PCH PIC。
逐项对照见 [双架构接口与指令映射](../spec/architecture-instruction-map.md)。

独立 HAL 不要求 C++、虚函数或每次运行时动态查找，也不会天然更慢。
目录少一层同样不能证明速度更快。当前选择主要服务于 Docker 范围和 xv6 可读性。

## 6. 改动效果与阅读方法

| 原来                                | 现在                       | 效果                           |
| ----------------------------------- | -------------------------- | ------------------------------ |
| 公共文件直接 include RV 头          | include 编译期选择的架构头 | 同一算法能分别编译成两种机器码 |
| 寄存器上下文结构放在公共 `proc.h` | 放在各架构 `context.h`   | C 与汇编按本架构约定配合       |
| 单一固定机器布局                    | 公共概念加架构/平台实现    | 必须区分的机器差异有明确归属   |

看到大量文件都修改时，先用 `git diff -- kernel/sleeplock.c` 这种命令看实际差异。
include 变化不代表文件系统、管道、缓冲区算法都被重新实现。
逐文件归类见 [第 14 讲](14-file-by-file-guide.md)。

相关设计映射见 [固件与启动契约](../spec/boot-firmware-contract.md)；
相关源码包括 [proc.h](../../kernel/proc.h)、[RV context.h](../../kernel/arch/riscv/context.h)、
[LA context.h](../../kernel/arch/loongarch/context.h)。构建和 ABI 测试会验证所选组合能编译并运行。

## 7. 两个容易被略过的小改动

`types.h` 新增 include guard，真实形式是：

```c
#ifndef WHU_TYPES_H
#define WHU_TYPES_H
/* 基础类型定义，省略 */
#endif
```

如果文件 A 和 B 都间接包含 `types.h`，同一个编译单元可能读到它两遍。
第一次设置标记，第二次发现标记已存在，就跳过重复定义。
这与多核的运行期锁无关，是编译前处理；本次没有因此改变 `uint64` 的位宽。

原来的 `riscv.h` 则成为只包含 `arch.h` 的兼容入口。
它不再保留整套原 M 态寄存器实现。兼容头让剩余旧 include 有明确落点，
不意味着代码仍可以在 S 态执行旧 M CSR 操作。
