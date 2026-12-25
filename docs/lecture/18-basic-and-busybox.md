# 第 18 讲：从能启动程序，到能运行完整 basic 和 BusyBox

[讲义目录](README.md) · [上一篇：稀疏 ELF 与页保护](17-sparse-elf-and-page-protection.md) · [下一讲：Lua 与 exec](19-lua-exec-and-test-evidence.md)

本讲解释阶段6建立的机制，并按当前源码核对。
仓库仍是 GNU11 C 与汇编的 xv6 扩展，公共内核服务于 RV、LA 两种架构。
第10讲保留早期教学背景；本讲所述文件、信号和挂载能力以当前源码及所链 spec 为准。
阶段7后来增加的脚本解释器和 clock5 会单独标明，不归入阶段6的历史成果。
最新通过情况统一看[官方测试状态](../spec/official-test-status.md)，这里不另建成绩表。

## 1. 一条 shell 命令为什么需要这么多内核机制

先看教学例子：`printf 'hello\n' > out; cat out | wc -c`。
shell 要打开文件，把标准输出接到文件，再创建管道和子进程，把一个程序的输出交给另一个。
它还必须关闭不再使用的管道端，等待子进程退出。程序退出之后，文件和管道才能正确回收。
因此，`cat` 的 ELF 能装载，只说明这条执行链的一部分成立。

basic 主要检查单项接口；BusyBox 是一个包含许多小工具和 shell 的真实可执行文件。
完整脚本把接口组合起来，也会暴露“每个接口单独能调用，组合后生命周期不对”的问题。
本讲按“进入用户程序 → 共享资源 → 等待与通知 → 文件和设备 → 执行整组测试”来读。
阶段的实际起点、取证及决策见[阶段6计划](../plans/README.md)与
[兼容性决策](../adr/0006-linux-compatibility.md)。

## 2. 标准 Linux ELF 入口的 a0 为什么必须是 0

普通 C 函数的第一个参数常在 `a0`，但 ELF 的第一条指令还不是 `main(argc, argv)`。
标准 Linux ELF 的启动代码先从初始 `sp` 读取 argc，再找到 argv、envp 和 auxv。
本项目支持的 RV/LA 启动约定把入口 `a0` 用作可选的动态加载器退出回调，即 rtld finalizer。
内核没有提供该回调，所以直接交接主程序或 `PT_INTERP` 解释器时都应给 `a0=0`。
解释器以后如何把有效回调交给主程序，是用户态解释器自己的工作。

阶段6前的错误很隐蔽：程序开始能打印，退出时才跳到很小的地址。
原因是沿用了 xv6 的 `exec` 成功返回 argc 约定，而[系统调用分派](../../kernel/syscall.c)
会把返回值再次写入新进程的 `a0`。例如 argc 为2，启动代码就可能把地址2当退出回调。
所以只在装载过程中写一次 `a0=0` 还不够，后面的返回路径也必须一致。

[exec.c](../../kernel/exec.c) 最终按新 ELF 的入口约定返回：`linux_stack ? 0 : argc`。
标准 ELF 的 argc 留在栈上；原生 xv6 和旧私有探针仍保留 `a0=argc、a1=argv`。
这也说明“使用 Linux syscall 表”和“使用标准 Linux 初始栈”是两个需要分别判断的属性。
可结合[入口探针](../../user/linux_entrytest.c)、[受控解释器](../../user/entryinterp.S)
及[ELF契约](../spec/linux-dynamic-elf.md)阅读，不能按程序名字猜入口 ABI。

## 3. fd 是编号，struct file 才保存共享的打开状态

fd 是进程自己表中的小整数，例如0、1、2通常用于输入、输出和错误输出。
`p->files->ofile[fd]` 指向内核的 `struct file`，后者保存偏移、访问方式、状态标志和后端引用。
这份“打开状态”也常叫 open file description，简称 OFD。它与磁盘上的文件 inode 不是同一个对象。

```mermaid
flowchart LR
    A["父进程 fd 3"] --> F["同一个 struct file：off、状态、引用数"]
    B["dup 得到 fd 4"] --> F
    C["fork 后子进程 fd 3"] --> F
    F --> I["inode 或 ext4、FAT、pipe 等实际后端"]
    D["再次 open 得到 fd 5"] --> G["另一份 struct file：独立 off"]
    G --> I
```

