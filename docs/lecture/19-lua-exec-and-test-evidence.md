# 第 19 讲：从 Lua 脚本启动失败，理解 exec、时间与测试证据

[讲义目录](README.md) · [上一篇：basic 与 BusyBox](18-basic-and-busybox.md) · [下一讲：libctest与线上反馈](20-libctest-and-online-feedback.md)

本讲解释阶段7的历史问题与交付；其后阶段8—10已继续补齐libctest链路，见[第20讲](20-libctest-and-online-feedback.md)。
本轮将现有成果整合交接主目录，历史测试仍以当时源码快照为依据。具体限制见
[ELF 契约](../spec/linux-dynamic-elf.md)、[兼容性决策](../adr/0006-linux-compatibility.md)；
最新逐组合成绩统一查[状态表](../spec/official-test-status.md)。

本讲希望你读完能回答：为什么 Lua 本身能运行，完整 Lua 脚本却失败？为什么
`execve` 的一个错误号会改变 shell 行为？为什么九条 success 之后还要检查时间与文件？

## 1. 先分清三个容易都叫“解释器”的东西

| 名称 | 它读什么 | 内核怎样启动它 |
| --- | --- | --- |
| ELF 动态解释器，如 `ld-linux-…so.1` | ELF 和共享库 | 按主 ELF 的 PT_INTERP 装载，先把 PC 交给它 |
| shell，如 BusyBox 的 `sh` | shell 命令与 `.sh` 文本 | 它自己是 ELF；也可以由 `#!` 指定为脚本解释器 |
| Lua 解释器 `lua` | `.lua` 源码 | 它自己是 ELF，再在用户态读取和执行 Lua 脚本 |

内核没有在阶段 7 实现 Lua 语言。数学、排序和字符串算法仍由盘里的 Lua/libm 执行；
内核负责真实进程、文件、内存、时钟以及正确的二进制入口。

实际完整链是：

```mermaid
flowchart TD
    C["contest 或独立运行器"] --> L["linux_lua：准备 cwd、PATH 和真实链接"]
    L --> B["对应 libc 的 BusyBox sh"]
    B --> W["原 lua_testcode.sh"]
    W --> S["九次执行 ./test.sh 脚本名.lua"]
    S --> K["内核解析 #! /bin/busybox sh"]
    K --> H["真实 BusyBox sh 解释原 test.sh"]
    H --> U["原 lua 程序执行原 .lua 文件"]
    U --> R["原 wrapper 记录、真实父子退出"]
    R --> A["独立补充语义；host 完整性检查"]
```

这里 cwd 是当前工作目录，决定 `./test.sh` 在哪里；PATH 是用户态 shell 查命令的目录列表。
它们不会让内核凭空具备不存在的 `/bin/busybox` 文件。

## 2. 为什么“单个程序通过”不足以证明整条链

修复前的阶段 7 基线做了三种不同实验：

| 实验 | 真正绕到的路径 | 当时观察 |
| --- | --- | --- |
| 直接执行 Lua 和单个 `.lua` | Lua ELF 与文件读取 | 可以运行 |
| 用 BusyBox sh 显式解释原 `test.sh` | 不要求内核先把 test.sh 当可执行文件解析 | 可获得九条原 wrapper 记录 |
| 执行原 `lua_testcode.sh` 完整嵌套链 | 必须处理其中的 `./test.sh` exec | 九次脚本启动错误，没有九条结果记录，外层仍退出 0 |

这三个实验把问题缩小到“嵌套脚本怎样启动”。如果把第二种诊断的记录复制成第三种的
成绩，就掩盖了用户真正要运行的入口尚未工作。原始失败保留在
`logs/run/stage7-lua-baseline-3yqd7a4h/`，后续成功没有改写这些记录。

## 3. errno 是调用契约，也会影响程序控制流

