# 第 15 讲：从机器启动到 scheduler——对照 RISC-V 理解 LoongArch 与多核协作

[讲义目录](README.md) · [上一篇：逐文件导读](14-file-by-file-guide.md)

本文最初依据 **主工作区 `/home/sevailen/whu-os`、分支 `xv6-test`、提交 `cbfd840`**
编写，作为 2026-11-13 的教学基线。2026-11-14 同步至 `whu-os-linux-compat` 时，
已对照其 `0580677` 核验：本文的入口、启动同步和调度主路线仍适用。后续 Linux
兼容能力以本 worktree 的[最新状态表](../spec/official-test-status.md)及相应 spec 为准，
后续教学从[第 16 讲](16-linux-compatibility-roadmap.md)接续。平台修复与
兼容性成果整合后，本文一并迁入 `whu-os-platform-submit`，保留上述历史教学基线。本文不要求
你先了解 LoongArch，也不要求你改代码才能阅读。

学习目标是沿着一条完整执行路线回答：

> 谁把 CPU 带到 `_entry`？为什么先写寄存器、再建栈？多个 CPU 为什么不会重复初始化？
> 它们怎样进入同一个 `scheduler()`，再各自运行不同的进程？

已有第 01～11 讲按机制分别展开；本讲按启动时间把这些机制串起来。RISC-V 简称 **RV**，
LoongArch 简称 **LA**。源码摘录标明出处；“教学例子 / 伪代码”仅帮助演算。

## 1. 先建立一张完整路线图

当前运行目标是 Docker 中的 QEMU `virt` 虚拟机器。QEMU 模拟 CPU、RAM、时钟、
串口和磁盘等硬件，Docker 提供运行 QEMU 与编译器的环境。WHU-OS 的启动代码是在
QEMU 的客体 CPU 上执行，不是在 Docker 的 Linux 内核里直接执行。

```mermaid
flowchart TD
    Q["QEMU 建立 CPU、RAM 和设备；装载内核"]
    Q --> R["RV：复位引导与 OpenSBI，交接到 S 态"]
    Q --> L["LA：当前 direct-ELF 启动契约，交接到 PLV0"]
    R --> RE["RV _entry：早期兜底、取 CPU ID、建栈"]
    L --> LE["LA _entry：DMW 与控制寄存器、取 CPU ID、建栈"]
    RE --> RS["RV start：本地状态、早期向量、主核清 BSS"]
    LE --> LS["LA start：早期向量、主核清 BSS、解释交接参数"]
    RS --> BP["boot_primary：解析并校验资源"]
    LS --> BP
    BP --> KM["主核 kernel_main：公共初始化及本核初始化"]
    KM --> SC["发布 core_ready，启动并等待次核 ONLINE"]
    SC --> G["可选自检，开放 scheduler_ready"]
    G --> S["每个已上线 CPU 执行自己的 scheduler 循环"]
    S --> P["选中进程，swtch 到该进程的内核栈"]
```

这张图主要画主核路线。次核从 `_secondary_entry` 进入，完成自己的准备后，和主核
汇合到同一个调度算法。第 9 节会把它们的时间关系展开。

需要先认识几个词：

| 名词 | 本讲中的含义 |
| --- | --- |
| CPU / 核 / RV hart | 本讲把可以独立执行指令的硬件线程作为一个调度 CPU；有自己的寄存器、PC、TLB 和本地中断状态 |
| PC | 下一步执行指令的位置；控制流跳转会改变它 |
| 主核 | 本次负责一次性公共初始化的 CPU，由 `boot_hartid` 记录 |
| 次核 | 被主核启动、复用公共结果的其他 CPU |
| CSR | CPU 的控制寄存器，用来设置特权级、异常入口、分页、中断等 |
| RAM | 内核代码、全局数据、页表、栈等共同存放的物理内存 |
| ABI | 交接约定，例如“哪个寄存器放 CPU ID，哪个寄存器放参数” |
| DTB / FDT | 描述内存、CPU、设备等资源的二进制设备树；不等于内核代码 |
| 上下文 | 暂停一段执行后，恢复它所需保存的状态；不同场景保存的范围不同 |

## 2. `_entry` 之前：内核是怎样出现在内存里的

### 2.1 内核 ELF、物理装载地址与入口地址

源码中的 `_entry` 是链接器指定的内核入口。链接器还安排代码、数据和栈预留区的地址。
装载器读取 ELF，按其中的装载信息把内容放进 RAM，然后按平台启动契约交接。

| 当前配置 | RV | LA |
| --- | --- | --- |
| 平台文件 | `mk/platform/riscv-qemu.mk` | `mk/platform/loongarch-qemu.mk` |
| 内核产物 | `build/riscv-qemu/kernel.elf` | `build/loongarch-qemu/kernel.elf` |
| ELF 入口符号 | `_entry` | `_entry` |
| 链接地址起点 | `0x80200000` | `0x9000000000200000` |
| 对应物理装载起点 | `0x80200000` | `0x200000` |
| Makefile 默认 CPU 数 | 3 | 4 |
| 编译时 CPU 容量 `NCPU` | 8 | 12 |
| Makefile 默认 RAM | 128 MiB | 256 MiB |

默认值可以被运行脚本 / 参数覆盖。例如 `NCPU=12` 是 LA 内核预留的容量，不表示每次
一定启动 12 个 CPU。实际 CPU 数由 QEMU 配置及 DTB 核对。

LA 的链接脚本摘录：

```ld
ENTRY(_entry)
. = 0x9000000000200000;
.text : AT(0x200000) {
  KEEP(*(.text.entry))
  /* 后续代码段内容省略 */
}
```

这里同时表达两件事：代码按高地址链接，字节装载到低物理地址。**高地址不表示机器有
那么大的 RAM。** 后面建立的 DMW 会解释高地址和物理地址之间的关系。

本讲以已声明的 QEMU direct-ELF 交接契约为边界，不把它扩写成任意 LA 实机的上电流程。
链接脚本能够证明 ELF 入口与装载布局；它不能单独证明 QEMU 复位时的第一条 PC。
不要把 `PA=0x200000` 直接等同于“CPU 上电第一条指令地址”。

源码：[RV 链接脚本](../../kernel/arch/riscv/kernel.ld)、
[LA 链接脚本](../../kernel/arch/loongarch/kernel.ld)、[Makefile](../../Makefile)。

### 2.2 RV：OpenSBI 先准备 M 态，再把控制权交给内核

当前 RV 使用 `-bios default`，在支持的 Docker / QEMU 环境中由 OpenSBI 提供固件。
WHU-OS 的 `_entry` 接手时已经在 **S 态**：

```text
QEMU 复位引导 / OpenSBI 的 M 态准备
        ↓
主核进入 WHU-OS _entry，处于 S 态
        a0 = hartid
        a1 = DTB 地址
        ↓
内核建立自己的栈、页表、异常和调度机制
```