教学例子：文件内容是 `abcdef`，`fd=open(...)` 后执行 `other=dup(fd)`。
先从 fd 读2字节得到 `ab`，再从 other 读2字节得到 `cd`，因为它们共享同一个偏移。
若再次独立 open 同一文件，新打开状态的偏移从0开始。fork 复制 fd 表的引用，也保留前一种共享关系。
代码入口是[file.h](../../kernel/file.h)、[filedup/fileclose/filevector](../../kernel/file.c)
和[进程创建](../../kernel/proc.c)。最后一个引用关闭时，才释放后端及相关资源。

`O_APPEND`、`O_NONBLOCK` 属于共享的打开状态；`FD_CLOEXEC` 属于某个 fd 槽。
给 fd 3 设置 CLOEXEC，不等于给同指向的 fd 4 设置。dup 的新槽按该接口约定设置标志，
fork 继承槽位标志；成功 exec 才关闭标记的槽，失败 exec 仍要保留旧进程的 fd。
这些分工见[sysfile.c](../../kernel/sysfile.c)的 dup/fcntl 路径及[exec.c](../../kernel/exec.c)。

共享偏移还要求并发读写有锁。[file.c](../../kernel/file.c)中的 `ext4_lock` 虽沿用旧名字，
现在会串行化多种可定位后端的偏移、seek 和向量 I/O。两个独立 open 的追加写还需要 inode 锁，
因为它们没有共享 OFD 锁，却都要在实际 EOF 处落笔。已写一部分再出错时，返回已完成的字节数，
不能把真实进展抹成全失败，也不能把剩余未写部分算作成功。针对性例子见[linux_fd](../../user/linux_fd.c)。

## 4. 管道关闭顺序，决定另一端能否结束

`cat out | wc -c` 中，管道把读端和写端连接到同一缓冲区。
当前[pipe.c](../../kernel/pipe.c)使用512字节环形缓冲、端点存活状态和自旋锁。
读端发现缓冲空但还有写端时，需要等待；所有写端真正关闭且缓冲读完，才返回0表示 EOF。
所以 shell 若在父进程遗留写端，`wc` 就可能一直等下去，哪怕 `cat` 已退出。

非阻塞读取暂时无数据会返回 `EAGAIN`；没有读端的写入产生 `SIGPIPE`，错误结果为 `EPIPE`。
若已有部分数据成功传输，优先报告那部分进展。阻塞模式下，小于等于管道容量的写请求会先等足空间，
再在锁内连续复制；readv/writev 的多个片段作为同一次管道操作处理。
这避免“readv 的第一个缓冲已经读到数据，第二个缓冲却又睡住”的错误。
`close` 通过 OFD 引用数影响端点存活，不能把“某一个 fd 关闭”直接当成“所有写者消失”。

## 5. clone、线程组与完整pthread的区别

当前[sys_linux_clone](../../kernel/sysproc.c)接受受限的TID/TLS标志和
`CLONE_VM/FILES/FS/SIGHAND/THREAD`组合，进入[proc.c的kclone](../../kernel/proc.c)。
普通fork仍复制私有地址空间；共享fd表时，close对另一task可见，普通read按共享OFD推进偏移。
共享mm的task看到同一用户内存，P2已用独立trapframe槽及VM/PT同步支持多个CPU真正并行。

G1先把组TGID与task TID分开；当前多成员组的getpid/gettid可以不同。
没有THREAD的共享mm父子仍是两个组，带THREAD才加入同一组。内核另有不随exec/yield改变的cookie，
供调度器和睡眠锁识别task；它不作为新syscall暴露。这样非leader exec改用户ID时，
不会把锁拥有者身份也一起改掉。futex初始切片已接入等待与唤醒，完整pthread仍需后续robust与取消协议。