原来 Linux execve 将不同装载失败统一折成 ENOENT，即“找不到文件”。但文件可能存在，
只是它不是当前装载器认识的格式。这时正确的 ENOEXEC 会让某些 shell 尝试文本回退。

| 原始返回示例 | 含义 | 调用者可能怎样处理 |
| --- | --- | --- |
| `-2` / ENOENT | 路径或解释器不存在 | 报找不到文件 |
| `-8` / ENOEXEC | 格式不能执行 | 某些 shell 尝试按脚本文本解释 |
| `-13` / EACCES | 执行权限或后端限制 | 报权限错误，不能偷偷改成脚本回退 |
| `-12` / ENOMEM | 本次分配内存失败 | 释放临时资源，向调用者报告失败 |

这些是 Linux **原始 syscall** 返回值。普通 C 程序经 libc 后，常看到函数返回 -1，
再从 `errno` 读取正的错误号；不要把两层表示混在一起。

[exec_common()](../../kernel/sysfile.c)负责从用户地址复制 path/argv/envp，区分 EFAULT、
路径过长和参数过多；[kexec()](../../kernel/exec.c)再区分路径、权限、格式、读取及装载分配错误。
底层 namespace 没有细分的错误仍继承原接口，不能据这次修改宣称所有 Linux errno 已兼容。
原生 xv6 `exec/execve` 继续将失败折叠为 -1，保留已有调用约定。

参数复制还必须考虑坏指针：正常走 `copyinstr`；失败后按页检查，区分不可读地址与可读但过长
字符串。遇到 NUL 就结束，不为了验证字符串后面无关的页而误报错误。

## 4. 为什么修正 ENOEXEC 后，还要实现 shebang

不能从参考 shell 源码推断盘中 BusyBox 一定走到相同回退。私有真实跟踪观察到：

```text
./test.sh       → ENOEXEC
/proc/self/exe  → ENOENT
```

盘中的回退还想重新执行 `/proc/self/exe`，而阶段7当时没有这个可执行身份接口。
阶段10后来加入真实执行对象pin，现支持self/自身数字PID的exe；详见第20讲，不能把此历史缺口当现状。
阶段 7 没有为此扩成完整 proc 文件引用模型；原 test.sh 本身已有真实 `#!/bin/busybox sh`，
因此实现通用、有界的 shebang，并由用户态建立正常的解释器链接。

shebang 就是脚本开头的 `#!`。它告诉内核“请执行这个程序，并把当前脚本交给它”。
教学调用示例：cwd 为 `/musl`，shell 请求：

```text
execve("./test.sh", ["./test.sh", "date.lua", NULL], env)
文件首行：#!/bin/busybox sh
```

当前 Linux 路径先按既有规则规范化。最后交给解释器的新参数是：

```text
argv[0] = "/bin/busybox"
argv[1] = "sh"
argv[2] = "/musl/test.sh"
argv[3] = "date.lua"
argv[4] = NULL
```

原 argv[0] 被丢弃，原 argv[1...] 保留，环境变量不变。`AT_EXECFN` 仍记录最初装载路径，
Linux 沿用已有规范化结果；不是最后变成解释器 ELF 的路径，也不承诺保留用户字面的 `./`。

### 为什么必须有边界

[script_args()](../../kernel/exec.c)限制最多四层解释器脚本，第五层或循环返回 ELOOP。
首行含换行最多 256 字节：换行在第 256 字节允许，再往后则拒绝；短文件可在 EOF 结束。
首行 NUL、空解释器或被截断的长首行都不能继续执行。

解释器路径小于 MAXPATH=128；可选余串只裁去首尾空格/tab，再作为**一个参数**，保留内部
空白。它不是 shell 的引号和转义解析器。MAXARG=32 含结尾 NULL，所以加入解释器参数后
可能触发 E2BIG；不能越过数组尾部硬塞。

最多四层的参数和首行记录按需放在一页临时内存中。它必须活到最终 argv 复制进新栈，
也必须在成功或任何失败出口释放；局部数组出作用域后还让 argv 指向它，会产生悬空指针。