OpenSBI 后续还提供启动其他 hart、远端 fence、部分定时器和复位等服务。普通内核代码
不需要退回自己实现的 M 态入口，也没有在这里用 `mret` 从 M 态降到 S 态。

其他 hart 由 HSM 固件服务保持在可启动状态；主核稍后请求它们从 `_secondary_entry`
开始执行。内核依赖“唯一主核进入冷入口”的契约，不在 `_entry` 中重新竞选主核。

### 2.3 LA：PLV0 接手，采用本架构的控制寄存器和启动方式

LA 使用 PLV0～PLV3 表达特权级。当前内核使用 **PLV0**，用户程序使用 **PLV3**。
可把它们的职责与 RV 的“内核 S 态 / 用户 U 态”对照，但它们不是相同寄存器位或相同
固件层次；LA 这里没有通过 OpenSBI 提供一层对应的 M 态代理。

当前只接受 QEMU direct-ELF 的特定参数：

| 交接内容 | RV 主核 | LA 主核 |
| --- | --- | --- |
| CPU ID | `a0` | 读取本核 CPUID CSR |
| 第一个交接参数 | `a0=hartid` | `a0=1`，当前适配层检查它 |
| 第二个交接参数 | `a1=DTB 地址` | `a1=物理命令行地址`，不能当作 argv 指针数组 |
| DTB 地址 | 来自 `a1` | 当前固定物理地址 `0x100000` |
| 其他核等待位置 | OpenSBI HSM 管理 | 当前 QEMU slave boot ROM 的等待路径 |

特别注意 LA 的命令行物理地址可能是 **0**。物理地址 0 可以有有效数据；转换成
内核 DMW 地址后再读取，不能因为 C 里空指针常写成 0，就直接丢弃这条交接信息。

这些检查实际在 [loongarch_qemu_boot()](../../kernel/platform/loongarch/qemu/boot.c)
中完成。替换成其他固件或平台时，需要重新定义交接契约。

## 3. RV 的 entry：用熟悉的架构建立参照

[RV entry.S](../../kernel/arch/riscv/entry.S) 只有很短的一段。主核和次核先设置不同标志，
再共用建栈代码：

```asm
_entry:
        li a2, 0                  # 交给 start 的 secondary=0
        j setup
_secondary_entry:
        li a2, 1                  # secondary=1
setup:
        csrci sstatus, 2          # 关闭 S 态全局中断
        la t0, boot_early_park
        csrw stvec, t0            # 栈还没准备好，异常先进入安全停驻路径
        mv tp, a0                 # 内核早期用 tp 保存 hartid
        li t0, NCPU
        bgeu tp, t0, boot_bad_cpu  # 先检查，再索引栈数组
        la sp, stack0
        addi t0, tp, 1
        slli t0, t0, 13           # (hartid+1) * 8192
        add sp, sp, t0
        call start
        j boot_early_park
```

这是源码加教学注释。`a0/a1` 保留了固件参数，`a2` 是入口自己补上的主次核标志。
`start(hartid, dtb, secondary)` 因而能够直接接收这三个参数。

这里建立的是 **S 态内核启动栈**。OpenSBI 使用过的固件栈和这组栈不是同一个对象。
`call start` 后编译器生成的函数序言、保存寄存器、局部变量和后续函数调用，都开始依赖它。

## 4. LA 的 entry：逐组理解新增的机器准备

LA 多出来的指令主要处理高地址访问方式、控制寄存器和不同的参数来源。
以下均对应 [LA entry.S](../../kernel/arch/loongarch/entry.S)。

### 4.1 先保存交接参数，再记录主次核身份

```asm
_entry:
        move $s0, $a0
        move $s1, $a1
        li.w $s4, 0
        b setup
_secondary_entry:
        li.w $s4, 1
```

主核需要保留 QEMU 传入的 `a0/a1`，因为稍后调用 C 时，`a0` 要改装本核 CPU ID。
`s4` 用于记录是否为次核。次核路径不依赖主核的命令行参数，C 的 secondary 分支不会
使用那两个字段重新解析启动资源。

这里的 `$a0` 与 RV 的 `a0` 都承担函数传参角色，但属于不同 ISA 的寄存器。
同名并不意味着其硬件编号、保存规则和指令编码完全一样。

### 4.2 DMW：先给高地址内核建立可用的内存访问方式

```asm
        li.d $t0, 0x8000000000000001
        csrwr $t0, 0x180          # DMW0
        li.d $t0, 0x9000000000000011
        csrwr $t0, 0x181          # DMW1
```

**DMW，Direct Mapping Window，直接映射窗口**：对某类高位地址，CPU 按窗口规则得到
物理地址及访问属性，无需逐级查询普通页表。当前使用两种窗口：

| 当前窗口 | 地址形态 | 当前访问属性 | 主要用途 |
| --- | --- | --- | --- |
| DMW0 | `0x8000...` | PLV0 可用，MAT=0，非缓存 / 强序访问属性 | 串口等设备寄存器 |
| DMW1 | `0x9000...` | PLV0 可用，MAT=1，一致可缓存访问属性 | RAM 中的内核代码与数据 |

例如，当前内核地址转换函数把：

```text
物理地址 PA        0x0000000000200000
内核 RAM 别名 KVA  0x9000000000200000
```

对应起来。你看到的是同一片内存的两种地址表达，而不是复制了两份内核。
设备的 DMA 地址仍要传物理地址，不能把 `0x9000...` 指针直接交给设备。

对熟悉 RV 的读者，可这样比较：RV 当前早期先以 `satp=0` 使用地址，之后建立普通内核
页表；LA 早期先准备 DMW，使高地址内核能工作，再配置普通页表机制。
DMW 本身不是一张四级页表，也不等于给整个内核建立了逐页读写执行权限。

### 4.3 CRMD、PRMD、EUEN：设置当前机器状态

```asm
        li.w $t0, 0xb0
        csrwr $t0, 0x0           # CRMD
        csrwr $zero, 0x1         # PRMD
        csrwr $zero, 0x2         # EUEN
```

| 寄存器 | 初学者可以怎样理解 | 这里做了什么 |
| --- | --- | --- |
| CRMD | “CPU 现在按什么模式工作” | `0xb0` 选择 PLV0、IE=0、DA=0、PG=1，DATF/DATM 均为 1 |
| PRMD | “异常返回时要恢复的部分旧模式” | 先清零，正式回用户态时再设置 |
| EUEN | “允许执行哪些扩展单元指令” | 先关闭浮点等扩展的使用；用户态浮点在后续路径准备 |

汇编里的 `0x0`、`0x1`、`0x2` 是 CSR 编号，并非 RAM 地址。例如
`csrwr $t0, 0x0` 操作的是本核 CRMD，不是往物理地址 0 写数据。前面的
`0x180/0x181` 同理，分别选中 DMW0/DMW1。

