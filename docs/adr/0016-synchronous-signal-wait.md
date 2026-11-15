# ADR0016：在既有普通信号模型内实现同步等待

状态：137机制已实现，双架构4CPU专项及相关保基线/两版平台回归通过。137轮原runner当时仍受其他依赖阻塞；后续A+B及278已使static小集合20/20通过，最新结果见[状态表](../spec/official-test-status.md)。
日期：2026-11-15。关联[阶段8](../plans/stage-8-libctest-runner-and-dynamic-entry.md)。

## 背景

原libctest runtest屏蔽并捕获SIGCHLD，fork后调用sigtimedwait等待子事件，再waitpid回收。
阶段8新基线八次原argv均因137 ENOSYS而杀死子进程；参考runner成功仍return1，不能用0作为门槛。
当前已有proc.lock保护的普通pending、siginfo与会清chan的入队唤醒，无需另建信号或调度框架。

## 决策

1. syscall137只扩展普通信号1—31的同步消费；size必须8，KILL/STOP从wanted移除，
   wanted高32—64位明确EOPNOTSUPP。它不提供实时队列、线程共享pending或进程组。
2. 在proc.lock下按pending&wanted选择；先Linux同步故障信号集合4/5/7/8/11/31，再按位序。
   只消费目标pending及其第一份info，不运行其handler，也不消费wait4的独立子状态事件。
3. 检查wanted/其他中断和登记chan在同一锁区间完成；有限等待维持tickslock→proc.lock顺序。
   既有入队在proc.lock下清chan，sleep最后复查chan，避免blocked SIGCHLD落在检查/登记间。
4. 不改变blocked。未预block且仍默认忽略的SIGCHLD可被既有规则丢弃；不能为保留它而改变
   忽略语义。现入队直接唤醒，因此无需复制Linux暂时解除屏蔽/real_blocked的实现模型。
5. timeout=NULL无限，零值轮询。先取已有目标；零轮询无目标优先EAGAIN。其他等待被非目标
   可交付信号打断返回EINTR，不经512/514或SA_RESTART重启；默认终止/STOP仍按真实处置执行。
6. 时间用r_time/实际频率分秒比较，不将任意用户秒数乘成纳秒或加成易溢出的绝对截止。
   tick只用于超时再检查，允许调度晚醒、不提前到期；信号自身直接唤醒，无关唤醒不重置截止。
7. 复用现128字节siginfo wire编码并先清零，输入set/time EFAULT在消费前；info输出失败在消费后。
   这与wait4某些状态事件“copyout成功后消费”不同，不承诺输出EFAULT时信号仍pending。

## 依据与后果

Linux v6.12的next_signal、do_sigtimedwait及syscall入口为契约参考，原文与SHA保存在
`logs/run/stage8-execution-lbiddiym/linux-v6.12-signal.c`及`linux-reference.json`。
F7LY存在pending消费和轮询路径，但原子登记、ABI布局和错误边界不能直接照搬；见
[实现对照](../spec/f7ly-comparison.md)。本项目继续GNU11 C与既有睡眠/锁模型。

选装`linux_timedwaittest`覆盖info字节/边界、同步优先、合并/首sender、登记竞争、blocked与
ignored/caught、EINTR/SA_RESTART、巨大/有限/零/无限超时、SIGCHLD后wait、STOP/致命信号及资源。
首轮231输入快照下，双架构4CPU新137/旧133/signal均真实PASS、launcher0；500ms实测约597ms。
证据`logs/run/stage8-timedwait-probe-4vh4qrc5/verification.json`，原133源码及断言保留。
零轮询与同时非目标pending的精确优先顺序目前为源码核对，不冒充确定性用户交错实测。

原runner首阻塞已解除，但四组static argv仍有真实getrlimit初始化错误，dynamic仍有运行库
路径问题；它们没有因137通过被记为全通过。资源限制与运行库绑定按阶段8具体补充范围决定。
本ADR不授权实现所有其他ENOSYS、增加RAM/盘容量、改变原runner或官方盘。

实现：[linux_signal.c](../../kernel/linux_signal.c)、[头文件](../../kernel/linux_signal.h)、
[分派](../../kernel/syscall.c)、[调用号](../../kernel/syscall.h)；契约见[ABI](../spec/syscall-abi.md)。