glibc 的 fork 可能请求 `CLONE_CHILD_SETTID`。这里写入的是4字节 PID，位置在子进程地址空间；
子进程进入用户态前，`forkret()` 才执行该写入。坏指针按当前契约忽略写入错误，
不能为了写 TID 擅自把原本未映射的洞补成内存。
`set_tid_address` 和 `CLONE_CHILD_CLEARTID` 登记清理地址；退出和成功exec在旧mm仍有
其他live使用者时尝试写4字节零，坏地址或只读地址会忽略写入失败。futex初始切片把清零与
普通key的唤醒接在同一个页表锁保护区间内，避免清零和选key之间发生映射变化。它已能唤醒
等待此TID字的task；这项底层协议通过仍不等于完整`pthread_join`及取消/robust已完成。
`CLONE_SETTLS`为子task设置TP；P2的THREAD和多成员组详见[第21讲](21-libctest-futex-and-lwext4.md)。

`CLONE_VM` 与文件映射 `MAP_SHARED` 是不同机制：前者共享整张页表和 VMA 元数据，后者只
让独立地址空间中的映射共享后端物理页。相关边界见[ABI契约](../spec/syscall-abi.md)，
clone、TID、TLS 与共享上下文场景可结合[linux_task](../../user/linux_task.c)阅读。
wait4 也有自己的编码：正常退出7得到原始状态 `7 << 8`，信号终止则在低位记录信号号。
shell 常把 SIGTERM 显示成143，那是 `128+15` 的 shell 表示，不能当成内核所有 wait 的返回值。

## 6. 信号怎样打断等待，又怎样回到原程序

信号是异步通知。`kill(pid, SIGTERM)` 请求目标结束，子进程状态变化用 SIGCHLD 通知父进程；
用户态地址访问故障也会走 SIGSEGV 等已有异常交付路径。这里已有普通1—31号信号，
相同普通信号的多次 pending 会合并；实时信号队列、备用信号栈和进程组仍不是现有能力。
KILL、STOP 不允许被屏蔽或安装 handler。实现见[linux_signal.c](../../kernel/linux_signal.c)
及[trap.c](../../kernel/trap.c)、[LA trap.c](../../kernel/arch/loongarch/trap.c)。

handler 不能只靠“把 PC 改过去”调用。内核还要在用户栈放置信号信息和上下文，保存原 PC、
整数寄存器、浮点状态与旧 mask；handler 返回后，通过用户可执行的 SIGTRAMP 返回 stub 发起
sigreturn，检查帧并恢复现场。内核自己的 trampoline 仍不开放给用户。
坏信号帧导致用户进程 SIGSEGV，不让用户提供内核 trapframe，也不让坏指针引发内核 panic。

再看一个竞争：父进程确认“暂时没有信号”，子进程恰好发来通知，父进程随后才睡下。
如果检查和登记等待分离，通知可能被错过。当前 `sleep_prepare_interruptible()` 在进程锁下
检查 pending 并登记等待 channel，信号发送路径在相同保护下唤醒；后端锁保护管道等对象的条件。
内部文件系统锁和日志事务仍保留原有等待规则，不把所有内核睡眠都随意打断。

被信号打断时，wait、pipe、console 等可重启操作根据 `SA_RESTART` 决定重做调用或返回 `EINTR`；
nanosleep、ppoll 不自动重启。`rt_sigsuspend` 临时换 mask 并等待 handler，返回时仍是 EINTR，
旧 mask 经信号返回恢复；无 handler 的 STOP/CONT 路径另按 NOHAND 规则重启等待。
不要把内部重启编号当成 libc 应收到的 errno。详细帧/方言和例子见
[信号契约](../spec/syscall-abi.md)、[linux_signaltest](../../user/linux_signaltest.c)。

`ppoll` 的例子是“等管道可读，最多等一小段时间，并临时允许某个信号”。
[linux_poll.c](../../kernel/linux_poll.c)保留每个输入槽：负 fd 忽略、坏 fd 产生 POLLNVAL，
同一个 fd 出现两次就保留两份结果；返回的是有事件的槽数。它查询实际后端就绪状态，
目前借已有 tick 再检查就绪，信号可立即唤醒，没有引入 epoll 或通用事件注册框架。

## 7. 文件名、权限和时间必须指向同一个真实对象

创建 `out` 时，mode、umask、inode 和打开状态要一起生效。
例如请求权限0666，在默认 umask022 下得到0644；带 `O_EXCL` 创建已有文件应失败，不能改写旧 mode。
当前是固定 root 单用户模型；root 可绕过部分读写权限，但执行普通文件仍需至少一个执行位，
只读 ext4 的写保护也不会因为 root 身份消失。权限检查不能用“所有访问返回成功”代替。

