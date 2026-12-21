# 双架构 syscall ABI 与 ELF 契约

本页描述 `kernel/syscall.c`、`kernel/sysfile.c`、`kernel/sysproc.c` 和
`kernel/exec.c` 的实际支持范围。表中“已分派”表示有处理函数，不代表完整 Linux
语义。测试盘结果另见 [basic 兼容性](basic-compatibility.md)。

## 分派与架构边界

进程根据自身 `syscall_abi` 查询 xv6 或 Linux 表，不跨表回退。两架构使用共同的
Linux asm-generic 调用编号；完整 64 位 `a7` 先做表边界检查，参数取 `a0`–`a5`，
返回值写入 `a0`。RISC-V 通过 `ecall`，LoongArch 通过 `syscall 0` 进入各自异常
入口，trapframe 布局由架构头文件及汇编偏移校验约束。

Linux 未分派调用返回 `-38`（`ENOSYS`）；xv6 未分派调用返回 `-1`。错误码是 ABI
返回值，不能因 libc 探测某个可选调用而改为恒定成功。

## Linux 已分派接口

分派表共 **124 个入口**。本轮在 200 项快照的 120 个入口上新增 50、52、286、287。十一套件恢复候选恢复了 `getpgid` 与 `getsid`。
全套件候选新增 `linkat`、`fallocate`、`clock_getres`、`socketpair` 和七个调度入口。
此前的 104 个入口已包含 `umask`（166）、`fchownat`（54）、`fchmodat`（53）、`setpgid`（154）及 `msync`（227）。
NET3 时为 99 个入口（新增setitimer103，NET1/NET2新增13个socket入口和setsid157；iozone后为84）（iozone新增pselect6(72)、sync81与SysV194—197）（P3新增robust99/100；PR #8新增futex98，PR #4新增madvise233；P2新增普通信号tkill/tgkill，PR #3接入truncate/ftruncate、fsync/fdatasync及定位写68；阶段10为67、阶段8为62、A+B为61、
137轮为60、阶段6G为59、阶段5B为32）。阶段10还在既有mmap/mprotect/prlimit等入口
补真实语义，不因扩展能力重复计算syscall数量；
历史小集合和最新全量结果分别见[当前状态](official-test-status.md)。P2线程组已完成约定验收（E69）；本节描述接口，不能代替当前快照的guest及官方测试证据。