CRMD 中 `IE=0` 表示暂时不接收普通可屏蔽中断；同步异常仍可能发生。
`DA=0、PG=1` 进入映射地址模式，而匹配 DMW 的访问可以直接走窗口。
因此“PG 已打开”不能理解为“启动时所有访存都已经查四级页表”。

`csrwr` 会交换源寄存器与目标 CSR 的值，和 RV 单纯写 CSR 的写法细节不同。
这里每次先装入需要的常数，写回到通用寄存器的旧值随后不再使用。

### 4.4 安装无栈兜底入口，读取 CPUID 并检查边界

```asm
        la.global $t0, boot_early_park
        csrwr $t0, 0xc           # EENTRY：普通异常入口
        csrrd $tp, 0x20          # CPUID
        andi $tp, $tp, 0x1ff
        li.w $t0, NCPU
        bgeu $tp, $t0, boot_bad_cpu
```

`EENTRY` 在职责上可与 RV `stvec` 对照：告诉 CPU 普通异常要跳到哪里。
现在还没有可供 C 使用的栈，所以先安排停驻兜底；CPU ID 越界时也只能使用无栈诊断。

LA 从硬件 CPUID 取得编号，启动时顺便放进 `$tp`；运行期 `boot_cpu_id()` 仍直接读
CPUID。RV 运行期则从内核 `tp` 取编号。进入用户态以后，用户 `tp` 可以承担 TLS
职责，不能把它当作始终不变的内核 CPU ID。

### 4.5 选择本核启动栈，整理 C 参数

```asm
        dbar 0
        la.global $sp, boot_stack
        addi.d $t0, $tp, 1
        slli.d $t0, $t0, 13
        add.d $sp, $sp, $t0
        move $a0, $tp
        move $a1, $s0
        move $a2, $s1
        move $a3, $s4
        bl start
```

`dbar 0` 是内存访问排序屏障。建栈公式与 RV 相同，只是指令不同。
`bl start` 跳转并记录返回位置，职责可与 RV `call start` 对照。

此时 C 接收到的是：

```c
start(cpuid, argc, commandline, secondary);
```

| 工作 | RV 指令例子 | LA 指令例子 |
| --- | --- | --- |
| 取符号地址 | `la` | `la.global` |
| 读控制寄存器 | `csrr` | `csrrd` |
| 写控制寄存器 | `csrw` | `csrwr`，有交换旧值语义 |
| 左移 13 位 | `slli` | `slli.d` |
| 跳转到 C 函数 | `call` | `bl` |
| 访存排序 | `fence` | `dbar` |
| 低功耗等待提示 | `wfi` | `idle 0` |

这些是职责对照，不是可以任意逐字替换的汇编翻译表。

## 5. 所有 CPU 的启动栈：先预留空间，后各自选中

RV 的 `stack0` 和 LA 的 `boot_stack` 都在 `start.c` 中声明：

```c
/* LA 源码摘录；RV 使用名字 stack0。 */
__attribute__((aligned(4096), section(".bss.stack")))
char boot_stack[NCPU][BOOT_STACK_SIZE];   // BOOT_STACK_SIZE = 8192
```

这是内核镜像布局预留的一整块空间，不需要等 `kinit()` 后调用 `kalloc()`。
每个 CPU 进入入口时，只需计算自己那一段的栈顶：

```text
sp = 栈数组起点 + (CPU ID + 1) × 8192
```

教学例子：假设栈数组起点为 `B`，启动 4 个 CPU：

```text
地址递增 →
B              B+8192         B+16384        B+24576        B+32768
| CPU0 的栈     | CPU1 的栈     | CPU2 的栈     | CPU3 的栈     |
          ← sp0          ← sp1          ← sp2          ← sp3
```

栈通常向低地址增长，所以初始 `sp` 指向各片段末尾。CPU0/CPU1 用相同函数代码，
但局部变量和返回地址写进各自的栈，不会因为共用 `start()` 而共用栈。

**空间统一预留；各 CPU 设置自己的 sp 的时刻不同。** 主核先使用自己的部分，次核
被启动后才设置自己的 sp。编译容量大于实际 CPU 数时，未使用的栈片段仍在预留范围内。

此外，每核还有 2 KiB 的早期异常栈。异常入口会改用这组栈，帮助在早期故障时输出诊断。
它与正常启动栈、进程内核栈分别有不同用途。

## 6. start：已经可以执行 C，但公共内核还没有初始化

### 6.1 两个 start 的职责对照

| 步骤 | RV | LA |
| --- | --- | --- |
| 本地初始状态 | 清 `sie`、设置 `satp=0`、本地 TLB 失效，设置 FS 状态 | DMW / CRMD 等已由 entry 准备 |
| 可报告故障的早期向量 | `stvec=boot_early_vector` | `EENTRY=boot_early_vector` |
| 主核路线 | 清普通 BSS → `boot_primary(hartid, dtb)` | 清普通 BSS → `loongarch_qemu_boot()` → `boot_primary(cpuid, 0x100000)` |
| 次核路线 | `boot_secondary(hartid)` | `boot_secondary(cpuid)` |

`entry.S` 要在没有可靠 C 运行条件时工作；`start.c` 接手时已有栈，可以用 C 表达简单
分支。资源解析和多核状态机继续放在 `kernel/boot/`，因此 entry/start 保持较短。

### 6.2 为什么只有主核清 BSS，而且必须避开栈

BSS 通常存放未显式初始化或零初始化的全局 / 静态变量。当前内核明确执行：

```c
void boot_clear_bss(void)
{
  extern char bss_start[], bss_end[];
  memset(bss_start, 0, bss_end - bss_start);
}
```

此时 `start()` 已经在启动栈上执行。链接脚本把 `.bss.stack` 放在普通 BSS 清零区间
之外，所以清零不会抹掉正在使用的返回地址和局部变量。

```text
内核镜像布局，概念图：
代码 / 只读数据 / 已初始化数据
启动栈与早期异常栈         ← 已经在使用，不属于下面的清零区间
bss_start
普通 BSS                  ← 主核清零一次
bss_end
```

次核进入时，主核已经建立了公共状态。如果次核再清一次 BSS，会抹掉锁、页表指针、
CPU 状态等已经有效的数据。因此 secondary 分支不会调用 `boot_clear_bss()`。

早期异常也分两步：建栈前只能停驻 / 无栈诊断；进入 start 后，`boot_early_vector`
可以切到专用异常栈，读取原因、PC 和故障地址，再调用 `boot_fault()`。
它用于诊断并停机，不是正式的用户缺页恢复处理器。

## 7. boot_primary：先弄清楚机器给了什么，再分配内存

[runtime.c](../../kernel/boot/runtime.c) 的 `boot_primary()` 是主核第一次进入的主要
公共启动逻辑。它尚未运行调度器，也不能假定页分配器已经可用。

它按顺序完成：

