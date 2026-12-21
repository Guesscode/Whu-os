# 睡眠锁与等待登记契约

实现：`kernel/sleeplock.c/.h`；等待基础：`proc.c`的sleep_prepare/sleep/wakeup，
interruptible登记：`linux_signal.c`。本契约描述C内核睡眠锁及P3初始futex切片的锁边界。

拥有者字段为64位`owner_cookie`，取自当前task分配期稳定身份；初始化/释放置0，
两种acquire与holdingsleep使用同一cookie。用户TID/TGID不参与拥有者比较，
de_thread改号不能把同一task判为他人，也不能把同TGID的不同task判为拥有者。
组身份与cookie分别持有；cookie不改变等待登记、锁序或唤醒策略。

多核通过内部 spinlock 保护 locked、owner_cookie、waiters 和 wake_pending。单核上持有该 spinlock
期间中断必定关闭，其他任务不能运行。利用这个条件，两种获取入口在锁空闲时可直接
关中断登记 owner_cookie 和 sleep_locks，释放入口在 wake_pending 为零时可在同样的
临界区校验并清除所有权。两条路径都恢复进入前的中断状态，不修改嵌套关中断计数，
临界区内禁止调度。快路径条件不成立时须在原 guard 内重新检查状态。

无竞争获取不登记睡眠；竞争时先
在guard内登记channel，再递增waiters并设置wake_pending，释放guard后sleep。返回先重取guard再递减，
同区间重查locked；interruptible prepare拒绝返回-1，不留下登记计数。内部不可中断获取
保持既有行为，kill不会在这个内核栈帧中跳过撤销登记直接退出。

waiters统计成功prepare到sleep返回并重取guard之间的调用，不只是SLEEPING进程。
提前唤醒或信号已经清除 chan 的任务也可能仍在计数。wake_pending 记录上次广播后
是否有新登记。释放时在 guard 内清除该标记并广播，清除所有匹配的 channel。
等待者需要重新睡眠时必须在 guard 内重新登记，最后一个等待者注销时也清除标记。
外部唤醒可以导致一次保守扫描。没有新登记时，即使已唤醒的等待者还未获得 CPU，
后续释放也无需再次扫描任务表。每个任务最多同时登记一次，编译时检查计数宽度。
锁不承诺FIFO公平。

所有在sleeplock地址上sleep的调用必须经过两个获取入口；不能绕过登记计数直接使用
同一channel。新增等待者也必须保持原guard→proc锁序，不能在持proc锁时反取guard。
合并重复广播只改变没有新登记时的工作量，不改变inode/buffer/OFD/namespace的所有权或引用寿命。

可复现host机制检查为`python3 scripts/test-sleeplock.py`，脚本在规定Docker镜像内编译真实
源文件，host模型边界在报告中保留。当前产品沿用该修复，实际双架构、多核、入口和平台
证据统一见[测试表](official-test-status.md)；决策与F7LY取舍见
[兼容性决策](../adr/0006-linux-compatibility.md)，服务器仍需独立复测。


## futex 等待与生命周期

`kernel/futex.c/.h`使用独立futex锁，实际等待节点保存在每task一页`wait_restart.buffer`中。
WAIT首次登记用可睡眠VM事务稳定映射，短PT锁查key，在PT锁外pin OFD或mm，
再按**VM事务→futex锁→PT锁**复查值并原子入队。WAKE、timer及清TID不等待VM事务；
exec owner持旧VM事务等待peer离场，反向取它会形成死锁。用户物理地址只在PT临界区使用。

WAKE/清TID在futex→PT下选择匹配节点，释放PT后仍持futex锁唤醒；wakeup进入task锁，
因此禁止持task/关系锁反向取futex锁。timer在tickslock外取futex锁。
节点与key pin使排队期间的mm/inode身份不能被回收复用；普通SHARED按原生inode/字节偏移
匹配，不依赖可被discard/munmap回收的物理页号。

EQ513与默认STOP保留节点、队列及原期限；暂停期间唤醒或超时会摘队并保存结果，
ABORT/CONT后领取原结果。真实信号则按ABI返回并清理，不将生命周期请求当作用户EINTR。
统一`linux_wait_reset`在清空保存状态前调用`futex_wait_reset`：取futex锁摘队，
释放该锁后fileclose/mm_put，最后由公共路径释放节点页。该路径须在task/关系/PT锁外，
freeproc与最终上下文释放只检查已无待回收节点，避免锁内可睡眠final put。

参数、时钟与支持边界见[ABI](syscall-abi.md#futex-初始切片)，专项入口见
[负载运行器](workload-probes.md)。C250完整平台发现条件变量回退后，D250已补最小REQUEUE3/131。
REQUEUE先持调用者VM事务预取目标mm/OFD引用，在futex→PT下完成wake前缀和迁移后缀，
只修改当前key/pin；原WAIT参数、channel、bitset和deadline保留。旧pin复制到至多NPROC项
释放表，全部锁外归还；未用目标引用同样锁外归还，不能解锁后访问已可被回收的waiter。
same-key只计数而不换引用。D公共/暂停迁移生命周期、原条件变量窄测与完整平台约定验收
已完成，结果和限制见[测试表E73](official-test-status.md)；robust与完整pthread不在本次最小增补内。
