# 官方测试集：测试内容、内核要求与通过优先级

历史核对日期：2026-11-13。原代码基准：持久 worktree `/home/sevailen/whu-os-linux-compat`，
分支 `feat/linux-compat-next`，HEAD `0580677`。

**当前应先保住已通过的 basic，补齐 ELF 装载和内存权限，再推进 BusyBox / Lua、
libc 语义、线程与信号，最后扩大性能、网络和实时测试。** 只增加 syscall 表项不能
满足这些测试；需要让调用背后的文件、内存、进程等机制真正完成工作。

本文是测试分析，不是新一轮全套通过报告。本次在 Docker 内只读提取了两架构磁盘中的
脚本和目录、核验了磁盘散列，并阅读官方参考源码与当前内核；没有启动 QEMU 运行测例。
下文“当前结果”来自已有验收记录，未执行的套件明确标注为未完整验收。

## 1. 本文分析的是哪些资源

### 1.1 Docker 工具环境与官方测试盘是两回事

| 对象 | 本次实际核对结果 |
| --- | --- |
| Docker 工具镜像 | `zhouzhouyi/os-contest:20260510` |
| 镜像 ID | `sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d` |
| 容器内 QEMU | RISC-V / LoongArch 均为 `10.0.2` |
| 容器内项目位置 | `/workspaces/whu-os`，由宿主主工作区挂载 |
| RISC-V 官方盘 | `/workspaces/whu-os/images/oscomp-preliminary-riscv64.img` |
| LoongArch 官方盘 | `/workspaces/whu-os/images/oscomp-preliminary-loongarch64.img` |
| 宿主测试盘目录 | `/home/sevailen/whu-os/images/`；新 worktree 不自带 `images/` |
| 官方参考源码 | `/home/sevailen/testsuits-for-oskernel`，`pre-2025`，提交 `8b58dd16d26d30f7c74d48d5832d870d3051b703`，核对时无修改 |
| 测试资源年代 | 项目沿用 2025 初赛资源；LA 发布包为 `pre-20250615`。Docker 标签不是测例年份 |

本次容器内计算的 SHA-256 与项目基线一致：

```text
RISC-V:    95973543db6b84a9a5e70f30da466ce292867aff5b689fb14c88dc9406e378b8
LoongArch: 1aa79d03cf41e2a80ae4ed43771101c1e67ec8db41c3c20b77792fe6b1b85b50
```

两份磁盘各为 4 GiB，整盘 ext4，无分区表。磁盘根目录含 `/musl`、`/glibc`，每个目录
都有 12 个 `*_testcode.sh`。本次提取的两架构同路径文本内容一致；这不表示其 ELF
机器码相同，也不表示两个架构的运行结果一定相同。资源来源见[测试资源清单](test-inventory.md)。

“musl / glibc”表示程序使用的两套 C 运行库。即使执行同一个 `echo`，启动时也可能
请求不同的 syscall，必须分别验证。不能用 musl 通过代替 glibc 通过。

### 1.2 清单规模与计数口径

下表数量均为**每个架构、每套 libc**；不是整套官方评分点总数。

| 套件 | 磁盘实际入口 | 数量如何理解 |
| --- | --- | --- |
| basic | `basic_testcode.sh` → `basic/run-all.sh` | 32 个具名程序 |
| BusyBox | `busybox_testcode.sh` → `busybox_cmd.txt` | 55 行命令，含 2 行分组提示；不等于 55 项独立内核功能 |
| Lua | `lua_testcode.sh` → `test.sh` | 9 次 Lua 脚本调用 |
| libctest | `libctest_testcode.sh` | static 清单 107 次、dynamic 清单 110 次，共 217 次；不是 217 个不同 syscall |
| libcbench | `libcbench_testcode.sh` | 1 个 `libc-bench` 程序；参考源码内有 27 个 `RUN` 调用 |
| iozone | `iozone_testcode.sh` | 8 次顶层调用，每次还会产生多个内部测试 / 指标 |
| lmbench | `lmbench_testcode.sh` | 包含 syscall、信号、进程、VM、I/O 和多档进程数，见第 5 节 |
| UnixBench | `unixbench_testcode.sh` | 27 个指标调用，不能只检查脚本末尾 |
| iperf | `iperf_testcode.sh` | 6 组客户端场景，另有服务器启动 |
| netperf | `netperf_testcode.sh` | 5 组客户端场景，另有服务器启动 / 清理 |
| cyclictest | `cyclictest_testcode.sh` | 无压力 / 有压力 × 1 / 8 线程，共 4 组 |
| LTP | `ltp_testcode.sh` | 直接遍历 `ltp/testcases/bin`；musl 有 2820 个普通文件，glibc 有 2840 个，均另有 2 个子目录 |

LTP 的普通文件包括测试和辅助程序，有的需要参数、设备或其他环境，不能把这些文件数
直接当作有效测例数或通过率分母。两架构的目录计数相同，也不能推导两套 libc 的所有
文件身份相同。项目已有的 `inventory-image-cases.sh` 只枚举部分套件，不能作为 12 组总体分母。

## 2. 测试如何作用于内核，以及怎样安排优先级

### 2.1 一条测试命令要经过什么

```mermaid
flowchart TD
    A[官方测试脚本与输入文件] --> B[BusyBox shell 启动测试程序]
    B --> C[ELF 装载与 musl 或 glibc 初始化]
    C --> D[用户态测试算法与断言]
    D --> E[Linux syscall ABI]
    E --> F[公共内核：进程、VM、文件、时间、网络]
    F --> G[架构机制与平台设备]
    D --> H[退出状态、测试输出、性能指标]
    H --> I[按测例规则判定]
```

