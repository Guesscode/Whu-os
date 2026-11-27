# WHU-OS 比赛镜像里的 LTP 主要测试用例

LTP（Linux Test Project）用用户态程序检查操作系统能否兑现 Linux 接口的约定。以 `fork01` 为例，内核既要创建子进程，又要让父进程拿到正确的 PID 和退出状态；以 `rename01` 为例，改名后对象的 inode 要保持一致，旧名字也必须消失。理解一个用例，最有价值的问题是：**程序做了什么，随后又通过哪个接口检查结果？**

对 WHU-OS，目前最明确的发现发生在测试框架启动阶段。2026-11-25 的本地记录中，4 个身份查询用例在两种架构、两种 libc 上共运行 16 次，全部在临时目录的 `chown` 操作处收到 `ENOSYS`，以 `TBROK` 结束。要判断这 4 个接口本身的兼容性，还需要让程序走到各自的断言。[RISC-V 运行记录](logs/run/docker-plus-v0ODnwdi/riscv-qemu/summary.json) · [LoongArch 运行记录](logs/run/docker-plus-v0ODnwdi/loongarch-qemu/summary.json)

后续按 LTP 源码核对了这些身份用例的后置前提：`getpid01`、`getppid01` 还会读取当前未提供的 `/proc/sys/kernel/pid_max`，`getgid01` 会查找 `nobody` 并调用 `setgid`；`get_robust_list01` 后半段还要求 `setuid(1)`，当前列为 deferred。B 侧当前清单在 `scripts/boot/ltp-cases.json` 逐项登记 28 个候选，覆盖旧框架进程、信号、管道、socket 与 VM 测例，并保留 `getuid01` 作为新框架 IPC 阻塞诊断。最新 28 项清单四组合运行中，`string01`、`sigaction02`、`kill12`、`connect01`、`listen01`、`send01`、`sendto01` 均以退出码 0 通过；musl 的 `sysconf01` 两架构也退出 0，glibc 则因 `_SC_CHILD_MAX` 的 TFAIL 非零退出。每架构共有 19 个二进制零退出（musl 10、glibc 9）；其中 `fork05` 无结果行，单独列作 no-result。`pause02/03`、`sigaction02`、`sigprocmask01` 的四组合复测已完成。`wait01` 使用新框架，源码确认其断言前也会先经过已知阻塞的 IPC chmod，因此暂列 deferred。[当前 smoke 清单](scripts/boot/ltp-cases.json) · [B/A 分工计划](docs/plans/team-validation-roadmap.md)

## 1. 这份讲解对应哪套测试

