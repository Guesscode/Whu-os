# 小型实际负载探针

状态：双架构、双 libc 的小探针及完整 BusyBox 已通过分项验收，完整脚本每组55/55，
另有真实 false、追加、后台终止与回收检查。最终源码快照及平台结果统一见
[阶段6验收与交接](../plans/stage-6-basic-and-busybox.md)；下文各次调查结果按原快照保留。

`linux_run /absolute/path [args ...]` 是原生 xv6 包装程序：fork 后以实际路径 execve，
传递参数并等待，输出 `linux-run: <path> exit=<status>`。它不截获 Linux 程序调用，
也不伪造被测程序的输出。

`scripts/boot/workloads.py` 选择官方盘的 `/musl/busybox` 和 `/glibc/busybox`，按画像
独立启动 QEMU 客体。预期如下：

| 参数 | 预期退出 | 必须出现的完整输出行 |
| --- | --- | --- |
| `true` | 0 | 无 |
| `false` | 1 | 无 |
| `echo whu-workload` | 0 | `whu-workload` |
| `basename /aaa/bbb` | 0 | `bbb` |

每项输出保存真实串口日志、命令和状态，并记录未实现 syscall。程序退出符合预期不代表
记录到的可选 syscall 已实现。超时、exec 失败和用户异常另行标记。

仅报告这 8 项 / 架构；官方完整 BusyBox 脚本包含 shell、管道、文件操作等更多能力，
不在此通过率中。

## 2026-11-13 Docker 结果

使用总体计划指定的镜像及两份只读官方盘：

```sh
bash scripts/boot/docker-workloads.sh riscv-qemu <RISC-V 官方盘>
bash scripts/boot/docker-workloads.sh loongarch-qemu <LoongArch 官方盘>
```

| 画像 | musl | glibc | 合计 |
| --- | --- | --- | --- |
| RISC-V | 4/4 通过 | 4 项均退出 127 | 4/8 |
| LoongArch | 4 项 exec 失败 | 4 项 exec 失败 | 0/8 |

两次运行器均返回 1，正确报告未通过项；这属于新增负载的能力调查，不是 basic
回归失败。宿主 / 容器和测试前后官方盘散列均一致。当前 worktree 的日志目录为：

- `logs/run/final/workloads-docker-riscv-qemu-zB6D8hxz`。
- `logs/run/final/workloads-docker-loongarch-qemu-F1Ca46S9`。
- `logs/run/final/elf-audit` 保存实际提取 ELF 的 SHA-256 及 readelf 头 / 段信息。

## 阶段 4 已识别依赖（历史）

**RISC-V glibc：缺少真实页保护。** 实际 BusyBox 是静态 ET_EXEC，无 PT_INTERP，
并非缺少解释器。四项日志均显示 syscall 226 请求
`mprotect(0x1b1000, 0x7000, PROT_READ)`，随后报告
`cannot apply additional memory protection after relocation` 并退出 127。
这是 ELF / RELRO 初始化需求；实现必须覆盖 ELF 区域，不能只保护 mmap VMA。

RISC-V musl 的成功项中也出现 79、96、135、144、146、174、176 的部分 ENOSYS
探测，不能因此把这些调用全部当成此次运行的致命依赖。

**LoongArch：连续 ELF 分配耗尽内存。** 两份 ELF 都是 machine=258、ELF64 小端、
ET_EXEC、flags=0x43，无 PT_INTERP / PT_DYNAMIC；LOAD 有序且不共享页，偏移同余合法。

| 文件 | 段 | 文件偏移 | 虚拟地址 | FileSiz | MemSiz |
| --- | --- | --- | --- | --- | --- |
| musl BusyBox | RX | 0 | 0x120000000 | 0x1f7888 | 0x1f7888 |
| musl BusyBox | RW | 0x1f7e48 | 0x1201fbe48 | 0x4e2 | 0x1d50 |
| glibc BusyBox | RX | 0 | 0x120000000 | 0x2bc9f6 | 0x2bc9f6 |
| glibc BusyBox | RW | 0x2bd130 | 0x1202c1130 | 0x690a0 | 0x6ff80 |

`kernel/exec.c` 首段以 `uvmalloc(pagetable, 0, ph.vaddr + ph.memsz, ...)` 装载，
而 `kernel/vm.c` 对整个区间逐页分配。由真实 ELF 和此算法可确定首段分别要求约
1,180,152 / 1,180,349 个物理页，超过该画像 256 MiB RAM。实际文件只约 2 / 3 MiB。
运行日志没有额外插桩区分 exec 内部失败分支；根因定位来自上述输入与源码对应。