例如 `sort test.txt` 的排序算法在 BusyBox 中，内核负责读文件、分配内存、输出结果，
并在发生异常或进程退出时正确处理。内核不需要实现“排序 syscall”。同理，Lua 数学
计算主要在用户态，内核要保证程序能启动、浮点寄存器不会在切换时损坏。

ELF 装载、初始栈、文件路径或 shell 失效时，程序可能还没进入测试主体就失败。
因此，“出现某个未实现 syscall”是线索；要结合退出位置判断是否为本次致命原因。

### 2.2 优先级定义

以下是根据 **WHU-OS 当前依赖、复用价值和实现成本** 给出的开发优先级，不是官方分值。
本次没有取得当前评测平台的完整评分权重，不能宣称该顺序能得到某个确定分数。

| 标记 | 含义 | 完成目标 |
| --- | --- | --- |
| **P0** | 公共运行前提，或必须保持的既有能力 | 两架构 basic 不回退；解除真实 ELF / libc 启动阻塞，使官方 shell 可用于后续测试 |
| **P1** | 基础机制复用广，适合下一轮增量推进 | BusyBox 常用命令、Lua、基础 libc 语义，以及与已有功能直接相关的 LTP 子集 |
| **P2** | 需要较完整的进程、信号、线程、VM 或文件机制 | 扩大 libctest；让 libcbench、iozone、lmbench、UnixBench 正确完成，再测性能 |
| **P3** | 依赖链较长，安排在基础兼容之后 | 网络、实时调度、大范围 LTP 与压力 / 性能优化 |
| **B：资源受阻** | 当前资源不满足测试前提 | 记录缺口；资源与实现范围重新确定后再推进，不记为通过 |

同一套件可以跨优先级，例如 LTP 的 `read` 错误分支适合早做，网络 / namespace 类则靠后。
“P3”表示开发顺序靠后，不表示可以用假成功替代实现。

### 2.3 当前实际进度

下表针对原兼容性 worktree 已归档的候选代码验收；**不是主工作区 `xv6-test` 的新验收结果**。
本报告形成时没有重跑这些测试。迁入后的新验收见[平台提交契约](platform-submission.md)。

| 内容 | RISC-V | LoongArch | 结论边界 |
| --- | --- | --- | --- |
| 官方 basic 程序，独立启动 | 60/64 | 60/64 | 各 libc 30/32；剩余 `mount` / `umount` |
| 官方 basic 程序，同次启动顺序运行 | 60/64 | 60/64 | 单核连续执行；不代表多核并发测试 |
| 项目选取的 BusyBox 探针 | 4/8 | 0/8 | `true/false/echo/basename` × 两套 libc；不是完整官方 BusyBox 套件 |
| 其余官方完整套件 | 未完整验收 | 未完整验收 | 不根据“盘中有程序”或“源码已有入口”估算通过率 |
| 项目入口矩阵、原生回归 | 入口矩阵两架构合计 18/18；原生 `usertests -q` 等已有通过记录 | 同左，18/18 是合计值 | 是自有回归，不能并入官方测试数量 |

官方 basic 的现有运行器使用原生 `basic_run` 启动真实 ELF；连续模式也没有因此变成
“官方 BusyBox shell + 原始顶层脚本已经跑通”。两种覆盖范围需要分别验收。

详细记录见 [basic 兼容性](basic-compatibility.md)、[负载探针](workload-probes.md)、
[映射验收](linux-memory-mapping.md)和[阶段索引](../plans/README.md)。

## 3. basic：32 个基础测试逐项说明

盘内 `basic/run-all.sh` 按下表顺序执行程序。测试步骤参考固定提交的 basic C 源码，
再与盘内清单和当前逐项验证器对照；源码说明不能替代对盘内 ELF 的实际运行。

basic 主要检查常用调用的成功路径。**通过 basic 不等于完整 Linux 语义**，非法参数、
并发、失败回滚和资源释放仍需要自有回归 / LTP 补充。