[原生格式](../spec/native-filenames.md)采用 v3 dinode，持久保存 mode 和时间有效位，
以及 atime/mtime/ctime 的秒、纳秒。当前读取采用 noatime；utimens 的 NOW/OMIT 有明确语义，
stat/statx 按真实对象报告时间和分配块。旧 v1/v2 镜像被拒绝，需要按构建流程重新生成。
实现分布在[fs.h](../../kernel/fs.h)、[fs.c](../../kernel/fs.c)和[sysfile.c](../../kernel/sysfile.c)。

软链接保存的是目标路径字符串。例如 `/work/link` 保存 `sub/file`，解析应从 `/work` 开始，
不是从调用进程的 cwd 开始；若目标为绝对路径，则从根开始。
[linux_fs.c](../../kernel/linux_fs.c)逐分量检查真实目录，再处理 `.`、`..` 和软链接，最多跟随40次。
open/stat 通常跟随末尾链接，unlink/rename 的末分量不跟随，readlink 则返回原始目标字节且不补 NUL。

rename 还会影响目录 fd 和 cwd 的路径缓存。进程持有目录 `a` 时，别人把它改名为 `b`，
后续相对查找应跟随原对象的新路径；若原目录被覆盖或删除，也不能偷偷改指向同名新 inode。
当前使用 namespace 休眠锁串行化相关变更，并更新或失效缓存；这仍不是完整 Linux 的已删除目录模型。
native rename 在一个日志事务里更新目录项和必要的父关系；跨后端移动拒绝。
只读 lower 条目的删除/移动也拒绝，没有 whiteout。实例见[linux_filetest](../../user/linux_filetest.c)。

## 8. 等到下一个 tick，不等于已经睡足指定时间

调度 tick 当前约100ms一次。假设程序在下一次 tick 前1ms请求睡100ms，
若只等待“tick 数加1”，就可能约1ms后返回。把计数换算成整数并不能消除这个相位问题。
当前[sysproc.c](../../kernel/sysproc.c)的 Linux 睡眠路径记录 `r_time()`，
用实际时钟频率计算已逝秒和纳秒；tick 用于唤醒检查，是否到期由真实时间决定。
因此可能因调度而晚醒，但不能因为刚好跨过 tick 就提前结束。

相对睡眠看经过多久；绝对睡眠看指定时钟是否到达目标。clock0 表示实时时间，clock1 表示单调时间。
[boot/realtime.c](../../kernel/boot/realtime.c)启动时读取实际 RTC，之后结合硬件计数器推进时间；
RV 与 LA 的 RTC 寄存器访问不同，不把 LA 当成有 SBI 的 RV。
当前 clock5 的同源读取是阶段7补充；`clock_nanosleep` 仍只接受 clock0/1。
相对等待被信号打断时给剩余量，绝对等待不使用 remaining；二者都不因 SA_RESTART 自动重做。
相位、绝对截止和中断例子见[linux_clocktest](../../user/linux_clocktest.c)。

## 9. /dev 是真实设备节点，挂载还需要真实磁盘内容

[init.c](../../user/init.c)建立 `/dev/null`、`tty`、`rtc`/`rtc0` 及块设备节点。
设备节点存 major/minor，内核按设备身份路由，并非看路径字符串返回某种预设输出。
`/dev/null` 写入丢弃数据、读取返回 EOF；`/dev/tty` 对应已有 console，未知终端 ioctl 返回 ENOTTY。
RTC 的 `RTC_RD_TIME` 从真实时间源转换出日历字段，目前不支持设置时钟或读取中断事件流。
这些操作及错误边界见[linux_device.c](../../kernel/linux_device.c)、[linux_devtest](../../user/linux_devtest.c)。

块设备节点还必须对应实际扇区范围。当前自有辅助盘由[scripts/mkaux.py](../../scripts/mkaux.py)
把原生镜像和真正的 FAT16 分区组合成35MiB MBR盘；官方裸 ext4 盘保持原样。

| 辅助盘区域 | 起始扇区（每扇区512字节） | 长度与用途 |
| --- | --- | --- |
| p1，逻辑 `/dev/vda1` | 2048 | 4000扇区，即2000个1KiB原生文件系统块 |
| p2，逻辑 `/dev/vda2` | 6144 | 65536扇区，即32MiB FAT16 |