1. 记录 `boot_hartid`，保存本次主核身份。
2. 校验 DTB 地址并解析 RAM、保留区、CPU、时钟、设备和启动参数。
3. 要求硬件 ID 连续为 `0..cpu_count-1`，且不超过本画像 `NCPU`。
4. 建立时钟 / 串口 / 中断资源信息；RV 探测 SBI，LA 从 CPUCFG4/5 得到恒定计数器频率。
5. 解析显式启动选项，校验所需能力。例如 RV 多核需要 HSM/IPI，并要求 RFENCE。
6. 检查内核、DTB、initrd 与保留区是否冲突，记录不可分配的范围。
7. 调用共享的 `kernel_main()`。

教学例子：机器声称提供一段 RAM，内核不能把整段都交给空闲页链表，因为其中可能
已经放着内核自身、启动栈、DTB 或固件。当前会保留这些区域；之后 `kinit()` 才依据
真实 RAM 减去保留区来建立页分配器。

FDT 解析器使用有界的静态结构，不依赖尚未初始化的堆。DTB 的原始内存会继续保留。
多个 CPU 后续共享整理后的 `boot_info`，不会各自重新解析整份 DTB。

## 8. kernel_main：一次性准备与每核准备分开

[kernel/main.c](../../kernel/main.c) 中只有一份公共初始化顺序，分支条件是：

```c
if ((uint)cpuid() == boot_hartid) {
  /* 主核分支 */
} else {
  /* 次核分支 */
}
scheduler();
```

这里比较的是 **主核身份**，没有写死 `cpuid()==0`。即使常见启动选择 CPU0，也应
理解为“负责公共初始化的那个 CPU”，不能把主核与数字 0 永久绑定。

### 8.1 主核按什么顺序准备公共数据

以下表格保持实际调用顺序：

| 调用 | 为下一步准备什么 |
| --- | --- |
| `consoleinit(); printkinit();` | 串口 / 控制台与内核输出设施 |
| `kinit();` | 可分配物理页与相应锁 |
| `kvminit();` | 建立共享内核页表；内部调用 `proc_mapstacks()` 分配并映射进程内核栈 |
| `procinit();` | 初始化进程表、每进程锁、pid / wait 锁及内核栈地址记录 |
| `trapinit();` | 初始化共享时间锁；不要与下面“每核安装向量”的 `trapinithart()` 混淆 |
| `irq_init();` | 登记串口中断处理者，准备平台中断控制器 |
| `kvminithart(); trapinithart(); platform_irq_init_cpu();` | 准备主核自己的页表寄存器、异常入口、定时器与 IRQ 接收状态 |
| `boot_realtime_init();` | 用 RTC 校准墙钟基准 |
| `binit(); iinit(); fileinit();` | 缓冲区、inode 缓存、打开文件表及其锁；当前 `fileinit()` 也通过 `linux_mmap_init()` 初始化共享页索引 |
| `virtio_disk_init(); virtio_ro_init();` | 原生磁盘与可选只读测试盘的驱动 / 队列准备 |
| `userinit();` | 建立第一个进程，置为 RUNNABLE，等待调度 |
| `boot_cpu_online();` | 主核声明自己已经完成准备 |

**这时还没有执行用户 `/init`，也没有在主核分支里完成 `fsinit()`。** 文件系统缓存和
驱动已准备，但可能睡眠的实际文件系统初始化留到首次进程上下文，见第 12 节。

### 8.2 每个 CPU 都必须做的本地准备

全局数据在共享 RAM 中，CPU 控制寄存器却是每个核自己的。主核写了自己的页表根或
异常入口，不会自动把其他核的相应寄存器一起设置。

| 工作 | RV 当前操作 | LA 当前操作 |
| --- | --- | --- |
| 使用共享内核页表 | `satp` 指向根表，并本地 `sfence.vma` | 配置 `PWCL/PWCH`、`PGDL/PGDH`、ASID、页大小与 refill 入口，再 `invtlb` |
| 普通异常入口 | `stvec=kernelvec` | `EENTRY=kernelvec`，另设置 TLBRENTRY / MERRENTRY |
| 本地定时器 | 默认 auto 模式优先 Sstc，不能使用时选 SBI TIME；显式 backend 选项另按契约处理 | 使用 `TCFG` 设置本地计时器，`TICLR` 清定时器中断 |
| 中断类别使能 | `sie` 中的外部、定时器、软件中断位 | `ECFG` 中的外部、定时器、IPI 位；另准备 IOCSR IPI 状态 |
| 平台每核 IRQ 配置 | 配置本核 PLIC context | 当前 `platform_irq_init_cpu()` 为空；所需本地 CSR/IPI 准备已在其他调用中做完 |

“平台每核 IRQ 函数为空”不等于 LA 没有中断配置。它的工作分散在当前平台初始化和
`arch_timer_init()` 中，应按调用链看，而不能按某一个函数的长度判断能力。

**配置允许的中断来源，与打开本核的中断总开关，是两件事。** 此时 RV 的
`sstatus.SIE`、LA 的 `CRMD.IE` 仍关闭；设置 `sie/ECFG` 和定时器，只是准备好来源和
触发时间。随后 scheduler 的 `intr_on()`，以及返回用户态时恢复的中断状态，才让
CPU 在相应执行阶段接收普通中断。同步异常仍会触发，不由这个开关屏蔽。

### 8.3 LA 为什么有 DMW 以后还要四级页表和 TLB refill

DMW 让指定高地址窗口可以访问 RAM / 设备。普通用户地址，以及当前设计中的一些
映射区域，仍然需要页表。当前 LA 页表是 4 KiB 页、四级索引；RV 则是 Sv39 三级。

LA 的 `arch_vm_activate()` 会配置：

| 配置 | 作用 |
| --- | --- |
| `PWCL/PWCH` | 告诉遍历机制各级索引在虚拟地址的哪个位置、占多少位 |
| `PGDL/PGDH` | 页表根相关寄存器，当前初始化为内核根的物理地址 |
| `ASID=0` | 当前没有分配多套硬件地址空间标签 |
| `STLBPS/TLBREHI` | 设置当前使用的页大小相关状态 |
| `TLBRENTRY` | 没有现成 TLB 翻译时进入的专门补充入口 |

当前 `handle_tlbr` 使用三次 `lddir` 下钻，再用两次 `ldpte` 分别读取相邻偶页、奇页的
叶子翻译，最后 `tlbfill` 填入 TLB。LA 的这类 TLB 表项包含一对页的翻译；当前每页
4 KiB，两页合起来覆盖对齐的 8 KiB 范围，不能因此把普通页大小误认为 8 KiB。

这就是当前四级表对应的 refill 路径。这里“四级”是本内核选择并通过 `PWCL/PWCH`
配置的布局，不是所有 LA 内核唯一允许的布局。正常 TLB 缺失可以只是“缓存没命中”，
不等于非法访问；缺少目录 / 映射或权限不允许时，才交给相应故障路径处理。

源码：[boot/vm.c](../../kernel/boot/vm.c)、[LA trapvec.S](../../kernel/arch/loongarch/trapvec.S)。
更完整的地址 / 页表讲解见[第 06 讲](06-virtual-memory-and-page-tables.md)。