| 测例 | 测试内容与原理 | 内核需要支持 | 优先级 / 当前结果 |
| --- | --- | --- | --- |
| `brk` | 查询堆顶，再两次增加 64 字节，打印三个地址 | 进程堆范围、真实页分配、边界与失败语义；Linux 原始 `brk` 返回实际 break | **P0**，已通过 |
| `chdir` | 建目录后切换，再查询当前目录 | 目录查找、cwd 引用及绝对路径维护 | **P0**，已通过 |
| `clone` | 指定子栈创建子进程，父子分别输出并等待 | SIGCHLD 类型 clone、子栈对齐、寄存器返回值、独立地址空间与回收；此例不证明线程支持 | **P0**，已通过 |
| `close` | 打开文件后关闭，检查返回值 | fd 合法性、引用计数、正确释放 | **P0**，已通过 |
| `dup2` | 把输出 fd 复制到编号 100，再经新 fd 输出 | 指定 fd 复制、覆盖旧引用、共享打开文件状态；libc 名称可能落到 `dup3` | **P0**，已通过 |
| `dup` | 复制 stdout，检查并打印新 fd；该例未通过新 fd 实际写入 | 分配空闲 fd、共享同一打开文件引用 | **P0**，已通过 |
| `execve` | 执行 `test_echo`，由新程序输出成功信息 | ELF、argv/envp、替换地址空间、正确入口；失败时保留旧进程镜像 | **P0**，已通过 |
| `exit` | 子进程退出，父进程确认结束 | 退出码、资源释放、唤醒等待者与僵尸回收 | **P0**，已通过 |
| `fork` | 创建子进程，区分父子返回值并 wait | 复制地址空间和文件引用，父子返回值，退出状态 | **P0**，已通过 |
| `fstat` | 打开给定文件，读取并输出元数据 / 大小 | 与目标 libc ABI 一致的结构体布局、真实 inode 元数据 | **P0**，已通过 |
| `getcwd` | 读取并输出当前工作目录 | 正确路径、用户缓冲区复制与长度检查 | **P0**，已通过 |
| `getdents` | 打开目录，获取目录项并打印结果 | `getdents64` 记录布局、游标和记录长度、目录后端读取 | **P0**，已通过 |
| `getpid` | 查询自身 pid 并输出 | 正确、稳定的进程标识 | **P0**，已通过 |
| `getppid` | 查询父进程 pid | 父子关系维护 | **P0**，已通过 |
| `gettimeofday` | 忙循环前后读取时间，检查两次值为正并打印差值 | ABI 时间结构、有效用户地址、真实时钟推进 | **P0**，已通过；不代表高精度定时已完成 |
| `mkdir_` | 创建目录并打开确认 | 可写文件系统、目录项建立与查找 | **P0**，已通过 |
| `mmap` | 写入 27 字节文件，用 `MAP_SHARED` 映射后读回内容 | 原生文件映射、R/W 权限、文件偏移与映射生命周期 | **P0**，已通过；官方该例未充分检查共享写回 |
| `mount` | 默认把 `/dev/vda2` 的 `vfat` 挂到 `./mnt`，随后卸载 | 真实设备 / 分区、FAT 后端、挂载路径路由与卸载 | **B**，未通过，见第 7 节 |
| `munmap` | 先建立文件映射，再解除并检查返回值 | VMA 撤销、页表/TLB 更新、文件与物理页引用释放 | **P0**，已通过；返回 0 不证明撤销后的访问一定失效 |
| `openat` | 打开 `./mnt`，以 dirfd 创建 `test_openat.txt` | 相对 dirfd 查找、创建文件、至少容纳该 15 字节名字 | **P0**，已通过；原 14 字节名字限制已修复 |
| `open` | 打开已有文本并读取固定内容 | Linux open flags、路径、fd、文件读；libc 通常使用 `openat` | **P0**，已通过 |
| `pipe` | 创建管道并 fork，子写入字符串并关写端，父读到 EOF 后等待子进程 | 管道缓冲、阻塞与唤醒、文件引用；全部写引用关闭后才出现 EOF | **P0**，已通过；仍需额外覆盖满缓冲等边界 |
| `read` | 从测试文件读取文本 | 文件偏移、读长度、EOF、用户地址复制 | **P0**，已通过 |
| `sleep` | 读时间、`sleep(1)`、再比较时间 | `nanosleep` 等待、调度唤醒、时间读取 | **P0**，已通过；参考断言很弱，不等于精确验证 1 秒 |
| `times` | 查询并打印进程 / 子进程 CPU 时间 | 时钟单位转换、tms 布局、CPU 时间统计 | **P0**，已通过；输出存在不证明完整计费精度 |
| `umount` | 先挂载，成功后才执行卸载 | 与 mount 相同的资源前提，挂点清理和后续访问语义 | **B**，未通过；前置 mount 失败时可能仍退出 0 |
| `uname` | 输出系统信息 | utsname 布局，真实架构名 `riscv64` / `loongarch64` | **P0**，已通过 |
| `unlink` | 创建文件后删除，再次打开应失败 | `unlinkat`、链接 / 打开引用与文件回收；该例不充分证明磁盘块回收 | **P0**，已通过 |
| `wait` | 等待任意子进程结束并检查状态 | `wait4(-1, ...)`、阻塞 / 唤醒及状态编码 | **P0**，已通过 |
| `waitpid` | 等待指定子进程并检查退出值 3 | 指定 pid 等待，Linux wait status 编码 | **P0**，已通过 |
| `write` | 将固定字符串写到标准输出 | fd 1、实际写出、返回字节数和用户指针检查 | **P0**，已通过 |
| `yield` | 3 个子进程各让出 CPU 并循环输出 5 次，父进程等待 | `sched_yield`、可运行进程切换与回收 | **P0**，已通过；不证明实时公平性 |

这里“已通过”均指两个架构、两套 libc 的已有 basic 结果。项目另用 `linux_names`、
`linux_vm` 验证长名、部分解除映射、共享页、生命周期、OOM 回滚等；这些补充回归不能
冒充官方新测例，也不应因为 basic 已过就删掉。

**程序名、C 库函数名和 syscall 名不一定相同。** 参考包装中的常见对应如下：

| 用户程序调用 | 内核侧实际接口 |
| --- | --- |
| `fork` | `clone(SIGCHLD, ...)` |
| `wait` / `waitpid` | `wait4` |
| `open` / `mkdir` / `unlink` | `openat` / `mkdirat` / `unlinkat` |
| `pipe` / `dup2` / `getdents` | `pipe2` / `dup3` / `getdents64` |
| `sleep` / `umount` | `nanosleep` / `umount2` |
| `fstat` | `fstat`，或 `statx(AT_EMPTY_PATH)` 后由包装转换 |

因此 32 个 basic 程序不等于 32 个独立 syscall。参考 `sleep` 包装的 `get_time()` 返回
毫秒，但测例请求睡 1 秒后只断言差值至少为 1，不能据此宣称一秒延时准确。项目验证器
与参考源码附带的 Python 判定也不完全相同，均不能冒充当前官方平台的完整评分服务。

例：同样是“mmap 成功”，验证深度可以不同：

```text
官方 basic：写文件 → 映射 → 读出预期字符串。
完整共享语义还要检查：进程 A 修改映射 → 进程 B / 普通 read 看见修改；
                     解除映射 → TLB 不再使用旧页 → 引用清零才回收。
```

## 4. 常用程序与 libc 正确性测试

### 4.1 BusyBox：命令能否在真实 shell 中协同工作

