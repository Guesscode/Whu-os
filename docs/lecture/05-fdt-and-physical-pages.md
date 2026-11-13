# 第 05 讲：不是每个内存地址都能拿来分配

[课程目录](README.md) · [上一讲](04-smp-and-publication.md) · [下一讲](06-virtual-memory-and-page-tables.md)

## 1. 先理解“一页”是什么

本内核通常以 4096 字节为单位分配物理内存，称为一页。
4096 字节是容量，物理地址则说明它位于机器内存的哪里。
`kalloc()` 返回一页供内核使用，`kfree()` 把合法页面交回分配器。

原实现按固定区间 `[end, PHYSTOP)` 建立空闲页链表。`end` 是内核镜像末尾，
`PHYSTOP` 是写在代码里的上界。在原固定 RV 环境中，这种办法简单。
新增固件占用和 LA 地址布局后，必须先知道真实 RAM 在哪里、哪些范围已经有人使用。

## 2. DTB 是虚拟机交给内核的硬件说明书

FDT 是 Flattened Device Tree，DTB 是它的二进制数据形式。
可以先把它理解成一份树状清单，描述内存、CPU、设备和参数。

教学示意，以下不是可以直接喂给解析器的二进制数据：

```text
根节点
├─ memory：RAM 从哪里开始、多大
├─ cpus：CPU ID、是否启用、timebase 频率
├─ reserved-memory：哪些内存不能分配
└─ chosen：console、命令行、initrd 位置
```

当前解析器只提取实际需要的字段；并不意味着已经支持任意板卡、任意 PCI 拓扑。
RV 从固件参数拿 DTB 地址，LA 在当前 QEMU direct-ELF 契约下使用物理 `0x100000`。

## 3. 为什么解析器有很多边界检查

DTB 是一块字节数据，里面有偏移和长度。假设总长是 100 字节，某个 block 声称从 90 开始长 40，
直接读就越界到 130。内核这时还没有一个成熟进程环境来隔离错误。

[fdt.c](../../kernel/boot/fdt.c) 的真实判断中有：

```c
so > total || structure_size > total - so
```

这里先确认起点不越界，再比较长度是否超过“剩余空间”。
比直接计算 `so+structure_size` 更容易防止无符号加法溢出。
解析器还检查魔数、版本、对齐、字符串终止、嵌套深度、重复属性、容量和区间重叠。

这些检查属于启动时的低频工作，不是每次分配一页都重新扫描 DTB。
解析结果保存在 `boot_info.resources`，后续使用整理好的资源。

DTB 的整数还按大端字节顺序存储，需要明确解码。例如字节 `00 00 10 00`
表示 `0x1000=4096`，不能不管格式就把字节指针强转成本机整数指针。
`be32()` 按规定把各字节左移后组合，让宿主解析器测试与内核解析采用相同含义。

## 4. 用一张内存图解释保留区

![RAM 减去保留区后才能分配](assets/ram-reservations.svg)

教学模型：假设有 16 页 RAM，页号为 0–15：

```text
页号  0  1 | 2  3  4 | 5  6  7 | 8 | 9 10 11 12 13 14 15
用途  固件 | 内核/栈 |   空闲   |DTB|          空闲
```

空闲页只有 `3+7=10` 页，不是 16 页。这个小模型用于演算，
真实内核还要求至少 512 个可用页，不能拿这个容量当可启动 QEMU 配置。

若把第 8 页 DTB 当空闲页分给用户，用户写入就可能毁掉仍保留的启动说明。
若把固件页分掉，SBI 服务可能被破坏。因此“真实存在”与“当前可以分配”是两种条件。

## 5. 当前 kinit 一次做区间减法

```mermaid
flowchart LR
    R["DTB 的真实 RAM 区间"] --> D["减去保留区；向页边界收缩"]
    B["固件 / 内核 / 栈 / DTB / initrd"] --> D
    D --> U["usable 合法页区间"]
    U --> F["一次建立 freelist"]
    F --> A["运行期 kalloc / page_alloc"]
```