## 9. 多核怎样联动：两道门、一次上线确认

### 9.1 先区分“共享数据”与“每核独立状态”

| 共享的内容 | 每核独立的内容 |
| --- | --- |
| 一份内核代码、进程表、内核页表、页分配器、驱动队列 | PC、通用寄存器、CSR、TLB |
| `boot_info`、`boot_hartid`、两个启动门、online 位图 | 启动 / 调度栈、早期异常栈、`cpus[id].context` |
| 由锁保护的文件缓存、时间和其他数据 | 本地定时器 deadline、中断状态、当前运行进程指针 |

多个 CPU 执行同一份函数代码，没有各自复制一套 `kernel_main()`。它们用 CPU ID
选择自己的状态，并且通过锁和发布协议协作访问共享数据。

### 9.2 第一道门 core_ready：允许次核使用公共初始化结果

主核完成第 8 节的准备后，调用 `boot_start_secondaries()`。源码中的关键顺序为：

```c
__atomic_store_n(&core_ready, 1, __ATOMIC_RELEASE);
for (uint id = 0; id < boot_info.cpu_count; id++) {
  if (id == boot_hartid) continue;
  __atomic_store_n(&boot_cpus[id].state, CPU_REQUESTED, __ATOMIC_RELEASE);
  arch_start_cpu(id);
}
```

`release` 表达“前面的公共准备先发布，看到门开的 CPU 才可以使用这些结果”。次核
在 `boot_secondary()` 中用 `acquire` 读取并检查这个门，从而建立对应的可见性关系。

这里次核不是先进入 C 后无限等待 `core_ready`：**正常契约要求主核先开门，再请求
启动次核**。次核若发现门没开，会报告启动顺序错误。

`volatile` 本身不能代替这组原子 / 内存排序关系。页表和内存缓存的可见性，也不同于
“让某个 CPU 立即停止使用旧 TLB”的同步要求。

### 9.3 RV：请求 OpenSBI 启动指定 hart

`arch_start_cpu(id)` 检查目标处于 HSM STOPPED 状态，再调用：

```c
sbi_hart_start(id, (uint64)_secondary_entry, 0);
```

OpenSBI 负责在目标 hart 上安排 S 态入口。目标进入 `_secondary_entry`，取得自己的
hartid，选择自己的栈，再经 `start(..., secondary=1)` 进入 `boot_secondary()`。
第三个参数 opaque 当前为 0，不是一个 `struct cpu *`，也没有传递逻辑槽编号。

这次 SBI 调用成功仅说明启动请求已被接受；主核仍需等待目标真正完成 ONLINE。

### 9.4 LA：硬件邮箱告诉次核“去哪里”，IPI 通知它“开始”

当前 LA 的目标次核由 QEMU slave boot ROM 的等待路径接手。主核使用 IOCSR 提供的
跨核邮箱 / IPI 操作：

这里的 **IOCSR 是另一套寄存器访问空间**，使用 `iocsrrd/iocsrwr` 指令，与配置本核
CRMD 的 `csrrd/csrwr` 区分。例如下面的 `0x1040` 是 IOCSR 中的 IPI 发送接口编号；
写入的数据里包含目标 CPU ID，因此能向指定的另一个 CPU 发通知。IPI 是
Inter-Processor Interrupt，即“处理器之间的中断”。

```c
/* platform/loongarch/qemu/boot.c，源码摘录。 */
io_fence();
mailbox(id, 1, 0);
mailbox(id, 0, (uint64)_secondary_entry);
io_fence();
uint32 value = (1U << 31) | (id << 16), port = 0x1040;
asm volatile("iocsrwr.w %0, %1" :: "r"(value), "r"(port) : "memory");
```

可以把它理解成“写好任务纸条，再按门铃”：

| 当前动作 | 目的 |
| --- | --- |
| `mailbox(id, 1, 0)` | 将当前不使用的附加参数位置清零 |
| `mailbox(id, 0, _secondary_entry)` | 把次核入口写到目标核的启动邮箱 |
| 前后 `io_fence()` | 约束内存 / IO 操作顺序，保证交接信息在通知前就绪 |
| 写 IOCSR IPI 发送寄存器 | 指定目标 CPU，发出启动通知 |

`mailbox()` 内部通过 IOCSR 发送接口分两次写 64 位数据的高 / 低部分；不是普通地
把 `_secondary_entry` 指针写到某个 C 数组里。启动接收行为依赖当前 QEMU ROM 契约，
不能将这套寄存器协议自动外推到任意 LA 主板。

目标次核最终从 `_secondary_entry` 开始，自己设置 DMW、CRMD、EENTRY 和 sp。
**主核写了自己的 DMW，不能代替次核设置 DMW。** 这正是次核还需要共用 entry 的原因。

运行期 TLB 同步也会用 IPI，但它的请求记录保存在 `boot/vm.c` 的内存数组里。
“启动硬件邮箱”和“运行期软件请求邮箱”不是同一个对象。

### 9.5 次核准备完以后，仍然要等第二道门

次核经过如下路线：

```text
_secondary_entry
  → start(secondary=1)
  → boot_secondary()
      检查 core_ready、硬件 ID、REQUESTED 状态
      将状态改为 ENTERED
  → kernel_main() 的次核分支
      kvminithart()
      trapinithart()
      platform_irq_init_cpu()
      boot_cpu_online()
      boot_wait_scheduler()
  → scheduler()
```

`boot_cpu_online()` 在本核准备完成后，把状态改为 ONLINE，再将自己的位加入
`boot_online_mask`。主核循环等待所有要求的位都出现。

教学例子：4 个 CPU，主核恰好是 0，可能观察到：

```text
0001：只有 CPU0 完成
0101：CPU2 先完成
0111：CPU1 也完成
1111：CPU3 最后完成，所有核已上线
```

这只是可能顺序，次核到达顺序与主核发出请求的顺序不必一致。

主核看到完整位图后，执行可选 `boot_selftest()`，然后设置 `scheduler_ready=1`。
次核一直等到这个门打开，才开始调度。

```mermaid
sequenceDiagram
    participant P as 主核
    participant S1 as 次核 1
    participant S2 as 次核 2
    Note over P: entry/start，清 BSS，解析资源
    P->>P: 公共初始化，本核准备，主核 ONLINE
    P->>P: release 发布 core_ready
    P->>S1: HSM 或 IOCSR 请求启动
    P->>S2: HSM 或 IOCSR 请求启动
    S1->>S1: secondary entry，建自己的栈，本地准备
    S2->>S2: secondary entry，建自己的栈，本地准备
    S2-->>P: 发布 ONLINE 位
    S1-->>P: 发布 ONLINE 位
    Note over S1,S2: 等待 scheduler_ready，期间处理同步请求
    P->>P: acquire 确认全部 ONLINE；可选自检
    P->>P: release 开放 scheduler_ready
    S1->>S1: acquire 观察到开放，进入 scheduler
    S2->>S2: acquire 观察到开放，进入 scheduler
    P->>P: 进入自己的 scheduler
```