**测试原理：** shell 逐行读取 `busybox_cmd.txt`，用 `eval "./busybox $line"`
执行并检查返回状态。文件类命令共用前面生成的 `test.txt`，存在顺序依赖。
`false` 预期返回非零，官方脚本专门豁免，不能按统一“非零即失败”处理。

| 命令类别及盘中例子 | 内核要求 | 优先级 |
| --- | --- | --- |
| `ash/sh -c exit`、`true/false`、`basename/dirname`、`expr`、`printf` | ELF / libc 初始化、argv/envp、退出与输出 | **P0→P1**，先解除启动阻塞 |
| `touch/cat/cut/od/head/tail/hexdump/md5sum/strings/wc/grep` | 创建 / 读取 / 关闭文件，正确偏移与 stdio 支撑；文本算法在用户态 | **P1** |
| `echo >`、`echo >>`、`sort ... \| uniq` | 重定向、追加写语义、dup、pipe、fork/exec/wait；不能忽略 `O_APPEND` | **P1** |
| `ls/find/du/stat/[ -f ... ]`、`mkdir/mv/rmdir/cp/rm` | 目录遍历、stat 类、rename、删除、复制，正确路径及权限 / 错误码 | **P1** |
| `date/cal/sleep`、`uname/pwd/which` | 时间、工作目录、环境变量 / PATH；不能只靠固定输出 | **P1** |
| `sh -c 'sleep 5' & ... kill $!` | 后台进程、pid、信号发送 / 交付、等待与回收 | **P2** |
| `ps/free/uptime/df/dmesg/hwclock/clear/more` | 按实际 applet 需要提供 `/proc` / 系统统计、文件系统统计、日志、RTC / 终端设备或 ioctl；具体依赖继续核对该构建配置与运行轨迹 | **P2**，设备类可延后 |

**当前阻塞有实测依据：** RV musl 四个小探针通过；RV glibc BusyBox 初始化请求
`mprotect` 保护重定位后区域，当前返回 ENOSYS，退出 127。LA 的两份 BusyBox 从
虚拟地址 `0x120000000` 开始，当前 ELF 装载器连续分配前方空洞，无法在 256 MiB RAM
内装下约 4.5 GiB 的地址跨度，表现为 exec 失败。需要稀疏装载，不能搬低 ELF 地址或
增大 RAM 来绕过。详见[探针证据](workload-probes.md)。

通过少量命令之后，还要单独验证 shell 语法、命令查找、shebang / 解释器路径、管道、
后台任务和整个命令序列。当前原生 xv6 shell 不是这些官方脚本已可运行的证明。

### 4.2 Lua：完整用户态解释器及文件 / 时间 / 浮点支持

**测试原理：** 每项由 `test.sh` 执行 `./lua <脚本>`，再判断 Lua 进程退出状态。
所有项建议 **P1**，前提是 Lua ELF / libc 与脚本读取已经可用。

| 脚本 | 测试主体 | 内核实现要求 |
| --- | --- | --- |
| `date.lua` | `os.date` 获得日期表 | 时间 syscall 和 libc 时间支持 |
| `file_io.lua` | 以写模式打开 `test.txt`，再关闭 | 可写目录、创建 / 截断文件、fd 生命周期 |
| `max_min.lua` | 求一组数的最大 / 最小值 | 程序运行与数值运算状态；算法由 Lua 提供 |
| `random.lua` | 用当前时间播种，检查随机值范围 | 时间接口；随机算法在用户态 |
| `remove.lua` | 打开前面文件，再删除 | 保留执行顺序，文件关闭与 unlink |
| `round_num.lua` | floor / ceil | 正确浮点执行与上下文保存 |
| `sin30.lua` | 计算 30 度正弦 | 浮点与 libm；不能要求内核实现三角函数 |
| `sort.lua` | 对 Lua table 排序 | 堆内存与正常执行；排序算法在 Lua 内 |
| `strings.lua` | 字符串长度、重复、大小写转换 | 读写用户内存、分配器与正常输出 |

**判定限制：** 这些脚本用顶层 `return -1` 表达某些失败，而这通常不会成为 Lua
进程非零退出码；`sort.lua` 还用 table 对象相等代替逐元素比较，`strings.lua` 有反向
判断。因此应分别记录“官方 wrapper 判成功”和“额外语义检查结果”，保留官方原文件。

### 4.3 libctest：C 运行库对 Linux 语义的细致依赖

**测试原理：** 先运行 static 清单，再运行 dynamic 清单。典型命令为：

```sh
./runtest.exe -w entry-static.exe string
./runtest.exe -w entry-dynamic.exe dlopen
```

`runtest` 负责启动、超时和回收，`entry-*.exe` 按名称分派测试主体。下面按能力族归纳
217 次调用，不把 libc 函数全部误列成内核 syscall。

| 盘中实际测例例子 | 测试原理与内核要求 | 优先级 |
| --- | --- | --- |
| `argv/env` | 验证启动参数和环境；需要 Linux 初始栈、字符串、指针和 auxv | **P1** |
| `string_* / qsort / strtol / snprintf / regex_* / iconv_*` | 大部分算法在用户态；需正确启动、堆、内存访问和必要 I/O；越界类可依赖保护页 | **P1** 的诊断目标 |
| `fdopen/fscanf/ungetc/stat/lseek_large/ftello_unflushed_append` | stdio 对 fd、偏移、追加写、元数据、EOF 与错误码的封装 | **P1** |
| `clock_gettime/time/strftime/utime` | 时钟与转换；文件时间更新另需真实后端支持 | **P1→P2** |
| `dlopen/tls_init/tls_local_exec/tls_get_new_dtv` | 动态装载 / 重定位和 TLS；需正确 ELF、文件映射、权限及线程指针上下文 | **P2** |
| `pthread_cond/pthread_cancel/pthread_tsd/pthread_robust_detach` 等 | 共享地址空间线程、TLS、futex、TID 生命周期、退出 / 取消 / robust 状态 | **P2** |
| `sigprocmask_internal`、涉及超时 / 取消的项 | 信号屏蔽、待处理集合、交付、用户 handler 与返回路径 | **P2** |
| `socket` | socket 对象、通信、阻塞与关闭；不能只提供 fd 编号 | **P3** |
| `rlimit_open_files/statvfs/getpwnam_r_*` 等 | 资源上限、文件系统统计或用户数据库 / 查找错误语义，按实际子项补齐 | **P2** |

