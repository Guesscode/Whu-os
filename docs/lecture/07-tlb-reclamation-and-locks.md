# 第 07 讲：删掉地址映射，为什么还不能马上还内存

[课程目录](README.md) · [上一讲](06-virtual-memory-and-page-tables.md) · [下一讲](08-interrupts-and-time.md)

## 1. TLB 是 CPU 的翻译速记本

每次访存都查好几级页表很慢，所以 CPU 用 TLB 缓存最近的“虚拟页→物理页”结果。
页表是正式规则，TLB 是缓存副本。修改规则后，缓存不一定自动立即忘掉旧结果。

教学例子：CPU B 的 TLB 记着 `VA 0x4000 → 物理页 P`。
CPU A 删除该映射并立刻把 P 分配给文件系统。若 B 仍能用旧缓存写 P，就会破坏文件系统的数据。
这解释了“释放一页”除了操作空闲链表，还必须处理旧使用者的访问资格。

## 2. 正确顺序：撤销规则、完成同步、再回收

![失效完成前不能复用页面](assets/tlb-free-order.svg)

```mermaid
sequenceDiagram
    participant A as 修改映射的 CPU
    participant B as 相关远端 CPU
    participant P as 页分配器
    A->>A: 清 PTE，发布内存写入
    A->>A: 本地 TLB 失效
    A->>B: 如有需要，请求远端失效
    B->>B: 执行相应屏障/失效
    B-->>A: 完成确认
    A->>P: 归还物理页
```

这里用共享内核映射说明远端同步，不代表每次解除一个用户页都向所有 CPU 发 IPI。
当前不支持 CLONE_VM，同一用户地址空间不能同时在两个 CPU 执行。
非当前用户页表在下次激活时保守失效，共享内核页表则需要同步其他在线 CPU。

## 3. gather 是“等手续完成再一起归还”的暂存篮

原 `uvmunmap()` 的循环直接释放物理页并清 PTE，没有明确的 gather 协议。
现在先清映射，把待回收页收集起来，完成必要失效后才真正归还。

[vm.c](../../kernel/vm.c) 的真实循环片段：

```c
uint64 pa = PTE2PA(*pte);
*pte = 0;
tlb_gather_add(&gather,a,pa,do_free);
```

循环完成后执行 `tlb_gather_finish()`。
[mm.c](../../kernel/mm.c) 中的关键顺序是：

```c
if(p && p->pagetable==g->root)tlb_flush_mm_range(&p->mm,g->first,g->end-g->first);
else arch_tlb_flush(g->root,g->first,g->end-g->first);
// 所有相关 CPU 确认后才能归还页面。
for(uint i=0;i<g->count;i++)kfree(g->retired[i]);
```

假设解除 3 个相邻页面，可以合并成一段失效范围，再归还这 3 页。
当前暂存最多 32 个待释放页，装满就先完成这一批，不能覆盖尚未同步完的旧记录。
`do_free=0` 的解除映射也仍须处理失效，只是不把物理页交回分配器。

## 4. active、generation、seen 分别记录什么

当前 `proc` 增加 `aspace mm`。aspace 是 address space，意为地址空间。

| 字段 | 直观含义 |
| --- | --- |
| root | 这本页表目录的根地址 |
| active | 哪个 CPU 正在执行这个地址空间 |
| generation | 当前规则版本号 |
| seen[cpu] | 该 CPU 上次已处理到哪个版本 |

教学例子：版本从 5 变为 6，CPU 2 的 seen 还是 5。
下次进入该地址空间时发现版本不同，先失效本地缓存，再把 seen 更新到 6。
这不是给页表分配了硬件 ASID 标签；当前 ASID 仍为 0，切换根仍要执行必要刷新。

当前 `aspace_enter()` 还检查 active 不得出现另一个执行 CPU，
防止不支持共享执行的实现被当成完整多线程地址空间系统使用。
`proc.c` 在调度进出时跟踪，`exec.c` 在替换页表时切换相应状态。

## 5. RV 和 LA 分别怎样做远端同步

RV 使用已确认固件支持的 SBI RFENCE，按在线硬件 ID 组成 mask 请求固件完成远端操作。
调用返回的错误必须检查，不是发出一个通知就假定远端已完成。

LA 使用 `sequence/ack` 邮箱和 IOCSR IPI：发送者发布请求，接收者完成失效后发布确认。
序列号让发送者知道确认属于哪一次请求，而不是误把上一次的 ack 当成当前完成。

```text
请求 sequence=10，ack=9  → 第 10 次还没完成
请求 sequence=10，ack=10 → 第 10 次已确认
```

普通 IPI 是通知，TLB 失效是具体工作，二者不是同义词。
没有同步请求的通知，不需要无理由刷新整个 TLB。
实现位于 [boot/vm.c](../../kernel/boot/vm.c)。

## 6. 为什么 spinlock 的空转循环变复杂了

自旋锁是拿不到锁时在 CPU 上重复尝试的短时锁。内核常在关中断状态使用它，
避免同一 CPU 被中断处理程序打断后又争用同一把锁。

设想 A 持有某把锁并等待 B 的同步确认；B 关着 IRQ，正在空转等待 A 的锁。
若 B 只能通过中断进入处理程序，B 不会处理请求，A 不会放锁，二者互等。

当前 [spinlock.c](../../kernel/spinlock.c) 将：

```c
while (__atomic_exchange_n(&lk->locked, 1, __ATOMIC_ACQUIRE) != 0)
  ;
```

改为：

```c
while (__atomic_exchange_n(&lk->locked, 1, __ATOMIC_ACQUIRE) != 0)
  arch_tlb_poll();
```

poll 表示主动查看并处理同步请求。接收侧只做本地屏障、写 ack，
不再获取 mm、调度或分配器锁，避免确认动作依赖当前等不到的锁。
这不是让等待者去执行普通进程调度，也不是允许重复获取同一锁。

`push_off()` 同时改用 `arch_irq_save()` 保存并关闭本地 IRQ，
把 RV/LA 寄存器差异放到架构实现。它没有自动锁住其他 CPU。
睡眠锁的算法仍没变，和第 02 讲相对应。

## 7. 指令缓存也需要考虑

加载程序时，内核把新指令写入内存。但 CPU 的取指路径可能保留旧指令状态。
`exec.c` 在提交新用户镜像前调用 `arch_icache_sync()`，让将执行它的 CPU 看到正确代码。
TLB 缓存地址翻译，指令缓存缓存指令内容；二者处理的对象不同。

## 8. 原来与现在的实际效果

| 原来 | 现在 | 意义 |
| --- | --- | --- |
| 原实现没有显式回收篮 | gather 后失效，再释放 | 页面复用有明确安全顺序 |
| 主要依靠原 RV 切换路径 | 明确两架构的本地/远端服务 | LA 也能正确同步 |
| 自旋空循环 | 等待时主动处理同步请求 | 避免关 IRQ 等锁与确认互相卡住 |
| 进程只保存页表根等状态 | 增加 mm 活跃/版本记录 | 跟踪当前实际支持的执行模型 |

这些机制首先解决正确性，不是证明“比 F7LY 更快”。目前没有共享 mm 多线程、ASID 标签分配或按核页缓存。
相关验证为服务自检、多核 `usertests -q`、fork/exec/内存回收和严格故障组；
不能把一次压力通过理解成证明不存在任何并发错误。
设计约束见 [固件与启动契约](../spec/boot-firmware-contract.md)。
