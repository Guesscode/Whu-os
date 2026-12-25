# 第 06 讲：一个地址为什么有多种写法

[课程目录](README.md) · [上一讲](05-fdt-and-physical-pages.md) · [下一讲](07-tlb-reclamation-and-locks.md)

## 1. 从“不同进程都有地址 0x4000”开始

进程 A 和 B 可以都读写自己的 `0x4000`，却不应该因此读到同一份私有数据。
CPU 通过页表，把程序使用的虚拟地址 VA 转换成实际物理地址 PA。
页表由内核管理，MMU 是 CPU 中执行地址翻译和权限检查的部件。

```mermaid
flowchart LR
    A["进程 A：VA 0x4000"] --> TA["A 的页表"]
    B["进程 B：VA 0x4000"] --> TB["B 的页表"]
    TA --> PA["物理页 P"]
    TB --> PB["物理页 Q"]
    K["内核访问物理页 P"] --> KA["内核别名 KVA"]
    KA --> PA
```

KVA 是内核使用的虚拟地址。它也属于虚拟地址，只是为了强调使用者是内核。
物理地址、用户虚拟地址、内核虚拟地址可能数值相同，也可能不同，语义不能混用。

## 2. 原来 RV 常见的数值相等掩盖了区别

在原 RV 内核直接映射的内存范围，KVA 和 PA 数值经常一样。
所以把一个页表项提取出的 PA 强转为指针，看起来就能访问。
LA 的内核却主要使用高地址 DMW 别名，同样写法就不再成立。

当前两架构 [cpu.h](../../kernel/arch/loongarch/cpu.h) 提供转换。LA 源码摘录：

```c
static inline uint64 kva_to_pa(uint64 v) { return v & 0x0000ffffffffffffUL; }
static inline uint64 pa_to_kva(uint64 v) { return (v & 0x0000ffffffffffffUL) | 0x9000000000000000UL; }
```

这是当前受支持地址布局的转换，不是任意平台通用的地址翻译器。
RV 对应函数目前直接返回数值本身。

教学演算，取物理页 `PA=0x00203000`：

```text
RV：KVA = 0x0000000000203000  （只说明转换函数；该数字不代表 RV 的有效 RAM 配置）
LA：KVA = 0x9000000000203000
设备 DMA 使用的 PA = 0x00203000
```

同一物理位置可以有不同访问地址。把 LA 的高地址内核指针直接写进设备 DMA 描述符，
设备不会自动套用 CPU 的 DMW 规则；第 09 讲会接着讲。

## 3. 页表像多级目录，PTE 像目录项

4 KiB 一页，64 位 PTE 每项 8 字节，所以一个页表页能装 `4096/8=512` 项。
每级使用虚拟地址中的 9 位作索引，因为 `2^9=512`。

```text
RV 当前三层：根表 → 中间表 → 叶表 → 物理数据页
LA 当前四层：根表 → 下级表 → 中间表 → 叶表 → 物理数据页
```

这里描述的是当前内核使用的普通页映射，没有实现通用大页。
“叶子”代表一个具体数据页的映射；非叶项指向下一级页表。

原 `walk` 从固定 level=2 向下走；当前 [vm.c](../../kernel/vm.c) 使用架构的 `PTLEVELS`：

```c
for (int level = PTLEVELS - 1; level > 0; level--) {
  pte_t *pte = &pagetable[PX(level, va)];
  if (*pte & PTE_V) {
    if(pte_is_leaf(*pte))panic("walk: large leaf unsupported");
    pagetable = (pagetable_t)pa_to_kva(PTE2PA(*pte));
  } else {
    /* 分配下级页表，省略 */
  }
}
```

`PTE2PA` 取出物理地址，`pa_to_kva` 得到内核能访问的指针。
公共循环不必复制成两份，但每种架构仍须解释自己的 PTE 权限编码。

## 4. “可读、可写、可执行”不能只抄位号

两架构表达页权限的硬件位不同。LA 还使用不能读/不能执行等含义的硬件权限位，
不能简单把 RV 的 R/W/X 数值全部照搬。
当前让架构提供 `pte_leaf`、`pte_is_leaf`、`pte_is_user` 等小接口。

当前 `mappages` 中的真实一行：

```c
*pte = pte_leaf(kva_to_pa(pa),perm);
```

这里变量名仍叫 `pa`，但现有调用约定允许传入内核可访问别名，再在内部转回 PA。
阅读旧 xv6 名字时要看实际实现：当前 `walkaddr()` 返回的也是内核可访问别名，
不是可以不经转换就交给设备的 DMA 地址。

这类保留旧函数名的适配减小了迁移范围，也增加了理解负担；不能只根据函数名判断地址语义。