**公共 runner 也是前提。** 参考源码 `libc-test/src/common/runtest.c` 在测试主体之前
就使用 fork/exec、SIGCHLD、sigprocmask、sigtimedwait、kill、waitpid、栈资源限制。
因此，即使 `string` 主体主要是纯计算，也不能直接断言原始官方 wrapper 已能通过。
提前直跑主体可以用于定位，但要标为自选诊断，不能替代官方入口验收。

参考源码中的 `runtest` 成功会输出 `Pass!`，最终仍 `return 1`。后续应结合实际 ELF
运行结果，按对应 START/END 内的断言、异常、超时与成功标记判定，不能仅检查最外层
退出码。static / dynamic 也不能相互替代；“静态链接”不保证启动阶段不调用 mprotect。

## 5. 性能测试：先完成正确工作，再评价快慢

性能组测的是某个真实工作量的时间、带宽或调度延迟。只打印一个数字、提前退出或
跳过等待都不算性能提升。比较时应固定架构、libc、QEMU、CPU/RAM、输入及预热条件。

### 5.1 libcbench — P2

**内容与原理：** `libc-bench` 的参考源码有 27 个 `RUN`，包括不同大小 / 碎片模式的
malloc、字符串搜索与填充、线程创建 / join / 锁、UTF-8、stdio、regex。每项 fork
子进程，执行工作后输出耗时；还尝试读取 `/proc/self/smaps` 统计虚拟内存、驻留和脏页。

**内核要求：** fork/wait、可信的 `clock_gettime`、brk/mmap/munmap 与回收、真实文件
I/O，以及线程、TLS、futex。`smaps` 打不开时参考程序仍能输出耗时，因此必须把内存
统计缺失单列，不能把输出的零当成“内存开销为零”。

**通过门槛：** 每个预期项目真正完成、子进程没有失败、计时有效，才讨论时间更短、
内存更少。当前线程能力不足，尚未完整验收。

### 5.2 iozone — P2

**内容与原理：** 盘中脚本的第一项为 `-a -r 1k -s 4m`；后续 7 项为
`-t 4 -r 1k -s 1m` 的不同组合，覆盖顺序读写、随机 / 逆向 / 跨步访问、stdio、
pread/pwrite 和 preadv/pwritev。通过传输字节数与耗时计算吞吐率。

**内核要求：** 文件创建、read/write、lseek、定位和向量 I/O、truncate、flush、准确
时钟、足够的文件容量及并发同步。`-t 4` 默认使用多进程，`-T` 才指定 pthread；
并发路径还需要共享内存和进程间同步，不能仅依据参数把它解释成“四线程测试”。

**当前硬限制：** 原生盘总大小约 1.95 MiB，单文件上限 268 KiB，连首项 4 MiB
文件都容纳不了。应先设计实际可写空间、文件寻址与资源回收，再补并发 / 性能路径。
扩大容量不能只改一个常量而忽略磁盘布局、日志和分配算法。

**通过门槛：** 每种访问模式都完成实际 I/O，返回长度正确、无文件 / 资源错误、指标
齐全有效。原始官方盘继续只读，可写工作区使用隔离的原生盘或明确设计的后端。

### 5.3 lmbench — P2，按子项逐步展开

**测试原理：** 重复微小操作，统计 / 摊销测量开销，输出延迟或带宽。
`lmbench_testcode.sh` 实际选择的内容如下：

| 子类 | 脚本中的场景 | 内核要求 |
| --- | --- | --- |
| 系统调用 / fd | `lat_syscall` 的 null/read/write/stat/fstat/open；`lat_select -n 100` | 正确 syscall、文件、select 就绪与超时；足够 fd / 全局文件资源 |
| 信号 | `lat_sig install/catch/prot` | 真实信号注册 / 交付 / 返回；权限异常与 mprotect，不可只返回成功 |
| 管道 / 进程 | `lat_pipe`、`lat_proc fork/exec/shell` | pipe、调度、fork/exec/wait、可执行 shell 和 PATH |
| 文件 / VM | `lmdd move=1m fsync=1`、pagefault、`lat_mmap 512k`、`lat_fs` | 可写 `/var/tmp`、至少 MiB 级文件、fsync、文件映射及异常路径 |
| 带宽 | `bw_pipe`、512 KiB 的 `bw_file_rd/bw_mmap_rd` | 实际数据传输、正确映射、页与文件缓存语义 |
| 上下文切换 | `lat_ctx -s 32 2 4 8 16 24 32 64 96` | 多进程、同步与调度；96 进程档已超出当前 `NPROC=64`，还需计入父进程 / shell |

不能认为最简单的 syscall 项只有一次 syscall 依赖；benchmark 公共框架还会使用
fork、pipe、signal/alarm 和 wait。建议先让框架正确运行，再逐类增加指标。
当前已有入口性能测试不等于这些官方 lmbench 指标已经通过。

### 5.4 UnixBench — P2