后续应按实际 LOAD 稀疏映射，保留静态 ELF 编码的地址；不能搬低地址或增加内存
掩盖缺口。后续范围见阶段 4 计划，本次没有顺带实施这些新能力。

关联[阶段计划](../plans/stage-4-workload-probes.md)及
[ADR 0011](../adr/0011-workload-driven-abi.md)。

## 阶段 5A 初次复验（2026-11-14，补 AT_RANDOM 前）

`fix/platform-submission / 945cef8` 加稀疏 LOAD 实现和本轮未提交工作区快照，使用
`zhouzhouyi/os-contest:20260510`（ID `sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`）。
通过上述 `docker-workloads.sh` 分别传入 `/home/sevailen/whu-os/images/` 下的
`oscomp-preliminary-riscv64.img` / `oscomp-preliminary-loongarch64.img`，单核、RV 128 MiB / LA 256 MiB。
两架构 musl 各 4/4；glibc 各 4 项用户故障，合计各 4/8，运行器均返回 1。
官方盘前后散列保持一致；没有改变 RAM 或重写测试 ELF。

LA 已越过原连续分配导致的 exec 阻塞。两架构 glibc 的当前首个故障均读取虚拟地址 1，
尚未到 mprotect：实际 ELF 的 auxv 分发表把 AT_RANDOM(25) 写入全局指针，随后读取
该指针的 16 字节生成 canary；现有 auxv 未提供 25，全局初值为 0。稀疏前错误覆盖页 0
的连续分配掩盖了此访问，现在保持空洞如实失败。随后两架构 shared basic 的 64 项
也全部在地址 1 故障，原 60 项身份全部回退，见 `basic-docker-riscv-qemu-p6JK59YV`
和 `basic-docker-loongarch-qemu-NyliBEsA`。因此随机源/AT_RANDOM 已成为保持阶段 5
验收基线的必要前提，需要具体范围调整；不能以伪造随机内容、恢复页 0 或降低基线绕过。

当前工作树中的证据（每轮含源码散列、镜像散列及真实命令）：

- `logs/run/workloads-docker-riscv-qemu-2Go4sRef/`。
- `logs/run/workloads-docker-loongarch-qemu-4YzO0yUz/`。
- `logs/run/stage5-glibc-triage-48mlPx2k/`：只读提取 ELF、故障指令和 auxv 指针数据流；
  RV PC `0xd0db2`、LA PC `0x12018e15c`，详见 `auxv-dataflow.txt`。

这些是 5A 的局部负载结果，5B 和完整阶段验收另记于[阶段 5 计划](../plans/stage-5-elf-and-page-protection.md)。

## AT_RANDOM 与 mprotect 接入后的复验

同日、同 Docker ID、单核 RV 128 MiB / LA 256 MiB 和同一只读官方盘，运行器仍正确
返回 1：musl 各 4/4，glibc 各 4 项 guest-error，合计各 4/8。源码包含稀疏 LOAD、
真实 AT_RANDOM 及 syscall 226；每次运行的 `source.sha256` 记录完整未提交快照。

- RV：`logs/run/workloads-docker-riscv-qemu-k6Xyf3FE/`。
- LA：`logs/run/workloads-docker-loongarch-qemu-GoKOVh26/`。

glibc 已越过旧 canary 空指针和 RELRO 的 ENOSYS 阻塞，但现在在更后的启动路径
发生低地址取指故障：RV `sepc=stval=2`，LA `ecode=3, era=badv=0`。
日志包含身份、readlinkat、prlimit64、getrandom 等未支持调用；仅凭出现 ENOSYS
不能证明其中哪一个导致最后故障。本轮不新增这些 syscall，也不把原 4/8 误写成
全 BusyBox 通过。两架构 shared basic 则各恢复 60/64，原 60 个身份全部保留。

上面 glibc 故障发生在未映射低页，并非 LoongArch 专项的 QEMU PNX 异常递归；
两个问题分别记录，不把用户 ABI 缺口归为模拟器问题。官方盘测试前后散列一致。

## 2026-11-15 只读核对与完整套件拟议验收

