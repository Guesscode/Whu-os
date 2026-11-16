# 睡眠锁与等待登记契约

实现：`kernel/sleeplock.c/.h`；等待基础：`proc.c`的sleep_prepare/sleep/wakeup，
interruptible登记：`linux_signal.c`。本契约描述当前C内核锁，不是Linux futex或共享mm线程。

拥有者字段为64位`owner_cookie`，取自当前task分配期稳定身份；初始化/释放置0，
两种acquire与holdingsleep使用同一cookie。用户TID/TGID不参与拥有者比较，
未来de_thread改号不能把同一task判为他人，也不能把同PID的不同task判为拥有者。
当前每个task仍只有单成员组；cookie不改变等待登记、锁序或唤醒策略。

每个锁的locked、owner_cookie、waiters均由内部spinlock保护。无竞争获取不登记睡眠；竞争时先
在guard内登记channel，再递增waiters，释放guard后sleep。返回先重取guard再递减，
同区间重查locked；interruptible prepare拒绝返回-1，不留下登记计数。内部不可中断获取
保持既有行为，kill不会在这个内核栈帧中跳过撤销登记直接退出。

waiters统计成功prepare到sleep返回并重取guard之间的调用，不只是SLEEPING进程。
提前wakeup或信号已清chan、尚未实际睡下或已经runnable的调用仍计数，因此允许保守
多扫，不能漏掉需要唤醒的登记。释放在guard内清所有者，仅waiters非零才调用原wakeup；
后者继续清所有匹配channel，并由原scheduler安排运行。锁不承诺FIFO公平。

所有在sleeplock地址上sleep的调用必须经过两个获取入口；不能绕过登记计数直接使用
同一channel。新增等待者也必须保持原guard→proc锁序，不能在持proc锁时反取guard。
省去扫描只改变无等待者时的工作量，不改变inode/buffer/OFD/namespace的所有权或引用寿命。

可复现host机制检查为`python3 scripts/test-sleeplock.py`，脚本在规定Docker镜像内编译真实
源文件，host模型边界在报告中保留。当前产品沿用该修复，实际双架构、多核、入口和平台
证据统一见[测试表](official-test-status.md)；决策与F7LY取舍见
[兼容性决策](../adr/0006-linux-compatibility.md)，服务器仍需独立复测。