**内容与原理：** 27 个指标调用包括 Dhrystone、Whetstone、syscall/context/pipe、
spawn/exec、9 组不同块大小的文件写 / 读 / 复制、1/8/16 并发 shell，以及整型 / 浮点 /
Hanoi。大多数调用运行 10 秒，文件与 shell 项运行 20 秒；脚本解析 `COUNT|...|`
生成 lps、MFLOPS、KBps、lpm。

**内核要求：** 进程、管道、shell、真实可写文件、资源回收、时钟和浮点状态。
尤其是参考源码 `UnixBench/src/timeit.c` 使用 SIGALRM / alarm 停止定时运行，
连纯整数计算项也不是“不需要信号”。文件项还要求超过当前原生单文件上限的容量。

**通过门槛：** 所有选定项目按时结束、每个指标实际生成且有效、无隐藏子进程失败。
脚本的 grep/awk 管道可能掩盖上游错误，只有最后一个命令退出 0 不够。

## 6. 网络、实时调度与 LTP

### 6.1 iperf — P3

**内容与原理：** 启动服务器监听 5001 端口，客户端连接 `127.0.0.1:5001`，分别运行 TCP/UDP 基础传输、
5 路并发、反向传输，共 6 组，每组 2 秒；输出吞吐，UDP 还涉及数据报统计。

**内核要求：** loopback TCP/UDP、socket/bind/listen/accept/connect、真实收发、
socket options、阻塞 / 就绪 / 超时、连接关闭及后台服务器生命周期。具体 ELF 是否
还依赖线程，要继续核对运行轨迹，不能从“并发连接”直接推断为某个线程模型。

**通过门槛：** 服务器真的可连接、数据到达对端、各方向和并发场景完成、指标有效。
`-b 1000G` 是请求发送速率，不是要求 QEMU 实际达到 1000 Gbit/s。

所选脚本访问的是本机 loopback，首先要实现内核网络栈，不必先完成 virtio-net
外网驱动。Docker 自身能联网不能替代客体 WHU-OS 的 socket 支持。

### 6.2 netperf — P3

**内容与原理：** 启动 netserver，访问 `127.0.0.1:12865`，每组 1 秒：

| 模式 | 实际测量 |
| --- | --- |
| `UDP_STREAM` / `TCP_STREAM` | 持续传输吞吐 |
| `UDP_RR` / `TCP_RR` | 请求—响应事务速率 |
| `TCP_CRR` | 建连接、请求—响应、关闭连接的事务速率 |

**内核要求：** 复用 loopback/socket 基础，补齐选项、缓冲、等待 / 唤醒、时间、服务
进程与信号清理；短连接场景特别考验连接资源回收。脚本最后 `kill -9` 服务。
须确认真实通信和服务器清理，不能只看客户端“success”字样。

### 6.3 cyclictest — P3

**内容与原理：** 在无负载和 hackbench 压力下，分别启动 1 / 8 个线程。
参数 `-a -i 1000 -p99 -D 1s -q` 指定绑核、1000 微秒间隔、实时优先级与运行时长，
测量“计划唤醒时刻到实际获得 CPU”的延迟，报告 min/avg/max。

**内核要求：** 真实 pthread / TLS / futex、CPU affinity、实时策略与优先级、精确
时钟和定时等待、可抢占调度。hackbench 压力路径还可能需要 AF_UNIX socketpair / IPC、
进程与信号；脚本使用 SIGINT 清理压力进程。所选命令没有 `-m`，不能仅因为工具支持
mlockall 就将它列为这些命令的确定前提。

**通过门槛：** 线程确实按策略运行，压力确实施加并回收，延迟统计来自真实唤醒。
当前基于 tick 的睡眠和 xv6 进程调度不能等同于上述实时能力。

### 6.4 LTP：按能力族选取，P1 开始，P3 扩大

**测试原理：** 与 basic 的成功路径相比，LTP 更深入地测试错误码、非法指针、边界、
权限、竞争、超时和回收。但盘中脚本直接运行目录下普通文件，**没有按标准 `runtest`
配置传入参数**。需要区分可直接执行的 case、helper 和缺少环境的 case。

下表名字已在盘内目录核对，代表能力族，不表示现在已运行或一定能直接通过：

| 能力族与例子 | 内核必须满足的语义 | 建议优先级 |
| --- | --- | --- |
| 文件 / 目录：`read01`、`write01`、`lseek01`、`getdents01` | 正常读写、EOF、偏移、EBADF/EFAULT 等错误、目录格式与引用回收 | **P1**，与当前文件改动一起选测 |
| 进程：`fork03`、`wait01`、`execve03` | 父子状态、继承、失败 exec、退出 / 等待、资源限制；逐项核查前提 | **P1→P2** |
| VM：`mmap06`、`munmap01`、`mprotect01` | 区间、权限、错误输入、共享 / 私有、缺页与信号；不能用 basic 读字符串代替 | **P1→P2** |
| 信号 / clone：`sigaction01`、`kill02`、`clone01` | 信号集合、交付 / 返回、flags、共享资源和同步生命周期 | **P2** |
| 时钟：`clock_gettime01`、`nanosleep01` | 时钟类型、精度、非法参数、等待 / 中断语义 | **P1→P2** |
| socket：`socket01`、`bind01` | 网络对象、地址 / 协议 / 错误码及端口行为 | **P3** |
| 挂载：`mount01`、`umount01` | 具体文件系统、设备、权限、挂点与资源清理 | **B**，所需资源先确认 |
| 身份 / 权限：`setuid01`、`getuid03` | 用户身份、凭据、访问控制；不能统一返回 root 来充当完整实现 | **P3** |

其他 futex、IPC、namespace、proc/sys、压力与特殊文件系统项目应按各自源码 / 元数据
建立清单，不能从目录总数直接推出“实现多少 syscall 就能全过”。