本次工作区为 `/home/sevailen/whu-os-platform-submit`、`fix/platform-submission`，
HEAD `9af2721880925808747c6321dd783d018d152d3f`，另保留六文件 execve 输出修复。
本节为实施前的历史核对，没有新的构建 / QEMU 结果；当时已测探针引用上节各4/8，不能视为完整BusyBox基线。

### 当时故障的静态细化

已有 glibc echo / basename 日志先输出正确正文，再低地址取指；故障不能再笼统理解为
“尚未进入 main”。当时 `kernel/exec.c` 的成功返回 argc 被 `kernel/syscall.c`
写回新镜像 a0。实际两架构 glibc `_start` 从栈读 argc，却把入口 a0 作为可选退出回调
传递并注册，退出时再间接调用。RV argc=2/3 都可解释 PC=2；LA 的 refill 对低地址的
处理也与 ERA=0 相容。当时这仍是**待运行时确认的根因假说**；后续实验证据见6A/6B实施结果。

`logs/run/stage5-glibc-triage-48mlPx2k/post-random-exit-analysis.txt` 记录反汇编链、
相关源码与历史 manifest 一致性、预期 RA / 目标寄存器，以及 argc=2→4 的证伪实验。
后续入口契约须区分标准 ELF `linux_stack` 与原生 / 私有 a0/a1，不按 ABI_LINUX 一概清零。

### 实际输入与评分边界

本轮只读提取两份官方盘的 musl/glibc wrapper 与清单：每组 55 行，含 2 行分组提示，
共 53 行非提示命令；每架构 110 次命令发生次数。四份清单相同，SHA-256 为
`e970e5ecf547980a7d2b3dd5ac2b1552115186055f3e44196550c0ba3356d623`。
`echo "bbbbbbb" >> test.txt` 出现两次，不能按文本去重；第 48/54 行 rm 与固定源码
`8b58dd16d26d30f7c74d48d5832d870d3051b703` 的带 `-f` 版本不同，以盘内输入为准。

wrapper 使用 `./busybox cat ./busybox_cmd.txt | while read line` 和 eval，每行报告
success/fail；false 被特殊豁免，输出内容本身不作断言。`read` 不带 `-r`，回显字符串
可能不同于清单的反斜杠原文。原样运行、原始命令身份、实际回显和补充语义须分别保留。

