# 第 08 讲：设备怎样通知 CPU，CPU 怎样计算时间

[课程目录](README.md) · [上一讲](07-tlb-reclamation-and-locks.md) · [下一讲](09-virtio-and-dma.md)

## 1. 中断像门铃，异常像当前操作出了状况

磁盘读完、键盘有输入、定时器到点，通常通过中断异步通知 CPU。
当前指令缺页、非法指令等则是同步异常。内核必须分清“设备来通知”和“某条指令需要处理”。
trap 是进入处理入口的统称，不能看到 trap 就理解成系统崩溃；系统调用也通过受控陷入执行。

```mermaid
flowchart LR
    D["UART / 磁盘设备"] --> IC["中断控制器"]
    IC --> T["架构 trap：确认事件类别"]
    T --> ID["取得 IRQ 源编号"]
    ID --> O["owner 表"]
    O --> H["对应设备 handler"]
    H --> C["确认/完成，允许后续通知"]
```

IRQ 编号用来标识通知源，不是进程 PID，也不是 CPU ID。

## 2. 原来根据编号猜设备，现在驱动登记处理者

原 RV `trap.c` 按 `UART0_IRQ`、`VIRTIO0_IRQ` 分支，直接调用对应驱动。
现在通过 [irq.c](../../kernel/irq.c) 的 `irq_register/irq_dispatch` 维护固定 owner 表。

当前分派核心源码：

```c
for(uint i=0;i<4 && owners[source][i].handler;i++)
  owners[source][i].handler(owners[source][i].context);
```

每个源最多 4 个 owner。LA PCI INTx 可能让多个设备共用一条中断线，
所以不能认为一个 IRQ 只属于一个设备；各 handler 应处理自己的设备状态。
启动时注册，系统已有 CPU ONLINE 后禁止继续注册，避免引入运行期注册并发机制。

教学例子：两块 PCI 磁盘共用 IRQ 16。IRQ 16 来了，公共层依次调用两者的 handler，
不能只凭编号就永远认定是第一块盘。

RV 控制器是 PLIC。一个 CPU 对应哪个 S 态 context，要读取 DTB 中的实际上下文编号；
它不一定等于 CPU ID，也不能随意按数组下标推算。
LA 则有自己的 IOCSR/ExtIOI/PCH 控制链，设备路由到实际主核。

## 3. LA 为什么只读一次 ESTAT

ESTAT 是 LA 记录异常类型和中断 pending 的状态寄存器。
读取两次可能得到两个时刻的现场：第一次设备还在请求，第二次请求已被撤销。
把这两个时刻混成同一个事件，可能误把正常中断当故障。

当前 [LA trap.c](../../kernel/arch/loongarch/trap.c) 先读取一次 `status=la_estat()`，
再把这一份快照传给分类函数。核心规则如下，属教学归纳：

```text
ECODE != 0 → 按同步异常/系统调用处理，不能被同时 pending 的中断掩盖
ECODE == 0 → 本次是异步中断，即使 pending 已撤销也安全返回
```

教学例子：CPU 接到串口中断，另一个 CPU 恰好写串口，使请求撤销。
本 CPU 开始处理时 pending 已空，这仍然不该触发“未知同步异常”panic。
反过来，一条非法指令恰好遇到 timer pending，也不能把非法指令吞掉。

平台 IRQ 处理中还调整了父级 pending 的确认顺序，避免处理函数唤醒其他 CPU 后产生的新事件被晚来的清除覆盖。
这些都是当前保留的真实问题修复，不是只为未来设备预留的框架。

## 4. timer 是闹钟，计数器是秒表，RTC 是日期钟

| 机制 | 解决的问题 | 例子 |
| --- | --- | --- |
| 硬件计数器 | 已经过了多少个计数单位？ | `r_time()` |
| 定时器 | 到某个时刻请触发中断 | 下一次 100 ms 调度节拍 |
| monotonic 时间 | 适合测持续时长的时间值 | 计算一次系统调用花多久 |
| realtime 墙钟 | 现在是 Unix 时间的哪一刻？ | `gettimeofday` |

