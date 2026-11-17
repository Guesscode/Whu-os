# 第 21 讲：从 libctest 走向线程与可写文件系统

[讲义目录](README.md) · [上一篇：libctest 与完整提交](20-libctest-and-online-feedback.md)

本讲解释[ADR 0007](../adr/0007-follow-f7ly-sequence.md)为什么选择当前的后续顺序。
`pread`、rename、共享mm、clone、sighand与TLS已有实现；P2线程组及真正并行已完成约定验收。
PR #8已补初始futex等待/唤醒及最小REQUEUE，D完成专项和完整平台约定验收；
初稿C曾有旧PASS回退，失败记录与D修复结果分别保留。
robust、取消和lwext4可写后端仍是待审阅后续目标。
最新官方成绩只查[状态表](../spec/official-test-status.md)。

## 1. libctest 是什么，为什么适合当路标

libc 是 C 运行库。`strlen` 一类函数可以只在用户态运行；`fopen`、
`pthread_create`、`clock_gettime` 等函数会调用内核。libctest 用许多小程序
检查运行库的行为，也会间接暴露内核 ABI 缺口。它不是单个“文件系统测试”。

本项目的原始链路是同 libc 的 BusyBox ash 运行原脚本，先 static 后 dynamic，
每组合 107+110 个盘内身份，由原 `runtest.exe` 启动、计时、发信号和回收。
完整调用链及当前结果见[第 20 讲](20-libctest-and-online-feedback.md)与
[运行契约](../spec/workload-probes.md)。一个测例在进入其主体前就可能被动态
装载器、shell、信号等待或文件打开挡住，因此要看失败发生在哪一层。

举例：`pthread_create` 最终可能要求内核创建共享地址空间的 task；
`pthread_join` 需要等待另一个 task 清除地址并唤醒。只给 `clone` 返回新编号，
或者只给 `futex` 返回 0，用户态依然无法正确共享和等待。

## 2. futex 是怎样让线程等待的

futex 可理解为“用户地址上的等待队列”。无竞争时，用户态通过原子指令改锁变量，
通常不进内核；竞争时，线程请求内核：**如果这个地址的值仍等于预期值，就睡下；
有人释放锁时，唤醒这里的等待者。**

```text
线程 A：读取锁值 1 → futex WAIT(addr, 1) → 内核原子核对并登记等待
线程 B：将锁值改为 0 → futex WAKE(addr, 1) → A 重新尝试取得锁
```

“核对并登记”不能拆成两个无保护步骤。若 B 恰好在核对之后、登记之前唤醒，
A 可能永远睡下去。这叫丢失唤醒。地址本身也不足以标识等待对象：两个进程都
可能使用相同虚拟地址，但各自映射不同内存；key 还要包含相应 mm 或共享对象身份。
超时、信号、退出和 unmap 会同时影响等待对象，因此等待者必须保留足够引用，
每条最终结束路径都要完成一次清理。