保留区若占用一页中的任何几个字节，那一整页都不能交给通用页分配器。
因此保留区向外按页取整，可用区向内取完整页。

[kalloc.c](../../kernel/kalloc.c) 中建立可用区的真实摘录：

```c
first=PGROUNDUP(first); end=PGROUNDDOWN(end);
if(first>=end)return;
```

教学数字：可用字节区间 `[0x1003,0x3fff)` 向内取整后是 `[0x2000,0x3000)`，
只剩一个完整 4 KiB 页。两头不足一页的部分不能作为普通页面交出去。

释放时当前代码检查页对齐、PA/KVA 转换是否合法、是否属于 usable 区间。
它不是承诺实现了所有形式的 double-free 检测；“属于合法区间”也不等于证明“从未重复释放”。

## 6. 新增分配接口解决什么问题

| 接口或选项 | 用法含义 | 当前边界 |
| --- | --- | --- |
| `kalloc()` | 取得普通一页，失败返回空指针 | 默认不保证页内容为零 |
| `page_alloc(0,PAGE_ZERO,&p)` | 取得一页并清零 | 确保不会把旧内容暴露给新使用者 |
| `PAGE_DMA32` | 要求物理地址小于 4 GiB | 不是要求返回的 KVA 数值小于 4 GiB |
| `page_batch_alloc` | 一次锁里摘取多页 | 返回实际取得的页数，可能不足请求数 |
| `order` | 表达页块大小的参数 | 当前只支持 0，即单页；没有高阶分配器 |

教学调用，必须处理实际错误：

```c
void *p = 0;
int rc = page_alloc(0, PAGE_ZERO, &p);
if (rc != 0) {
  // 调用者退出当前操作或回滚，不能使用 p。
} else {
  // 现在才可以使用这页；实际调用者最终需要 page_free(p, 0)。
}
```

原普通 `kalloc/kfree` 的调试填充值改为可选 `PAGE_POISON`。
调试填充帮助暴露错误，却不等于零初始化；需要零页的调用者明确请求 PAGE_ZERO。

## 7. batch 为什么可能更省锁

假设取得再归还 32 页，逐页接口需要 32 次取页锁、32 次还页锁；
批量接口可以取时一次、还时一次。它减少的是锁操作次数，不是把 32 页变成一页。
当前实现把清零放到锁外，使别的 CPU 不必等整批 memset 完成才能分配。

没有实现按 CPU 的私有页缓存。批量微基准有效，也不代表所有旧 `kalloc` 调用都已换成 batch。

## 8. LA 物理地址 0 为什么不是“没有参数”

当前 QEMU 把 LA `-append` 命令行放在物理地址 0，并把这个地址交给内核。
物理地址 0 是一个地址值，不是已经转换好的 C 空指针语义。

[LA 平台 boot.c](../../kernel/platform/loongarch/qemu/boot.c) 的真实代码先转换：

```c
const volatile char *source=(void *)pa_to_kva(a1);
```

再有界复制到命令行缓冲区。首字节 `\0` 才表示空字符串。
不能写 `if (!a1) return;` 就把实际存在的命令行跳过。
PA/KVA 的区别会在下一讲具体演算。

## 9. 这一讲对应的修改与验证

主要文件：[fdt.c](../../kernel/boot/fdt.c)、[boot.h](../../kernel/boot/boot.h)、
[runtime.c](../../kernel/boot/runtime.c)、[kalloc.c](../../kernel/kalloc.c)、[page.h](../../kernel/page.h)。
测试：[fdt-test.py](../../scripts/boot/fdt-test.py) 使用 ASan/UBSan 检查解析边界；
[selftest.c](../../kernel/boot/selftest.c) 验证零页、资源和 DTB 保留；故障组覆盖内存不足和容量错误。
原 DTB 当前永久保留，不存在读完后释放/搬迁的协议。