两道门的意义不同：`core_ready` 表示公共资源可用；`scheduler_ready` 表示要求的 CPU
已完成本地准备，并且启动阶段检查已经结束，可以共同调度进程。

### 9.6 CPU 启动状态与进程状态不要混淆

| CPU 启动状态 | 含义 |
| --- | --- |
| OFFLINE | 尚未进入当前内核的上线流程 |
| REQUESTED | 主核已经记录启动请求 |
| ENTERED | 次核已进入公共启动协调逻辑 |
| ONLINE | 本核页表 / trap / timer / IRQ 准备完成，已发布上线 |

主核走 `OFFLINE → ONLINE`；次核走 `REQUESTED → ENTERED → ONLINE`。
这些状态不能代替进程的 `RUNNABLE/RUNNING/SLEEPING`。ONLINE 的 CPU 仍可能在等
调度门，或者进入调度器以后没有进程可运行。

普通次核上线等待上限为 30 秒，次核等待调度门上限为 35 秒。启动失败会将调度门
标为 -1；迟到核发现失败就停驻，不会在错误状态下自行进入 scheduler。
`late-cpu` 自检会使用专门的延迟 / 短超时，和普通启动分开看。

## 10. scheduler 运行在哪里，如何防止两个核选中同一进程

### 10.1 每核执行一份循环，共享一张进程表

所有 CPU 最终都调用 `scheduler()`。每个 CPU 在自己的启动栈上进入这个无限循环，
使用 `cpus[id]` 保存自身上下文与当前进程指针。

源码核心片段来自 [proc.c](../../kernel/proc.c)，省略了外围循环和检查：

```c
acquire(&p->lock);
if (p->state == RUNNABLE) {
  p->state = RUNNING;
  c->proc = p;
  aspace_enter(&p->mm);
  swtch(&c->context, &p->context);
  /* 进程让出 CPU，回到这里以后： */
  mycpu()->intena = 0;
  aspace_leave(&p->mm);
  c->proc = 0;
}
release(&p->lock);
```

教学例子：CPU0、CPU1 同时看到进程 P：

1. CPU0 先取得 `P.lock`，发现它是 RUNNABLE，改成 RUNNING。
2. CPU1 暂时拿不到锁，不能同时修改 P 的状态。
3. CPU0 已进入 P 的执行路径后，P 按协议释放锁；CPU1 再拿到锁时看见 RUNNING，
   就跳过 P，寻找其他 RUNNABLE 进程。

如果 P 此前已经睡眠或让出 CPU，状态可能再次变成可调度；但对应上下文切换也由锁
保护到完成，另一个 CPU 不会在旧执行尚未交接完时同时运行它。

当前采用共享进程表扫描，没有为每个 CPU 建立独立运行队列。`aspace_enter()` 还会
检查同一用户地址空间不能同时在多个 CPU 上活跃；当前不支持 CLONE_VM 共享执行线程。
这不等于不能共享物理页：当前不同用户地址空间已能通过原生普通文件的 `MAP_SHARED`
共享页面，具体范围见[Linux 内存映射契约](../spec/linux-memory-mapping.md)。

### 10.2 为什么 scheduler 不在“某个固定进程”里

scheduler 是每个 CPU 的内核执行循环，它本身不是进程表里的普通用户进程。
CPU 空闲、选择任务时，`c->proc` 为 0；选中任务后才设置为对应 `struct proc *`。

没有 RUNNABLE 进程时，调用 `arch_idle()`：RV 使用 `wfi`，LA 使用 `idle 0`。
它们是等待事件的机器指令；唤醒 / 返回以后仍需重新扫描进程表。

源码循环会先 `intr_on()` 再 `intr_off()`，之后在关中断的受控路径中扫描和进入等待。
这是当前 xv6 风格的中断 / idle 协调方式，不应概括成“整个调度循环始终开着中断”。

## 11. swtch：真正把 CPU 从调度器交给进程

### 11.1 三种栈分别负责什么

| 栈 | 属于谁 | 何时使用 |
| --- | --- | --- |
| 启动栈 / 后续调度器栈，8 KiB | 每个 CPU | entry、启动 C 调用、scheduler 循环 |
| 进程内核栈，当前 2 页即 8 KiB | 每个进程槽 | 进程在内核中的执行、系统调用、异常与阻塞路径 |
| 用户栈 | 每个用户进程 | 用户函数调用和局部变量 |

进程内核栈还带有不映射的 guard 间隔。它们在 `kvminit()` 内的 `proc_mapstacks()`
分配并映射；`procinit()` 保存每个进程槽对应的虚拟栈地址。

启动栈不能在首次进入 scheduler 后直接释放，因为 scheduler 本身还在使用它。
切到进程以后，调度器的 sp 被保存；进程交还 CPU 时，还要恢复这个 sp 回来继续执行。

```mermaid
flowchart LR
    S["CPU0 的 scheduler<br/>CPU0 启动栈"] -->|"swtch 保存 CPU context，装入进程 context"| P["进程 P 的内核执行<br/>P 的内核栈"]
    P -->|"sched 中 swtch 回 CPU context"| S
    P -->|"准备用户现场，sret 或 ertn"| U["用户程序 P<br/>P 的用户栈"]
    U -->|"系统调用、中断、异常"| P
```

### 11.2 同一个 swtch 算法，两套寄存器保存代码

`swtch(old, new)` 保存旧执行的返回地址、sp 和 ABI 要求的 callee-saved 寄存器，
再装入新执行的相应值。这里无需保存所有用户寄存器；用户异常现场另由 trapframe
及异常汇编负责。

| 保存对象 | RV | LA |
| --- | --- | --- |
| 返回地址 / 栈指针 | `ra`、`sp` | `$ra`、`$sp` |
| 其他 C 上下文 | `s0`～`s11` | `$s0`～`$s8`、`$fp` |
| 存 / 取 64 位寄存器 | `sd` / `ld` | `st.d` / `ld.d` |
| 按装入的返回地址继续 | `ret` | `jirl $zero, $ra, 0` |

LA 汇编中的核心动作可概括为以下源码摘录（中间保存 / 恢复其他寄存器省略）：

```asm
swtch:
        st.d $ra, $a0, 0
        st.d $sp, $a0, 8
        # 保存其余 callee-saved 寄存器
        ld.d $ra, $a1, 0
        ld.d $sp, $a1, 8
        # 恢复其余 callee-saved 寄存器
        jirl $zero, $ra, 0
```

这里 `$a0` 指向旧 context，`$a1` 指向新 context。装入新 sp 后，CPU 仍是同一个 CPU，
但使用的栈和后续执行位置变了。`swtch` 本身没有负责 ELF 装载，也不直接完成用户态返回。

