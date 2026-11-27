# 官方测试集：测试内容、内核要求与通过优先级

原资源调查日期：2026-11-13；本文于 2026-11-16 整理，保留盘内输入、参考源码和测试原理。
原调查基准为 `/home/sevailen/whu-os-linux-compat`、`feat/linux-compat-next / 0580677`；
它是历史来源，不是当前内核版本或新的运行结果。

本页不维护另一份阶段进度、源码能力表或测试成绩。当前接口见[ABI 契约](syscall-abi.md)，
本地/线上成绩及证据见[最新状态表](official-test-status.md)，下一步范围见[计划索引](../plans/README.md)。
下面的 P0—P3 表示能力依赖与候选先后，不代表自动批准实施或官方评分权重。
功能先完成真实工作，再评价性能；只增加 syscall 分派不能满足测试。

## 1. 本文分析的是哪些资源

### 1.1 Docker 工具环境与官方测试盘是两回事

| 对象 | 2026-11-13 实际核对结果 |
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

原调查在容器内计算的 SHA-256 与项目基线一致：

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

**入口核对：** 该固定测试环境的独立 `scripts/ltp/ltp_testcode.sh` 会遍历这些普通文件；但 `source/scripts/test_all.sh` 第 23–24 行把打印提示和 `./ltp_testcode.sh` 调用都注释掉了。因此，若某个上层评测只启动 `test_all.sh`，LTP 组不会执行；若平台另行调用 LTP 入口，则仍按二进制返回码计分。当前本地仓库没有线上调度器日志，不能仅凭线上 0 分判断这两条路径中的哪一条发生。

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

以下按能力依赖、复用价值和实现成本给出候选优先级，不是当前阶段待办或官方分值。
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

### 2.3 需求、能力与成绩的分工

本页描述测试要求，不把 2026-11-13 的 60 项 basic 或小型 BusyBox 探针当成当前边界。
实现范围查[ABI](syscall-abi.md)、[ELF](linux-dynamic-elf.md)、[映射](linux-memory-mapping.md)
与[挂载](mount-resources.md)，每个架构/libc 的实际执行结果查[状态表](official-test-status.md)。
原生回归、官方测例、自选探针和性能采样分别统计，不能合成一个总体通过率。

## 3. basic：32 个基础测试逐项说明

盘内 `basic/run-all.sh` 按下表顺序执行程序。测试步骤参考固定提交的 basic C 源码，
再与盘内清单和当前逐项验证器对照；源码说明不能替代对盘内 ELF 的实际运行。

basic 主要检查常用调用的成功路径。**通过 basic 不等于完整 Linux 语义**，非法参数、
并发、失败回滚和资源释放仍需要自有回归 / LTP 补充。

