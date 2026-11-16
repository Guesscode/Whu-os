# 第 21 讲：从 libctest 走向线程与可写文件系统

[讲义目录](README.md) · [上一篇：libctest 与完整提交](20-libctest-and-online-feedback.md)

本讲解释[ADR 0007](../adr/0007-follow-f7ly-sequence.md)为什么选择当前的后续顺序。
`pread`、rename、基础共享 mm、clone、sighand 与 TLS 已有实现；futex、完整线程组
及 lwext4 可写后端仍是目标设计。最新官方成绩只查[状态表](../spec/official-test-status.md)。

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
超时、信号、退出和 unmap 会同时触碰队列，所以每一条路径都必须释放引用。

当前 [sysproc.c](../../kernel/sysproc.c) 的 `clone` 接受受限的
`CLONE_VM/FILES/FS/SIGHAND`、child-TID 生命周期 flag 和 `CLONE_SETTLS`。
`set_tid_address` 登记清理地址，但退出尚无 futex 唤醒；futex 98 尚无分派。
因此它们还不能支撑 glibc pthread 的 join/mutex 等完整同步路径。后续按
[目标规格](../spec/next-stage-functional-contract.md)实现等待与唤醒。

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
**共用同一张页表和 VMA 集合**。由于 TRAPFRAME 仍位于固定虚拟地址，当前用
公平 ticket 让共享 mm 的 task 轮流进入用户态，并在切换时重绑 TRAPFRAME；
调度器等待 ticket 时会先释放候选 task 的 `p->lock`，取得轮次后再检查其状态，
避免正在运行的 task 在 wait4 中检查子 task 时形成锁依赖。这提供共享语义，但还不是并行线程执行。

```mermaid
flowchart LR
    A["task A：独立寄存器、栈、TID"] --> M["共享 mm：页表、VMA、brk"]
    B["task B：独立寄存器、栈、TID"] --> M
    M --> P["物理页和文件映射引用"]
```

因此先让 mm 有明确的引用和同步，再为每个 task 建独立 trapframe 与内核栈；
`CLONE_SETTLS` 会为子 task 设置架构 TP，但这不等同于实现 `CLONE_THREAD`、
TGID、完整 libc TLS 生命周期或并行用户态执行。当前共享 sighand 也只在
`CLONE_VM` 组合下开放，signal mask 仍属于每个 task。`munmap` 或 `mprotect` 改 PTE 后，还要让
另一 CPU 确认 TLB 失效，才能回收旧物理页；只在本 CPU 刷新不够。
共享 files/fs/sighand 又带来 fd、cwd 与信号对象的最后引用问题；这些上下文现已
有引用生命周期，exec 的 sighand 替换也只在成功提交时生效。
这些稳定后，futex 才能安全地把等待者绑定到正确的 task/mm。

线程组的信号也分两个层次：`kill(tgid, sig)`面对整个进程，内核先选择一个未屏蔽信号的成员；
如果大家都屏蔽它，信号留在组pending里，之后由解除屏蔽的成员接收。task退出前会把尚未交付的
进程来源信号迁回组pending，避免线程退出吞掉进程信号。SIGKILL终止全组；默认停止信号要等所有
成员停止后才向父进程报告一次，SIGCONT再恢复全组。这里不能把“共用 sighand”误解为“所有信号状态
都共用”：mask仍是task私有，futex等待与pthread join还没有实现。

多成员 `exec` 也必须把“准备新镜像”和“替换整个线程组”分开。现在路径、参数或ELF本身有错误时，
先返回对应错误；有效候选准备完成后，由于可恢复静止和 `de_thread` 尚未实现，返回 `EAGAIN` 并丢弃候选，
旧组继续运行。不能先杀掉其他线程，再发现写回或候选准备失败；只有所有可能失败的准备都完成后，
才可以进入不可逆的组身份移交。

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