对应：[RV swtch.S](../../kernel/swtch.S)、[LA swtch.S](../../kernel/arch/loongarch/swtch.S)、
[RV context.h](../../kernel/arch/riscv/context.h)、[LA context.h](../../kernel/arch/loongarch/context.h)。

### 11.3 p->lock 为什么要跨越 swtch

从 scheduler 切到 P 时，P 的状态、执行栈和 CPU 归属正在一起变化。如果在真正切换前
就放开锁，另一个 CPU 可能观察到不完整的交接状态。

因此锁按当前 xv6 协议交接：scheduler 持有 `p->lock` 切入进程；第一次进入时由
`forkret()` 释放，后续恢复则由相应进程路径释放。进程要调用 `sched()` 返回调度器前，
又必须持有 `p->lock` 并先改变 RUNNING 状态；调度器恢复后完成收尾并释放锁。

这不是允许任意跨 CPU 释放自旋锁，而是同一 CPU 上上下文切换的特定协议。

## 12. 第一次调度：为什么从 forkret 开始，什么时候运行 /init

### 12.1 userinit 只是把第一个进程放到起跑线

当前 `userinit()` 的主要动作是：

```c
p = allocproc();
initproc = p;
p->cwd = namei("/");
p->state = RUNNABLE;
release(&p->lock);
```

`allocproc()` 已经准备了 trapframe、用户页表和初始内核 context：

```c
p->context.ra = (uint64)forkret;
p->context.sp = p->kstack + KSTACK_PAGES * PGSIZE;
```

所以首次 `swtch()` 装入这个 context 后，就会从 `forkret` 在进程内核栈上开始执行。
它不是一个已经运行过、现在恢复的旧现场，而是内核主动构造的“第一次运行现场”。

哪个 CPU 第一个抢到这个 RUNNABLE 进程，就由哪个 CPU 执行它。调度门开放以后，
不能保证一定是主核先运行 `/init`。

### 12.2 forkret 才进行需要进程上下文的初始化

第一次 `forkret()` 按以下顺序执行：

```text
释放 scheduler 交接过来的 p->lock
    ↓
fsinit(ROOTDEV)
    ↓
ext4_ro_probe()
    ↓
kexec("/init", ...)
    ↓
arch_user_return()
```

`fsinit` 中的磁盘访问可能需要睡眠和等待中断。到了这里，已有当前进程、进程内核栈
以及可用的 scheduler，才具备阻塞后让其他任务执行的条件。

只读 ext4 探测在这里检查第二盘资源，不等于执行 Linux `mount()`。原生 `/init`
来自当前根文件系统；不能把“能访问 ext4”解释成“启动时执行了 mount 系统调用”。

这个版本没有让 `userinit()` 先放一段 initcode 到用户地址 0 再由它 exec `/init`；
阅读其他 xv6 版本时，需要区分这里实际采用的 `forkret → kexec` 路线。

### 12.3 从内核回用户态：RV 的 sret 与 LA 的 ertn

| 准备 | RV | LA |
| --- | --- | --- |
| 用户入口地址 | 写 `sepc` | 写 `ERA` |
| 返回后的权限 / 中断状态 | 设置 `sstatus.SPP/SPIE` | 设置 `PRMD` 的 PPLV/PIE，当前准备返回 PLV3 |
| 用户页表 | trampoline 路径切换 `satp` | userret 路径切换 `PGDL` 并失效本地 TLB |
| 下次用户异常入口 | `stvec=uservec` 的 trampoline 地址 | `EENTRY=uservec` |
| 最终返回指令 | `sret` | `ertn` |

LA 返回路径还会准备扩展单元状态并恢复用户浮点现场。CPU 进入 PLV3 后执行 `/init`；
其后 `/init` 打开控制台、fork 子进程并 exec `sh`，最终出现 shell 提示符。
到这一步才从“内核能够调度”走到了“用户能输入命令”。

## 13. 启动结束以后，多核怎样继续联动

### 13.1 每核有自己的定时器，只有主核累计全局 ticks

当前量子为 100 ms。每核维护自己的 deadline，定时器到期后进行本核时间记账并设置
下一次 deadline；若当前有进程，异常处理路径可调用 `yield()` 进入调度。

全局 `ticks` 只由 `boot_hartid` 对应 CPU 推进，避免 4 个 CPU 都每次加一而使全局时间
快 4 倍。其他核的本地定时器仍然工作，能够触发自己的调度。

RV 通过 Sstc 或 SBI TIME 编程；LA 从 `rdtime.d` 读恒定计数器，把公共绝对 deadline
转换为当前计数差，写 `TCFG`，并用 `TICLR` 清事件。两者的公共时间含义相同，机器
编程方法不同。

LA 当前使用一次性计时：`TCFG` 的 enable 为 1、periodic 为 0，delta 向上按 4 对齐
且至少为 4。定时器到期后，公共 `boot_clock_tick()` 再安排下一次；不是启动时设置
一个硬件周期后永远不再编程。若处理延迟跨过多个 tick，代码也会计算经过的间隔数。

### 13.2 设备中断到主核，也可以唤醒别的核曾经运行的进程

当前普通设备 IRQ 路由使用 `boot_hartid`：RV 配置主核 PLIC context；LA 通过
PCH PIC / ExtIOI 路由到主核。每核定时器与 IPI 是另外的通知来源。

教学例子：假设这次主核为 CPU0。

```text
CPU1 上的进程 P 发起磁盘请求
    ↓ 请求尚未完成
P 注册等待并睡眠，CPU1 回到 scheduler
    ↓
磁盘完成，中断到主核 CPU0
    ↓
CPU0 的驱动处理完成并 wakeup(P 的等待通道)
    ↓
P 变成 RUNNABLE
    ↓
某个 CPU 下一次扫描时选中 P，继续原来的进程内核调用
```

“某个 CPU”可以是 CPU0、CPU1 或其他核。进程的内核栈属于进程，后续由哪个 CPU
恢复它取决于调度。

当前 `wakeup()` 在锁下清等待通道、更新进程状态，**不发送调度 IPI**。
空闲核依赖中断和后续扫描发现任务，不能把未来更精细的远端唤醒策略写成当前实现。

### 13.3 IPI 用于明确的跨核通知，不能代替共享内存同步

IPI 是一个 CPU 通知另一个 CPU 的中断。例如共享内核页表改变时，可能需要其他核
失效旧 TLB：

| RV | LA |
| --- | --- |
| 调用 SBI RFENCE，由 OpenSBI 协调远端操作与完成 | 在共享内存写请求 sequence/op，IOCSR 发送 IPI，目标执行失效后写 ack |

主核在启动自检阶段就可能发出这些请求，而次核此时还在等待调度门。因此等待循环与
自旋锁空转路径会调用 `arch_tlb_poll()`；LA 可以主动读取请求并完成确认，不必只依赖
普通中断立即被接收。