逻辑 vda 表示本项目的辅助盘角色，minor0是整盘，1/2是分区，不承诺 Linux 的物理枚举命名。
日常画像辅助盘在 x0、官方盘在 x1；提交画像顺序相反，角色映射保持清楚。
[virtio_disk.c](../../kernel/virtio_disk.c)的分区初始化校验 MBR、容量、重叠和溢出，
原生 I/O 加 p1 偏移，新块接口按 slice 检查边界；两分区复用原辅助盘 transport/队列。

教学例子：先创建空目录 `/mnt`，再 `mount("/dev/vda2", "/mnt", "vfat", 0, 0)`。
[linux_mount.c](../../kernel/linux_mount.c)验证块节点和目标目录，再由[fat16.c](../../kernel/fat16.c)
验证真实 BPB/FAT。发布后 `/mnt/a.txt` 路由到 FAT；若 FAT 中没有它，查找应失败，
不能又从被覆盖目录找出同名文件。卸载撤销路由后，原目录才重新可见。
这使历史 basic 缺少的 mount/umount 有真实资源可用；60→64属于[阶段6对应快照](../plans/README.md)的演进。

## 10. 为什么 close(fd) 之后 umount 仍可能 EBUSY

打开 FAT 文件时，OFD 持有 mount 引用；dup/fork 共享这份 OFD，最后一次 close 才释放它。
cwd 另外持有 mount 引用，进行中的 lookup 也需要临时引用，避免后端在使用中被卸载。
例如进程在 `/mnt` 内打开文件，再 close 文件，cwd 仍在挂载内，umount 仍可能 EBUSY；
子进程若继承了那个打开状态，也会延长它的生命。

这里至少有三类保护：[namespace 休眠锁](../../kernel/linux_fs.c)保护路径变更和挂载发布，
mount 的 `io_lock` 串行化可能睡眠的 FAT I/O，短时间的 `ref_lock` 保护 active/ref 状态。
不能持着自旋锁去等磁盘。卸载在相关保护下复查引用，检查后端故障状态，再撤销发布。
所有 FAT 写同步完成，没有另一个未刷回的后台 dirty cache。
原始块写也与挂载串行：根已占用的整盘/p1不能被 raw fd 改写，FAT 挂载期间 p2 raw 写同样被挡住。

当前只有一个真实 FAT 分区和有界后端，不是完整 VFS：FAT16 支持8.3名字、簇分配、读写、目录及截断，
不支持长文件名创建、FAT rename/symlink、mmap 或 exec，也没有断电一致性保证。
打开的 FAT 对象删除会 EBUSY；覆盖已有 native cwd/目录 fd 的目录也拒绝，保护现有身份缓存。
这些边界和错误实例见[挂载契约](../spec/mount-resources.md)、[linux_mounttest](../../user/linux_mounttest.c)。

## 11. ps、free、df、dmesg 的数字从哪里来

这些工具需要系统的实际状态。[linux_system.c](../../kernel/linux_system.c)提供受限 proc：
PID目录、stat 的前24字段、meminfo、mounts等；每次 open 生成一页稳定快照，dup/fork共享偏移，
最后 close 释放页。因此一次分段读取不会半途拼上另一时刻的数据；重新 open 才取得新快照。
PID、PPID、状态来自进程表；未实现的 session、控制终端等模型不会伪造出完整 Linux 内容。

VM 是映射的虚拟空间量，RSS 是实际驻留页数：只做 lazy 扩堆而尚未触页时，两者可以不同。
当前 mm 的拥有者在 exec、fork、映射变更等完成后发布统计，观察者不跨核遍历正在释放的页表。
阶段6曾测到逐页 sbrk 每次全扫产生二次成本；现在成功增长按新增页更新，lazy fault单独计入，
收缩仍对真实 PTE 重数。原因、单次性能对照和历史 oracle 证据见[阶段6交接](../plans/README.md)。

