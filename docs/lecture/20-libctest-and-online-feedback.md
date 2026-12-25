# 第 20 讲：从 libctest 到提交入口，理解接口、生命周期与真实成绩

[讲义目录](README.md) · [上一篇：Lua、exec 与测试证据](19-lua-exec-and-test-evidence.md) · [下一讲：线程与可写文件系统](21-libctest-futex-and-lwext4.md)

本讲解释阶段 8—10：为什么几个 libc 测例需要信号、随机数、文件映射和进程回收共同
配合；线上 BusyBox 超时又怎样引出一次有测量依据的锁优化。这里讲的是当前源码已经
实现的机制。最新通过数量统一查[官方测试状态表](../spec/official-test-status.md)，
不能把本讲中的某轮结果当作以后版本的成绩。

第 17—19 讲保留了早期阶段的问题背景。例如阶段 7 尚无 `/proc/self/exe` 对象接口，
阶段 8 的 glibc 动态入口还被文件映射挡住；这两项后来在阶段 10 补齐，下面分别解释。
这也不表示线程、futex、socket 或完整 Linux ABI 已经实现。

## 1. libctest 到底在测试谁

libc 是 C 程序与内核之间的一层运行库。`strlen` 可能只在用户态读内存；`fopen`、
`pthread_create` 等操作则可能经过多层库函数，最终请求内核的文件、线程或等待服务。
因此，一个名字看起来像“字符串测试”的程序也可能先被启动器或动态装载器挡住。

原盘中的完整调用链可以简化为：

```mermaid
flowchart TD
    P["contest 或独立运行器"] --> L["linux_libctest：准备真实运行环境"]
    L --> S["本 libc 的 BusyBox ash"]
    S --> G["原 libctest_testcode.sh"]
    G --> R["原 run-static.sh，再 run-dynamic.sh"]
    R --> T["原 runtest.exe：超时、信号、回收"]
    T --> E["原 entry-static.exe / entry-dynamic.exe"]
    E --> C["原测例断言"]
    C --> V["保留原输出；逐身份检查协议与功能结果"]
```

static 把所需库代码放进可执行文件；dynamic 还需要用户态动态装载器寻找和映射共享库。
两种入口最终都依赖真实内核服务。直接运行某个 entry 成功，只证明这条短路径，不能代替
包含信号和超时管理的原 `runtest.exe`。

相关源码入口是 [linux_libctest.c](../../user/linux_libctest.c)、
[libctest.py](../../scripts/boot/libctest.py) 和[动态 ELF 契约](../spec/linux-dynamic-elf.md)。

## 2. 第一关为什么是信号等待，而不是测例本身

原runner先屏蔽SIGCHLD，再创建子进程，通过`rt_sigtimedwait`同步等待子进程事件；
超时后还要杀死、回收子进程。阶段 8 起初卡在 syscall 137，就是这个同步信号等待接口。

可以把 pending 想成“已经到达、尚未取走的信号集合”。137 从指定集合中取走一个 pending
信号，返回信号编号，按需填写 128 字节的 siginfo；这次同步消费不调用用户 handler。
SIGCHLD 通知与 `wait4` 保存的子进程退出状态是两回事，取走通知不能让子进程无法回收。

实现最关键的部分并非返回哪个数字，而是等待竞争：

```text
危险的分步操作：检查没有信号 → 信号到达 → 才登记“我要睡眠”
正确的约束：检查 pending 与登记等待 channel 共用同一段 proc.lock 临界区
```

否则通知已经发出，进程却可能在通知之后睡下去，形成丢失唤醒。
[sys_linux_rt_sigtimedwait()](../../kernel/linux_signal.c)复用已有等待与调度路径，
有限等待按硬件单调时钟的实际经过时间判断；无关唤醒不会重新开始计时。

当前范围是普通信号 1—31；实时信号需要排队记录每次发送，不能用一个 pending bit 冒充。
因此等待集合包含 32—64 时明确返回 EOPNOTSUPP。零超时没有目标信号返回 EAGAIN，
非目标可交付信号可中断实际等待并返回 EINTR。完整边界见
[同步信号等待契约](../spec/syscall-abi.md)。

## 3. 栈上限查询为什么必须说真话

原 helper 还会查询栈上限，再尝试要求 100 KiB。WHU-OS 的标准 Linux exec 实际策略是
固定 64 KiB 用户栈加 guard，不能仅为让初始化继续就声称拥有更大的可增长栈。

