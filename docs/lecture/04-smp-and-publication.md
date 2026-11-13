# 第 04 讲：让多个 CPU 按顺序加入内核

[课程目录](README.md) · [上一讲](03-entry-stack-and-bss.md) · [下一讲](05-fdt-and-physical-pages.md)

## 1. 多核不是把初始化执行多遍

多个 CPU 可以同时运行不同进程，但空闲页链表、进程表、文件系统状态通常只有一份。
如果三个 CPU 同时执行三次“把所有页加入空闲链表”，同一页就可能被重复分配。
所以要让一个主核初始化公共状态，其余次核只准备自己的本地状态。
SMP 就是多个 CPU 协同使用同一套内核和内存。

## 2. 原来固定 CPU 0，现在记录实际主核

原 `main.c` 使用 `if (cpuid() == 0)` 决定谁做公共初始化。
其余核等待 `started` 标志，然后准备本地 VM/trap/IRQ。

OpenSBI 可以让非零 hart 成为首先进入内核的主核。若仍然等 CPU 0 执行公共初始化，
实际主核可能等待一个还没被请求启动的 CPU，导致无法继续。

当前 [main.c](../../kernel/main.c) 的源码摘录：

```c
if((uint)cpuid()==boot_hartid) {
  /* 公共初始化、省略 */
  boot_start_secondaries();
  /* 可选自检、省略 */
  boot_release_scheduler();
} else {
  kvminithart();trapinithart();platform_irq_init_cpu();
  boot_cpu_online();
  boot_wait_scheduler();
}
scheduler();
```

这里注释是为讲解省略的部分；完整顺序请看源码。`boot_hartid` 保存实际主核 ID，
`cpuid()` 仍然是当前硬件 ID，不是另建的逻辑槽号。

教学例子：4 核、主核 ID 2。公共初始化由 CPU 2 做，次核集合是 0、1、3；
全局时钟也由 CPU 2 推进。主核身份和编号 0 是两件事。

## 3. 两道门各自保证什么

```mermaid
sequenceDiagram
    participant P as 主核
    participant G as 共享状态
    participant S as 次核
    P->>P: 解析资源、建立公共内核对象
    P->>G: release 写 core_ready=1
    P->>S: 请求从次核入口启动
    S->>G: acquire 读 core_ready
    S->>S: 准备本地 VM/trap/timer/IRQ
    S->>G: 发布 ONLINE
    P->>G: 等待所有 CPU ONLINE
    P->>G: release 开放 scheduler_ready
    S->>G: acquire 看到调度门开放
    S->>S: scheduler
```

第一道 `core_ready`：全局对象准备好，次核才可以使用。
第二道 `scheduler_ready`：所有要求的 CPU 都完成本地准备，才允许开始调度进程。

发出了启动请求，只代表“请你开始”，不代表远端已经建立好异常向量和定时器。
两道门把公共准备、远端准备、开始运行三件事分开。

## 4. release/acquire 为什么不是普通赋值

教学场景：主核先写 `memory_list`，后写 `ready=1`；次核看到 `ready=1` 就使用链表。
CPU 和编译器可能重排或延迟内存操作的可见性。需要建立“看见发布标记后，前面的准备也可见”的关系。

当前 [runtime.c](../../kernel/boot/runtime.c) 使用：

```c
__atomic_store_n(&core_ready,1,__ATOMIC_RELEASE);
```

次核对应读取：

```c
if(!__atomic_load_n(&core_ready,__ATOMIC_ACQUIRE))
  boot_panic("secondary before public initialization");
```

可以把 release/acquire 想成配套的交接动作。它们约束内存可见顺序，
但不负责凭空启动 CPU，也不代替设备通知。
当前次核入口发现门没开会报错，而不是把不符合协议的进入顺序无限等下去。

## 5. ONLINE 位图怎样读

`boot_online_mask` 每一位表示对应硬件 ID 是否已经上线：

```text
CPU ID        3 2 1 0
上线位图      0 1 0 1    → CPU 0、2 已上线，二进制 0101 = 0x5
全部 4 核     1 1 1 1    → 0xf
全部 3 核       1 1 1    → 0x7
```

当前代码用 `(1UL << cpu_count)-1` 算期望集合，前提是 ID 连续，且容量在位图范围内。
RV 最大容量 8、LA 最大容量 12，不等于每次都启动这么多核；默认分别是 3、4。

状态也有区别：OFFLINE 表示尚未加入；REQUESTED 表示主核已请求；ENTERED 表示已经进入次核代码；
ONLINE 表示本地准备完成。主核直接 OFFLINE→ONLINE，次核逐步经过另外两个状态。

## 6. 次核是怎样被叫醒的

| 架构 | 具体办法 | 不能误解成什么 |
| --- | --- | --- |
| RV | SBI HSM `hart_start` 指定 `_secondary_entry` | 不是让所有核重新清 BSS |
| LA | 写 IOCSR mailbox，配合 IPI 唤醒等待中的核 | 不是复用 RV SBI 指令 |

IPI 是核间中断，类似 CPU 给另一个 CPU 的通知；mailbox 是传递启动地址或请求的小块寄存器/状态。
这些机制由 [RV sbi.c](../../kernel/arch/riscv/sbi.c) 和
[LA 平台 boot.c](../../kernel/platform/loongarch/qemu/boot.c) 提供。

## 7. 出错为什么不偷偷少开一个核

当前支持严格启动：要求的核没上线，就失败，而不是默默以更少的核继续运行。
正常上线等待上限为 30 秒。发生失败时：

```c
__atomic_store_n(&scheduler_ready,-1,__ATOMIC_RELEASE);
```

`0` 是等候，`1` 是开放，`-1` 是失败。开放门使用原子比较交换，只允许 0→1，
不能让某个迟到路径把 -1 改回成功。

教学例子：CPU 3 启动过慢。主核超时后标记失败；CPU 3 后来醒了，看到失败门就停驻，
不会在其他 CPU 已进入错误处理时独自进入调度器。
自检 `late-cpu` 用 3 秒延迟和 2 秒超时实际覆盖这个场景。

当前不是 CPU 热插拔系统，没有运行中停核再启动、降级、休眠恢复等生命周期。
这些机制的缺席不影响已确认的“一次启动”需求。

## 8. 修改效果与证据

| 原来 | 现在 | 为什么有用 |
| --- | --- | --- |
| CPU 0 是主核 | 独立 `boot_hartid` | 正确接住 OpenSBI 的非零主核 |
| 一个 started 标志 | 资源发布与调度门分开 | 区分全局准备和全部次核完成 |
| 原固定入口等待 | 按固件/平台请求次核 | 符合两架构实际唤醒方式 |
| 原入口没有失败门协议 | 有界等待、失败锁定、迟到停驻 | 避免失败后又继续调度 |

最近已有日志实际出现 RV 主核 ID 1、6、2；不只是设计上允许。
相关测试为 [smoke.py](../../scripts/boot/smoke.py)、[negative.py](../../scripts/boot/negative.py)。
它们核对真实 online 集合和主核 ID，不把“请求发出”算作“启动成功”。
详细契约见 [boot-firmware-contract.md](../spec/boot-firmware-contract.md)。
