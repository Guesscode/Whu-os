# 第 03 讲：为什么先建栈，再调用 C

[课程目录](README.md) · [上一讲](02-architecture-and-headers.md) · [下一讲](04-smp-and-publication.md)

## 1. 栈是函数工作的临时空间

设想 C 函数 `f()` 调用 `g()`：CPU 需要保存返回位置，编译器还可能把局部变量和寄存器暂存到内存。
这块按调用顺序使用的空间叫栈，`sp` 是栈指针。这里的栈通常向低地址增长。

刚进入内核时，不能假设已经有一块可用的 C 栈。
所以最先用少量汇编确定 CPU ID、算出自己的栈顶，再调用 C 的 `start()`。

## 2. 原来的栈与现在的栈

原 `kernel/entry.S` 的核心意思是：

```text
读取 M 态 mhartid
sp = stack0 + (hartid + 1) × 4096
调用 start
```

当前 RV 不再读 M 态寄存器 `mhartid`，而使用固件交给 `a0` 的 hartid。
当前 [RV entry.S](../../kernel/arch/riscv/entry.S) 源码摘录：

```asm
mv tp, a0
li t0, NCPU
bgeu tp, t0, boot_bad_cpu
la sp, stack0
addi t0, tp, 1
slli t0, t0, 13
add sp, sp, t0
call start
```

逐步读：`tp=a0` 保存本核 ID；检查它是否小于容量；取栈数组起点；
`slli 13` 左移 13 位，相当于乘 `2^13=8192`；加到栈基址上；最后调用 C。
检查必须放在使用栈之前，不能先写坏相邻内存，再在 C 里报“CPU 超限”。

| 内容 | 原来 | 现在 |
| --- | --- | --- |
| RV CPU ID 来源 | M 态 `mhartid` | OpenSBI 的 `a0`，再保存进内核 `tp` |
| 每核启动栈 | 4096 字节 | 8192 字节 |
| ID 与数组下标 | 直接对应 | 仍直接对应，不使用逻辑槽映射 |
| 无栈越界/早期故障 | 原入口没有统一协议 | `bootvec.S` 提供诊断与停驻 |
| 启动入口 | RV 一套 | RV/LA 各一套，交给公共启动 |

## 3. 用具体数字算一次

教学假设：栈基址 `B=0x100000`，3 个 CPU，栈大小 `8192=0x2000`。

```text
CPU 0 使用 [0x100000, 0x102000)，初始 sp = 0x102000
CPU 1 使用 [0x102000, 0x104000)，初始 sp = 0x104000
CPU 2 使用 [0x104000, 0x106000)，初始 sp = 0x106000
```

`[a,b)` 表示包含起点、不包含终点。初始 `sp` 指向区间上边界，第一次压栈往下使用空间，
所以公式是 `(id+1)×大小`，不是 `id×大小`。
这是演算地址，不是当前内核真实链接位置。

当前支持 ID 连续 `0..cpu_count-1`。假设机器只给出 ID 0、4，不能拿 CPU 数 2 的数组直接下标 4；
本实现会拒绝这种拓扑，不承诺任意稀疏 ID。

## 4. BSS 是什么，为什么清它

全局变量 `int ready;` 没有显式初值，C 环境要求它开始为 0。
许多这样的全局数据放在 BSS 段，文件中不需要存一大串零，只需说明运行时需要多少空间。
当前主核显式把 `[bss_start,bss_end)` 清零，保证后面的初始化从正确状态出发。

但启动栈也是一个未初始化数组。如果先在里面建立 C 调用栈，又把它一起清零，
函数的返回地址和局部状态就可能被清掉。

![启动栈与 BSS 清零边界](assets/stack-and-bss.svg)

[RV start.c](../../kernel/arch/riscv/start.c) 的真实声明：

```c
__attribute__((aligned(4096),section(".bss.stack")))
char stack0[NCPU][BOOT_STACK_SIZE];
```

`aligned` 指定起点对齐；`section` 指定放入独立的 `.bss.stack`。
[链接脚本](../../kernel/arch/riscv/kernel.ld) 先收集这一段，再定义普通 BSS 边界：

```ld
.bss.stack (NOLOAD) : {
  . = ALIGN(16);
  *(.bss.stack)
} :data
```

随后 `.bss` 中才设置 `bss_start/bss_end`。因此普通 BSS 清零不会覆盖当前启动栈和异常栈。
`NOLOAD` 也不代表这段“不占内存”，只表示无需从文件装载这一段的数据字节。

[runtime.c](../../kernel/boot/runtime.c) 的清零代码：

```c
void boot_clear_bss(void)
{
  extern char bss_start[],bss_end[];
  memset(bss_start,0,bss_end-bss_start);
}
```

主核调用一次，次核跳过。否则次核清零会擦掉主核已经建立的锁、内存链表和进程状态。

## 5. 主入口和次核入口为什么分开

两条汇编入口给 `start` 一个“是否次核”的参数。主核需要解析资源和初始化全局对象，
次核只准备本地 CPU 状态并加入已存在的内核。

```mermaid
flowchart TD
    P["主入口：建立本核栈"] --> PS["start：安装早期异常向量"]
    PS --> Z["只清一次普通 BSS"]
    Z --> B["boot_primary"]
    S["次核入口：建立本核栈"] --> SS["start：安装早期异常向量"]
    SS --> BS["boot_secondary：不清 BSS"]
    B --> K["kernel_main"]
    BS --> K
```

当前 entry/start 文件短，是因为固件解析、CPU 服务和故障诊断各有归属。
这些功能没有凭空消失，也不能因为入口文件行数少就推断总运行成本下降。

## 6. LA 为什么还需要多几条汇编

LA 的内核使用高地址 DMW 别名。DMW 是直接映射窗口，可以把特定高地址范围直接对应物理内存。
必须先配置窗口，后面才能安全使用高地址的代码/数据和栈。
当前 [LA entry.S](../../kernel/arch/loongarch/entry.S) 因此比 RV 多了必要的 DMW/PLV 配置。

它还要保留 QEMU 交接的参数，再读取本地 CPUID，按相同公式建栈，最后传给 C。
相同的是“先有可用栈，再跑普通 C”的原理，具体 CSR 指令不能照搬 RV。

## 7. 提前出错时怎么办

普通 trap、进程栈和调度器此时可能还没准备好，所以两架构都有 `bootvec.S`。
早期向量切换到本核专用的 2 KiB 异常栈，再调用 `boot_fault()` 报告 CPU、原因、PC 和故障地址。
PC 是当前指令位置；它帮助判断是在哪一步出错。
嵌套异常或无法安全继续时停驻，不继续执行损坏状态。

当前维护两类静态栈：每核 8 KiB 启动栈、2 KiB 早期异常栈。
直接使用硬件 ID 不会减少栈数量，它减少的是索引映射和描述符依赖。

## 8. 怎样确认不是“看上去安全”

[binary-check.py](../../scripts/boot/binary-check.py) 检查真实 ELF 中的栈大小、对齐、互不重叠、
不与普通 BSS 重叠和向量对齐。故障测试再实际触发 early-fault，验证诊断路径。
仅检查 C 数组声明还不够，因为最终位置由链接脚本决定。

设计映射见 [固件与启动契约](../spec/boot-firmware-contract.md) 和 [ADR 0005](../adr/0005-firmware-dual-architecture-entry.md)。
建议阅读顺序：entry.S → start.c → 链接脚本 → runtime.c 的 `boot_clear_bss()`。