[sys_linux_prlimit64()](../../kernel/linux_system.c)因此先补充本进程 RLIMIT_STACK 的
只读查询：返回真实的 64 KiB soft/hard cap，设置仍拒绝。它报告的是内核的栈策略上限，
不是此刻 SP 下方还剩多少空间，也不是用户自己 mmap 出来的所有内存。

原 helper 对 100 KiB 请求可自行返回 -1，原启动路径忽略该结果后继续运行；内核和测试
都没有把它改成成功。是否通过仍由后续原断言决定。一个接口的使用者可能允许某次失败，
所以不能见到负值就随手放宽内核契约。

阶段 10 又补充了真实 RLIMIT_NOFILE 查询与设置：每进程初值 128，分配新 fd 必须遵守
soft limit，降低上限不关闭已有 fd，已降低的 hard limit不能凭空提高。fork 继承限制，
exec 保留限制。这个功能有真实状态和分配入口约束，不能与“只读固定栈查询”混为一谈。
其他资源和跨进程设置仍未实现，详见[资源限制契约](../spec/syscall-abi.md)。

## 4. AT_RANDOM 与 getrandom：同样是随机字节，入口却不同

第 17 讲的 AT_RANDOM 是 exec 构造初始栈时提供的 auxv 项：它指向新栈中的 16 字节随机
数据。libc 启动时可以直接读取。`getrandom` 则是程序运行后主动发出的 syscall 278，
要求内核把随机字节复制到指定缓冲区。有前者不代表后者已经存在。

阶段 8 曾有一个容易误判的失败：RV glibc 启动时调用未实现的 getrandom，留下 errno 38；
稍后的 clock 调用本身成功，但原测例还检查 errno，于是失败。成功的库函数不必清空旧 errno。
修复应补真实随机接口，不能在内核里改 libc 的 errno，也不能按 clock 测例制造成功。

[exec_random.c](../../kernel/exec_random.c)从已核验 DTB 的真实 32 字节 seed 初始化
ChaCha20，使用两个独立的生成域：

| 使用者 | 生成域 | 对外行为 |
| --- | --- | --- |
| exec 的 AT_RANDOM | nonce 0、独立计数器 | 每次标准 Linux exec 尝试取新 block 的前 16 字节 |
| syscall 278 | nonce 1、独立计数器 | 支持 flags 0/1，单次最多返回 256 字节 |

nonce 和计数器是这里区分输出序列的参数；分域可以避免两个接口复用同一个 block。
计数器耗尽后拒绝回绕。DTB 中的种子被消费后擦除，临时随机缓冲使用后也擦除。
用户缓冲失败时，已经分配的随机 block 仍被消耗，不能退回后再次输出。