| 编号 | 调用 | 当前能力与限制 |
| --- | --- | --- |
| 17 | `getcwd` | 返回维护的 Linux 绝对工作目录，检查缓冲区长度 |
| 23、24、25 | `dup`、`dup3`、`fcntl` | 共享文件引用 / 偏移，描述符 CLOEXEC 独立；dup3 支持 O_CLOEXEC，拒绝同一 fd；支持 DUPFD / GETFD / SETFD / DUPFD_CLOEXEC / GETFL / SETFL。原生卷、x0 与 p3 的 inode 支持非阻塞 POSIX 字节范围锁 GETLK / SETLK，关闭此进程持有的同 inode 任一 fd 会释放其锁。F_SETLKW 与 OFD 锁尚未接入。 |
| 34、35 | `mkdirat`、`unlinkat` | 在可写 xv6 层操作，支持已声明的 dirfd / 路径解析；只读 ext4 不可删除，无完整权限及 whiteout 语义 |
| 49、50 | `chdir`、`fchdir` | 按路径或已打开目录切换 cwd。原生卷按 inode 识别，p3 校验打开对象，x0 支持只读目录。已删除的原生目录可通过 fd 进入，随后 getcwd 返回 ENOENT。 |
| 56 | `openat` | 支持读 / 写模式、`O_CREAT`、`O_EXCL`、`O_TRUNC`、`O_DIRECTORY`、`O_CLOEXEC`；64 位 ABI 接受 O_LARGEFILE 且不扩大后端文件大小上限；支持 APPEND / NONBLOCK / NOFOLLOW；无通用 copy-up 及完整 flags |
| 29 | `ioctl` | 真实字符设备RTC_RD_TIME，console/tty未知请求ENOTTY；cmd取低32位，详见设备契约 |
| 39、40、43、44 | `umount2`、`mount`、`statfs`、`fstatfs` | 真实辅助盘FAT16及挂载引用/统计，见[资源与挂载](mount-resources.md) |
| 45、46 | `truncate`、`ftruncate` | native与FAT regular file按真实后端截断；拒绝活跃映射，native扩展为稀疏零区；路径截断遵守只读ext4边界 |
| 47 | `fallocate` | 校验范围及可写 fd。普通预分配和 `KEEP_SIZE` 请求超过 p3 总容量时返回 ENOSPC，其他尚未支持的分配返回 EOPNOTSUPP。 |
| 52、53、54 | `fchmod`、`fchmodat`、`fchownat` | 52 钉住已打开的文件，保留 dup、改名和解除链接后的对象身份。原生卷和可写 p3 的权限位、属主、属组及 ctime。53 取三个参数并跟随末分量链接，54 支持 `AT_SYMLINK_NOFOLLOW` 及 `AT_EMPTY_PATH`。 |
| 57 | `close` | 释放 fd 持有的文件引用 |
| 59 | `pipe2` | 建立管道，支持 flags=0 / O_CLOEXEC；坏用户数组、fd 耗尽、全局文件对象 / 页分配失败分别保留 EFAULT / EMFILE / ENFILE / ENOMEM，失败回收全部端点 |
| 61 | `getdents64` | 将已有目录视图转成 Linux 目录记录，受当前文件后端与路径模型限制 |
| 63、64 | `read`、`write` | 使用真实文件 / 管道 / 设备后端；官方ext4只读、辅助p3经挂载可写；部分后端错误统一折算，尚非完整 Linux 错误细分 |
| 73 | `ppoll` | 实际fd就绪、逐槽revents、单调超时和临时mask；观察延迟至多一个现有tick，详见下节 |
| 62、65、66 | `lseek`、`readv`、`writev` | 普通文件 / 管道向量 I/O、共享偏移及部分完成；管道不可 seek，设备多 iovec readv 不支持 |
| 67 | `pread64` | 真实位置读取，保持共享OFD位置；支持既有可seek后端，流为ESPIPE，边界与前缀见下节 |
| 68 | `pwrite64` | OFD锁内定位写后恢复共享位置；native/FAT/可写ext4及可写块设备复用真实写路径，保留APPEND及后端边界 |
| 69、70 | `preadv`、`pwritev` | 在给定的 64 位偏移完成向量 I/O，保留共享文件位置。管道返回 ESPIPE。 |
| 286、287 | `preadv2`、`pwritev2` | flags=0 时支持显式位置，以及 offset=-1 时消费并推进共享位置。管道只接受后一种用法。非空传输指定 RWF 标志返回 EOPNOTSUPP。 |
| 36、38、78、276 | `symlinkat`、`renameat`、`readlinkat`、`renameat2` | 原生与p3可写ext4符号链接，rename遵守各后端合同；renameat2 仅 0 / NOREPLACE，跨后端 EXDEV、下层迁移不支持 |
| 37 | `linkat` | 支持原生卷及可写 p3 的卷内硬链接，包含 dirfd 和 `AT_SYMLINK_FOLLOW`。跨后端返回 EXDEV，暂不支持空源路径和 FAT 硬链接。 |
| 48、79、88、439 | `faccessat`、`newfstatat`、`utimensat`、`faccessat2` | 访问检查、路径元数据和持久时间戳，见下节 |
| 80、291 | `fstat`、`statx` | 转换原生 / ext4 元数据；`statx` 支持限定 path / fd / flags，不能外推完整身份、时间戳或文件系统能力 |
| 81 | `sync` | 写回原生共享页、等待日志提交、同步活跃可写ext4缓存及辅助设备FLUSH；真实分配/I/O/能力错误继续返回，不影响原生sys_sync合同 |
| 72 | `pselect6` | LP64 read/write/except集合、真实就绪位总数、期限/临时mask/EINTR和内部暂停；负nfds为EINVAL，按NOFILE已分配表容量裁剪，已选坏fd为EBADF。LM1-A已完成规定验收，详见下节 |
| 82、83 | `fsync`、`fdatasync` | native先写回共享映射缓存、等待日志提交，再发送virtio FLUSH；FAT在挂载锁内FLUSH；可写ext4同步真实后端缓存和设备；未协商能力返回EOPNOTSUPP，管道返回EINVAL |
| 154 | `setpgid` | 修改调用进程或同一会话内尚未 exec 的直接子进程的 PGID。可用目标 TGID 建组，或加入会话内已有组。零 pid 指调用者 TGID，零 pgid 指目标 TGID。 |
| 155、156 | `getpgid`、`getsid` | 查询已发布任务所属进程组的 PGID、SID。零 pid 指调用者。进程退出后可查询到父进程完成回收，负 pid 或已不存在的任务返回 ESRCH。 |
| 157 | `setsid` | 以调用者 TGID 创建 PGID/SID。当该数值仍被任何进程组占用时返回 EPERM。fork 继承，exec 保留。 |
| 198、200—210、242 | `socket`、`bind`至`shutdown`、`accept4` | 有界IPv4本机UDP/TCP，fd/OFD、标量/向量IO、poll与stat接线；非外部网络，见[公共合同](next-stage-functional-contract.md#loopback-network-contract) |
| 199 | `socketpair` | 创建互连的 AF_UNIX SOCK_STREAM 端点。协议为 0，可带 NONBLOCK 和 CLOEXEC，两个 fd 一起发布。不涉及地址绑定或连接。 |
| 93、94 | `exit`、`exit_group` | raw exit只退当前task；exit_group固定一次组退出原因并终止全部成员，普通状态取低8位 |
| 96、178 | `set_tid_address`、`gettid` | 登记4字节退出清零目标并返回task TID；旧mm有其他live使用者时真实清零并唤醒一个非PRIVATE futex等待者 |
| 98 | `futex` | WAIT/WAKE与WAIT_BITSET/WAKE_BITSET、REQUEUE3/131、受限普通/原生SHARED key、原期限及clear-TID唤醒；非PI robust退出接入相同key，详见下节 |
| 99、100 | `set_robust_list`、`get_robust_list` | 24字节LP64逐task登记/注销及真实TID查询；有界非PI owner-death清理，详见退出协议 |
| 101、115 | `nanosleep`、`clock_nanosleep` | 以硬件时钟判定期限，通过真实定时器截止队列唤醒。信号返回 EINTR，相对等待可读回剩余时间，两者均不受 SA_RESTART 重启。 |
| 103 | `setitimer` | ITIMER_REAL、32字节LP64 itimerval、旧值与取消、线程组SIGALRM。CPU定时器返回EOPNOTSUPP，未知种类返回EINVAL |
| 113、169 | `clock_gettime`、`gettimeofday` | 使用启动时钟服务；`clock_gettime` 支持 realtime(0)、monotonic(1)、realtime_coarse(5)；5读取同一真实realtime源，睡眠仍仅0/1 |
| 114 | `clock_getres` | 支持时钟 0、1、5，返回实际计数器周期向上取整到纳秒。结果指针可为空。 |
| 116、179 | `syslog`、`sysinfo` | 真实printk ring、进程/内存/时钟/负载；syslog仅READ_ALL3与SIZE_BUFFER10 |
| 118—121、125、126 | `sched_setparam`、`sched_setscheduler`、`sched_getscheduler`、`sched_getparam`、`sched_get_priority_max`、`sched_get_priority_min` | 查询 FIFO、RR 的范围为 1–99，OTHER、BATCH、IDLE、DEADLINE、EXT 为 0，非法策略返回 EINVAL。可设置 OTHER，以及单核客体上的 FIFO。`sched_setparam` 在目标任务锁内保留调度策略，OTHER 要求优先级 0，FIFO 要求 1–99。提高 FIFO 优先级受目标线程组 RTPRIO soft 限制。任务按优先级调度，同优先级按就绪顺序。 |
| 122、123 | `sched_setaffinity`、`sched_getaffinity` | 查询实际在线 CPU 掩码。设置接受包含全部在线 CPU 的掩码，部分在线 CPU 的约束暂不支持。 |
| 124 | `sched_yield` | 交出当前 CPU |
| 129—131、133—136、139 | `kill`、`tkill`、`tgkill`、`rt_sigsuspend/action/procmask/pending/return` | 普通信号1—31、libc定向32/33、组pending与task定向pending、真实用户帧与FP/TLS、组STOP/CONT和阻塞中断；无完整实时队列 |
| 137 | `rt_sigtimedwait` | 普通1—31同步pending消费、128B info、单调超时及EINTR；高32—64等待集合EOPNOTSUPP，详细顺序见下节 |
| 153 | `times` | 累计组内存活/已退出成员及任意成员回收的子组tick，转换为Linux时钟单位；精度受调度tick限制 |
| 160 | `uname` | 返回当前架构及兼容 ABI 标识，不表示内核源自所报 Linux 版本 |
| 166 | `umask` | 原子替换文件创建掩码的低九位并返回旧值。初值 0022，fork 复制，`CLONE_FS` 共享，exec 保留。 |
| 172、173 | `getpid`、`getppid` | 读取当前组TGID及父组TGID；gettid可与TGID不同，组身份独立于mm |
| 174—177 | `getuid`、`geteuid`、`getgid`、`getegid` | 暴露既有单用户模型的真实固定root身份0；无身份setter、set-id exec或能力切换，不宣称多用户凭据 |
| 194—197 | `shmget`、`shmctl`、`shmat`、`shmdt` | 最小IPC_PRIVATE、IPC_RMID、自动附接与READONLY；64段/每段32MiB，真实fork共享及exec/退出引用；具体错误/限制见[映射合同](linux-memory-mapping.md#iozone公共接线) |
| 214 | `brk` | 堆位于镜像 / 解释器 / 栈之后，增长上限 32 MiB；失败返回原 break |
| 215 | `munmap` | 解除 mmap 区域，支持部分解除及区间拆分；不解除 ELF / 堆 / 栈 |
| 220 | `clone` | 接受CHILD_SETTID/CLEARTID、PARENT_SETTID、SETTLS、VM、FILES、FS、SIGHAND、THREAD及空sem-undo的SYSVSEM/旧DETACHED；THREAD要求SIGHAND，SIGHAND要求VM；非THREAD要求SIGCHLD，THREAD退出信号限0/10/17；非零SP原样交付，C ABI对齐由用户trampoline恢复；RV child_tid=a4/TLS=a3，LA child_tid=a3/TLS=a4 |
| 221 | `execve` | 支持 path / argv / envp、ELF及最多4层有界shebang；保留路径/格式/权限/I/O/分配/参数错误，详见[ELF契约](linux-dynamic-elf.md#脚本与错误返回) |
| 222 | `mmap` | 匿名 PRIVATE、原生 PRIVATE/SHARED、ext4 PRIVATE、官方盘只读 SHARED 及 p3 可写 SHARED；支持受限 MAP_FIXED、NONE 及 EOF 洞 |
| 226 | `mprotect` | 真实修改已有用户页的NONE/R/RW/RX/RWX，预检、共享写回、VMA拆分及架构同步；契约见[页保护](elf-and-page-protection.md) |
| 227 | `msync` | 校验地址、范围和 flags，支持同页一致性的 MS_INVALIDATE / 异步提示及 p3 SHARED 的 MS_SYNC 范围写回；见[p3 映射契约](linux-memory-mapping.md#p3-shared-mapping) |
| 233 | `madvise` | 仅匿名PRIVATE的DONTNEED(4)：真实回收数据页/RSS，保留VMA与权限，后续合法访问补零；其他advice及文件范围EINVAL，空洞ENOMEM；见[映射契约](linux-memory-mapping.md) |
| 260 | `wait4` | 正 PID 选择指定子进程，−1 选择任意子进程，0 选择调用时的进程组，小于 −1 选择相应 PGID。支持 WNOHANG、WUNTRACED、WCONTINUED 和真实的信号终止、停止、继续状态。非空 rusage 返回 ENOSYS。 |
| 261 | `prlimit64` | 当前组支持查询全部 16 个资源号。STACK、NOFILE、RSS、NPROC、LOCKS、RTPRIO 可以有界设置，其他资源的设置边界见下文。跨组操作返回 EOPNOTSUPP |
| 278 | `getrandom` | 真实DTB种子/ChaCha20独立public域，支持flags0/1，单次最多256字节，按页返回真实copyout前缀；不含熵池/重播种，详见下节 |

非PI robust99/100已在P3接入，登记、查询及退出清理边界见下文。
未实现入口仍返回ENOSYS；basic验证器允许loader探测日志不代表对应能力存在。

### futex 初始切片

实现为`kernel/futex.c/.h`，D250交付时支持WAIT=0、WAKE=1、REQUEUE=3、
WAIT_BITSET=9、WAKE_BITSET=10，均支持PRIVATE128。CLOCK_REALTIME256仅用于
WAIT_BITSET；REQUEUE加该flag且没有其他未知flag时返回ENOSYS，其他非法flag仍EINVAL。
未支持operation返回ENOSYS；D250未包含CMP_REQUEUE、WAKE_OP、PI、robust与取消。
后续P3已接非PI robust及内部定向32/33，当前退出与信号合同见下文。
C250原缺REQUEUE且完整平台有4个旧PASS回退；D已补最小3/131并完成专项与完整
平台约定验收，真实结果/限制统一见[测试表E73](official-test-status.md)。
REQUEUE不增加新的syscall入口数量。
地址必须4字节对齐且处于用户地址范围，分别返回EINVAL/EFAULT。值、bitset取低32位，
BITSET的零mask返回EINVAL；WAKE返回实际选中的等待者数，空队列为0。
WAKE的count按有符号32位解释；与已核验Linux行为一致，匹配存在时count≤0仍选择一个。

PRIVATE key为`(mm, VA, private)`，普通匿名key为`(mm, VA, ordinary)`，两者互相隔离；
原生MAP_SHARED使用`(inode, 文件字节偏移)`，不同mm/虚拟地址可相遇。
PRIVATE_WAKE仅检查access_ok范围，不要求页驻留；普通WAKE需要可读有效后端，合法discard洞
可先补页。普通匿名key要求可写页，原生SHARED只读alias仍可按inode匹配；不扩展到其他
SHARED后端。用户物理页指针只在PT锁内使用，不按物理页号建立长期key。
初次WAIT以短VM事务稳定VMA并在PT锁外pin OFD或mm；最终比较与入队共用futex锁，关闭
比较后唤醒遗漏窗口。用户值已不等返回EAGAIN，不伪装一次成功等待。

REQUEUE的a0为源地址、a4为目标地址；a2/a3分别取低32位有符号整数作为wake/move数量。
**a3是整数，不是timespec指针**；a5忽略。接受flag后先检查负数量并返回EINVAL，再验证
两地址key；0/0也验证两个key但不改变队列。先唤醒最多wake个，再迁移最多move个，
返回两者总数；wake=0不会照搬普通WAKE的零count行为。相同地址或同inode/offset别名的
same-key允许，迁移部分仍计数但不替换key/pin；计数分别比较，避免大数量相加溢出。

迁移不完成WAIT，不读取目标锁字作比较，也不改变原WAIT的address/operation/expected、
channel、bitset或最初deadline。只修改当前排队key及其引用；后续WAKE/超时/清理按当前
key/pin处理，EQ513/STOP恢复仍领取同一持久节点，不从原地址重新enroll。
调用者的短VM事务稳定源/目标映射，PT/futex锁外预取至多NPROC份目标mm/OFD引用；
futex→PT锁内一次完成源key复核、wake前缀与迁移后缀，解PT后唤醒，释放VM/futex后
归还旧pin和未使用引用。普通匿名目标key属于调用者mm，不错误地使用跨mm等待者的mm。

WAIT的timeout为相对monotonic期限，WAIT_BITSET为绝对monotonic或REALTIME期限；
NULL是不定时等待，timespec负数或nsec≥10⁹返回EINVAL。超时返回ETIMEDOUT，硬件timer
取周期调度期限和最近futex期限，tick在tickslock外完成到期选择。
每个实际等待者保留一页`wait_restart.buffer`节点、key引用及原期限；内部EQ513/组STOP
不会摘队再入队，因此暂停中即使锁字未改变，WAKE或到期结果仍能被ABORT/CONT后的调用领取。
真实信号中断定时等待返回EINTR，不提供restart_block；不定时等待使用既有ERESTARTSYS规则。
正常返回、致命退出及成功exec终止peer时统一先摘队、锁外释放pin，再清保存状态和释放页。

`linux_futextest`覆盖公共参数/等待/跨mm原生SHARED、REQUEUE及真实clear-TID唤醒；
`linux_futexex`与`futex-exec-matrix.py`覆盖公开模式及私有exec/STOP切点。
私有overlay只修改离线副本的exec/futex观察点，不进入产品内核。D的双架构1/4CPU公共探针、
56场景/8启动生命周期及8个原musl条件变量身份窄测已通过，原5秒不变；
完整平台逐身份回归另行完成；源码、限制及实际结果统一见[测试表E73](official-test-status.md)。

### 线程组与内部身份

`proc.group`持有`task_group`引用；普通fork和不带THREAD的CLONE_VM新建组，
THREAD加入调用者的组，files/fs仍分别按flag决定共享。组记录TGID、父组、创建中/存活/
待离场成员及exec/exit状态；不代替mm/files/fs/sighand引用。父组关系由wait_lock唯一维护。
候选USED先登记创建屏障，发布前复核epoch；资源失败在锁外回收引用，坏TID目标不撤销创建。

Linux getpid/gettid分别读取TGID/TID，getppid沿父组导出TGID；native getpid读取task TID，
native kill按TID定位后请求整个目标组退出。
同组任意成员可以wait普通子组，成员本身不可单独wait；wait不是pthread join。
leader先退出保留有界锚点并释放实际上下文，最后成员、候选及off-CPU回收完成后才发一次组事件。
非leader成功exec取得原TGID对应的可见TID，旧TID撤销，cookie和物理trapframe槽不改。
exec前先静止peer并完成全部可失败准备；失败恢复旧组，提交后才终止peer并换镜像。
`/proc/<TGID>/stat`报告真实组成员数；最终zombie保留一个身份锚点，num_threads为1。
VM/RSS从已pin的mm读取同一对已发布统计，worker更新共享映射后不会读取leader的旧缓存。
新exec根在公开指针前先准备统计，避免旧对象释放睡眠期间暴露初始化的0值。
`task_cookie`为每次proc槽分配的64位稳定身份，exec/yield不变，回收后不可复用；
0保留为空身份，计数耗尽panic而不回绕复用。scheduler暂时pin mm，放开task锁后按
cookie/state/mm重查；不再等待共享mm的ticket。睡眠锁以cookie识别拥有者，不依赖以后可能改号的用户TID。见
[锁契约](sleep-locks.md)及[后续生命周期目标](next-stage-functional-contract.md#13-taskgroup-所有权与锁序g1-起实施)。
正数32位TID计数耗尽后拒绝新分配（Linux clone为EAGAIN、native fork为−1），
不执行signed溢出或复用旧ID；64位cookie的耗尽策略与此分别处理。

### 有界栈上限（P4）

RV64 和 LA64 的 `prlimit64(pid, resource, new, old)` 均使用调用号 261。pid 为 0 或当前组 ID 时可查询以下 16 个资源。pid 取低 32 位有符号值，resource 取低 32 位无符号值。负 pid 或超出 0–15 的编号返回 EINVAL，跨组调用返回 EOPNOTSUPP。

| 资源 | 初始 soft / hard | 设置与执行 |
| --- | --- | --- |
| CPU、FSIZE、DATA、AS、RTTIME | infinity / infinity | 当前没有独立的每进程限额，提供 new 返回 EOPNOTSUPP。RAM、地址空间和后端文件大小仍有各自的边界。 |
| CORE、MEMLOCK、SIGPENDING、MSGQUEUE、NICE | 0 / 0 | 当前配置没有 core dump、内存锁定、排队信号分配、POSIX 消息队列或 nice 提升能力。可设置 {0,0}。 |
| STACK、NOFILE | 栈容量、描述符表容量 | 分别控制后续 exec 的栈大小和 fd 分配范围。 |
| RSS、LOCKS | infinity / infinity | Linux 保留的限额字段，在线程组中存储，fork 复制，exec 保留。 |
| NPROC | NPROC / NPROC | 线程组保存用户设置。客体的实际 UID 固定为 0，适用 Linux 的 UID 0 豁免，任务数另受全局槽位限制。 |
| RTPRIO | 99 / 99 | 提升 FIFO 优先级须满足当前 soft limit，已持有的优先级可保留或降低。 |

支持设置的资源均检查 soft ≤ hard。降低 hard 后再提高会返回 EPERM。无效输出地址返回 EFAULT。
[实现](../../kernel/linux_system.c) · [Linux 限额语义](https://man7.org/linux/man-pages/man2/getrlimit.2.html)

STACK soft/hard初值均为`LINUX_USERSTACK * PGSIZE`（512KiB），存在线程组并受wait_lock保护。
THREAD共享；普通fork及非THREAD clone复制，包括CLONE_VM但不同组的情况；exec保留限制。
输入/输出是两个连续uint64 cur/max（16字节），new/old均可为NULL，new/old别名合法。
先快照new；cur>max为EINVAL，提高已降低hard或超过512KiB为EPERM，无CAP_SYS_RESOURCE提权。
输出旧值失败返回EFAULT并不提交新限制，跨页copyout可留下前缀。
旧值快照、输出及发布在关系锁内串行；用户copy只持PT短锁，不等待VM事务或文件IO。

设置不会撤掉已经映射的当前栈。后续标准 Linux ELF exec 采样 soft，按页向上取整预留栈并保留
真实 guard。参数、环境及 auxv 按 soft 字节边界检查，其余预留页在首次合法访问时提交。
soft 为 0 时返回 E2BIG，失败保留旧镜像及限制。
不提供自动栈增长，不将限制当成当前SP余量，也不限制用户自行mmap的pthread栈。
旧ff/2及native私有栈仍沿用一页合同，和标准Linux exec区分。跨组操作按上表中的 pid 范围处理。

原libctest的100KiB lowering现在真实生效，不修改runner或忽略setup诊断。
固定只读查询属于P4之前的历史策略：默认栈扩大后继续拒绝设置会造成原runner初始化回退，
因此以有实际消费者的最小线程组状态和exec接线替代。验收与原失败版本见P4计划和唯一测试表。

### 描述符与任务数量限制

resource=7（RLIMIT_NOFILE）支持查询和设置本进程的 soft/hard limit，初值均为 `NOFILE=256`。
两值当前归files上下文：fork复制，CLONE_FILES连同fd表共享，尚非完整Linux进程级rlimit模型。
成功/失败exec保留数值；成功exec解除files共享后独立持有副本。
降低上限不关闭已有高编号fd，现有fd仍可读写/关闭。
open/pipe/dup通过共同分配入口只选择小于soft的fd，耗尽返回EMFILE；dup3目标达到soft
返回EBADF，F_DUPFD/F_DUPFD_CLOEXEC的起点达到soft返回EINVAL。正常原生分配也遵守该进程限制。

输入输出均为16字节LP64结构。先copyin新值再验证，cur>max返回EINVAL，max>256或
提高本进程已降低的hard返回EPERM；当前没有CAP_SYS_RESOURCE提权或跨进程设置模型。
new/old可以指向同一结构，返回变更前的值。输出失败时不提交新限制，copyout仍可留下
输出前缀；任一失败不修改限制。new=NULL为纯查询，old=NULL不输出，不支持的资源仍明确拒绝。
全局打开文件对象池容量为 `NFILE=512`，用尽时 pipe 和 open 等返回 ENFILE。dup 和继承可以引用同一对象。
系统最多使用 `NPROC=512` 个 task 槽，线程和进程均占一槽。clone 缺 task 槽返回 EAGAIN，
分配内存失败返回 ENOMEM。CPU、AS、NPROC 等其他 Linux rlimit 及自动栈增长暂不支持。
对应测试为`linux_rlimittest`的nofile部分和原libctest `rlimit_open_files`；
容量调整和实测状态见[LM3 验收](../plans/lmbench-original-workload.md#lm3-resource-budget)。

### 有界boot-seeded随机字节

278的length是完整64位size_t，flags取低32位：mask0x7之外的未知bits先EINVAL，已知
GRND_RANDOM2/GRND_INSECURE4的任意组合EOPNOTSUPP，支持0及GRND_NONBLOCK1。
flags合法后，length0不访问buffer/不消费状态；其他请求最多真实生成并返回256字节，
大请求允许short read。copyout按页，失败返回已经完整复制的前缀；尚无输出为EFAULT。
坏指针可以消费已经分配的随机block，不回滚或复用。临时block和256字节syscall缓冲均擦除。

真实种子仍仅由已验证DTB在primary boot消费；旧AT_RANDOM nonce0/counter和16字节路径
不变，新public nonce1及独立counter与其分离。共同random_lock只保护生成/分配与内核
缓冲，用户copyout在锁外。完整请求先检查ceil(n/64)个block余量，计数器到2^32后拒绝
复用；public耗尽不消耗AT_RANDOM域。无种子时NONBLOCK返回EAGAIN、普通请求EIO，
耗尽EIO，这是明确的boot-seeded子集，不实现完整Linux未就绪阻塞、熵池或重播种。

实现不写libc errno、不按测例名或固定8字节成功分支；恢复真实getrandom后，RV glibc
启动路径不再新产生errno38，原clock调用及原断言保持。依据及限制见
[兼容性决策](../adr/0006-linux-compatibility.md)，源码/实测绑定见[测试表](official-test-status.md)。

`files_context.cloexec[]` 是描述符独立的标志，fork复制、CLONE_FILES共享整表；
普通 dup / F_DUPFD 清新描述符标志；
F_DUPFD_CLOEXEC、dup3(O_CLOEXEC)、pipe2(O_CLOEXEC) 设置新标志。
F_SETFD 按 Linux 语义只保存低 FD_CLOEXEC 位，忽略未定义位；最低 fd 按完整参数检查，
负数或越过 NOFILE 返回 EINVAL，合法范围无空槽返回 EMFILE。
成功exec先提交私有files候选，再仅关闭自身CLOEXEC，普通fd仍引用原OFD；失败exec保留原共享表及标志。
候选引用、旧表及被摘OFD的最终释放均避开mm不可调度提交区。该规则包括原生/私有目标。
pipe先在表锁内预留两个空槽，用户结果复制成功后一次发布；失败仅撤销未发布预留，
不按可能已被复用的fd号回收。普通分配跳过预留，dup3目标与预留冲突返回EBUSY。
关闭及槽重用清除CLOEXEC标志。共享file offset不存放在此数组中。
GETFL / SETFL 操作共享 open file description 的 status_flags；APPEND / NONBLOCK 对 dup / fork 可见。
普通文件追加在每个现有日志分块的 inode 锁内重新取 EOF，大 write 不承诺整次原子。
NONBLOCK 管道无数据 / 空间返回 EAGAIN，至多512字节 pipe writev 作为一次原子写；
设备 NONBLOCK 及设备多 iovec readv 暂不支持，不假定所有后端有相同能力。

单核关中断且文件表独占时，普通匿名流管道可以在系统调用入口直接向空槽短写，
也可以整段读出唯一的内联槽。短写允许无读者等待或一个已睡眠的读者，仍要求读端打开。
短读仅在无等待者、无消费偏移、目标页已驻留可写且非 COW 时提交。涉及 FIFO、包模式、
跨页、部分消费、splice 编码槽或其他不满足条件的请求走原路径。回归入口为
`linux_run /linux_filetest --pipe-only` 和 `linux_run /linux_cowtest`。

## 信号、进程与可中断等待

信号定点、旧回归与完整shell均有双架构实测；逐轮快照及最终候选结果见[阶段计划](../plans/README.md)。
action由引用sighand及其锁保护，mask和定向pending归task并由proc.lock保护；
进程pending归group.sig_lock保护，普通异步交付只由未屏蔽成员领取；137同步等待可按
wanted集合领取已屏蔽信号。tkill/tgkill不转成组广播。
定向发送的siginfo记录SI_TKILL=-6及发送者TGID；已接入libc内部32/33的处置及定向交付，验收见E74测试表。
普通fork复制action/mask、pending从空开始，CLONE_SIGHAND仅在VM组合下共享action；
成功exec重置caught处置、保留ignore/mask/pending、重置方言/临时状态，失败exec不改变它们。
原生/私有ELF转入时同样清除旧Linux handler，不能按原调用者ABI跳入旧地址。

共享mm不再永久串行：每task使用独立supervisor trapframe虚拟槽，允许多个CPU同时进入用户态。
可睡眠VM事务保护VMA/brk/映射快照并临时暂停用户执行；页表短锁保护PTE和逐页用户复制。
copyin/out不等待VM事务或用户gate；写回按copy_seq复核，撤映射经远端TLB确认后回收。
调度预留仍pin mm并复核cookie/state；最后live的原子释放者清理VMA，最后mm引用仅析构。
旧表/OFD的可睡眠释放延后；详细锁序见[映射契约](linux-memory-mapping.md)。

raw rt_sigaction标准为24字节handler/flags/mask，size=8；实际官方RV musl以SA_RESTORER
明确声明32字节handler/flags/restorer/mask。默认standard24，已声明的RV进程仅查询时
沿用legacy32，fork继承、exec重置。首次legacy仅查询和混合方言的不可判别情况不保证自动识别；
不会为兼容向标准24字节对象写32字节。公共libc的152字节struct不是raw syscall结构。
rt_sigprocmask要求size=8，rt_sigpending允许0—8字节；KILL/STOP不能屏蔽或设置handler。
普通信号与libc保留的定向32/33采用每task合并pending，SIGKILL优先；
32/33支持处置、mask、sigreturn和tkill/tgkill，kill的进程定向32—64、34—64的新处置及定向发送
仍返回EOPNOTSUPP，不提供实时排队；mask仍保留64位，137高位等待集合仍拒绝。
备用栈未实现，ucontext诚实标为SS_DISABLE，SA_ONSTACK采用无备用栈时的普通栈回退。
接受历史兼容位SA_INTERRUPT(0x20000000)，保存和读回前清除该位。
SA_RESTART与其余已支持flags独立保留。

### ITIMER_REAL

103读取`it_interval`、`it_value`，各为有符号64位秒和微秒。负值或微秒达到一百万返回EINVAL，
超大有效时长按有符号纳秒上限饱和。输入完整复制和验证后替换计时器，再输出旧值。
new/old指针可别名，旧值坏地址返回EFAULT时新值已经生效。
NULL输入和零it_value均取消并清零周期，已排队SIGALRM继续可领取。102（getitimer）、POSIX timer和timerfd仍未分派。

每个task_group有一个定时器。THREAD共享，同一组跨成功或失败exec保留，fork和独立clone初始未启用。
leader退出但组仍存活时保留。exit_group和最后成员退出会撤出活跃链表。
时钟使用硬件单调期限，向共享pending队列发送SI_KERNEL(128)的SIGALRM。
周期在组SIGALRM被实际领取时按原相位跳过已过周期并恢复计时，屏蔽期间最多保留一个普通信号。
定向SIGALRM的领取不会恢复这个组定时器。超时状态和信号mask沿用原等待合同。

活跃链表由wait_lock保护，时钟快路只读取链首期限。组信号交付沿wait_lock→task→group-signal→sighand，
在ticks/futex锁外处理到期，重排硬件期限与远端kick在释放组关系锁后进行。
同步SIGALRM领取的期限检查和chan登记共用task锁，时钟唤醒通过同一把锁关闭丢唤醒窗口。

两架构信号帧均为siginfo128后接真实ucontext，整数/TP、RV GP及标量FP完整转换。
RV帧1088字节；LA含FPU/FCC扩展和终止头为880字节。sigreturn只恢复用户字段，
不接收kernel trapframe；坏帧终止用户进程为SIGSEGV，不panic或静默回退。
每task的槽为`TRAPFRAME-slot*PGSIZE`，保留区底为`TF_BANK_BASE=TRAMPOLINE-NPROC*PGSIZE`。
Linux ABI专用共享RXU页`SIGTRAMP=TF_BANK_BASE-PGSIZE`提供rt_sigreturn；Linux分配/装载/
保护范围在它之前。native不预占该页，原生堆上界为TF_BANK_BASE；释放时按真实共享物理页
身份摘stub，不能泄漏native同地址heap页。内核trampoline保持非用户页。

Linux wait4普通退出编码为exit低8位<<8，signal终止低7位为signo；没有实际core dump位。
STOPPED与continued事件在copyout成功后消费，原生wait仍返回原xstate。
显式SIGCHLD IGN/NOCLDWAIT使子进程退出时移交真实init reaper，原parent无可等待child；
默认SIGCHLD忽略不会自动回收。wait_lock与proc.lock协调parent通知、状态发布和回收。
正PID kill检查真实进程，signal0只探测；无进程返回ESRCH，PID1受保护，向进程组投递信号尚不支持。

clone在子forkret首次回用户前写4字节child_tid，独立或共享mm均适用；忽略坏地址错误且保持Linux洞未映射。
没有对应flag时忽略额外指针。parent/child TID各写4字节且地址相互独立，坏目标忽略，
跨页失败允许已经写入的前缀。clear-TID在旧mm尚可访问且仍有其他live使用者时清零，
随后注销；成功exec同样处理旧登记，失败保留。文件SHARED上的晚清零经预备覆盖写回，
不新增该组合的拒绝条件。有效对齐目标在同一futex→PT临界区完成4字节release清零及
非PRIVATE key唤醒选择，随后解PT锁再唤醒；坏地址不阻断退出。

P3增加set_robust_list99/get_robust_list100。每task登记一个用户指针，长度必须为24，
NULL可注销，注册时不解引用；fork/clone不继承登记。查询pid=0为当前task，其他值按TID查询，
不存在返回ESRCH；当前全部任务固定uid/euid0，访问检查在该凭据模型下允许已有任务。
结果先copyout 8字节长度再copyout 8字节head，坏目标EFAULT，可观察到前一项已写入。
退出及成功exec在clear-TID前清理；失败exec保留登记，非leader exec按改号前TID识别旧锁主人。
LP64 head含next、有符号offset和pending；至多遍历2048项，PI标记项跳过，pending去重后单独处理。
通过futex→PT短锁及32位CAS仅清除本task持有锁的owner位、保留原WAITERS并设置OWNER_DIED，按普通非PRIVATE key
唤醒一个等待者；pending的零owner路径补足可能尚未发生的unlock唤醒。坏地址、只读字、溢出和
循环不阻断资源回收；不取得可睡眠VM事务，以免与exec等待peer互锁。
原始探针不是完整pthread验收，实际专项及原libctest结果以测试表对应快照为准。

wait、pipe、console、nanosleep和ppoll的用户等待原子检查pending再登记channel；
信号在proc.lock下清channel并唤醒，内核FS/log等内部锁保持原有不可中断等待。
仅console用户输出串行锁额外提供可中断获取。完成部分I/O时返回已完成字节；断端管道
生成SIGPIPE并返回EPIPE。restartable wait/pipe/console用内部ERESTARTSYS在交付前按
SA_RESTART恢复原a0/PC，否则向用户暴露EINTR；nanosleep和ppoll不重启。

内部exec/组停止的静止请求不充当用户信号。可睡眠调用先释放当前栈帧的资源再停在安全点，
保留原请求、截止时间及已安装临时mask；ppoll的私有输入页另有退出回收者。
失败exec恢复后续接原等待，不泄漏假EINTR、不重新计时或重读已复制的mask/输入。
真实信号仍遵守上述EINTR/SA_RESTART/remaining规则；成功exec终止peer时回收保存状态。

ppoll保留重复和负fd槽，坏fd为POLLNVAL，ERR/HUP无须显式请求，返回有revents的槽数；
后端在自己的锁下检查真实状态。复用现有tick观察就绪，信号可以立即唤醒；超时比较
硬件时钟已逝时间而非tick增量，不提前返回。临时mask在选择handler前保留，frame保存
原mask，sigreturn恢复原mask。raw非零timeout写回剩余时间；与Linux一致，该特殊写回
失败不覆盖原结果，pollfd输出失败仍为EFAULT。尚无独立legacy select/epoll入口。

pselect6(72)接受三组LP64 fd位图，负nfds为EINVAL，超过当前已分配NOFILE表容量的部分裁剪，
不按已降低的soft rlimit裁剪。只读写`ceil(nfds/64)*8`字节；选中范围外的末字尾位清零。
输入先完整复制到一页task私有缓冲，read/write/except按序回写，返回三集合就绪位之和，
同fd在两组就绪时计2。有效的已选坏fd为EBADF；普通文件/管道真实filepoll决定就绪，
EOF/HUP与ERR映射到普通读写集合，except仅PRI。输入坏页/输出坏页为EFAULT；
输入集合可别名，全部输出基于原快照，写出顺序保持；错误/EINTR不写集合，但坏输出可有已写前缀。

定时/临时mask/真实EINTR、STOP-CONT与内部EQ513仍沿上述等待协议。内部暂停不重读集合、
timeout或mask，原期限不重置；零fd仍支持真实定时与无限信号等待。每次probe临时pin当前槽对象，
不持spinlock跨后端调用/释放，也不跨sleep/exec暂停保存OFD引用；此时仅私有位图页由wait_reset回收。
共享fd表并发close在下次probe可见为EBADF，原槽复用可观察新对象；不保证等待期间固定原OFD。
LM1-A规定验收已完成，具体快照与原身份回归见[lmbench计划](../plans/lmbench-original-workload.md#lm1-a-validation)。


### 阶段8：普通信号同步等待

137接受raw八字节set、可空128字节info、可空16字节timespec64及size=8。它从pending&wanted
同步取走信号，不按~blocked过滤；KILL/STOP移除，高32—64等待集合明确EOPNOTSUPP。
普通同步信号集合4/5/7/8/11/31优先，再按位序；原mask保持，handler不执行。SIGCHLD消费
与wait4子状态事件独立，后者仍可真实回收。未block且默认忽略的信号仍可按既有处置丢弃。

NULL timeout无限，零值无目标时EAGAIN（已有目标优先取走）；有限等待以硬件单调经过时间
比较，不提前到期，无关唤醒不重置截止。非目标可交付信号中断为EINTR，不随SA_RESTART
重启；默认终止/STOP仍走实际处置。size或时间非法EINVAL，输入set/time坏地址EFAULT且
不消费；非空info输出EFAULT发生在消费之后，不能套用wait4的copyout后消费顺序。

选择/消费与登记chan遵守proc.lock→group.sig_lock，有限等待的tickslock在二者外层；复用入队清chan及
sleep最后检查，没有新等待框架。首轮双架构4CPU137/旧133/signal通过，精确快照及局限见
`logs/run/stage8-timedwait-probe-4vh4qrc5/verification.json`；全阶段结果见
[阶段8](../plans/README.md)，决策见[兼容性决策](../adr/0006-linux-compatibility.md)。

## 文件、路径与持久元数据

Linux 路径参数使用 128 字节缓冲区，包含末尾 NUL。在这个范围内遇到不可读页返回
`EFAULT`，读满 128 字节仍无 NUL 返回 `ENAMETOOLONG`，NUL 可以位于最后一个可读字节。
该规则覆盖两条路径的 `linkat`、`renameat` 以及普通路径和挂载入口。exec 的参数和环境字符串有独立长度上限。
[路径参数实现](../../kernel/sysfile.c) · [Linux v6.12 路径获取](https://github.com/torvalds/linux/blob/v6.12/fs/namei.c)

Linux路径逐分量查找再处理`.`/`..`，相对链接基于链接所在目录，绝对链接从根开始；
最多40次follow，支持native链接到只读ext4目标。stat/open尾斜杠要求真实目录，
unlink/rename末分量链接不跟随；readlink按实际长度复制，不补NUL。可信ext4支持
fast/extent-backed链接读取；没有扩展到任意ext4格式或完整metadata checksum。

namespace休眠锁串行创建、unlink、rename、chdir及fork的cwd发布，目录fd缓存和各进程
cwd在rename成功后按完整分量前缀更新。被覆盖/删除的目录fd及cwd不重定向到同名新inode：
相对解析返回ENOENT；这不是完整的deleted-directory inode-based路径能力。原生cwd与Linux
绝对cwd同步。下层同名条目的删除 / 移动拒绝，不提供whiteout，跨后端rename返回EXDEV。
在可写 p3 上，空目录作为 cwd 时可由 `rmdir` 删除。删除或被 rename 覆盖后，同一目录的
cwd 仍占用挂载，`getcwd` 和以该 cwd 为基准的相对路径返回 ENOENT，绝对 `chdir` 可恢复。
打开的 p3 目录句柄仍使 `rmdir` 返回 EBUSY。rename 覆盖目录后，旧句柄可继续遍历原目录，
以其为基准的相对查找返回 ENOENT。[客体与盘面验证](../plans/team-validation-roadmap.md#ltp-pgid-cwd)
下层目录materialize逐层短事务，rename的名称变更和父`..`/nlink在一个原生日志事务完成；
空间不足时在清源之前失败。O_EXCL在父inode锁内检查并创建，已有文件mode不变。

原生FS v3持久mode、时间有效位及atime/mtime/ctime秒与纳秒；详见
[原生格式契约](native-filenames.md)。固定 root 单用户。原生可写层与 p3 新建文件、目录时按调用者的
文件系统上下文应用掩码。普通文件通过 `openat(O_CREAT)` 新建时保留请求的低 12 位权限，
`umask` 仅清除其中的读、写、执行权限位。重新打开或截断已有文件使用原权限。
目录创建按低 9 位权限及 `umask` 取值，符号链接权限为 0777。FAT 使用挂载后端的合成权限。
[Linux v6.12 普通文件创建](https://github.com/torvalds/linux/blob/adc218676eef25575469234709c2d87185ca223a/fs/namei.c#L3245-L3299)
`fchownat` 在 namespace 锁内解析目标。普通路径跟随末分量链接，空路径可指定已打开的文件。
UID 和 GID 各以 32 位保存，传入 `(uid_t)-1` 或 `(gid_t)-1` 保留对应字段。
非目录清除 set-user-ID 位，组执行位已设置时也清除 set-group-ID 位。`fchmodat` 设置 mode 的低 12 位，
保留文件类型、属主和属组，并更新 ctime。原生和 p3 的
`fstat`、`newfstatat`、`statx` 可读回更新。官方只读 ext4 返回 EROFS，可写 FAT 返回 EOPNOTSUPP。
原始 `faccessat` 接收三个参数并忽略 a3。`faccessat2` 接收
`AT_EACCESS`、`AT_SYMLINK_NOFOLLOW` 和 `AT_EMPTY_PATH`，在查找路径前拒绝未知 mode 或 flags，
返回 `EINVAL`。末项符号链接按 `AT_SYMLINK_NOFOLLOW` 决定是否跟随。传入 `AT_EMPTY_PATH`
和空字符串可检查已打开的文件描述符或 `AT_FDCWD` 指定的当前目录。实际 UID/GID 与有效
UID/GID 在固定 root 模型中相同，因此 `AT_EACCESS` 使用相同凭据。root 可绕过读取、写入和目录
搜索所需的 DAC 权限，普通文件的执行检查仍要求至少一个执行位。对官方只读 ext4 普通文件
和目录请求写入权限返回 `EROFS`。[Linux v6.12 实现](https://github.com/torvalds/linux/blob/adc218676eef25575469234709c2d87185ca223a/fs/open.c#L467-L549)

只读 ext4 的 utimens 返回 `EROFS`。读取沿用 noatime，显式 utimens 支持 NOW/OMIT，
完整预检后再写，两个OMIT按Linux不查路径立即成功。可写 p3 支持按路径及打开的描述符更新
真实 inode，更新的 atime、mtime 与 ctime 在同一次 inode 更新中写入。符号链接根据 NOFOLLOW
选择对象。stat/statx保留真实mode、分配块和时间有效位。

clock_nanosleep仅clock0/1、flags0/TIMER_ABSTIME，其他clock/flag为EINVAL；相对等待按硬件
已逝时间，绝对等待与相应clock_gettime同源。相对EINTR写剩余，绝对模式忽略remaining，
两者均不受SA_RESTART重启。源码接入和客体验收进度分别见阶段6计划。

### 64位文件位置 I/O（阶段10及后续）

RV64 与 LA64 的 `preadv` 和 `pwritev` 从第 4 个系统调用参数取得完整的有符号偏移。
内核先复制 iovec 描述符并检查用户地址范围，然后在同一打开文件描述的锁内完成各段传输并恢复原偏移。
负偏移返回 `EINVAL`。地址范围内的后续数据页无法访问时，返回已传输的字节数，首段即故障时返回 `EFAULT`。
[向量实现](../../kernel/file.c) · [Linux v6.12 位置参数与 I/O 边界](https://github.com/torvalds/linux/blob/v6.12/fs/read_write.c)

共享open-file description的off为uint64，但有效位置限定0..INT64_MAX。
lseek的SET/CUR/END在加减前检查：负结果EINVAL，超出有效范围EOVERFLOW，失败不改位置。
允许在普通文件上定位到4GiB以上；这不是扩大原生文件容量或新增稀疏洞写入。
native读取先判断真实EOF再转成readi的32位偏移，越EOF读0，不绕回低位；
写入仍遵守原生文件上限和原有拒洞规则，native目录超32位cookie的getdents明确EINVAL。
ext4/FAT/块盘维持真实后端容量，不能把64位位置解释为无界数据存储。

pread64/pwrite64使用LP64四参数fd/buffer/count/offset，count沿read上限0x7ffff000处理，
拒绝负offset和溢出地址；pread只对支持seek的native/ext4/proc/FAT/实际块设备提供位置读取；
pwrite仅接可写native/FAT/实际块设备。pipe、console/RTC/null/zero等流仍ESPIPE。
可中断OFD锁覆盖保存位置、真实I/O和无条件恢复，
所有read/write/vector/seek/getdents位置消费者使用同一锁；已有CLONE_FILES与受限共享mm task，
dup/fork同OFD的并发操作也不会观察临时位置。错误、EOF与短读均保留原共享位置。
`O_APPEND`仍由底层写语义选择EOF；native文件不允许创建稀疏洞，越过EOF的位置写返回EINVAL。
后续线程阶段须重新核对fdget及锁序，不把现有证明直接外推并发close。

`ftruncate(fd, length)` 与 `truncate(path, length)` 支持 native regular inode 与 FAT regular file；
`ftruncate`要求可写fd且不改变共享文件位置；有效只读fd返回EINVAL，正长度的无效fd返回EBADF。
负长度在fd/路径解析前返回EINVAL，路径调用按当前固定root身份解析。长度超过
有符号64位范围为EINVAL，native超过文件容量为EFBIG；FAT按真实簇余量返回ENOSPC。
native扩展只更新长度，未分配区读取为零；缩短会清掉保留末块EOF之后的数据并释放尾块。
FAT扩展实际分配并清零新簇。文件存在映射时两种截断均返回EBUSY，避免映射页与后端长度
不同步；只读ext4路径截断返回EROFS，ext4没有可写fd。位置写本身仍拒绝在当前EOF之外造洞。

坏用户页返回EFAULT或已复制的真实前缀，锁等待中断保留既有ERESTARTSYS语义。
`linux_pread`/`linux_preadtest`为选装专项，覆盖位置读写保持、边界、dup/fork并发、
EOF/拒洞及真实后端；host模型不等于guest锁等待EINTR已验证。原fflush_exit/lseek_large
保持原断言，实际快照与结果见[阶段10](../plans/README.md)。

## 内存边界

`brk` 在 fork 中继承，成功 exec 后重置；分配失败返回原 break。匿名 `mmap`
支持 flags=`MAP_PRIVATE | MAP_ANONYMOUS`（0x22）和 offset=0，忽略 fd，允许忽略
非固定地址提示。单次长度不超过32MiB，保护支持NONE或含R的R/W/X组合。
[Linux v6.12 mmap 文件引用](https://github.com/torvalds/linux/blob/adc218676eef25575469234709c2d87185ca223a/mm/mmap.c#L504-L546)
MAP_STACK仅作为Linux无操作提示接收，仍创建原PRIVATE/SHARED类型的真实VMA，不提供自动栈增长；
glibc线程栈的guard/mprotect仍按真实权限处理，未知flag仍拒绝。
每mm最多8192个映射区间，普通映射立即分配；匿名PRIVATE/NONE可作有界非驻留保留，
在堆预留区之后寻找可用空洞；`munmap` 支持
部分解除、拆分和空洞复用，fork / exec / exit 维护其生命周期。阶段 2B 支持原生
普通文件的私有/共享映射，全局最多128个原生共享页；阶段10新增只读ext4 PRIVATE、
受限MAP_FIXED和兼容DENYWRITE，ext4 EOF后整页真实SIGBUS。原生文件仍拒绝超EOF映射，
与范围 pin 冲突的截断以及普通匿名 SHARED 仍未支持。边界与错误码见
[映射契约](linux-memory-mapping.md)。

LM2-R支持官方不可变只读ext4的NONE/R/RX SHARED，独立128页表按固定卷身份、inode号及页偏移
共享真实帧，覆盖独立open/mm及fork；每项file身份引用和每PTE页引用分别回收，Cached统计真实驻留页。
写映射/升W为EACCES，容量/分配失败为ENOMEM，读失败为EIO；EOF洞与PRIVATE沿用相同信号和复制错误。
官方只读卷保持 eager，阶段验证见[LM2-R 记录](../plans/lmbench-original-workload.md#lm2-r-proposal)。
p3 可写 ext4 的 SHARED 提供按需缺页和同对象共享页。系统调用 227（msync）校验范围与 flags，
对 p3 共享映射的 MS_SYNC 执行范围写回及卷同步。权限、EOF、错误及资源边界见[p3 映射契约](linux-memory-mapping.md#p3-shared-mapping)。

Linux 文件短写返回实际已写字节数；原生 xv6 inode 写在 syscall 边界保持短写返回
`-1` 的既有规则。错误用户源地址不能覆盖已有共享映射修改。

Linux 的 `vmfault` 不为地址空洞补页。标准 Linux ELF 按非空 LOAD 的实际页范围
分配，完整空洞不映射；旧私有 ABI / 原生 xv6 装载路径仍保留连续布局。
本轮稀疏候选暴露的 AT_RANDOM 缺口已补齐；阶段验证状态另见计划，不沿用旧通过数。

## ELF 与初始栈

两架构均校验 ELF64 小端、版本、机器类型及头 / 文件范围：RISC-V 的 machine
为 243，LoongArch 为 258。私有 OSABI=0xff、ABI version=1 使用 xv6 ABI；
version=2 的旧探针使用 Linux syscall 表但仍沿用 xv6 的 `a0/a1` 入口。
标准 SYSV / Linux、ABI version=0 使用 Linux syscall 表及 Linux 初始栈。
这些标记不是认证或安全边界。

标准 ELF 的内核入口 `a0=0`，表示没有由内核提供的 rtld finalizer；argc 来自初始栈。
这一约定同时适用于直接进入主程序与进入 PT_INTERP 解释器，不能被 syscall 成功返回值
再次覆写为 argc。解释器随后交给主程序的有效 finalizer 由用户态解释器负责。
原生 / 旧私有入口仍为 `a0=argc`、`a1=argv`，以新 ELF 的格式选择，而非按旧调用者 ABI 选择。

标准 ELF 接受受限 ET_EXEC，或带单一 PT_INTERP 的 ET_DYN。主程序 ET_DYN 固定
bias=0x200000；解释器置于主程序之后的独立 2 MiB 对齐区域，进入解释器入口。
无解释器 ET_DYN、需要解释器但缺失 PT_INTERP、LOAD 无序或虚拟页重叠等情况拒绝。
装载细节与路径别名见[动态 ELF 契约](linux-dynamic-elf.md)。

标准 Linux 默认预留 512 KiB 用户栈并保留 guard，初始 sp 16 字节对齐，依次为 argc、argv、
NULL、envp、NULL、auxv。当前提供 `AT_PHDR/PHENT/PHNUM/PAGESZ/BASE/ENTRY`、
`AT_UID/EUID/GID/EGID/SECURE`、`AT_RANDOM/EXECFN` 及 `AT_NULL`。四个身份值与本内核的
UID、GID 查询一致，均为 0。当前 exec 不产生 set-id 或 capability 身份转换，`AT_SECURE`
为 0。AT_RANDOM 指向新栈中的 16 字节数据，源自实际 DTB seed 和每次 exec 唯一的
ChaCha20 block。缺失随机源时标准 Linux exec 失败。详见[初始栈与随机源契约](linux-dynamic-elf.md)。

fork 继承 ABI；exec 在新镜像成功提交时切换 ABI、页表、入口和 sp，失败保留旧镜像。
标量浮点状态在 exec 时初始化，具体保存 / 恢复由各架构处理。原生 xv6 用户栈不因
Linux 栈大小调整而改变。

## 验证与维护

`abi_test`、`linux_p0` 验证 ABI 分派与畸形输入；`linux_static` 验证真实 Linux
初始栈、auxv、brk 及控制台 writev；`linux_dyn` 使用受控解释器验证入口与回滚。
官方 basic 则分别报告两架构、两套 libc 的实际结果，不能用上述原生探针替代。

新增 syscall 时必须同时维护分派、参数 / 错误码、底层生命周期、对应测试及本表。
阶段 0 的能力核对和验证器变更见 [兼容性决策](../adr/0006-linux-compatibility.md)
与[阶段计划](../plans/README.md)。

### 定位写pwrite64

`pwrite64(68)`先pin fd对应OFD，在位置锁内暂存偏移、设置指定位置、复用真实后端写入，
随后恢复偏移；并发read/write/pread不会观察临时位置。只写fd可用，只读fd返回EBADF。
负位置或超出有符号64位范围为EINVAL，用户范围溢出为EFAULT；count按既有Linux上界裁切。
当前支持native、FAT与可写块设备；流及无定位写契约后端为ESPIPE。APPEND沿原写路径取EOF，
native越EOF定位写仍拒绝稀疏洞；短写、坏指针及错误均保留后端真实结果，不保证全写。
清TID仍经PT锁/copy_seq保护，exec旧mm写回协议不因新增定位写而改变。

## 系统观察与设备

proc提供root/PID目录、PID/stat(字段1–24)、PID/status、meminfo、mounts，以及当前self/exe链接。
`status` 按打开时的快照报告名称、状态、TGID、PID、父进程、线程数和当前单 root 凭据。
`/proc/sys/kernel/pid_max` 是只读文本，由任务 ID 分配器使用的 `LINUX_PID_MAX` 生成。
`sys`、`kernel` 目录和该文件可以枚举，PID 分配耗尽时仍沿用上文返回值。
普通文本/目录每open一页
稳定快照，dup/fork共享偏移，最后close释放；cmdline未实现，用户程序以真实comm回退。
PID/PPID/state来自组/任务表，VM/RSS由共享mm统一发布；观察者pin mm后读取同一对
受PT锁保护的统计，不跨CPU扫描正在变更的PTE。exec/fork/brk/mmap/munmap等按实际
PTLEVELS及VMA空洞重新计数；native成功非零sbrk也重新发布，VM为PGROUNDUP(sz)。
lazy增长不增加驻留页，实际fault成功后在PT锁内增加RSS；失败及零增量sbrk不改统计。
PGID/SID由真实线程组报告并沿fork/exec维护；controlling tty和fault accounting未支持，相关字段为0、tpgid=-1。尚无完整POSIX作业控制或procfs。

`/proc` 根目录每次打开保存最多 `NPROC` 个按升序观察到的线程组 ID。记录按读取时生成，
保留变长 dirent、字节偏移及共享打开文件对象的读取位置。
`/proc/self`动态指向当前PID目录；self或本进程数字PID的exe为真实执行对象magic link。
native inode/ext4 volume+inode由独立file引用pin住，fork继承、成功exec替换、失败保留、
退出在proc锁外释放；新exec候选受NFILE限制，耗尽ENFILE并保留旧镜像/对象。
open返回独立位置的真实文件描述，exec从对象读取，rename/unlink/同名替换不改变对象身份。
readlink显示被维护的实际路径，原名已删除/替换时加` (deleted)`；未知native规范名时
EOPNOTSUPP，仍可按对象open/exec。其他活PID/exe未提供授权模型，EOPNOTSUPP；
O_PATH未扩展。普通路径保持原AT_EXECFN规范化，proc magic保留展开前执行operand。

sysinfo LP64为112字节，mem_unit4096，total/free取真实allocator managed/free页；
无swap/highmem模型，对应0；sharedram尚未单列SysV段/共享文件页，不把该0用作共享内存测量。MemAvailable保守等于free，不把尚不可回收的共享文件cache
冒称available；Cached统计真实共享file页。Buffers与bufferram统计新只读磁盘buffer的实际分配页。
1/5/15分钟负载为主100ms tick每5秒采样RUNNING/RUNNABLE的EMA，Linux16位定点。
printk独立4096字节ring只收内核输出，不截获consputc用户stdout；syslog3非破坏读，10返回容量，
其他action不支持，锁内snapshot、锁外copyout。

/dev/null为major2/minor0，真实丢弃write/EOF read且无需解引用buffer；/dev/tty为既有console
major1/minor0，未知terminal ioctl ENOTTY，不伪造TTY；/dev/rtc和rtc0为major3/minor0，
RTC_RD_TIME九int/36字节取boot_realtime_ns校准UTC。RTC仅只读ioctl、不提供event stream/写时钟，
console/RTC NONBLOCK不支持，null/zero允许。`/dev/zero`为实际major5/minor0节点，
read按用户页复制真实零字节、后续坏页返回已完成前缀；无进展EFAULT，零长度不访问buffer。
支持普通信号中断/重启，write与null一样真实丢弃且不读取源；poll可立即读写，未知ioctl ENOTTY。
不支持zero文件映射或seek/pread，不把零字节当随机源。节点check/poll/ioctl均按实际major/minor，不能按文件名
返回假设备；字符节点rdev编码真实身份，逻辑块设备见挂载契约。

阶段6G实测RV ash wait还要求133 rt_sigsuspend；已实现并通过双架构定点及旧signal回归，
完整最终平台与增量源码版本仍按阶段计划区分。
其契约是临时8字节mask、真实可中断等待，handler后EINTR且sigreturn恢复旧mask，
SA_RESTART不重启；无handler的STOP/CONT等路径用ERESTARTNOHAND514恢复调用，
不与512的普通restartable I/O混同。专项和最终平台复验状态以阶段计划为准。


P4资源续接：legacy clone的非零用户SP原样交给子任务，不在公共分派中强制16字节对齐或向下取整。
原RV musl trampoline使用低四位为8的SP，再自行恢复C调用对齐；flags/TID/TLS及用户访问检查保持原路径。
Linux v6.6 RV/LA copy_thread的对应赋值与SHA保存在本批验证证据中；坏用户SP仍由实际用户访问触发故障，
不伪造可访问栈。本批回归结果另见阶段计划，源码变化不代表验收已通过。

### 随机设备读取

`/dev/urandom`与278复用同一公共随机域；每次后端读取最多256字节。readv逐段读取，
整次向量调用可累计超过256字节。用户复制按页保留已完成前缀，
坏首地址EFAULT，零长度不消耗输出，临时缓冲擦除。只读打开与readv已接，Linux设备号1:9；
null在Linux stat中为1:3，原生设备号不变。设备可读就绪不承诺新熵到达，真实种子不可用时沿原错误返回。