## 5. 为什么稀疏地址空间需要 walk_span

进程可以保留很大的虚拟范围，真正访问时才分配少量物理页，这叫延迟分配。
想象一本 10 亿页的电子目录，只有第一页和最后一页实际有内容。
复制进程时若每个虚拟页都查一次，绝大多数时间都在确认“这里没有”。

教学演算：一段 1 GiB 的空洞包含 `1 GiB / 4 KiB = 262144` 个页地址。
逐页扫描要做 262144 次尝试。若中间某个高层目录项本来就不存在，
可以一次跳过它覆盖的全部范围。

[vm.c](../../kernel/vm.c) 的 `walk_span()` 源码摘录：

```c
uint64 span=1UL<<(PGSHIFT+9*level);
*next=(va| (span-1))+1;return 0;
```

例如 level=1 时，`span=2^(12+9)=2 MiB`。`next` 指向该子树范围之后的第一个地址。
这是根据页表结构跳过已知空区间，不能把仍存在的映射跳掉。
当前 `uvmcopy` 和 `uvmunmap` 都使用该遍历方式。

## 6. 内核映射也发生变化

| 问题 | 原来 | 现在 |
| --- | --- | --- |
| RAM 映射到哪里结束？ | 固定 PHYSTOP | RV 使用实际资源中的 RAM 范围 |
| 只读数据和可写数据是否分开？ | 原映射相对粗 | RV 显式分开 text、rodata、data 权限 |
| LA 内核高地址如何访问 RAM？ | 没有 LA 端口 | 配置 DMW，并区分 PA/KVA |
| 页表层数和权限解释 | 公共代码固定 RV | 公共遍历加架构编码 |

ELF 的 RX/R/RW 段是装载描述；运行时映射还要看架构配置。
LA 广泛使用 DMW，不代表整个 LA 内核已经实现逐页 W^X。
W^X 的意思是一块区域不同时既可写又可执行，不能把文件段分组直接当作完整运行时保证。

## 7. RV trampoline 为什么要放在两张页表的同一个位置

用户页表与内核页表不同。进入内核时，CPU 需要执行几条代码来保存现场、切换页表；
但执行到一半换了地址翻译，当前下一条指令还必须能被找到。

RV 用 trampoline 这一小页代码作过桥：它在两张页表中具有相同的虚拟位置，
权限是供内核入口使用，并不是任意用户代码都能读写这页。
当前仍沿用 xv6 思路，链接脚本检查它恰好占一页，用户 trapframe 单独存各进程的现场。

```text
用户页表下进入 trampoline
    ↓ 保存用户寄存器、取得内核所需信息
切换到内核页表：trampoline 所在虚拟位置仍有有效代码
    ↓
进入普通内核 trap 处理
```

LA 有自己的 trap/refill/返回指令和 DMW 路径，不能直接用 RV 的 satp/sret 序列。
公共 `arch_user_return()` 将“回到用户态”的职责交给相应实现，原调度器无需复制一份。

## 8. LA 的 TLB refill 为什么多一段汇编

RV 在当前分页配置下由硬件按照 Sv39 规则遍历页表。LA 端口还设置了专门的 TLB refill 入口，
用本架构的目录遍历指令读取页表并填 TLB。
TLB refill 是“缓存没有现成翻译，需要查正式页表”的过程，本身不等于用户访问非法。

[LA trapvec.S](../../kernel/arch/loongarch/trapvec.S) 的源码摘录：

```asm
lddir $t0, $t0, 3
beqz $t0, refill_invalid
addi.d $t0, $t0, -1
```

`lddir` 取得下级目录信息，返回 0 时必须先转去缺目录路径。
不能对 0 减 1 再当有效地址继续走，否则会把正常缺页变成错误的物理内存访问。
代码随后使用 `ldpte/tlbfill` 等指令，缺目录时填无效结果，让普通缺页处理决定延迟分配或报错。
完整执行还依赖 `boot/vm.c` 设置的页表布局寄存器，不只是一段独立汇编。

## 9. 本讲还没解决的一件事

页表是内存中的规则，CPU 还可能缓存旧规则。即使你已经清掉 PTE，
另一个 CPU 也可能暂时持有旧翻译。所以页表修改后还需要 TLB 同步，再回收旧物理页。
这就是下一讲的主题。

相关代码：[vm.c](../../kernel/vm.c)、[RV cpu.h](../../kernel/arch/riscv/cpu.h)、
[LA cpu.h](../../kernel/arch/loongarch/cpu.h)、[boot/vm.c](../../kernel/boot/vm.c)。
相关验证包括 `usertests -q` 中的稀疏内存、fork/exec、lazy 分配测试及二进制检查。
契约见 [固件与启动契约](../spec/boot-firmware-contract.md)。