sysinfo 用4KiB的 `mem_unit` 返回 allocator 的总页数/空闲页；`/proc/meminfo` 中的
Buffers、Cached 分别反映实际只读块缓存和共享文件页。
无 swap 等模型的字段为0，MemAvailable保守等于free。负载均值每5秒采样 RUNNING/RUNNABLE，
更新1/5/15分钟的指数平滑值；这不是瞬时 CPU 百分比。计算在[proc.c](../../kernel/proc.c)。
`/proc/mounts`来自实际挂载登记，statfs报告各后端真实容量，不把官方ext4容量算成可写空间。
[printk.c](../../kernel/printk.c)的4096字节 ring只收内核日志；syslog先在锁内复制快照再向用户拷贝，
不会把用户stdout当内核日志。例子与限制见[linux_systemtest](../../user/linux_systemtest.c)。

## 12. find 慢了，先量出它到底在做什么

阶段6的完整脚本曾在最后的 find 超时。仅凭超时无法区分死锁与大量重复 I/O，
因此先检查进展并测量读取请求。下面是阶段6保存的同源 RV/musl 单次 find 诊断，属于历史测量。

| 方案 | 耗时 | 512字节读请求 |
| --- | --- | --- |
| 基线 | 158.147秒 | 853530 |
| 仅复用 geometry | 158.721秒 | 840610 |
| 64×4KiB只读块缓存 | 48.378秒 | 19488 |

减少少量请求没有带来可测的时间收益，因此没有把 geometry 方案当作解决结果。
最终缓存位于[virtio_ro.c](../../kernel/virtio_ro.c)的块读取入口，最多保留64页并按近期使用情况替换。
未命中时真实读取数据，完整填充后才标有效；分配失败回退未缓存读取，I/O故障使缓存失效并下线设备。
官方盘永久只读这一前提使数据复用成立；该方案不直接承担可写 FAT 的缓存一致性工作。
实际占用页计入 Buffers。完整条件见[只读ext4契约](../spec/ext4-readonly.md)和
[负载记录](../spec/workload-probes.md)，不能据单架构单次测量宣称普遍加速倍数。

## 13. 用户态 launcher 管流程，内核提供通用机制

[init](../../user/init.c)建立设备节点，日常模式启动 shell；提交模式启动
[contest](../../user/contest.c)，回收孤儿进程，结束后 sync/poweroff。
contest 按清单启动真正的测例并设置 watchdog；超时后停止后续套件，避免尚存后代干扰下一项。
当前平台还接入阶段7的Lua及阶段10的完整libctest，详细执行顺序见[平台契约](../spec/platform-submission.md)。

basic 使用[basic_prep.S](../../user/basic_prep.S)进入测例目录后 exec；
[linux_suite](../../user/linux_suite.c)建立对应 libc 的 cwd/PATH，以真实 BusyBox shell 运行原脚本。
它给裸 `ls`、`sleep` 建立到该 libc 原 BusyBox 的普通链接，不复制超出原生文件上限的 ELF。
内核仍处理通用路径和 exec，不按测例名字选择输出。

外层 shell 退出0不代表每条命令成功。BusyBox wrapper对 false 有特殊处理，最后一次 echo也可能成功；
宿主[busybox.py](../../scripts/boot/busybox.py)因此检查原清单的顺序、重复项和完整记录。
独立补充再实际验证 false退出1、追加文件、后台进程与回收；原命令没有采集到的退出码仍记未知。
完整执行、补充语义、参考评分各自保留含义，最新差异仍查[状态表](../spec/official-test-status.md)。

最后，35MiB辅助盘不意味着原生测试获得了35MiB空间：原生p1仍只有2000块，32MiB新增空间属于FAT。
以[阶段7冻结时](../plans/README.md)的 LA 默认构建为例，mkfs后余270块，启动创建 `/dev` 再用1块，
`writebig`需要268个数据块和1个间接块。把所有诊断程序都塞进默认盘，就可能挤掉这个空间。
[Makefile](../../Makefile)因此把设备、挂载、系统等较大的新诊断放入 `TEST_PROGRAMS` 选装；
完整默认回归与选装诊断分别使用私有镜像，不能删除 writebig 断言或增加原生容量掩盖冲突。
阅读时可从[linux_fd](../../user/linux_fd.c)的一个例子追到 file/proc，再从
[linux_mounttest](../../user/linux_mounttest.c)追到 mount/FAT；每次同时看正常操作、错误分支和最后由谁释放资源。
