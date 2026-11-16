# 下一阶段功能规格（目标，尚未实现）

本文定义[ADR 0007](../adr/0007-follow-f7ly-sequence.md)选定路线的验收契约。
当前行为仍以[ABI](syscall-abi.md)、[映射](linux-memory-mapping.md)、
[挂载](mount-resources.md)和[状态表](official-test-status.md)为准。
目标以真实 libc/官方程序的调用参数核对。当前已有基础 `CLONE_VM`、共享
files/fs/sighand，以及独立 clone 子 task 的 `CLONE_SETTLS` 初步支持；完整
线程组、futex 与 robust 仍未实现。不支持的组合保持明确错误。

## 1. 共享资源、线程组与 clone

- `clone(220)` 逐步从独立 mm 的 fork 子集扩展。当前接受 SIGCHLD、
  CHILD_SETTID/CLEARTID、SETTLS、VM、FILES、FS、SIGHAND 的受限组合；
  SIGHAND 要求 VM。`THREAD`/TGID 语义尚未实现。每个 task 有独立内核栈、
  trapframe 和 TID；SETTLS 初始化子 task 的 TP。共享 mm、files、fs、sighand
  分别持引用。
  `getpid` 返回 TGID，`gettid` 返回 TID；睡眠锁仍以唯一 task 身份判定拥有者。
- fd 表内获取 OFD 引用后才解锁；close 先摘槽再释放，最后 put 可睡眠。
  CLOEXEC 属于 fd 槽，偏移与状态属于 OFD。cwd、exe、VMA 和后端对象各持有
  必要引用；线程退出不能提前销毁同组共享资源。
- `clone` 的 parent/child TID、`set_tid_address`、clear child TID、
  单线程退出、`exit_group`、wait、fork 与 exec 的顺序要有真实语义。
  exec 成功时处理其他线程并切换 mm；失败保持旧对象与线程状态。
- 同一 mm 的页表、VMA、brk、ELF/栈状态受统一同步保护。
  任一 CPU 撤销映射后，相关 CPU 确认 TLB 失效才释放物理页。
  用户拷贝、权限变更、fork 与文件映射不能看到已释放对象。

验收：两个 task 共享内存与 fd，独立 TID/TLS 正确；并发 close/dup/read、
fork/exec/exit、坏指针、OOM 和失败回滚无悬挂引用；RV/LA 多核反复运行。

## 2. futex、robust 与取消

- `futex(98)` 首批支持原 libc 实际使用的 WAIT/WAKE 及 PRIVATE 标志。
  WAIT 的用户值比较与入等待队列不能丢唤醒；同一地址在不同 mm 的 key
  必须隔离，共享映射跨进程 key 需有真实后端身份，未实现则明确拒绝。
  超时用规定时钟，信号中断和唤醒返回准确错误；无效地址返回 EFAULT。
- `clear_child_tid` 先清用户地址，再唤醒对应 futex；地址失效不能破坏退出清理。
  `set_robust_list(99)` 的链遍历有长度、用户指针与循环边界；owner 死亡
  设置 OWNER_DIED 并唤醒。取消、detach、once 与普通信号的交互按原用例验收。
- 队列节点与 task/mm 引用覆盖等待、超时、kill、unmap 和退出；不以周期轮询或
  固定成功返回替代等待/唤醒。若原调用需要 REQUEUE/PI 等额外操作，先列调用
  与原断言，再分批扩展。

验收：原 libctest 的 create/join、mutex、cond、sem、robust、cancel 身份逐项
通过；受控交错覆盖“比较后、入队前”、超时与唤醒同时发生、地址重用和线程退出。

## 3. 文件接口补齐

现有 `pread64(67)`、`readv(65)`、`writev(66)`、原生 rename 保留并回归。
新增 `pwrite64(68)`、`ftruncate(46)`/`truncate(45)`、`fsync(82)`/
`fdatasync(83)` 仅在对应后端具备语义时开放：

- 定位写不改变共享 OFD 偏移；append 的 EOF 选择与写入在同一对象锁内完成。
  短写报告真实前缀，坏用户地址不能把未复制的数据写入文件。
- 截断更改真实文件大小，扩展形成零洞；映射期间的收缩若尚未实现 PTE
  撤销、跨核失效与 EOF 规则，则返回 EBUSY。只读后端返回 EROFS。
- 同步成功必须覆盖后端缓存与块设备 flush 所要求的范围；若设备不提供
  可验证的持久化能力，返回不支持错误，不能把普通 write 完成当作 fsync。
- 目录 fd、cwd、打开后 unlink、rename 后旧 fd、软硬链接和跨后端 EXDEV
  使用真实对象身份。不同后端不静默回退到被覆盖目录。

验收：dup/fork 共享位置、定位写不变位置、短写/ENOSPC/EFAULT、重启读回、
并发追加、unlink/rename 旧 fd、跨挂载错误、同步故障传播。

## 4. 上游 lwext4 可写后端

固定上游 C 版提交、SHA、许可与本地改动；只从源码离线构建。
在同一辅助盘新增 p3，保留 p1 原生、p2 FAT 和官方盘只读身份。
块回调按真实 slice 边界和 512 字节 sector 验证，内核缓冲有界；
未知 ext4 特性、脏日志或不支持的恢复状态在挂载前拒绝。

挂载实例与 inode 组成对象身份。打开后删除保持对象到最后引用，路径名称可复用；
库若不提供该语义，适配层必须补齐并验收。卸载先阻止新引用，检查 fd、cwd、
exe、VMA 和进行中 I/O，完成真实同步后撤销路由；失败保留可诊断状态。
可写 mmap/exec 在文件锁、写入互斥、脏页与 EOF 规则验收前不开放。

验收：私有镜像 4 MiB 文件与两份 8000 KiB 文件并存且逐字节可核对；
长名称、目录、链接、rename、截断、空间耗尽、I/O 故障、卸载、重启与双架构
真实 virtio 适配。宿主后端测试不等于 guest 集成通过。

## 5. 原负载与 socket 后续

先保持 basic、BusyBox、Lua 及完整 libctest 原脚本、原输入、有效断言与时间上限。
libcbench 可在当前文件系统下先运行以定位非 FS 缺口；iozone/lmbench/UnixBench
需可写容量、脚本工作目录、执行文件/相对资源及必要进程间同步逐项满足后运行。
不因一个工具启动就计整组通过。glibc 的 locale/库资源差异单独分类。

本机 IPv4 回环 socket 在上述共享 fd/等待生命周期稳定后单列：UDP 传输与
TCP listen/connect/accept/收发/关闭、NONBLOCK、poll、信号和资源耗尽必须
真实工作。首批不承诺外部网络、路由或完整 socket API；具体调用按原
functional/socket 程序取证后写入其独立规格。