| 测例 | 测试内容与原理 | 内核需要支持 | 优先级 / 判定限制 |
| --- | --- | --- | --- |
| `brk` | 查询堆顶，再两次增加 64 字节，打印三个地址 | 进程堆范围、真实页分配、边界与失败语义；Linux 原始 `brk` 返回实际 break | **P0** |
| `chdir` | 建目录后切换，再查询当前目录 | 目录查找、cwd 引用及绝对路径维护 | **P0** |
| `clone` | 指定子栈创建子进程，父子分别输出并等待 | SIGCHLD 类型 clone、子栈对齐、寄存器返回值、独立地址空间与回收；此例不证明线程支持 | **P0** |
| `close` | 打开文件后关闭，检查返回值 | fd 合法性、引用计数、正确释放 | **P0** |
| `dup2` | 把输出 fd 复制到编号 100，再经新 fd 输出 | 指定 fd 复制、覆盖旧引用、共享打开文件状态；libc 名称可能落到 `dup3` | **P0** |
| `dup` | 复制 stdout，检查并打印新 fd；该例未通过新 fd 实际写入 | 分配空闲 fd、共享同一打开文件引用 | **P0** |
| `execve` | 执行 `test_echo`，由新程序输出成功信息 | ELF、argv/envp、替换地址空间、正确入口；失败时保留旧进程镜像 | **P0** |
| `exit` | 子进程退出，父进程确认结束 | 退出码、资源释放、唤醒等待者与僵尸回收 | **P0** |
| `fork` | 创建子进程，区分父子返回值并 wait | 复制地址空间和文件引用，父子返回值，退出状态 | **P0** |
| `fstat` | 打开给定文件，读取并输出元数据 / 大小 | 与目标 libc ABI 一致的结构体布局、真实 inode 元数据 | **P0** |
| `getcwd` | 读取并输出当前工作目录 | 正确路径、用户缓冲区复制与长度检查 | **P0** |
| `getdents` | 打开目录，获取目录项并打印结果 | `getdents64` 记录布局、游标和记录长度、目录后端读取 | **P0** |
| `getpid` | 查询自身 pid 并输出 | 正确、稳定的进程标识 | **P0** |
| `getppid` | 查询父进程 pid | 父子关系维护 | **P0** |
| `gettimeofday` | 忙循环前后读取时间，检查两次值为正并打印差值 | ABI 时间结构、有效用户地址、真实时钟推进 | **P0**；不代表高精度定时已完成 |
| `mkdir_` | 创建目录并打开确认 | 可写文件系统、目录项建立与查找 | **P0** |
| `mmap` | 写入 27 字节文件，用 `MAP_SHARED` 映射后读回内容 | 原生文件映射、R/W 权限、文件偏移与映射生命周期 | **P0**；官方该例未充分检查共享写回 |
| `mount` | 默认把 `/dev/vda2` 的 `vfat` 挂到 `./mnt`，随后卸载 | 真实设备 / 分区、FAT 后端、挂载路径路由与卸载 | **P0**；设备、后端和卸载须真实执行 |
| `munmap` | 先建立文件映射，再解除并检查返回值 | VMA 撤销、页表/TLB 更新、文件与物理页引用释放 | **P0**；返回 0 不证明撤销后的访问一定失效 |
| `openat` | 打开 `./mnt`，以 dirfd 创建 `test_openat.txt` | 相对 dirfd 查找、创建文件、至少容纳该 15 字节名字 | **P0**；原 14 字节名字限制已修复 |
| `open` | 打开已有文本并读取固定内容 | Linux open flags、路径、fd、文件读；libc 通常使用 `openat` | **P0** |
| `pipe` | 创建管道并 fork，子写入字符串并关写端，父读到 EOF 后等待子进程 | 管道缓冲、阻塞与唤醒、文件引用；全部写引用关闭后才出现 EOF | **P0**；仍需额外覆盖满缓冲等边界 |
| `read` | 从测试文件读取文本 | 文件偏移、读长度、EOF、用户地址复制 | **P0** |
| `sleep` | 读时间、`sleep(1)`、再比较时间 | `nanosleep` 等待、调度唤醒、时间读取 | **P0**；参考断言很弱，不等于精确验证 1 秒 |
| `times` | 查询并打印进程 / 子进程 CPU 时间 | 时钟单位转换、tms 布局、CPU 时间统计 | **P0**；输出存在不证明完整计费精度 |
| `umount` | 先挂载，成功后才执行卸载 | 与 mount 相同的资源前提，挂点清理和后续访问语义 | **P0**；前置 mount 失败时可能仍退出 0 |
| `uname` | 输出系统信息 | utsname 布局，真实架构名 `riscv64` / `loongarch64` | **P0** |
| `unlink` | 创建文件后删除，再次打开应失败 | `unlinkat`、链接 / 打开引用与文件回收；该例不充分证明磁盘块回收 | **P0** |
| `wait` | 等待任意子进程结束并检查状态 | `wait4(-1, ...)`、阻塞 / 唤醒及状态编码 | **P0** |
| `waitpid` | 等待指定子进程并检查退出值 3 | 指定 pid 等待，Linux wait status 编码 | **P0** |
| `write` | 将固定字符串写到标准输出 | fd 1、实际写出、返回字节数和用户指针检查 | **P0** |
| `yield` | 3 个子进程各让出 CPU 并循环输出 5 次，父进程等待 | `sched_yield`、可运行进程切换与回收 | **P0**；不证明实时公平性 |