## 5. `/bin/busybox` 是普通文件链接，不是内核特殊暗号

原盘没有这个根路径，所以[linux_lua](../../user/linux_lua.c)通过已有 symlink 接口，建立
指向本次 `/musl/busybox` 或 `/glibc/busybox` 的普通链接。内核仍按普通路径解析。

为什么不能无条件覆盖，再无条件删除？如果 `/bin` 或链接本来属于别的程序，这会破坏
已有文件。因此启动器核对类型和目标，冲突就失败；只回收自己创建、dev/ino 身份及目标
均未变的对象，且先等待子进程结束。musl 和 glibc 串行切换也遵守同一规则。

这里 dev/ino 是设备与文件实体的标识。路径字符串仍相同，不保证实体还是原来那个；
这就是清理时还要查身份的原因。

主文件和解释器都保持native/ext4普通文件、至少一个执行位等限制；一般proc/FAT仍拒绝执行。
阶段10仅为self/自身数字PID exe增加真实对象magic入口，不是允许任意proc文件执行。
后端检查在预留原生文件日志空间之前，避免与 FAT 卸载的锁顺序相反。
shebang 和 PT_INTERP 在同一 namespace 锁内解析、检查、打开；主 exec 路径仍是先规范化、
再锁内检查/打开的两阶段模型，不宣称整次路径查找原子。

## 6. exec 失败时，原程序为什么还能继续报告错误

exec 替换的是当前进程的程序镜像，不是“每执行一次就创建一个新进程”。成功后 PID 可保持，
代码、数据、栈和入口变成新程序；失败时调用者应继续运行，处理错误。

因此当前装载过程先准备独立的新页表、新 LOAD、新栈和参数。可失败的文件读取、内存分配、
旧共享映射写回全部完成后，才进入最终提交：关闭 CLOEXEC、处理信号 exec 规则、切换 mm，
最后回收旧页表。脚本解析若尝试多个解释器，仍只提交最终镜像一次。

若在半途就关闭 fd 或销毁旧页表，后面的 ENOMEM 会让调用者连错误都无法正常处理。
[linux_execerrtest](../../user/linux_execerrtest.c)因此检查失败后 PID、内存内容、fd 偏移、
CLOEXEC 和信号状态；还覆盖脚本层数、参数、env/auxv 及真实 OOM 后恢复。
旧 `/init` 直接调用者也改为检查所有负错误，不能只认识 -1。

## 7. 时间看起来像数字，为什么仍然可能完全错误

Lua 的 `os.time()` 通过 libc 获取时间。阶段 7 的补充检查发现 glibc 实际请求
`clock_gettime(5)`；原内核只支持编号 0/1，返回 EINVAL。这个程序路径随后读到未正确填写
的时间结构，出现与父进程真实时间不符的数值。数学随机播种也因此失去预期时间来源。

编号 5 是 CLOCK_REALTIME_COARSE。它可以先理解为墙钟时间的一种读取接口，
不是“让进程睡眠五秒”。当前[linux_clock_read()](../../kernel/sysproc.c)让它读取既有真实
realtime 服务，与编号 0 使用同一来源；没有填固定日期，也没有新增更快的缓存时钟。
`clock_nanosleep` 仍只接受原支持的 0/1，不能因为读取支持 5 就自动允许该编号睡眠。

怎样证明 Lua 真用了正确时间？父进程在运行 Lua 前后各读一次 CLOCK_REALTIME，Lua 将
自己的秒值写到文件，父进程读回后检查：

```text
父进程启动前的秒值 ≤ Lua 写出的秒值 ≤ 父进程结束后的秒值
```

仅断言年份大于 1970 无法发现一个“看起来像日期、实际来源错误”的数值。
UTC 日期往返验证还使用 `TZ=UTC0`，避免把时区差异误认成内核时间错误。

## 8. 原记录、补充语义、退出码和评分各证明什么