源码取自比赛测试仓库 `pre-2025` 的固定提交 `8b58dd16`，LTP 子目录为 `ltp-full-20240524`。两张官方镜像各有 **2,840 个 glibc 目录普通文件、2,820 个 musl 目录普通文件**。其中有独立程序、脚本及辅助程序，目录文件数不能直接换算成独立断言数或分数。下文选取的具名用例都已在两张盘的两套 libc 清单中核对；当前 B 侧候选清单包含 28 项，完整来源和筛选依据见 `scripts/boot/ltp-cases.json`。[比赛测试仓库固定版本](https://github.com/oscomp/testsuits-for-oskernel/tree/8b58dd16d26d30f7c74d48d5832d870d3051b703) · [RISC-V 清单](logs/run/docker-plus-v0ODnwdi/riscv-qemu/image-cases.tsv) · [LoongArch 清单](logs/run/docker-plus-v0ODnwdi/loongarch-qemu/image-cases.tsv)

盘内入口遍历当前 libc 的 `ltp/testcases/bin`。遇到普通文件，先打印 `RUN LTP CASE`，执行文件，再打印文件名和退出码。这个版本的包装脚本会**无条件打印** `FAIL LTP CASE … : $ret`，即使退出码是 0。读日志时，先找对应程序的结果行，再核对退出码和组结束标记。线上回执只给了 LTP 总分 0，单靠这个数字无法还原执行过哪些程序。[入口脚本源码](testsuits/current/source/scripts/ltp/ltp_testcode.sh)

## 当前本地 smoke 阻塞

`scripts/docker-run-plus.sh both ltp` 按 `scripts/boot/ltp-cases.json` 运行 28 个候选。最新批处理结果在 `logs/run/docker-plus-wincghEk/`：每架构 202 个 `TPASS` result token，双架构合计 404；这是本地断言计数，不是官方分数。四组合共 42 次二进制退出码为 0（每架构 musl 11、glibc 10），其中 38 次有 TPASS，36 次满足无失败/警告且退出 0 的严格本地分类。新增 `fdatasync02` 每组合产生 2 个 TPASS，但 signal 48 的 TWARN 令其退出 4；新增 `set_robust_list01` 每组合 2 个 TPASS、`sigaction01` 每组合 4 个 TPASS，均无警告且退出 0；两项增加 8 次本地零退出代理。零退出只是和本地包装脚本一致的候选级代理，不代表全部断言通过：`fork05` 虽退出 0，但只产生 TINFO，没有结果行，应标记为 no-result。四组合中，`string01`、`sigaction02`、`kill12`、`connect01`、`listen01`、`send01`、`sendto01`、`set_robust_list01`、`sigaction01` 有结果且退出 0；musl `sysconf01` 也退出 0，但有 TCONF。旧框架部分测试仍报告 signal 48 不支持，故保留 partial 状态。`sysconf01` 每组合执行 56 项查询：musl 为 37 TPASS、19 TCONF；glibc 为 45 TPASS、10 TCONF、1 TFAIL。glibc 的失败是 `_SC_CHILD_MAX` 返回 `EOPNOTSUPP(95)`，对应内核 `prlimit64` 当前不支持 `RLIMIT_NPROC`。`recv01` 和 `recvfrom01` 四组合均有真实 TFAIL：内核对 MSG_OOB、MSG_ERRQUEUE 返回 `EOPNOTSUPP(95)`，与用例期望的 errno 不同；`recvfrom01` 还发现非法地址指针的错误优先级差异。这些 socket 语义属于 A 侧缺口，B 侧保留失败证据。`mprotect01` 每组合两条 TPASS 后因 `/dev/zero` 共享映射 TBROK；`munmap03` 因 `RLIMIT_DATA` 返回 `EOPNOTSUPP(95)` TBROK；`getuid01` 在 `setup_ipc()` 阶段因 `fchmodat(53)` 返回 ENOSYS 而 TBROK，尚未进入 `getuid()` 断言。`sched_getaffinity(123)` 和 `umask(166)` 的 ENOSYS 仍是非致命记录。官方回执仍为 LTP 0，TPASS token 数不能直接换算成官方得分。逐项结果与统计在该目录的两份 `summary.json`、`ltp-pass-counts.json`；`wait01` 因同一公共 `fchmodat(53)` 阻塞仍列 deferred。

前后两个阻塞点都是公共 Linux syscall/VFS 路径：`fchownat(54)` 与 `fchmodat(53)`；`sched_getaffinity(123)` 是当前非致命探测。lwext4 有独立的 path-based `whu_lwext4_chown()` 和 `whu_lwext4_chmod()` 后端入口，但本次 `/dev/shm` 落在 guest 根目录路径，未经过可写 ext4 p3；因此后端入口的存在不能算该 LTP 阻塞已修复，也不能记为 LTP 通过。官方 testsuits 维护者确认评分会按每条 LTP 测例的 `PASS` 统计，[issue #54](https://github.com/oscomp/testsuits-for-oskernel/issues/54)；扩展入口会将串口检测到的未实现 syscall 编号加入每条用例的 summary，便于按阻塞成因推进。

作为边界对照，同日 `scripts/test-lwext4-host-image.sh` 在私有 ext4 镜像通过，覆盖 chmod/chown/set-times 元数据操作及相关后端行为；收据在 `logs/run/lwext4-host-ltp-blocker-20261126/`。这是 B 的后端专项结果，不会抵扣四组合 LTP 的 0 个 TPASS。

随后 B 修正了 lwext4 `chown` 对 `-1` 的处理：它必须表示“保留该属主字段”，不能把 `0xffffffff` 写进 inode。host 专项分别检查保留 UID、保留 GID、两者都保留，并检查更新后仍可读回原值；测试在 vendored 上游源哈希通过后再次通过，记录在 `logs/run/lwext4-chown-sentinel-pinned-20261126/`。LTP 本次路径仍在 guest 根目录，所以这项后端修复不会绕过尚缺的公共 `chmod`。

## 2. 一条结果究竟说明什么

| 输出 | 含义 | 应当检查什么 |
|---|---|---|
| `TPASS` | 当前断言观察到了预期行为 | 同一个程序可能还有其他断言，继续看到本用例结束。 |
| `TFAIL` | 已经执行检查，实际结果偏离预期 | 对照返回值、数据内容、对象状态和错误码。 |
| `TBROK` | 测试执行条件或过程被破坏 | 先找触发中断的操作，例如临时目录、子进程或辅助文件准备失败。 |
| `TCONF` | 当前配置不满足该项运行条件 | 检查可选功能、架构条件、权限或辅助程序是否齐备。 |
| `TINFO`、`TWARN` | 进度说明或警告 | 连同后面的断言一起读。 |

在 C 源码里，`SAFE_*` 常用于准备或清理。这样的调用一旦失败，框架可以提前结束。真正的判定往往写成 `TST_EXP_*` 或显式的 `if`。例如一个负向用例调用失败并收到预期的 `errno`，就应得到 `TPASS`。只统计系统调用“成功了几次”会读反这类结果。[结果标志定义](testsuits/current/source/ltp-full-20240524/include/tst_res_flags.h) · [断言宏](testsuits/current/source/ltp-full-20240524/include/tst_test_macros.h)

## 3. 进程身份、创建和退出

| 用例 | 源码做了什么，怎样判定 | WHU-OS 需要提供的行为 |
|---|---|---|
| `getpid01` | 从 `/proc/sys/kernel/pid_max` 读取上限，创建子进程，检查子进程读到的 PID 大于 1 且不超过该上限。 | proc 文件可读，进程能创建和回收，子进程能查询自己的 PID。 |
| `getppid01` | 同样先读 `pid_max`，随后检查返回的父 PID 是否超过上限。这个版本只检查上界。 | 提供可解析的 proc 内容和父 PID 查询。即使此项通过，也需其他用例检查重设父进程等行为。 |
| `getuid01` | 使用 LTP 的 `GETUID()` 包装和 `TST_EXP_POSITIVE`。该版本的宏接受非负值，因此 UID 0 合法。 | libc 调用能到达正确的身份查询入口，返回合法 UID。 |
| `getgid01` | 框架查找 `nobody` 的账户记录，设置其 GID，再检查 `getgid()` 是否等于该账户的组号。 | 需要用户态账户记录、设置组身份的权限，以及能随进程更新的真实 GID。 |

这四项解释了为什么“已经实现 getpid”仍可能在比赛盘上得不到任何关于 PID 的结论。实测中 `chown(path, -1, 0)` 出现在临时目录准备阶段，其中 `-1` 要求保留原所有者，`0` 是目标组号。日志显示此调用返回“功能未实现”。即使越过这一步，`getpid01` 和 `getgid01` 的下一层依赖也不同。[getpid01](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/getpid/getpid01.c) · [getppid01](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/getppid/getppid01.c) · [getuid01](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/getuid/getuid01.c) · [getgid01](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/getgid/getgid01.c)

- **sigaction01** 安装带 `SA_RESETHAND`、`SA_SIGINFO` 的 SIGUSR1 handler，并检查 handler 运行时的 action flags、当前信号是否按规则屏蔽，以及通过 `kill` / `pthread_kill` 自发信号后的 `siginfo_t`。四组合均有 4 个 TPASS、退出码 0；它实际验证了普通信号处理路径，不代表实时信号队列已实现。[源码](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/sigaction/sigaction01.c)
- **set_robust_list01** 先传入错误的结构长度，检查 `EINVAL`，再用 24 字节长度登记当前线程的 robust-list head，检查成功。它只验证登记接口的长度检查和基本存储，不覆盖线程退出时遍历 robust list 并修复 owner-dead futex 的完整内核行为。本地四组合都得到 2 个 TPASS、退出 0。[源码](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/set_robust_list/set_robust_list01.c)
- **fork01** 创建子进程。子进程把自己的 PID 写进文件，以 42 退出。父进程等待指定子进程，检查返回的 PID、正常退出标志和退出码 42，再读文件交叉验证 PID。仅仅让父子执行流都继续运行，还不足以通过这一项。[源码](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/fork/fork01.c)
- **waitpid01** 检查另一种退出路径。子进程因指定信号终止后，父进程检查返回 PID、`WIFSIGNALED` 和 `WTERMSIG`。内核要在等待状态字中保留终止原因，普通退出码无法代替信号编号。[源码](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/waitpid/waitpid01.c)
- **execve01** 在 `PATH` 中查找辅助程序 `execve01_child`，fork 后向它传入参数 `canary` 和测试环境变量。这里同时用到可执行文件装载、初始用户栈里的参数与环境，以及框架在新程序中的初始化。若辅助程序找不到，父程序会先报告 `TCONF`。[父程序](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/execve/execve01.c) · [辅助程序](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/execve/execve01_child.c)

## 4. 文件系统：数据、偏移、元数据和名字

下面的接口都涉及文件，但每个用例观察的对象不同。排查时应从失败断言反推负责它的那层，例如 `lseek01` 的偏移错误和 `rename01` 的旧目录项残留就是两类问题。

| 用例 | 操作与核心判据 |
|---|---|
| [open01](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/open/open01.c) | 创建带 sticky 位的文件，并用 `O_DIRECTORY` 打开目录。对打开的 fd 做 `fstat`，分别检查 sticky 位和目录类型位。能拿到 fd 只是第一步。 |
| [read01](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/read/read01.c) | 准备一个写入 512 字节的文件，把偏移移回开头后调用 read。此版本主要检查读取未返回错误并打印读到的数量，不能据此推断所有短读和内容校验都已覆盖。 |
| [write01](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/write/write01.c) | 写入指定长度的数据，检查系统调用成功且返回的字节数等于预期长度。 |
| [lseek01](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/lseek/lseek01.c) | 对预先写有已知数据的文件移动偏移，检查返回的新位置，再从那里读取并检查内容。返回值正确却没有更新打开文件的偏移，也会暴露。 |
| [dup01](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/dup/dup01.c) | 复制 fd，对两者执行 `fstat` 并比较 inode 编号。该用例直接验证两个描述符指向同一文件对象。 |
| [fdatasync02](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/fdatasync/fdatasync02.c) | 验证 `fdatasync(-1)` 返回 `EBADF`，再验证 `/dev/null` 上的 `fdatasync` 返回 `EINVAL`。本地四组合的两条断言都得到 TPASS，但旧框架在执行前还因 signal 48 不受支持输出 TWARN，进程最终退出 4，不能算整项通过。 |
| [stat01](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/stat/stat01.c) | 对准备好的路径读取元数据，检查 UID、GID、大小、模式和链接数。实现要同时处理文件系统元数据和用户态结构体布局。 |
| [rename01](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/rename/rename01.c) | 分别给文件和目录改名。比较改名前后的设备号及 inode，并确认用旧路径查询得到 `ENOENT`。单纯复制内容再新建对象可能丢失身份。 |

## 5. 管道、就绪通知和套接字

- **pipe01** 通过管道写入一段已知数据，再读回并比较长度和内容。它检查读写端是否连接到同一缓冲区。更复杂的阻塞、并发与关闭行为还需其他测试覆盖。[源码](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/pipe/pipe01.c)
- **poll01** 检查可写端的 `POLLOUT` 和有数据可读时的 `POLLIN`，同时读取 `revents`。实现若只返回正的就绪数量，却没有填写每个 fd 的事件位，程序仍会失败。[源码](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/poll/poll01.c)
- **socketpair01** 重点检查错误分支。例如非法地址族应给出 `EAFNOSUPPORT`，非法类型应给出 `EINVAL`。它关心的是套接字 API 能否向 libc 准确描述失败原因。Netperf 能测出 TCP 吞吐，对这些断言没有直接证明力。[源码](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/socketpair/socketpair01.c)

## 6. 虚拟内存：映射边界、解除映射、修改权限

- **mmap01** 使用长度不足整页的文件。文件末尾到该页末尾的区域应可读，初始值应为零；对这段尾部区域的修改不应写回为文件内容。实现要同时保存文件的字节长度和页对齐后的映射范围。[源码](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/mmap/mmap01.c)
- **munmap01** 先建立映射，再解除映射，并观察随后访问该地址的行为。正确结果要求映射确实失效。只从内核的映射记录里删除一项，却保留仍可访问的页表项，会造成用户可见的差异。[源码](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/munmap/munmap01.c)
- **mprotect01** 区分多种拒绝原因，包括未映射地址的 `ENOMEM`、页起点不对齐的 `EINVAL`，以及试图给受限文件映射增加写权限的 `EACCES`。把所有非法请求统一返回一个错误码，无法通过这一组。[源码](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/mprotect/mprotect01.c)

## 7. 时钟、睡眠、同步与进程间通信

| 用例 | 它在检查什么 | 实现要点 |
|---|---|---|
| [clock_gettime01](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/clock_gettime/clock_gettime01.c) | 查询多种时钟，区分支持情况，同时检查调用确实填入了合理的 `timespec`。 | 区分时钟 ID，按 ABI 写回秒与纳秒字段。 |
| [nanosleep01](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/nanosleep/nanosleep01.c) | 定时框架在调用前后取时并采样，测试函数还检查正常完成时返回 0。 | 线程要实际休眠并由定时器唤醒。一个立即返回成功的空实现会反映在测量值上。 |
| [futex_wait01](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/futex/futex_wait01.c) | 内存值匹配、等待超时应得到 `ETIMEDOUT`；初值与期望值不同时应得到 `EWOULDBLOCK`。还分别检查带和不带 private 标志的路径。 | 在进入等待前比较用户内存，把“无需等待”和“等待后超时”区分开。 |
| [semget01](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/ipc/semget/semget01.c) | 建立 System V 信号量集合，读取其属性，检查信号量数量和创建者有效 UID。 | 分配可查询的 IPC 对象，保存数量与所有者元数据。 |
| [msgget01](testsuits/current/source/ltp-full-20240524/testcases/kernel/syscalls/ipc/msgget/msgget01.c) | 建立 System V 消息队列，发送并接收消息，然后比较收发内容。 | 创建、发送、接收必须使用同一队列状态。单独返回一个有效外观的队列 ID 无法完成往返。 |

## 8. 如何把一条 LTP 报错定位到 WHU-OS

以这次 `getpid01` 为例，串口中的第一条决定性结果是 `TBROK: chown(...) failed: ENOSYS (38)`。先定位到框架准备临时目录，再核对 libc 的实际系统调用。RISC-V/glibc 的这份串口在报错前记录了未实现的系统调用 54，对应 `fchownat`。因此第一处可以复查的是文件所有者和组的变更路径。等准备阶段通过，再检查 proc 文件和 PID 断言。把这三个阶段写进同一条复现记录，可以避免把同一个框架错误误记成四种身份接口故障。[原始串口](logs/run/docker-plus-v0ODnwdi/riscv-qemu/ltp/glibc/getpid01/guest.log) · [框架临时目录实现](testsuits/current/source/ltp-full-20240524/lib/tst_tmpdir.c)

定位其他用例也可以沿用这一读法：先记录架构、libc、用例名和第一条结果，再找到源码里的对应断言。如果是数据不一致，追踪写入与读回经过的对象；如果是 `errno` 不一致，核查内核返回值到 libc 的转换；如果是超时，确认等待的事件及负责唤醒的路径。最后保留退出码和串口原文。仓库里可以从这些实现开始读：[文件系统](kernel/linux_fs.c)、[文件映射](kernel/linux_mmap.c)、[就绪通知](kernel/linux_poll.c)、[信号](kernel/linux_signal.c)、[套接字](kernel/linux_socket.c)。

在已安装官方测试环境的本机，从仓库根目录执行以下命令可运行 B 侧阶段性 smoke 清单。当前用例名、源码和筛选理由以 `scripts/boot/ltp-cases.json` 为准。`ltp-pass-counts.json` 同时保存 TPASS token 数和退出码为 0 的二进制数；两项都是本地诊断数据，不是官方积分。比如 `fork05` 的退出码虽为 0，但没有测试结果行，不能算功能通过。每次会新建结果目录，`image-cases.tsv` 便于查盘内文件，`input.json` 记录清单和镜像身份，`summary.json` 分类记录通过、断言失败、框架中断、条件不足及无结果，逐项 `guest.log` 保留串口现场。讲义中其他具名用例用于解释测试源码，不代表当前已执行。

```sh
SUBMISSION_QEMU_VOLUME=whu-qemu-9-2-1 scripts/docker-run-plus.sh both ltp
SUBMISSION_QEMU_VOLUME=whu-qemu-9-2-1 scripts/docker-run-plus.sh both ltp-batch
SUBMISSION_QEMU_VOLUME=whu-qemu-9-2-1 LTP_CASE_TIMEOUT=120 PLUS_TIMEOUT=7200 scripts/docker-run-plus.sh both ltp-full
```

`ltp` 每个用例单独冷启动，`ltp-batch` 在每个架构/libc 上用同一个客体按清单顺序运行。26 项候选的批处理与冷启动逐项结果相同；最新 28 项批处理结果在 `logs/run/docker-plus-wincghEk/`，记录 404 个 TPASS token、42 次零退出、38 次零退出且有 TPASS、36 次严格通过（均为双架构总数）。该模式为扩大本地筛查减少 QEMU 重启，不改变官方测试入口或分数。

`ltp-full` 则按固定测试环境的盘内文件清单遍历 `ltp/testcases/bin/` 下全部普通文件，并按 shell glob 顺序直接执行。每个架构/libc 使用一个客体；本地 runner 会把辅助盘 p3 ext4 挂到 `/tmp`，给 LTP 框架临时文件提供可写空间。每项开始前只清理 `/tmp/LTP_*` 和 `/dev/shm/ltp_*`，避免失败项留下的框架临时文件污染后续用例；可用 `LTP_CASE_FILTER=linkat02,fallocate02` 限定文件名做短回归。单项超过默认 120 秒（可用 `LTP_CASE_TIMEOUT` 调整）时，宿主会结束该 QEMU 客体、记录超时，然后重启客体继续后面的文件。整组最长运行时间由 `PLUS_TIMEOUT` 控制。它用于发现候选清单之外的 PASS，逐项日志落在 `ltp-full/` 子目录。注意，p3 挂载是本地扩展 runner 的环境准备；固定测试仓库的 `ltp_testcode.sh` 本身只遍历并执行文件，不含这条挂载命令。

截至 2026-11-27，四种架构/libc 组合的全盘扫描均已跑完，共执行 11,320 个文件：RV-musl 2,820 个、RV-glibc 2,840 个、LA-musl 2,820 个、LA-glibc 2,840 个。合计 207 个零退出、407 个 TPASS token、45 个“零退出且有 TPASS”的严格通过项，客体因单项超时或异常重启 46 次。这个扫描基于合并远端提交前的代码快照；合并后重新跑的 28 项批处理统计与之前相同。之后的 runner 复核在每项前清理 `/tmp/LTP_*` 和 `/dev/shm/ltp_*`，避免前序失败留下的 LTP 临时目录耗尽后续用例空间。LoongArch musl 的 `linkat02` 从原先 `mkdtemp()` ENOSPC 推进到 `chown(...,-1,0)` syscall 54 ENOSYS；`fallocate02` 也在同一 `chown` 初始化处停止，`chmod01` / `chown05` 则卡在 syscall 53 ENOSYS。清理只修正本地运行环境，没有产生新的 TPASS。它们是本地筛查指标，不能折算成官方分数；线上 LTP 当前仍为 0。完整记录见 [官方测试状态](docs/spec/official-test-status.md) 和 [本地分数与验收记录](ONLINE-SCORES.local.md)。

更多 LTP 子系统还涉及调度、文件系统专项、设备驱动、容器和资源控制等。判断某一专项是否适用于比赛内核，要同时核对镜像里的程序、所需内核配置与设备，以及实际运行记录。[LTP 内核测试目录](testsuits/current/source/ltp-full-20240524/testcases/kernel) · [WHU-OS 测试资源清单](docs/spec/test-inventory.md)

### `/dev/shm` 软链接实验结论（2026-11-27）

把 `/dev/shm` 指向 p3 ext4 `/tmp` 没有增加 TPASS 或严格通过，`getuid01` 仍在 chmod syscall 53 `ENOSYS` 处 TBROK；记录为 `logs/run/docker-plus-1JjgeUWU/`。ext4 不能代替 tmpfs，因此 runner 中已撤回该软链接。正式布局下重跑 `linkat02`、`fallocate02`、`chmod01`、`chown05` 的双架构双 libc 结果在 `logs/run/docker-plus-lsptcEHo/`：四组合全部 TBROK，前两项卡在 `chown(...,-1,0)` syscall 54，后两项卡在 `/dev/shm` 的 chmod syscall 53。没有新增本地 PASS 或官方分数；下一步需要 A 接入公共 `fchownat(54)`、`fchmodat(53)`，再由 B 验证它们实际调用 lwext4 后端。

### 合并 GitLab 后的完整全盘扫描（2026-11-27，本地诊断）

2026-11-27 使用 `SUBMISSION_QEMU_VOLUME=whu-qemu-9-2-1 LTP_CASE_TIMEOUT=120 PLUS_TIMEOUT=7200 scripts/docker-run-plus.sh both ltp-full`。源码快照基于本地 merge commit `9381dd7`，含未提交 B 改动；`source.tar` SHA-256 为 `8f83b727f873010feaef90513cf6419e30ed17c301f22746ea93f4b72c9ca6de`。运行目录 `logs/run/docker-plus-0JHYtdaV/`。四组合完整执行 11,320 个普通文件，runner 最终返回 1，表示 LTP 用例失败，不是扫描中断。

| 组合 | 文件 | 退出码 0 | TPASS token | 严格通过 | 客体重启 |
| --- | ---: | ---: | ---: | ---: | ---: |
| RISC-V musl | 2,820 | 65 | 128 | 15 | 13 |
| RISC-V glibc | 2,840 | 68 | 142 | 16 | 16 |
| LoongArch musl | 2,820 | 72 | 134 | 18 | 14 |
| LoongArch glibc | 2,840 | 68 | 141 | 16 | 16 |
| 合计 | 11,320 | 273 | 545 | 65 | 59 |

退出码 0 是本地包装脚本 PASS 判据代理；严格通过要求有 TPASS、无 TFAIL/TBROK/TCONF/TWARN 且退出码为 0。TPASS token 是测试断言数，不能直接折算为官方点数。全盘日志中 4,696 个普通文件运行报告 syscall 53 未实现，600 个报告 syscall 54 未实现；大量用例在主体开始前被阻断。线上最新 LTP 回执仍为 0，未绑定本轮源码 SHA。完整逐项结果见各架构的 `ltp-full/{musl,glibc}/`、`ltp-pass-counts.json` 和 `summary.json`。