278 按页复制，后续页坏了就返回已完整复制的前缀；尚无输出则 EFAULT。没有 seed 时，
NONBLOCK 返回 EAGAIN，普通请求返回 EIO，没有固定值或时间戳回退。这仍是依赖可信启动
种子的有界机制，没有实现熵池、重播种、随机设备或 ASLR；见
[随机字节契约](../spec/syscall-abi.md#有界boot-seeded随机字节)。

## 5. 线上 BusyBox 超时，为什么最后只改睡眠锁释放

用户提供的旧线上回执是 587 分。RV musl 的 BusyBox 整组到 240 秒预算后中止，后面的
RV glibc BusyBox 与两组 Lua 没有执行。日志缺最后的 find 记录，并不能证明 find 死锁；
相同 du 输出在线上花得更久，也不能直接证明磁盘是瓶颈。

阶段 9 先对真实遍历路径测量，发现大量 inode、buffer、文件位置及 namespace 睡眠锁释放。
旧 `releasesleep` 即使没有等待者，也调用通用 `wakeup(lk)`；后者遍历 NPROC=64 的进程表，
逐个取得进程锁。目录遍历频繁释放锁，使这些空扫描成为实际成本。

现在 [sleeplock.c](../../kernel/sleeplock.c)在自己的 guard 锁内维护 waiters：

```text
获取不到睡眠锁：成功登记等待 → waiters 加一 → 睡眠 → 返回并重取 guard → 减一
释放睡眠锁：在同一个 guard 内清 owner → waiters 非零时才调用通用 wakeup
```

waiters 不能只数状态为 SLEEPING 的进程：已经被唤醒、尚未回来撤销登记的进程也在范围内。
登记、条件检查和释放必须服从同一把 guard，否则“省一次唤醒”可能变成永久漏唤醒。

在相同插桩和工作量的局部对照中，du 从 54.901 秒降到 10.804 秒，find 从 54.483 秒降到
10.746 秒。这是该对照负载的测量，不是整个系统或服务器的加速倍数。详细不变量见
[睡眠锁契约](../spec/sleep-locks.md)。通用 channel 候选筛选、Pipe 零等待者优化、伙伴算法
和调度优化仍属于[后续讨论](../plans/discussion-issues.md)，没有随这次修改全部搬入。

## 6. glibc 装载共享库，需要怎样的 mmap

内核按 PT_INTERP 启动动态装载器后，装载器还要自己寻找共享库、调用 mmap 建立布局，
然后完成重定位。找到 `libm.so` 只解决“文件在哪里”，没有解决“能否按真实权限映射”。

阶段 10 在原有独立地址空间、立即分配的模型内补充以下能力：

| 装载需求 | 当前实现 | 仍然保留的边界 |
| --- | --- | --- |
| 从官方只读盘映射共享库 | ext4 普通文件 MAP_PRIVATE，VMA 持真实文件引用 | 不提供 ext4 SHARED 写回 |
| 预约一段暂不可访问的空间 | PROT_NONE，保留物理页与专用叶标记，撤用户访问 | 不是释放内存，也不是普通 stack guard |
| 在预约布局中放入具体段 | 受限 MAP_FIXED，真实替换重叠区间 | 仅限 mmap arena，不能覆盖 ELF、brk 预留区、栈或特殊页 |
| 接受旧装载器兼容位 | 忽略已废弃的 MAP_DENYWRITE | 其他未知 flags 仍拒绝 |

VMA 是“这段虚拟地址应有什么语义”的记录，PTE 是硬件真正用于地址转换和权限检查的
页表项。PROT_NONE 必须让两者一致；恢复权限时也不能把原来不可访问的 stack guard
误认为可恢复的普通映射。两架构通过各自 PTE 定义表达叶标记，页表遍历、fork、拷贝和
释放路径都要一起认识它，不能只在 mmap 分派里加一个分支。

MAP_FIXED 也不能先拆旧页，再尝试分配新页。当前流程是：

```mermaid
flowchart LR
    V["预检区间拆分与 VMA 容量"] --> N["准备新页、文件内容和页表层级"]
    N --> W["完成必要的旧共享页写回"]
    W --> C["撤旧 PTE、同步 TLB、提交新 VMA/PTE"]
    V -->|"失败"| O["保留旧映射"]
    N -->|"失败"| O
    W -->|"失败"| O
```

这让容量不足、OOM、文件读取失败不会摧毁调用者原有映射。已经完成的磁盘写回无法撤销，
所以不能把它夸成任意外部副作用都可回滚的事务。阶段10交付时每进程最多32个VMA；
后来的P3将共享mm区间表扩为64项，并把两份准备快照移到各自的分配页，避免挤占内核栈。
单映射最多32MiB的边界保留；实现见 [linux_mmap.c](../../kernel/linux_mmap.c)，合同见
[内存映射契约](../spec/linux-memory-mapping.md)。

## 7. 文件映射超过 EOF，为什么有时是零，有时是 SIGBUS

EOF 是文件的实际末尾。以 4096 字节页、5000 字节文件、从 offset 0 映射三页为例：

| 映射范围 | 当前 ext4 PRIVATE 行为 |
| --- | --- |
| 第 1 页：0—4095 | 真实文件内容 |
| 第 2 页：4096—8191 | 前 904 字节来自文件，其余清零 |
| 第 3 页：8192—12287 | VMA 保留，但整页超过 EOF，不分配用户 PTE |

把最后一页也填成零，会让程序误以为文件还有可用内容。当前用户访问在保护允许时触发
SIGBUS/ADRERR；若保护本来就不允许访问，先得到 SIGSEGV/ACCERR。内核 `copyin/out/instr`
遇到该洞返回 EFAULT，不替用户态执行一条访存指令，也不自动补出一页。

fork 复制私有页和 NONE 页，保留 EOF 洞与文件引用；munmap、exec、exit 回收对应资源。
这补齐了当前真实装载需求，仍没有变成通用 lazy 文件缺页、可写 ext4 或共享 mm 线程。
页保护结果还须按架构和实际 QEMU 配置查看证据，不能把一种架构的检查直接算给另一种。

## 8. `/proc/self/exe` 为什么必须指向对象，不能只是保存路径

完整 libctest 的 `run-*.sh` 没有 shebang。当前盘中的 BusyBox ash 收到真实 ENOEXEC 后，
会重新执行 `/proc/self/exe` 来解释文本。阶段 7 的 shebang 只解决有 `#!` 的脚本，不能
替代这里的执行文件身份接口；内核也不能默认把任意文本当成 shell 程序。

设进程执行 `/tmp/prog`，随后这个名字被删除，或被另一个文件占用。如果只保存字符串，
再次打开它可能失败，或者悄悄打开另一份程序。当前 [proc](../../kernel/proc.h)持有
`exe_file` 引用：native pin 住真实 inode，ext4 保留真实 volume/inode 身份。

fork 继承引用；exec 先准备候选，成功才换成新对象，失败保留旧对象；exit 在进程锁外释放。
`/proc/self/exe` 与自身数字 PID 的 exe 通过这个对象 open/exec，open 另建独立文件位置，
不重新按展示路径查找。readlink 才负责显示名称，原名失效时可带 ` (deleted)` 后缀。

因此“对象还在”和“这个名字还在”是不同的问题。引用保护对象生命周期，并不冻结原生
文件的历史内容；当前也没有提供其他 PID 的执行文件权限模型、O_PATH 或完整 procfs。
具体入口见 [linux_system.c](../../kernel/linux_system.c)、[exec.c](../../kernel/exec.c)
及[当前执行文件契约](../spec/linux-dynamic-elf.md#当前执行文件与无shebang回退)。

LA musl 盘里的 `sh` 实际选 hush，它没有同样的无 shebang 回退。完整启动器因此明确选
**当前 libc 自己的 BusyBox ash**，保留原脚本、原 runner、cwd 和运行库路径，不跨库借用
另一个程序，也不改官方盘。

## 9. pread、64 位位置与 `/dev/zero`，怎样连接到 libc

阶段 10 还补了几个被原断言实际触发的接口，而非只增加 syscall 表中的名字：

| 问题 | 实际修改 | 不能据此推导的能力 |
| --- | --- | --- |
| 高文件位置被 32 位 offset 截断 | OFD 位置拓为 64 位，lseek 先检查负值及加减溢出 | 不表示原生文件容量超过原格式上限 |
| libc 要求不改变当前位置的读取 | syscall 67 真实 pread64 | pipe、console、zero 等流仍不可 seek/pread |
| 程序读取 `/dev/zero` | 真实 major 5/minor 0 设备节点，逐页复制零数据 | 不提供 zero mmap，也不是随机源 |
| libc 查询当前身份 | 暴露现有固定 root 模型的 uid/euid/gid/egid=0 | 没有凭据设置、多用户权限或 capability 模型 |

OFD 即 open file description，是内核中保存共享位置和状态的文件对象；dup 和 fork 可让
多个 fd 指向同一个 OFD。pread 的要求是“从指定位置读取，但不改变共享位置”。

当前 [filepread()](../../kernel/file.c)在可中断的 OFD 锁内保存位置、执行真实读取、
无条件恢复位置；read/write/vector/seek/getdents 的位置消费者服从同一锁。于是共享该
OFD 的另一个进程看不到中间的临时位置，错误、EOF 和短读也不会留下偏移变化。
以后加入共享 fd 表的线程时，必须重新证明并发 close 与文件引用的安全性。

lseek 到 4 GiB 以上可以合法，但读超过真实 EOF 应返回 0，不能截断后绕回文件开头；
合法位置不等于该文件系统能写出那么大的文件。zero 的后续页坏了也只返回已完成的真实
前缀，无进展则 EFAULT，不能报成功却没写数据。细节见
[文件位置契约](../spec/syscall-abi.md)与
[设备实现](../../kernel/linux_device.c)。

## 10. 接入完整脚本，还要证明子进程和临时资源已经收尾

原完整清单每组合 static 107、dynamic 110，启动器直接执行原脚本的全部 217 次调用。
五项诊断 CLI 仍保留，但不能把五项的生命周期证明直接用到全量：任意测例可能关闭继承
的 fd，所以“管道 EOF 了”不一定证明所有后代已经结束。

full 模式在私有、单工作负载 VM 中先取 `/proc` PID 基线，等实际 shell 结束，再多轮
重新枚举。新增 PID 必须明确是 zombie，或读取时已经 ENOENT，才能记为已关闭；随后还
要有一轮没有新未知 PID，防止刚检查的子进程临退出前又派生后代。

读失败、仍存活的未知进程、达到枚举边界或 128 轮耗尽都只能记 deferred，保留临时资源、
返回非零，并中止后续平台组。这个证明依赖当前 PID 单调不复用、独立 mm，以及基线父进程
和 watchdog 不再派生工作；未来线程模型不能自动继承它。

准备 `/tmp`、musl 解释器链接和 `/bin/sh` 时也记录 dev/ino/type/target 与拥有权；只清理
自己创建且身份未变的对象，不无条件删除原有目录。平台还用真实 pipe gate，先创建稳定
watchdog，再放行 launcher，避免 launcher 把稍后出现的 watchdog 当作泄漏。延时几秒不能
代替这个同步关系。Linux wait4 状态缓冲使用四字节 int，也不能拿未完全覆写的八字节 long
来比较退出码。

当前 [contest](../../user/contest.c)按 basic→BusyBox→Lua→libctest 串行运行，各套件先
musl 后 glibc；[init](../../user/init.c)最后同步并主动关机。libctest 保留原 runner 的
每 case 五秒限制，外层 watchdog 只监管完整脚本。提交构建安装必要 launcher，诊断程序
按需选装，仍保留原生 `writebig` 的空间和断言，没有通过扩大磁盘掩盖安装容量问题。

## 11. “执行完整”和“全部通过”必须分开读

原 runner 有一个特殊约定：即使打印 `Pass!`，成功路径也返回 1。反过来，原 shell 最后
一次 echo 返回 0，也不能证明前面的 217 个测例全通过。因此验证需要同时保留：

| 观察层 | 回答的问题 |
| --- | --- |
| 原身份、顺序、START/END | 该跑的原调用是否完整执行，有没有遗漏、重复或串组 |
| 每项 Pass/FAIL、诊断及超时 | 原功能断言是否成功 |
| shell/launcher 退出和生命周期 | 启动、等待与清理是否可靠结束 |
| 官方原参考评分器重放 | 指定版本评分规则怎样解释这份日志 |

[libctest.py](../../scripts/boot/libctest.py)分别报告 harness 与 functional 状态；
[submission.py](../../scripts/boot/submission.py)还核对八组顺序和最终汇总。测例正文的
原字节可保留，例如 socket 错误输出中的 NUL 只影响该项判断；损坏的控制标记仍必须拒绝。
真实功能失败会让严格 CLI 返回 1，不能因为自动关机就宣布全套 PASS。

以状态表保存的 **阶段 10 A240** 记录为例，四组合共执行 868 次原调用，全部运行：
独立整轮 691 通过、177 失败；平台 QEMU 10.0.2 为 692/868，9.2.1 为 691/868。
不同轮各有一项原五秒超时，不能挑最好片段拼成一次结果。后续 B240 只改未被原脚本调用的
项目自测，完整清单采用实际内核/调用 ELF 重建绑定；这也不等于 B 又实跑了一遍全量。

本地平台原参考评分为 1352/1351，包含其他已接入套件；线上最新回执仍是旧版 587 分。
本地结果不能覆盖尚未取得的新线上回执。原参考评分器期待每组合 220 身份，而当前盘缺
三个原调用，所以功能分母 217、参考分母 220，不能改盘补造缺项。逐架构/libc、失败分类、
源码快照、资源和证据都以[唯一状态表](../spec/official-test-status.md)为准。

## 12. 下一步为何转向线程与 socket，而不是给剩余调用返回 0

当前 musl 每组合常规剩 25 项，主要是线程/futex 与 socket；glibc 还包含额外 futex
消费者、纯 libc 契约、locale 资源以及会话模型差异。例如 iconv 路径没有显式创建 pthread，
仍可能使用 futex，不能仅按测试名字归类。Linux 参考运行可以帮助定位库或资源问题，但
参考系统的 Pass 不能计为 WHU-OS 的成绩。

futex 的核心是把“用户内存中的条件”与“内核里的等待/唤醒”原子衔接。若恒定返回 0，
等待者可能忙转、丢失同步或破坏互斥；clone 复制独立 mm 也不能冒充共享地址空间线程。
下一阶段需要一并设计共享 mm/fd 生命周期、TLS、线程退出与回收、clear_child_tid、
robust/取消和信号规则，再按真实调用者补 futex；socket 也需要自己的真实端点和等待语义。
这些依赖按用户决定留待下一阶段，当前原失败继续保留。

性能候选则先留在[discussion-issues](../plans/discussion-issues.md)：功能测试稳定后，
对相同资源和负载定位热点，再决定是否引入 channel/Pipe、分配器或调度优化。参考 F7LY
有助于理解前提和竞争，但不会自动给当前 C 内核带来它的共享模型或测试成绩。

读完本讲回看源码时，可以沿着一条真实失败链逐层定位：原脚本是否启动、runner 是否能
等待、ELF/共享库是否能装载、syscall 是否履行契约、最后是否真正回收。这样每次修复都
有明确的调用者、边界和证据，接入提交入口也能保持可解释、可复现。