原 `test.sh` 根据 Lua 进程的退出状态打印 success/fail；但 Lua 文件的顶层 `return -1`
通常不会使进程退出 1。原 sort 测试又比较 table 身份，strings 判断也有方向问题。
所以应保留原脚本执行，并增加独立断言，不能改写官方脚本“修成通过”。

| 证据 | 它回答的问题 |
| --- | --- |
| 九条原 wrapper 记录 | 原九个脚本是否按原身份和顺序得到成功记录 |
| 实际 shell 退出 | 这次原脚本的 shell 怎样结束；最后一次 echo 可能仍是 0 |
| 补充断言 | 文件二进制读回/删除、真实时间、数学容差、逐元素排序等是否满足预期 |
| launcher 自身退出 | 原 shell 与补充、准备、回收是否整体成功 |
| 固定原评分器重放 | 指定版本的评分规则怎样解释这份原日志 |

补充先用真实 `os.exit(7)` 验证 raw wait 状态 `0x700`，再运行 assert 脚本；文件测试包含
NUL 字节读回和删除后 ENOENT，sin 使用明确的 `1e-12` 容差，排序逐元素比较。
它们是额外证据，不能倒填为原九项没有采集的逐项 raw exit。

[lua.py](../../scripts/boot/lua.py)拒绝缺项、重复、错序、错误 libc、补充失败和非零 launcher。
[submission.py](../../scripts/boot/submission.py)还检查每个记录只属于一个正确套件片段，
阶段7全局六组顺序和完整汇总都一致；阶段10后扩为含libctest的八组。不能只抽取一段正确正文，把多出来的失败或组外记录丢掉。

## 9. 平台提交也是完整调用链的一部分

阶段7的[contest](../../user/contest.c)顺序执行basic两组、BusyBox两组、Lua两组；
当前又加入libctest两组，原脚本与生命周期见第20讲。
[init](../../user/init.c)在 runner 结束后同步并关机。basic 每项、BusyBox 每组、Lua 每组
分别有既定 watchdog；超时停止整轮，避免残余后代与后续测例混跑。

平台还保留先前 execve 的精确前两行输出护栏。提交模式静默通用“未实现 Linux syscall”
诊断，是为了不把内核探测消息插进官方断言的位置；未实现调用仍返回 ENOSYS，故障诊断保留。
这解释了为什么输出格式也是交付契约，而不是把测例自身失败藏起来。

脚本启动器与 exec 诊断采用选装方式，默认原生盘保留 `writebig` 的空间；不能为增加几个
测试程序就悄悄扩大文件系统，或删除有效的写满盘断言。平台盘只安装它需要的附加程序。

## 10. 下一步为什么先看 libctest 的 runner

libctest 不只是一堆独立程序。原 `runtest.exe` 会创建子进程、处理 SIGCHLD、等待信号、
管理超时、杀死超时进程并回收；真实 `entry-static.exe` / `entry-dynamic.exe` 再进入测例。
阶段 7 调查发现原 argv 调用先卡在 syscall 137，即 `rt_sigtimedwait`。

单独 static entry 能退出 0，仍不能替代原 runner 验收；dynamic entry 的 127 也尚未区分
内核 exec 拒绝和 loader 启动失败。原 runner 源码还有“打印 Pass! 后仍 return 1”的约定，
下阶段必须按照其 Pass!/FAIL、信号和超时协议判断。

这些是阶段7当时的证据与问题。随后阶段8—10补137、资源/随机、glibc映射和执行文件身份，
已经完整执行四组合原清单，但仍有线程/socket等真实失败。后续说明见
[第20讲](20-libctest-and-online-feedback.md)及[统一阶段总结](../plans/README.md)，
下一功能阶段见[计划](https://github.com/sevailen/Whu-os/blob/5bd0604392247698a649c4f132ba6460e9f3b70d/docs/plans/next-stage-linux-compatibility.md)，不追写成阶段7已有能力。