**判定陷阱：** 当前 `ltp_testcode.sh` 在每个程序结束后无条件打印
`FAIL LTP CASE <name> : <ret>`，所以不能 grep `FAIL` 统计失败数。应综合测试自身
输出及状态：`TPASS`、`TFAIL`、`TBROK`、`TCONF`、`TWARN` 等；`TCONF` 表示条件不足，
不能算 PASS；helper 或未执行主体也不能算 PASS。参考源码的返回标志还可能按位组合。

## 7. 当前内核与测试要求之间的主要差距

本表列出本 worktree 的真实边界，便于判断“要改 syscall 入口还是底层机制”。
细节以 [syscall ABI](syscall-abi.md)、[映射契约](linux-memory-mapping.md)为准。

| 当前实现 | 对测试的影响 | 所需工作方向 |
| --- | --- | --- |
| Linux 分派表有 31 个入口，未支持的调用返回 ENOSYS | 函数名存在不代表 flags / errno / 生命周期完整 | 按实际测例补参数、后端及错误路径，避免空成功实现 |
| ELF 仍连续分配到段末，mprotect 未实现 | LA BusyBox 高地址装载失败；RV glibc BusyBox RELRO 失败 | **P0**：稀疏 LOAD + 配套 fork/free/copyin；真实 PTE 权限及 TLB 同步 |
| 初始 auxv 为子集，动态 ELF 为受限模型 | 新 libc / 动态负载可能在进入 main 前失败 | 核对真实 ELF、解释器、AT_RANDOM / TLS 等实际需求 |
| 可写 xv6 + 只读 ext4；可写 xv6 层名称分量 62 字节，路径缓冲 128 字节（含 NUL） | 部分普通命令可用，但长路径、符号链接和联合视图语义仍有限 | **P1**：按负载完善路径、元数据、rename / seek / flags 等 |
| `writev` 仅控制台；无 lseek / fcntl / fsync / ftruncate 等分派 | stdio、复制、定位与性能 I/O 仍有缺口 | 补真实文件 / 管道后端及短读写语义 |
| 原生盘约 1.95 MiB；单文件 268 KiB | iozone 4 MiB、lmbench 1 MiB 等请求直接超界 | **P2**：可写容量与文件布局设计，不降低官方工作量 |
| 每进程 32 个 VMA，单次 mmap 与堆增长各限制 32 MiB；共享文件页全局 128 页 | 当前 basic 足够，广泛 libc / VM / 压力用例未必足够 | 根据工作负载核对上限；保持失败回滚和可观察错误 |
| 不支持 ext4 mmap、MAP_FIXED、PROT_NONE、匿名 SHARED、msync、完整 EOF/SIGBUS | 动态装载、共享内存和 VM 边界用例受限 | 分阶段扩展映射语义；不能把 mmap 一项通过当成完整 VM |
| clone 仅 `SIGCHLD=17`，复制独立地址空间 | basic clone 通过不等于 pthread 可用 | **P2**：共享地址空间、线程身份、TLS、futex、线程退出 |
| 无完整 Linux 信号交付 / 返回 / 屏蔽 | libctest runner、UnixBench、BusyBox kill 等受阻 | **P2 前置**：信号机制及与阻塞 / 退出的配合 |
| 当前 `NPROC=64`、`NFILE=100` | lmbench 96 进程档、fd 压力等存在资源边界 | 核对同时存活的对象数量，配套内存 / 引用与容量测试 |
| 无 socket 系列分派、无实时策略 / affinity | 网络和 cyclictest 无共同基础 | **P3**：先 loopback 通信；线程与时钟之后再做实时调度 |

### mount / umount 为什么单独暂缓

两套 libc 的实际 mount/umount 程序默认请求 `/dev/vda2`、`vfat`、`./mnt`。
现有官方盘是整盘 ext4，当前 QEMU 配置只有原生盘和官方 ext4 盘，没有匹配 FAT 分区；
内核也没有 FAT、通用块设备节点 / 分区和挂载路由。

用户已明确选择保持现有测试环境，因此这两项记为 **B：资源受阻且实现未完成**。
不能靠改变参数、忽略挂载或恒定返回 0 宣称通过。以后恢复该阶段时，应先明确实际资源、
设备命名与后端，再验证挂载、访问、卸载和清理。详见[挂载资源说明](mount-resources.md)。

## 8. 建议的通过顺序与阶段验收门槛

| 顺序 | 推进内容 | 用什么证明完成 |
| --- | --- | --- |
| 1 — P0 | 每架构保留 60 项 basic 身份（每 libc 30 项）；补稀疏 ELF、mprotect、必要启动 ABI | 双架构 / 双 libc 的 basic 不回退；真实 BusyBox 探针通过；新增 VM 权限、空洞、失败回滚回归 |
| 2 — P1 | 跑通官方 shell，完善文件 / 进程常用语义 | 按原始顺序执行 BusyBox 命令，逐项报告；Lua 9 项与补充语义检查分别报告 |
| 3 — P1/P2 | 信号公共前提、libctest 基础族、关联 LTP 错误分支 | 原始 runner 能启动和正确超时 / 回收；逐项记录 static/dynamic、架构、libc，不混算 |
| 4 — P2 | 线程 / TLS / futex、共享内存和较完整 VM | 线程生命周期、同步竞争、退出回收回归；扩大 pthread libctest 与相关 LTP |
| 5 — P2 | 文件容量和 I/O、benchmark 公共框架 | iozone / lmbench / UnixBench / libcbench 的选定工作量真实完成，再保存性能基线 |
| 6 — P3 | loopback TCP/UDP、实时调度、更多 LTP | 网络传输与清理、实时线程真实运行及有效延迟统计，资源不足与实现错误分开 |

