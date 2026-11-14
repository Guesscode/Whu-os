# 第 09 讲：磁盘读取如何跨越两种机器

[课程目录](README.md) · [上一讲](08-interrupts-and-time.md) · [下一讲](10-elf-syscalls-and-statx.md)

## 1. 从 read() 到真正的数据传输

文件系统说“读第几个块”，并不知道设备通知寄存器在哪。
块驱动负责组织请求；传输层负责找到设备寄存器、协商功能、配置队列和通知。
VirtIO 是虚拟设备与驱动之间的一套协议，不等于某一种 CPU 指令集。

![公共队列与两种平台传输](assets/virtio-flow.svg)

原 `virtio_disk.c` 和 `virtio_ro.c` 都直接操作 RV QEMU 的 VirtIO MMIO 寄存器。
LA QEMU 的磁盘呈现为 PCI 设备，所以不能把原地址换个常量就认为完成端口。

## 2. 这次抽出来的接口很窄

[virtio_transport.h](../../kernel/platform/virtio_transport.h) 的源码摘录：

```c
int vt_open(struct virtio_transport *,uint,int);
int vt_queue(struct virtio_transport *,uint64,uint64,uint64,uint16);
void vt_ready(struct virtio_transport *);
void vt_notify(struct virtio_transport *);
uint vt_ack(struct virtio_transport *);
void vt_reset(struct virtio_transport *);
```

你可以依次理解为：打开设备、给设备队列地址、标记准备好、通知有新请求、确认中断、复位。
上层不再每次判断是 RV MMIO 还是 LA PCI；构建时只链接当前平台那一份 `vt_*` 实现。

| 平台 | 启动时做的不同工作 |
| --- | --- |
| RV QEMU | 按 MMIO 版本使用 legacy PFN/连续队列或 modern 队列地址寄存器 |
| LA QEMU | 经 PCI ECAM 找设备，读取 BAR 与 VirtIO capability，取得队列/通知等寄存器地址 |

BAR 描述设备的寄存器窗口；capability 告诉驱动某种设备能力与寄存器区域在哪里。
当前只实现已需的 PCI/VirtIO 路径和 INTx，没有新增通用 PCI 全功能框架或 MSI-X。

## 3. 队列为何有三个部分

VirtIO 块请求常用描述符链：请求头、数据缓冲、状态字节。
描述符不是数据本身，而是“数据在哪、长度多少、设备能不能写”的说明。

```mermaid
flowchart LR
    H["描述符 0：操作类型与扇区号"] --> B["描述符 1：数据地址与长度"]
    B --> S["描述符 2：完成状态字节"]
    A["avail：驱动发布请求编号"] --> H
    S --> U["used：设备发布完成编号/长度"]
```

读磁盘时，设备往数据缓冲写；写磁盘时，设备从缓冲读。
所以 `VRING_DESC_F_WRITE` 表示“允许设备写这段内存”，不是“这是一个写磁盘请求”。

教学例子：读扇区 100 的 512 字节。
驱动填写读操作和 sector=100，给一块 512 字节数据缓冲，再给一个状态字节。
发布到 avail 并通知；设备把数据写完，发布 used 和状态，驱动才让等待者继续。

## 4. DMA 为什么必须用 PA

DMA 是设备直接访问内存，避免让 CPU 一字节一字节搬数据。
设备读取队列里的地址时，不会使用当前进程页表，也不会自动理解 LA 的内核 DMW 高地址。

原代码直接把内核指针转整数填描述符，RV 数值相等时可以工作；LA 上就会给设备错误地址。
当前 [virtio_disk.c](../../kernel/virtio_disk.c) 的真实代码：

```c
disk.desc[idx[1]].addr = kva_to_pa((uint64)b->data);
disk.desc[idx[1]].len = BSIZE;
```

教学演算：CPU 持有缓冲 KVA `0x9000000000400000`，对应 PA `0x400000`。
CPU 访问使用前者；描述符交给设备使用后者。少掉转换会影响真实读写正确性。
队列页、请求头、状态缓冲也要转换，不能只改数据页的一处。

## 5. 为什么填完队列还要 io_fence

通知设备前，必须先让请求内容与 avail 更新按要求可见。
否则设备可能先看到“有新请求”，却读到还没发布完整的描述符。

当前代码中的关键次序：

```c
io_fence();
disk.avail->idx += 1;
io_fence();
vt_notify(&disk.transport);
```

这里省略了之前填写 ring 和描述符的部分。屏障保证可见顺序，
它不是等待磁盘完成；完成还要靠 used 状态和正常驱动的中断唤醒路径。

## 6. 为什么有普通盘和只读盘两套上层

| 驱动 | 用途 | 当前处理方式 |
| --- | --- | --- |
| `virtio_disk.c` | xv6 原生可写文件系统 | 保留原异步队列、等待与完成唤醒 |
| `virtio_ro.c` | 官方 ext4 测试盘 | 保持只读、单请求、bounce 缓冲和严格完成检查 |

bounce 缓冲是驱动控制的中转页：设备先写到这页，检查成功后再复制给调用者。
只读盘当前主要通过轮询 used 完成，等待时 yield；不能把它也说成与原生盘相同的中断完成模型。
注册的只读 IRQ handler 负责确认中断状态。

这两套上层职责不同，不强行合成同一种队列；共用的是底层 transport。
原先的只读 ext4 功能也不是本次新发明，本次让它能从两种机器的磁盘路径读到数据。

## 7. 完成状态为什么不能只看“有结果了”

只读读一个扇区时，设备可写的总长度为 `512+1=513` 字节，包括数据和状态字节。
驱动还要确认完成 ID 正确、used 增量正确、status=0。长度或 ID 异常代表协议/设备出错。

[virtio_ro.c](../../kernel/virtio_ro.c) 的真实检查：

```c
if ((uint16)(ro.used->idx - ro.used_idx) != 1 || id != 0 ||
    len != RO_SECTOR_SIZE + 1 || status != 0)
  goto fail;
```

当前超时按 `clock_frequency()*2` 计算两秒，失败后停用并复位设备。
不把旧缓冲内容当成“这次读成功”。缺少第二块测试盘不阻止原生 shell 启动。

## 8. “只读”有多层保护

驱动只发读请求，设备若宣告 RO 则协商该能力，但不再要求设备必须宣告 RO。
日常运行器以 `readonly=on` 接入官方盘；平台复现用只读源卷与 snapshot，
同时保留平台所用的可写设备特征，验证软件只读路径。详见[提交契约](../spec/platform-submission.md)。
运行器比较宿主和容器内测试前后散列，确认没有改官方盘。
原生可写层使用快照，其写入不等于官方 ext4 已经变成可写文件系统。

尚无通用 overlay copy-up、白化、完整 mount，也没有因为统一 transport 就补齐这些功能。
白化是联合文件系统用来表示“下层文件已被隐藏/删除”的记录机制，这里仅帮助理解未支持范围。

## 9. 变化的作用与验证

这次将“队列怎么表达请求”与“平台怎样访问设备”分开，并补齐 PA/DMA 和错误处理。
它保留已有队列算法，避免复制两套文件系统和驱动业务逻辑。

源码：[RV transport](../../kernel/platform/riscv/qemu/virtio.c)、
[LA transport](../../kernel/platform/loongarch/qemu/virtio.c)、[IRQ 注册](../../kernel/irq.c)。
已有验证包括原生快速测试和双架构官方 basic；
RO 故障注入/构建切换专项未列入当前合并候选的独立验收，不能仅因脚本适配路径就标记通过。
映射见 [固件与启动契约](../spec/boot-firmware-contract.md)。