官方 README 所链接合作仓库的固定参考
[judge_busybox.py](https://github.com/oscomp/oskernel-testsuits-cooperation/blob/44fa7ac65f292580c3974a8252f533c4484ebe6b/judge/judge_busybox.py)
有 54 行 / 53 个去重后预期身份；它期待盘内没有的 `kill 10`，没有盘内 printf 和后台
sleep/kill 复合命令，按完整命令字典的末次匹配计入状态并保留额外匹配项。
因此完整 55 行成功也不能直接等于此参考 scorer 满分，实际平台采用版本尚未知。
提取、差异和评分静态分析保存在 `logs/run/busybox-plan-audit-hh0ou5ww/`；本次未计新分数。

### 阶段6完整运行器与验收契约

- 使用对应 libc 的真实 BusyBox shell 执行原样脚本；显式解释器调用可避开盘根不存在的
  `/busybox` shebang 路径，但仍须正确 cwd、隔离的 PATH 和真实 applet 安装路径。
  `user/linux_run.c`仍保留小探针用途；新增`linux_suite`标准Linux父程序负责完整shell、
  对应cwd/PATH、实际符号链接安装及clone/wait监督。
- 按架构 / libc / 输入散列 / 序号记录 55 行，不丢重复项；核验组边界、发生次数及顺序。
  超时、缺项、guest fault、exec 失败和非预期退出分别标记。不能只用最后 echo 或 shell 退出 0 判 PASS。
  wrapper 的 success/fail 不等于原始退出码；分别记录实际捕获的进程状态与补充专项，
  未采集的退出码记未知，不从豁免 false 等文本推造退出码。
- suite补充检查 false=1、追加后内容、管道传递和后台进程终止 / 回收；rename、复制与目录
  错误路径另由文件专项覆盖。这些检查不改原脚本，也不替代完整脚本。逐 applet 重放仅用于诊断。
- 系统信息、设备和挂载来自真实状态；`which ls`、后台 sleep 等必须通过通用路径解析
  找到真实可执行项，不用测例名特判。命令安装、fd/信号、路径、RTC / proc 与 basic
  资源调整的实现边界及证据见[阶段 6 路线](../plans/stage-6-basic-and-busybox.md)。
- 本地完整执行、补充语义、固定参考计分和实际服务器成绩分别报告。保留原探针为快速回归，
  不把其分母升级成全套。平台最后需无输入运行 basic + BusyBox、保持正文格式并自动关机。

决策提议见 [ADR 0014](../adr/0014-basic-and-busybox-roadmap.md)。本节起初为验收提案，随后按用户授权实施；旧探针、官方输入保持，当前实现与逐快照证据见阶段6。


## 阶段 6A / 6B 实施结果（2026-11-15）

基点仍为 `9af2721`，测试快照包含本轮未提交入口修复、启动器和既有六文件输出修复。
私有诊断确认低地址取指来自错误退出回调：argc=2/4 时，RV s10=2/4、RA=0xd585e；
LA t0=2/4、RA=0x12018fcf0，故障 ERA=0/4。`kexec()` 已以新镜像的 `linux_stack`
选择成功返回0，避免分派把 argc 写入新 a0；原生 / 私有仍传 argc/argv。

固定 Docker ID 和日常 RAM 沿用阶段5，QEMU10.0.2，源盘只读且前后散列一致：

| 检查 | 本轮实测 |
| --- | --- |
| RV 小探针 | musl4/4、glibc4/4，合计8/8；`workloads-docker-riscv-qemu-3erMJskN` |
| LA 小探针 | musl4/4、glibc4/4，合计8/8；`workloads-docker-loongarch-qemu-Zvk8iCBJ` |
| 双架构同次启动 basic | 各60/64，原60身份保留；`basic-docker-riscv-qemu-jaWWPuvt` / `basic-docker-loongarch-qemu-a6UtLTkB` |
| 完整 BusyBox 首次调查 | RV两组shell exit2，LA两组exit127；四组均0/55记录，因脚本open返回EINVAL失败 |

完整脚本日志：`busybox-docker-riscv-qemu-0Ljrx5Gf` /
`busybox-docker-loongarch-qemu-2lfKAWHP`。私有 fdtrace 确认两架构均为 musl
openat(flags=0x88000)、glibc(flags=0x80000)，对应当时未支持的 O_CLOEXEC /
O_LARGEFILE；不能把这次0/55算成“完整 BusyBox 已通过”。下一增量据此实现描述符
标志与生命周期，再复验脚本，不以日志中的其他 ENOSYS 自动扩大范围。

完整运行器现为 `scripts/boot/docker-busybox.sh <profile> <官方盘> [--timeout 秒数]`，
对应 `busybox.py`；标准 ELF `linux_suite <musl|glibc>` 真实建立 Linux cwd、clone/exec/wait，
每组单独VM / 原生盘 snapshot，PATH 指向该 libc 的安装目录。
逐序号报告 wrapper 状态，原始命令退出码未知则 null；该轮尚未验收完整语义和参考 scorer。
18项解析器单测和四组输入只读提取通过，运行器不会把最终 echo 的零退出当整套成功。
所有上述相对日志目录位于当前 `logs/run/`；更具体快照、命令和后续进度见阶段6计划。

### 阶段6已接入的完整链

`docker-busybox.sh <profile> <官方盘> --timeout 240`每libc独立VM，所有55项保持原序与重复，
只读源盘和独立可写snapshot。原样脚本之后，suite独立exec false并验证wait raw0x100，
受控shell真实覆盖/追加三行、裸sleep后台、PID控制管道握手、kill15/wait143、父读回与进程消失
及ECHILD。原shell exit=N保留原含义，supplement失败则suite进程自身非0，不能把两者混淆。

当前运行器要求一条准确补充PASS且位于原组END之后、shell exit之前；缺失/重复/错序/FAIL
均失败，原55项raw_exit仍为null。历史日志可用默认不强制补充的离线解析并标not-run，
不能直接算当前验收通过。平台在同一次启动串行basic及两组BusyBox后关机，最终结果见阶段6。

已测遍历热点后只采纳有界RO块cache：RV/musl同源单find基线158.147s/853530扇区请求，
单纯geometry复用158.721s/840610未见收益，不接入；64×4KiB LRU数据页版本48.378s/19488请求、
同输出exit0。缓存只服务永久只读盘，锁内完整填充才发布，故障全部失效/offline，分配失败
回退真实512B读取，实际保留页计入Buffers。该单次单组测量不是双架构普遍性能结论，
完整脚本与平台仍分别实测。


### 阶段7的完整Lua链

`scripts/boot/docker-lua.sh <profile> <官方盘>`使用固定Docker私有源码，选装标准Linux ELF
`linux_lua <musl|glibc>`；日常RV128MiB/LA256MiB、每libc独立1CPU VM，180秒上限。
官方盘只读，原生/FAT盘snapshot，记录host/container前后hash、实际source和镜像ID。
启动器以真实BusyBox sh显式解释无shebang的lua_testcode.sh，嵌套test.sh仍原样执行；
内核通用shebang解析`#!/bin/busybox sh`。用户态创建普通/bin/busybox链接指向当前libc，
既存冲突不覆盖，等待子进程回收后仅删除本轮创建且身份/目标未变的对象。

原顺序date、file_io、max_min、random、remove、round_num、sin30、sort、strings，各一次。
`lua.py`验证九身份/顺序、分组、缺项/重复/错误/超时、真实shell和父launcher退出；
wrapper未暴露的各Lua raw_exit仍null，顶层return及原table/string判断不作为独立断言。
补充在独立目录运行真实Lua assert：UTC日期往返、文件含NUL读回/关闭/删除ENOENT、
max/min、时间播种与随机范围、floor/ceil、sin误差<=1e-12、逐元素排序和字符串操作；
先验证os.exit(7)得到raw0x700，再验证断言脚本0。Lua时间文本必须夹在父进程前后真实
CLOCK_REALTIME秒值之间；不以合理年份替代真实时间来源。

补充PASS必须唯一、在原组END之后和shell exit之前；任一失败使launcher非0。
`linux-lua: libc exit=N`仍仅代表原shell；不能把它当补充或launcher状态。脚本正文和hash
随测试证据保存，原官方脚本不改。17项host测试拒绝缺失、重复、跨libc、FAIL、错序、
组外记录和异常。独立第三轮四组均9/9、补充通过、shell/launcher0；最终快照及平台结果
见[阶段7](../plans/stage-7-lua-and-libctest-discovery.md)和[状态表](official-test-status.md)。

新增clock_gettime(5)来自glibc time()真实调用；它读现有realtime源，不扩大clock_nanosleep。
阶段7当时的libctest只调查原runner argv：双架构双libc/static-dynamic八次均卡在syscall137与
sigtimedwait失败，无Pass!。单独entry诊断不能替代runner，完整107/110仍未跑；下一步须先
定义真实等待/超时/信号消费契约并独立定位dynamic entry启动。后续阶段8已由用户启动，见下节。

### 阶段8普通信号等待与原libctest小集合

普通信号137契约见[ABI](syscall-abi.md)及[ADR0016](../adr/0016-synchronous-signal-wait.md)。
`linux_timedwaittest`是无libc的标准Linux ELF，必须显式选装，不计入官方libctest分母：

```sh
SMOKE_TEST_PROGRAMS='linux_timedwaittest linux_sigwaittest' \
  bash scripts/boot/docker-smoke.sh riscv-qemu --cpus 4 \
  --commands 'linux_timedwaittest,linux_sigwaittest,linux_signaltest'
```

LA将profile改为`loongarch-qemu`；两者均使用私有选装盘和QEMU snapshot，不在该盘跑writebig。
原133的探针名为`linux_sigwaittest`，不能据其名字把它算成137覆盖。新137检查128字节
siginfo与跨页边界、真实sender/CHLD状态、合并/同步优先、输入与输出EFAULT不同的消费顺序、
登记竞争、blocked/caught/ignored、非目标EINTR/SA_RESTART、零/有限/无限/巨大time、
CHLD消费后wait回收、STOP/致命信号和fd/mmap保留。精确的零轮询与同时非目标pending优先
目前仅源码核对，不声称已由确定性用户交错测出。默认盘的usertests/writebig另测。

`bash scripts/boot/docker-libctest.sh <profile> <官方盘>`默认只选原清单中的
`argv、clock_gettime、env、fdopen、string`五项，按原序号及原runtest/entry参数运行，
每个libc/static-dynamic组合独立VM。原runner内部等待5秒；host启动上限45秒，默认等待
每次退出记录35秒，随后换行/提示符分别最多5/10秒。共同runner阻塞后停止该组，其余项
记not-run。可设置`LIBCTEST_SOURCE_ARCHIVE`绑定冻结归档，
记录实际源码与盘内wrapper/清单/ELF的hash、cwd、argv、环境及源盘前后hash。

137轮及显式`--baseline`调用经过
`linux_run /basic_prep /<libc>/runtest.exe -w entry-<mode>.exe <case>`；
`basic_prep`将cwd置为对应libc并以空env执行，且不准备/tmp。外层export不能改变它的空env。
当前默认选装`linux_libctest`，调用`linux_run /linux_libctest <libc> <mode> <case>`，
子进程仍用原runtest/entry参数及cwd；static/musl dynamic为空env，glibc dynamic仅提供
`LD_LIBRARY_PATH=/glibc/lib`。这是新增运行环境适配，不冒充原脚本设置。

所有五项统一准备真实/tmp；musl dynamic另按RV/LA精确PT_INTERP建普通链接到各自真实
/musl/lib/libc.so。目录/链接记录类型/dev/ino/目标及拥有权，已有正确对象借用，冲突不覆盖。
原runner/固定五entry不主动关闭未知fd的前提已核对；新增非CLOEXEC保活pipe写端在exec/fork
间继承。launcher wait原runner后等待真实EOF，证明这些继承者已经关闭fd/终止，并不证明
init已经回收所有孤儿zombie。异常runner/wait/pipe路径不能证明安全时保留对象，明确
cleanup-deferred/launcher失败，由本次私有VM终止收束。它不是任意进程的subreaper服务。
EOF后仅删除本方拥有、身份/目标未变的链接及空目录；检查/删除不是对并发恶意rename的
原子防护，适用本轮单负载VM。选装盘不跑writebig，不改默认init和文件系统容量。

原runtest成功也return1，所以分开报告唯一完整START/END、Pass!/FAIL、初始化与正文错误、
真实runner raw256/exit1、launcher实际退出及host传输退出；原entry的raw退出未直接采集时
仍为null。新协议要求begin/prepare/lifetime/runner/cleanup/end各一条且身份/顺序匹配，
writer>=3且F_GETFD真实0、cleanup=ok/children=closed、launcher与native报告0。
launcher0只证明准备/监督/清理闭环；原runner打印FAIL时仍由host拒绝通过。Pass!加runner1
只有在协议完整、无setup/body错误及guest故障时才算passed。getrlimit错误即使伴随Pass!
也为setup-blocked；不能过滤日志后升级成绩。这个独立小集合尚未接入提交入口。

解析器保留物理行与原字节，不拼接内核诊断打断的文件名/行号；不完整source错误、夹杂的
内核诊断、裸CR、无终止LF和异常字节均拒绝误通过。137轮36项项目反例及143项独立检查通过，
阶段7基线8份和137后8份真实日志的主要分类保持一致。证据为
`logs/run/stage8-libctest-parser-fix-lw0senr5/verification-final.json`及
`logs/run/stage8-timedwait-probe-4vh4qrc5/parser-audit/review-5514fbe91226.json`。
当前B parser保留这些边界，55项项目测试及3506项独立检查通过，16份旧真实日志分类不变；
独立证据为`logs/run/stage8-b-independent-parser-q51sx14c/verification.json`。

选装`linux_rlimittest`覆盖261固定策略的16字节ABI、参数低32位、查询/拒绝/指针错误、
fork/exec、真实16页/guard及Linux hole不增长，和137/133/signal/clock分别计证据。
它不把100KiB设置为成功，不把guard/空洞故障当成LA NX专项通过；实际范围见[ABI](syscall-abi.md)。

当前137已解除原runner的同步等待阻塞；真实剩余阻塞、完整通过/未运行数与后续授权范围
只在[状态表](official-test-status.md)和[阶段8计划](../plans/stage-8-libctest-runner-and-dynamic-entry.md)
维护。dynamic rawexec诊断区分exec返回ENOENT与loader自身退出127，不能用直跑替代原runner。

后续获批278增加选装`linux_randomtest`：flags/长度/指针/跨页short read、fork多进程、
真实exec和AT_RANDOM保留/刷新、fd/mmap/mask资源断言分别验证。样本不重复仅是复用回归，
真实来源/域分离/计数器不回绕由boot源核对、OpenSSL独立KAT和私有host机制测试佐证。
234冻结下两架构4CPU random/rlimit/137/133/signal/clock均PASS及launcher0，不在该选装盘
跑writebig。原static20已全部通过，musl dynamic10也通过；glibc两argv仍映射失败，余8
not-run。没有改原case/clock断言或靠成功时清errno恢复通过，详细契约见
[ADR0018](../adr/0018-dtb-seeded-getrandom.md)。