读计数器本身不等于设置定时器，设置定时器也不等于读真实日期。

## 5. 从“固定 10 MHz”改成按实际频率换算

频率 `hz` 表示一秒有多少个计数。10 MHz 是每秒 10,000,000 次。

```text
频率 10 MHz：2,000,000 ticks / 10,000,000 = 0.2 秒
频率 100 MHz：2,000,000 ticks / 100,000,000 = 0.02 秒
```

同一个计数值，在不同频率下不代表相同秒数。
原 `sysproc.c` 的一些路径使用固定乘数/除数，现在调用公共频率换算接口。
RV 频率来自 DTB timebase，LA 来自 CPUCFG。

这里的硬件 counter ticks 与内核全局变量 `ticks` 还不同：
前者按高频计数器增长，后者以约 100 ms 的内核节拍累计。
`clock_tick_interval()` 用频率除以 10，保持原来的 100 ms 语义。

## 6. Sstc 原来就有，新增的是安全选择与回退

原内核在 M 态打开 Sstc，然后 S 态直接写 `stimecmp`。
现在许可由 OpenSBI 控制，S 态不能自行写 M CSR 强行打开。
当前每核进行受控探测：auto 模式能用 Sstc 就直接设置，否则走 SBI TIME。

[RV timer.c](../../kernel/arch/riscv/timer.c) 源码摘录：

```c
cpu->timer_backend=(mode!=1 && sstc)?2:1;
```

设置截止时刻的两条路径：

```c
if(cpu->timer_backend==2)asm volatile("csrw 0x14d, %0" :: "r"(deadline) : "memory");
else if(sbi_set_timer(deadline))boot_panic("SBI set_timer failed");
```

强制 `sstc` 但不可访问会明确失败；LA 使用 TCFG/TICLR 本地机制，不接受 RV 专用 timer 后端参数。
这不是把所有定时器操作都变成固件调用，也不是首次给原 RV 增加 Sstc。

## 7. 中断迟到了，如何避免时钟越来越慢

教学假设：预定 deadline=100 ms，每隔 100 ms 一次，却到 350 ms 才开始处理。
若只做 `ticks++`，就漏掉了 200、300 ms 的节拍；若下一次设成“现在+100”，还会不断漂移。

当前 [clock.c](../../kernel/boot/clock.c) 按绝对 deadline 补算：

```c
uint64 elapsed=now>=deadlines[slot]?(now-deadlines[slot])/interval+1:0;
deadlines[slot]+=elapsed*interval;
```

例子里 elapsed=`(350-100)/100+1=3`，下一次 deadline 为 400 ms。
实际代码还维护进程时间和唤醒。全局 `ticks` 只由 `boot_hartid` 推进，
不是每个 CPU 都加一次，也不固定由 CPU 0 推进。

## 8. 墙钟怎样得到日期

[realtime.c](../../kernel/boot/realtime.c) 启动时从 RV goldfish RTC 或 LA LS7A RTC 取得 Unix 时间基准，
记录当时计数器。之后用“基准日期时间 + 计数器增量”得到 realtime。
来源无效或溢出会返回错误，不用固定假日期冒充成功。
当前没有因此实现完整 NTP 校时或复杂 suspend/resume 时间维护。

## 9. 怎么验证这一讲

原来固定 RV 的设备分支、context 和时间假设，现在成为 owner 注册、平台控制器和按频率换算。
测试包括服务自检的 IRQ 分类、IPI、时钟、RV Sstc 开启/禁用矩阵、LA 多核压力和真实 basic 时间测例。
相关文件：[irq.c](../../kernel/irq.c)、[plic.c](../../kernel/plic.c)、
[LA irq.c](../../kernel/platform/loongarch/qemu/irq.c)、[sysproc.c](../../kernel/sysproc.c)。
接口说明见 [固件契约](../spec/boot-firmware-contract.md)。