这也避免“发送方持锁等确认、接收方关中断等同一把锁”的互等。页回收遵守
“撤销映射 → 完成必要失效 → 回收”的 gather 顺序，详见[第 07 讲](07-tlb-reclamation-and-locks.md)。

当前没有 CLONE_VM，同一用户地址空间不同时在多个 CPU 上执行。进程迁移使用地址
空间版本检查及激活时的刷新；共享内核根才向其他 online CPU 发起对应的远端 TLB 同步。
不同用户地址空间通过 `MAP_SHARED` 引用同一物理页时，各自仍持有独立页表；共享页引用
与最终释放由文件映射机制管理，不能将它与“多个 CPU 同时使用同一用户页表”混为一谈。

## 14. 用一次四核启动把所有阶段串起来

以下是 **教学时序**，假设主核 ID 为 0，次核到达顺序为 2、1、3。它不代表日志必须
按该顺序输出；这里也不提供本轮未实际执行的“测试结果”。

| 时刻 | CPU0 | CPU1 / CPU2 / CPU3 | 已经具备的能力 |
| --- | --- | --- | --- |
| T0 | 从平台交接到 `_entry` | 固件 / ROM 等待 | 内核字节已装载到 RAM |
| T1 | 建本核栈，进入 start，清普通 BSS | 尚未进入内核次入口 | 可运行早期 C |
| T2 | 解析 DTB，建立资源及保留区 | 等待 | 知道哪些内存能分配 |
| T3 | 公共初始化、本核 VM/trap/timer、准备首进程 | 等待 | 公共内核对象和首个 RUNNABLE 进程已建立 |
| T4 | ONLINE；发布 core_ready；请求启动其他核 | 陆续执行 `_secondary_entry`，各自建栈 | 次核能够使用已发布的公共对象 |
| T5 | 等 online 位图达到 `1111` | 各自本地初始化、ONLINE、等调度门 | 所有核具备运行内核的本地条件 |
| T6 | 可选自检后开放 scheduler_ready | 观察调度门并继续 | 每核都可以进入 scheduler |
| T7 | 扫描进程表 | 也扫描进程表 | 锁保证首进程只被一个核选中 |
| T8 | 可能空闲，也可能运行首进程 | 某核进入 forkret，完成 fsinit 与 exec | 可以执行 `/init` 和后续 shell |

同一张图在 RV 和 LA 上的主线一致；平台交接、地址模式、异常 / 定时器寄存器、次核
启动手段和 `swtch` 指令各有自己的实现。

## 15. 对照源码阅读时，最容易混淆的地方

| 容易产生的理解 | 当前实现的准确含义 |
| --- | --- |
| `_entry` 就是机器复位的第一条指令 | 它是内核 ELF 入口；前面已有平台装载与交接 |
| LA 的 PLV0 就是 RV 的 M 态代理层 | 当前 LA 内核在 PLV0 工作，没有这层 OpenSBI 代理关系 |
| 高地址内核要求对应大小的物理 RAM | 当前 LA 高地址通过 DMW 对应低物理内存 |
| 主核建了页表，次核就自动能用 | 页表数据共享，但每核还要设置自己的控制寄存器和 TLB 状态 |
| 所有核都要清 BSS / 调用 kinit | 清 BSS 和公共对象初始化只由主核完成 |
| 次核进入 entry 就已 ONLINE | 还要经过 C 交接和本地 VM/trap/timer/IRQ 准备 |
| ONLINE 立刻代表运行用户程序 | 次核还要等 scheduler_ready；调度器还要选中进程 |
| userinit 已经运行了 /init | 它只准备首进程；首次 forkret 才 fsinit / kexec |
| scheduler 使用进程内核栈 | scheduler 使用每 CPU 的启动栈；swtch 后才改用选中进程的内核栈 |
| 第一个进程一定由主核运行 | 调度门开放后，任何核都可能先选中它 |
| 每次 wakeup 都给目标核发 IPI | 当前只是更新共享进程状态；并没有这条普遍的调度 IPI 路径 |
| swtch 完成用户态返回 | swtch 只切 C 内核上下文；用户返回另走 trapframe 和 sret / ertn |

## 16. 建议怎样带着问题读代码

第一遍只跟随主核，不钻入驱动细节：

```text
mk/platform/<架构>-qemu.mk
→ kernel/arch/<架构>/kernel.ld
→ entry.S → start.c
→ kernel/boot/runtime.c 的 boot_primary
→ kernel/main.c
→ kernel/proc.c 的 scheduler
```

第二遍只跟随一个次核：

```text
boot_start_secondaries
→ RV sbi.c / LA platform/.../boot.c 的 arch_start_cpu
→ _secondary_entry → start → boot_secondary
→ kernel_main 次核分支 → boot_cpu_online → boot_wait_scheduler
→ scheduler
```

第三遍看第一次上下文切换：

```text
allocproc 预设 context.ra / context.sp
→ userinit 标记 RUNNABLE
→ scheduler 持锁选中
→ swtch
→ forkret → fsinit → kexec → arch_user_return
→ /init → sh
```

| 本讲主题 | 主要源码 / 补充讲义 |
| --- | --- |
| RV 入口和启动服务 | [entry.S](../../kernel/arch/riscv/entry.S)、[start.c](../../kernel/arch/riscv/start.c)、[sbi.c](../../kernel/arch/riscv/sbi.c) |
| LA 入口与地址窗口 | [entry.S](../../kernel/arch/loongarch/entry.S)、[start.c](../../kernel/arch/loongarch/start.c)、[cpu.h](../../kernel/arch/loongarch/cpu.h) |
| LA QEMU 参数 / 启动 / 定时器 | [平台 boot.c](../../kernel/platform/loongarch/qemu/boot.c) |
| BSS / 资源 / 多核发布 | [runtime.c](../../kernel/boot/runtime.c)、[boot.h](../../kernel/boot/boot.h) |
| 唯一公共初始化顺序 | [main.c](../../kernel/main.c) |
| 本地页表与跨核同步 | [boot/vm.c](../../kernel/boot/vm.c)、[mm.c](../../kernel/mm.c) |
| IRQ 路由 | [irq.c](../../kernel/irq.c)、[RV plic.c](../../kernel/plic.c)、[LA irq.c](../../kernel/platform/loongarch/qemu/irq.c) |
| 调度、首进程与用户 init | [proc.c](../../kernel/proc.c)、[proc.h](../../kernel/proc.h)、[user/init.c](../../user/init.c) |
| 更细的栈和发布解释 | [第 03 讲](03-entry-stack-and-bss.md)、[第 04 讲](04-smp-and-publication.md) |
| 当前支持的硬件 / 固件边界 | [固件与启动契约](../spec/boot-firmware-contract.md) |

这份讲义及本次同步的验证范围是源码、调用关系、地址 / 寄存器配置、图和链接核对；
没有因为文档同步重跑 Docker / QEMU。既有运行证据与复现方法见
[入口验收记录](../spec/firmware-dual-entry-validation.md)，不代表本次同步重新执行了这些测试。