这是依赖顺序，不是要求一次性实现完整 Linux。某个 P2 负载若已满足条件，可以提前
选测；同一时间仍应聚焦明确能力族，避免把网络、线程、VM、文件系统同时大改。
若实际 shell 启动 / 等待路径依赖信号，应把该最小公共前提前移到 shell 阶段，不能
因为表中完整信号支持排在后面就跳过真实依赖。

满足这些套件也不需要重写已经稳定的 entry/start 或照搬一个独立 HAL。新增需求主要
落在共享内核的 exec、VM、文件、进程和 syscall 语义；只有寄存器、异常、TLB、上下文等
机制差异才进入架构代码。

## 9. 判定、证据与复现

### 9.1 统一记录规则

1. 用 `(架构, libc, 套件, 测例/模式, 输入盘散列)` 标识结果，同时保存源码快照、
   Docker ID、QEMU 配置、退出状态与原始输出。
2. 分别记录通过、断言失败、启动失败、超时、未运行、资源不足；后两类不能记为通过。
3. 功能项看真实断言与状态，性能项看完成的实际工作量和有效指标；分组 END 或 shell
   退出 0 不是整组通过证明。项目 basic 运行器也必须查看逐项 JSON，不能只看进程退出码。
4. 保留官方脚本和输出格式；自选探针、项目回归、修改输入后的实验分别报告。
5. 官方制盘与串行执行约定见参考 README。当前脚本 shebang 含 `/bin/sh`、
   `/bin/bash`、`/busybox sh` 等，运行方式 / 解释器路径必须有真实支撑。可以明确用已支持
   的 shell 执行兼容脚本，但不能把未覆盖的语法或路径假定为已实现。
6. 保留 `#### OS COMP TEST GROUP START/END ... ####` 分组信息及 libc 后缀，例如
   `iperf-musl`、`iperf-glibc`，并保留测例状态；执行结束后
   按运行契约关机。现有诊断运行器能逐个启动 ELF，不等于自动扫描并执行全部官方入口已完成。

### 9.2 本次只读分析证据

提取文件仍保留在原兼容性 worktree 的历史证据目录
`/home/sevailen/whu-os-linux-compat/logs/run/official-suite-audit-20261113/`：

- `disk-scripts.json`：两架构、两套 libc 的脚本文本和目录清单。
- `audit-metadata.json`：代码 / 镜像 / 参考源码版本、读取方式及脚本 SHA-256。
- `riscv64/`、`loongarch64/`：按盘内路径保存的脚本副本。

这些是本地分析证据，不是新测试日志；`logs/` 不纳入 Git。没有改写源磁盘、官方程序或
内核源码。报告中的底层测试原理来自固定参考源码；未对全部 ELF 做源码等价性证明，
后续如遇二进制行为不同，应以该盘实际 ELF、脚本和运行记录为准。

在当前容器中可以这样重查资源（命令只读，不启动测例）：

```sh
# 容器名会变化，先用 docker ps 确认。
docker exec <容器名> qemu-system-riscv64 --version
docker exec <容器名> debugfs -R 'ls -p /musl' \
  /workspaces/whu-os/images/oscomp-preliminary-riscv64.img
docker exec <容器名> debugfs -R 'cat /musl/iozone_testcode.sh' \
  /workspaces/whu-os/images/oscomp-preliminary-riscv64.img
docker exec <容器名> sha256sum \
  /workspaces/whu-os/images/oscomp-preliminary-riscv64.img \
  /workspaces/whu-os/images/oscomp-preliminary-loongarch64.img
```

WSL 内 `docker` 不可用时，本次使用的现有客户端为
`/mnt/c/Users/Sevailen/AppData/Local/Programs/DockerDesktop/resources/bin/docker.exe`。
无需为读取资源更换工具镜像或安装新的测试环境。

### 9.3 源码与后续实现入口

| 需要核对什么 | 路径 / 文档 |
| --- | --- |
| 12 组脚本、执行约定 | [固定版本官方源码](https://github.com/oscomp/testsuits-for-oskernel/tree/8b58dd16d26d30f7c74d48d5832d870d3051b703)，其中 `scripts/`、`README.md` |
| basic 测试主体 | 官方源码 `basic/user/src/oscomp/*.c`；当前判定 [basic_validate.py](../../scripts/basic_validate.py) |
| libctest wrapper / 用例 | 官方源码 `libc-test/src/common/runtest.c`、`src/functional/`、`src/regression/` |
| 性能测试底层算法 | 官方源码 `libc-bench/main.c`、`iozone/iozone.c`、`lmbench_src/src/`、`UnixBench/src/timeit.c` |
| LTP 条件与状态 | 官方源码 `ltp-full-20240524/testcases/`、`include/tst_res_flags.h`，以及盘内实际文件 / 脚本 |
| Linux syscall 分派与能力 | [syscall.c](../../kernel/syscall.c)、[syscall-abi.md](syscall-abi.md) |
| ELF 与内存映射 | [exec.c](../../kernel/exec.c)、[vm.c](../../kernel/vm.c)、[linux_mmap.c](../../kernel/linux_mmap.c) |
| 文件与资源上限 | [sysfile.c](../../kernel/sysfile.c)、[linux_fs.c](../../kernel/linux_fs.c)、[fs.h](../../kernel/fs.h)、[param.h](../../kernel/param.h) |
| 进程、调度与 clone | [proc.c](../../kernel/proc.c)、[sysproc.c](../../kernel/sysproc.c) |
| 已有执行脚本 | [测试资源与执行清单](test-inventory.md)，包含 basic / smoke / workload 入口 |

未来更新本页时，应先核对当前磁盘版本和脚本，再同步套件规模、能力边界及优先级；
不能把新的 Docker 标签、参考仓库新提交或别的 worktree 成果直接当作本分支当前状态。