当前 [sysproc.c](../../kernel/sysproc.c) 的 `clone` 接受受限的
`CLONE_VM/FILES/FS/SIGHAND/THREAD`、parent/child-TID生命周期flag和`CLONE_SETTLS`。
`set_tid_address` 登记清理地址，退出在旧mm仍有其他使用者时清4字节并唤醒等待者；
futex98现已分派WAIT/WAKE与两个BITSET操作。这接上了初始等待链，但完整pthread仍需
robust和取消。D已补最小REQUEUE3/131并完成相关专项及完整平台约定验收；
结果和剩余失败统一见[测试表E73](../spec/official-test-status.md)。
当前边界见[ABI](../spec/syscall-abi.md#futex-初始切片)，
后续目标见[目标规格](../spec/next-stage-functional-contract.md)。

例如，同一个进程的两个线程可以用`(mm, 虚拟地址)`约定等在哪个锁字上；两个进程把同一
原生文件映射到不同地址时，必须改用`(inode, 文件偏移)`才能相遇。内核会保留对应mm或
文件引用，直到等待结束；如果直接记物理页号，旧页被munmap或discard释放再复用，就可能
把新对象误认为旧锁。PRIVATE与普通key还必须区分，不能无条件混用。

另一个容易遗漏的例子是失败exec：线程A正在futex等待，线程B准备exec，内核先暂停A，
此时线程C唤醒该锁字，随后exec失败。若暂停时把A的等待记录扔掉，恢复后再检查锁字，
即使字值未改变也无法知道C已经唤醒过，A就可能永久睡下。现在每个实际等待者用一页内存
保存队列节点、结果及最初期限；暂停期间WAKE或timer把结果留在这份记录里，恢复后领取。
STOP/CONT采用同样原则；真正的用户信号中断则返回对应错误并释放记录。

这里新增的内存也必须回收：正常返回、线程退出和成功exec终止旧线程统一先摘队，
再在锁外释放mm/文件引用及节点。`linux_futextest`检查公共行为，`linux_futexex`矩阵
检查确实入队并在exec/STOP期间保留结果；私有观察点只在测试副本，不进入产品内核。

REQUEUE解决的是“换一条队继续等”。条件变量唤醒许多线程时，大家还要争同一把mutex；
可以先叫醒少量线程，再把其余等待记录移到mutex对应的队列，等锁可用时再叫醒。
迁移不是WAIT已成功，所以内核不能把结果改成0，也不能重算100ms或200ms期限。
D只更换节点当前的队列key及其引用，原WAIT参数和期限保留；原地址之后的WAKE不会误叫醒
已迁走的节点。即使源和目标是同一个key也允许，按原操作的处理数量返回。

这次窄测让两架构musl的cond/cond_smasher共8个原身份通过，仍保留原5秒。
它证明这些真实调用已能跑通，并不证明整套libctest或完整pthread已经完成。
D随后另行完成完整平台逐身份核对；仍有真实失败，不能把局部补齐解释为全套通过，
C版本的回退记录也会保留。

## 3. pread 和 rename 解决的是两种不同问题

`read(fd, buf, n)` 使用并推进**打开文件描述**中的共享位置。
`pread(fd, buf, n, offset)` 从指定位置读，不推进它。
例如父子进程 fork 后共用一个 OFD：父进程在位置 100 调用 pread 读取位置 0，
子进程下一次普通 read 仍应从 100 开始。WHU-OS 已有 `pread64(67)`，
见[filepread()](../../kernel/file.c)；它当前在同一 OFD 锁内暂存、读取、恢复位置。
共享线程引入后，必须重新核对 fd 生命周期与同时 close，不能只沿用“本 task
不会并发 close 自己的 fd”的旧前提。`pwrite64(68)` 已实现同类保存/恢复路径；
它在可写 native、FAT 和块设备后端定位写，既保留共享 OFD 位置，也沿用后端的追加与拒绝稀疏洞规则；
`linux_mounttest` 在 FAT 上验证了定位写后读回内容和偏移不变。
`ftruncate(46)` 与路径 `truncate(45)` 已支持 native/FAT 文件；native 扩展使用稀疏零区，
FAT 按簇扩展。二者在文件仍映射时返回 `EBUSY`，只读 ext4 路径返回 `EROFS`。

`mmap`写文件会先改共享内存页。仅等待日志、再向设备发送FLUSH，仍可能遗漏这些页；
原PR #3就存在这个缺口。现在`filesync()`先按inode同步全部可能被修改的共享缓存，
再等待日志提交、执行设备FLUSH。即使调用者没有映射，另一个进程对同一文件的修改也会被写回。
写回期间临时保留缓存页和inode引用，防止最后一个映射退出时把数据或引用提前释放；
这不表示并发写入能得到原子文件快照。

验证时，普通read可能直接读到同一份缓存，所以“写后读一致”不能证明落盘。
`linux_synctest prepare`让子进程保留脏映射，父进程同步后停住；停止本QEMU，
再用同一私有可写盘启动新QEMU执行verify，才能检查冷读数据。本轮两架构正例通过，
仅移除缓存同步的同ELF负例都真实失败；完整QEMU9清单仍718/868，旧通过项没有回退。

rename 更改的是**目录中的名字映射**，不是打开文件对象的身份：

```text
open("/a") 得到对象 X → rename("/a", "/b") → 旧 fd 仍指向 X
再次创建 "/a" 得到对象 Y → 旧 fd 仍指向 X，不会变成 Y
```

WHU-OS 已有原生 rename 与真实 exe pin；[sysfile.c](../../kernel/sysfile.c)
负责 Linux 路径操作。跨后端 rename 应返回 EXDEV，不能把一个后端的文件
偷偷复制到另一个后端。将来接可写 ext4 时，文件对象不能靠路径字符串在每次
读写时重新查找，否则旧 fd 在 rename/unlink 后会读错文件。

## 4. 为什么共享 VMA 和 clone 必须一起设计

VMA 是进程记录的一段虚拟地址区间，包含权限、文件映射和偏移。
现在 [linux_mmap.c](../../kernel/linux_mmap.c)把页表、VMA 与 brk 放在引用计数的
`mm_context` 中。普通 fork 复制地址空间；已实现的 `CLONE_VM` 让两个 task
**共用同一张页表和VMA集合**。早期TRAPFRAME固定在同一虚拟地址，曾用公平ticket
让共享mm的task轮流进入用户态并重绑TRAPFRAME；等票前放开task锁，避免wait4锁环。
P2已改为每task独立槽及VM/PT两层同步，平时允许真正并行，具体过程见第7节。

```mermaid
flowchart LR
    A["task A：独立寄存器、栈、TID"] --> M["共享 mm：页表、VMA、brk"]
    B["task B：独立寄存器、栈、TID"] --> M
    M --> P["物理页和文件映射引用"]
```

因此先让mm有明确的引用和同步，再为每个task建独立trapframe与内核栈；
`CLONE_SETTLS`只设置架构TP，线程组和并行由P2的其他实际路径共同完成，
完整libc线程等待还依赖P3。共享sighand只在
`CLONE_VM` 组合下开放，signal mask 仍属于每个 task。`munmap` 或 `mprotect` 改 PTE 后，还要让
另一 CPU 确认 TLB 失效，才能回收旧物理页；只在本 CPU 刷新不够。
共享 files/fs/sighand 又带来 fd、cwd 与信号对象的最后引用问题；这些上下文现已
有引用生命周期，exec 的 sighand 替换也只在成功提交时生效。
这些稳定后，futex 才能安全地把等待者绑定到正确的 task/mm。

F7LY 的历史中先出现 futex 初稿，随后调整文件表、共享 VMA 和 clone；
其早期 clone 提交明确写着 untest。我们参考其发现的问题与推进方向，
不把提交顺序当成可直接照抄的正确实现。批次见[代码计划](../plans/f7ly-followup-implementation.md)。

## 5. lwext4 是什么，为什么还需要“接线”

lwext4 是上游的 C 版 ext2/3/4 文件系统库。它处理 ext4 的磁盘结构、块分配、
目录项和文件数据。WHU-OS 已有[只读 ext4 读取器](../spec/ext4-readonly.md)，
能从官方测试盘读程序；这不等于可写 ext4，也不能把只读盘当工作盘。

引入库后，应用的 `open` 不会自动到达它。必须逐层接线：

```mermaid
flowchart TD
    U["用户程序：open/read/write/rename"] --> S["Linux syscall 与 fd/OFD"]
    S --> N["路径逐分量解析与挂载路由"]
    N --> O["可写 ext4 对象适配：身份、引用、锁、错误码"]
    O --> L["上游 lwext4：ext4 格式与文件操作"]
    L --> B["p3 块回调：有界内核缓冲与 sector"]
    B --> D["辅助盘 virtio 设备"]
```

接线至少包含四件事。第一，辅助盘增加真实 p3，同时更新镜像生成、MBR 解析、
设备 minor 与 raw 写保护；不能动官方只读盘。第二，挂载路由在 p3 命中后只查
这个后端，找不到文件不能回退到被覆盖目录。第三，打开文件、cwd、exe 和 VMA
持真实对象引用，满足 rename/unlink 后仍可使用旧对象。第四，库的缓存写回、
块设备 flush、卸载与 fsync 要有可验证的顺序；普通 write 返回不等于断电持久。

库源码会随项目固定版本并离线构建，许可、特性位和日志恢复需要先核实。
F7LY 的 fs2 曾先加入大量 lwext4 源码，下一提交才加入 VFS 适配，随后仍标为
“部分初始化”。这正说明“库已编译”与“用户程序可安全使用文件系统”之间还有
对象、设备、命名空间及失败回收的工程工作。

## 6. 学完后怎样对照源码

先看现有[syscall 分派](../../kernel/syscall.c)、[文件对象](../../kernel/file.h)、
[路径解析](../../kernel/linux_fs.c)和[挂载](../../kernel/linux_mount.c)，确认现在
哪些操作已经存在；再看[进程](../../kernel/proc.c)与[映射](../../kernel/linux_mmap.c)，
标出“单 task 独占 mm”的前提。未来实现每一批后，按[目标规格](../spec/next-stage-functional-contract.md)
和[代码计划](../plans/f7ly-followup-implementation.md)核对真实代码与测试；
本讲里的目标不能提前读成当前能力。

## 7. P2线程组怎样工作

G1把“一个进程的号码”和“当前执行任务的号码”分开；P2继续让多个task加入同一个组。
`getpid()`读组TGID，`gettid()`读成员TID。每个成员仍有自己的内核栈、trapframe和TLS，
mm、文件表、cwd和信号处置则各自按clone flag共享引用。普通fork仍创建独立组。

可以把组看成一本成员登记簿：创建中的候选、活成员、正在离开CPU的成员分别计数。
创建不是分配完页就直接运行，还要复查组是否已开始exec或退出。raw `exit(93)`只退当前成员，
`exit_group(94)`固定整个组的退出原因；leader先退保留等待锚点，父进程要等所有成员真正
离开CPU后才能wait成功。同组成员能wait普通子进程，wait不承担pthread join。

exec先做新镜像，再让旧成员在没有文件/管道等锁的安全返回点停住。文件写回检查失败时
恢复旧组；通过所有可失败准备后才终止旧成员。退出清TID可能再次改动文件SHARED页，
所以提交后还要覆盖写回已经预检的现有块。另一个组也可能共享旧mm，而且已经在内核里
准备退出；暂停用户执行拦不住它的清零。内核因此记录复制序号，写回后发现序号改变就重刷，
确认稳定后在同一页表锁内减少live并处理最后映射，防止清零漏在两步之间。
非leader成功exec会取得原TGID对应的可见TID，
内部cookie和trapframe物理槽保持稳定，睡眠锁的拥有者身份因此不会混淆。

真正并行还需要保护页表。现在每个task有自己的supervisor trapframe虚拟槽；VM事务
只在修改映射时暂时暂停用户执行，平时允许多个CPU同时运行同一mm。逐页用户复制用短PT锁，
不等可睡眠VM锁，避免持pipe/inode锁的复制与文件写回互相等待。撤映射须等远端TLB确认
以后才释放页。验证同时检查纯用户互相依赖的多轮握手和旧串行版本负对照，不能只看四核启动。

本节描述已完成的P2实现，具体验收覆盖见[计划](../plans/f7ly-followup-implementation.md)和
[测试表](../spec/official-test-status.md)。P2先接通clear-TID真实清零，PR #8进一步接通
futex唤醒和初始等待；最小REQUEUE现已在D候选实现并通过专项，robust、取消内部信号及
完整pthread仍归待审阅后续P3。
raw线程/futex探针通过不等于原pthread用例全部通过。C250就是实际例子：专项均通过，
完整清单却发现两架构musl条件变量共4个旧PASS变成原5秒timeout，所以不能只看总通过数增加
就放行。D补上最小REQUEUE后，先验证原条件变量，再完成最终同源完整清单，
逐身份确认没有旧PASS回退；这才完成本批约定验收。具体成绩和剩余失败查E73。