逐项当前成绩统一见状态表。项目另用 `linux_names`、`linux_vm` 验证长名、部分解除映射、
共享页、生命周期和 OOM 回滚；这些补充回归不能冒充官方新测例，也不应因 basic 已过而删掉。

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

真实输入还要求正确的装载和权限：LA BusyBox 从虚拟地址 `0x120000000` 开始，
地址跨度不能被误当作物理分配量；glibc 的 RELRO 要求真实 mprotect。这些早期缺口已由
后续阶段修复，不能继续列为当前阻塞。设计与教学见[稀疏装载讲义](../lecture/17-sparse-elf-and-page-protection.md)，
当前实现和成绩分别以契约及状态表为准。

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

**资源前提：** 默认原生分区约 1.95 MiB、单文件上限 268 KiB，不能容纳首项 4 MiB
文件。自有辅助盘虽另有 32 MiB FAT16 分区，也必须真实挂载到工作路径并核对后端能力，
不能将其容量算给原生文件。先确认实际 cwd、文件寻址、同步与回收，再验证并发/性能；
改变容量不能忽略磁盘布局、日志和分配算法，不能减小官方工作量。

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
| 上下文切换 | `lat_ctx -s 32 2 4 8 16 24 32 64 96` | 多进程、同步与调度。96 档还需要父进程、启动器和控制管道，容量与原负载结果见 [LM3](../plans/lmbench-original-workload.md#lm3-resource-budget) |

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

**计分口径：** `ltp_testcode.sh` 对每个普通文件单独运行并保存 `$?`，随后无条件打印
`FAIL LTP CASE <name> : <ret>`；这个固定前缀不能用于 grep 失败，实际观测量是每个二进制的退出码。
测试源码的 `tst_exit()` 会把 `TFAIL`、`TBROK`、`TWARN`、`TCONF` 标志按位累积后作为退出码，
所以即使串口有多个 `TPASS`，只要最终退出码非零，这个二进制仍不能记作 PASS。
官方 testsuits 仓库维护者在 [issue #54](https://github.com/oscomp/testsuits-for-oskernel/issues/54)
确认按每个测例的 PASS 统计。扩展 runner 因此同时记录 `TPASS` token（诊断用）和退出码为 0 的
用例数（与本地包装脚本的 PASS 判据一致）；后者仍只是本地代理，不代替线上评分回执，也不能推导每项的官方权重。

**当前 B 侧 smoke 清单：** `scripts/boot/ltp-cases.json` 固定所选 LTP 版本、`runtest/syscalls` 命令及用例前提，当前选 28 个二进制。`ltp` 为每个用例冷启动，`ltp-batch` 在每个架构/libc 的单个客体里顺序运行同一清单；双架构对照结果相同，差异和边界见状态表。最新 28 项双架构四组合运行目录为 `logs/run/docker-plus-wincghEk/`（单客体批处理，含逐项断言支撑与严格通过统计）。每架构有 21 个退出码为 0 的运行（musl 11、glibc 10），共 42 次；其中 `fork05` 虽退出 0，但只有 TINFO、没有结果行，故不能当作功能断言通过。`string01`、`sigaction01/02`、`kill12`、`connect01`、`listen01`、`send01`、`sendto01`、`set_robust_list01` 四组合均为零退出；musl `sysconf01` 也两架构零退出，glibc `sysconf01` 因 `_SC_CHILD_MAX` 的 TFAIL 非零退出。新增 `fdatasync02` 在四组合都产生两条 TPASS，但旧框架 signal 48 的 TWARN 令退出码为 4，不能记候选级通过。新增 `set_robust_list01` 四组合均为 2 TPASS，`sigaction01` 四组合各 4 TPASS；两者均退出码 0、无 TWARN。`recv01`、`recvfrom01` 四组合均报告 errno 语义失败，详见状态表。全批 404 个 TPASS token 是断言数；42 次零退出中，38 次至少有一个 TPASS，36 次满足本地严格通过分类（无 TFAIL/TBROK/TCONF/TWARN 且退出 0）。这些本地数不代替官方回执。扩展 runner 同时记录这两个指标；退出码计数只是和本地包装脚本一致的代理，不代替官方回执。`getuid01` 仍在公共 `fchmodat(53)` 处 TBROK；该测试通过创建 `/dev/shm` 避开 `tst_tmpdir/fchownat(54)`，但当前根文件系统 chmod 缺口仍在。`wait01` 因同一框架 IPC 初始化列为 deferred。`getpid01`/`getppid01` 还需要 `/proc/sys/kernel/pid_max`，`getgid01` 会查询 `nobody` 并调用 `setgid`；未纳入的 `get_robust_list01` 在检查跨进程权限前会调用当前未支持的 `setuid(1)`，已列为 deferred。此清单仅服务 B 侧本地候选复核，不改变正式提交入口。

## 7. 对照当前内核时要核对什么

从原调用、flags、后端与生命周期判断缺口，不用 syscall 数量估算兼容程度。
当前支持范围只有各主题 spec 一份权威描述，避免在本页重复陈旧的“未实现”表：

| 需要核对的能力 | 当前契约 |
| --- | --- |
| syscall、信号、资源限制、文件/进程接口 | [双架构 ABI](syscall-abi.md) |
| 稀疏 LOAD、auxv、解释器及真实执行对象 | [ELF 装载](linux-dynamic-elf.md) |
| 文件 PRIVATE/SHARED、NONE/FIXED/EOF、失败回滚 | [内存映射](linux-memory-mapping.md) |
| 真实 MBR、原生/FAT16 分区、挂载与忙引用 | [挂载与资源](mount-resources.md) |
| 实际运行、未运行/暂缓、环境限制与线上差异 | [最新测试状态](official-test-status.md) |

某个 LTP/benchmark 要求的文件系统、设备、并发模型或容量，仍须对照它自己的真实输入；
basic 的 FAT 挂载已实现，不代表任意文件系统或全部挂载语义可用。
共享 mm/线程/futex 与 socket 是后续功能方向，不能从独立 mm 的 clone、文件共享页或
Docker 可联网推定它们已具备；具体批准范围由下一步计划决定。

## 8. 功能与性能阶段的门槛

先保护既有 basic/BusyBox/Lua 及已通过的 libctest 身份，再围绕选定能力族验证错误、
竞争、退出与资源回收。线程/futex 等公共依赖应先正确实现，原 benchmark 完成真实工作后
才能记录吞吐或延迟。loopback 功能与外网驱动、普通调度与实时策略分别立项，不能混成一次改造。

当前阶段总结及后续路线只维护在[计划索引](../plans/README.md)；
channel/Pipe、伙伴分配器、调度与上下文优化见[讨论簿](../plans/discussion-issues.md)，
在功能测试稳定并有热点测量前均为候选。本页不是实施全部测试或全部优化的授权。
继续使用共享 C/汇编和现有架构边界，不因参考内核覆盖较广而重写 entry/start 或增加独立 HAL。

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

### 9.2 历史只读分析证据（2026-11-13）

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
| 已有执行脚本 | [测试资源与执行清单](test-inventory.md)，含 basic、BusyBox、Lua、完整 libctest 与提交入口 |

未来更新本页时，应先核对当前磁盘版本和脚本，再同步套件规模、能力边界及优先级；
不能把新的 Docker 标签、参考仓库新提交或别的 worktree 成果直接当作本分支当前状态。
