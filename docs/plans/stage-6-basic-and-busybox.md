# 阶段 6 实施与验收：完整 basic 与 BusyBox

状态：**6A—6G源码及本阶段约定的本地验收完成；服务器成绩未验证**。日期：2026-11-15。
当前候选与交接见[第11节](#11-阶段6最终验收与交接)；第1—10节的规划前提及过程结果按历史快照保留。
本文件保留本阶段快照的验收记录；跨阶段的当前通过情况统一见[最新状态表](../spec/official-test-status.md)。

草案形成时用户要求“开始规划下一步路线，目标为通过 basic 和 BusyBox 测试”。本文件提出
规划轮未改内核、未运行新内核测试、

随后用户明确“按照 plan 推进，相关问题也可以参考 os-companion 里 F7LY 的内核源码实现”。
据此按阶段门槛推进实施，先完成 6A / 6B；参考项目仅作实现依据，不替换现有 C / 汇编架构。
资源方案实施前核对平台约束与真实布局。

关联：[阶段 5 交接](stage-5-elf-and-page-protection.md#9-本轮验收与续接)、
[负载与验收契约](../spec/workload-probes.md)、
[拟议 ADR 0014](../adr/0014-basic-and-busybox-roadmap.md)。

## 1. 起点与保留项

  HEAD / 本计划基点 `9af2721880925808747c6321dd783d018d152d3f`。
- 已有阶段 5 提交：`2b06f2b` 稀疏 ELF / 真实 AT_RANDOM；`5878cd9` 真实 mprotect；
  `9af2721` 记录交付和固定 QEMU 限制。它们已在本版本，不需重新实现或从其他 worktree 搬入。
- 保留六个候选 execve 输出修复文件：`kernel/syscall.c`、`scripts/boot/submission.py`、
  `scripts/test-basic-validate.py`、`docs/plans/platform-submission.md`、
  `docs/spec/platform-submission.md`、`docs/adr/0013-platform-submission.md`；
  以及未跟踪的`docs/templates/new-conversation.md`。初期保留这些文件，后续6G只追加
  本阶段所需平台集成与验证，不覆盖原输出护栏；原helper与16断言另作逐函数保留核验。
  平台行位置验收依赖该候选修复，不能只 checkout HEAD 就宣称具备相同评分输出。
其他 worktree 的并发归属未知，不能据
  `git worktree list` 推断无人工作；本路线不分配其他对话的源码版本。
- `docs/plans/README.md` / `next-stage-linux-compatibility.md` 仍有“阶段 5 草案”和
  execve 待办的旧描述。实际状态以上述提交、阶段 5 交接和平台续修记录为准；总索引

| 已有能力或结果 | 依据与限制 |
| --- | --- |
| 标准 ELF 稀疏 LOAD、真实 AT_RANDOM、mprotect | 当前 `exec.c`、`exec_random.c`、`linux_mmap.c` 等；原生与私有 ABI 保留 |
| 长名、mmap / munmap、共享文件写回 | 阶段 1 / 2 已有；`DIRSIZ=62`，不再安排重复长名开发 |
| 双架构 basic 各 60/64 | 阶段 5 独立、连续、平台验收的历史结果；每 libc 30/32，缺 mount / umount |
| 双架构 BusyBox 探针各 4/8 | musl 各 4/4，glibc 各 4 项低地址取指；只涉及 true / false / echo / basename |
| 只读 ext4 + 受限原生 overlay | 能新建小文件和合并目录，未有 symlink、通用挂载、FAT、copy-up / whiteout |
| 平台自动运行 | 当前 `contest` 仅运行 basic，未执行完整 BusyBox；输出护栏修复仍为候选源码 |
| 固定 QEMU 的 LA NX | 9.2.1 / 10.0.2 的 PNX 投递有独立环境阻塞；辅助修正版通过不能替代正式验收 |

本节表格为规划时的**历史证据**；当前重跑及增量结果见后文，不能混为同一快照。阶段 5 的源码与固定目标验收状态分别保留；
普通 BusyBox 工作不以升级 QEMU 为前提，遇到新的 NX 故障时再核对是否属于同一环境问题。

## 2. 目标和完成定义

1. **basic**：RISC-V / LoongArch × musl / glibc，现有官方盘每组 32 项，目标每架构
   64/64；独立启动、同次启动和平台提交均保留原身份、断言及 execve 正文位置。
   mount / umount 必须对应真实设备、真实文件系统与正确引用生命周期。
2. **BusyBox**：执行每份盘内原样 `/<libc>/busybox_testcode.sh` 和 `busybox_cmd.txt`，
   每组 55 行（含 2 行提示），每架构 110 次命令发生次数，四组共 220 次。
   保留原顺序、重复项、管道、重定向、后台任务及文件依赖；不能用四个探针或逐项
   独立 exec 替代完整 shell。另验证 `false` 确实退出 1、追加文件内容与子进程回收等语义。
3. **计分**：完整执行、补充语义和参考 scorer 分开报告。已固定参考版本与盘清单不一致，
   实际平台 scorer 版本未知，不能把 55 次命令或本地 PASS 直接称为官方满分。
4. **交付链**：最终 `make all` 仍离线从源码生成四个既定产物；平台两设备顺序不变，
   无输入串行运行 basic 和 BusyBox 后自动关机；官方源盘内容和散列不变。

不包含语言 / 入口重写、独立 HAL、完整 Linux VFS、共享地址空间线程、futex、网络、
LTP 或脱离负载的性能优化。本阶段新增机制引入并经测量确认的验收回归，按必要修复处理并
单列证据；真实负载若提出其他新依赖，先给出调用证据和调整建议，不自动加入。
信号与文件接口仅按本路线中实际 shell / applet 所需契约实现，不能用空成功接口代替。

## 3. 推荐顺序和阶段门槛

| 增量 | 工作与依赖 | 达到什么条件才算完成 |
| --- | --- | --- |
| 6A：标准 ELF 入口 | 先证伪 / 证实入口 a0 假说，再做针对性修复 | 原生 / 私有 ABI 不变；两架构各 8/8（每 libc 4/4）；每架构原 basic 60 身份无回退 |
| 6B：完整套件运行器 | 与 6A 并行准备清单、解析和启动环境；实际完整调查接在 6A 后 | 四组原样脚本均尝试运行，首个阻塞、缺失项和超时可准确定位；此门槛不要求整套已通过 |
| 6C：shell、进程和 fd | 依 6B 的调用轨迹确定 ash/hush 的真实需求，与 6D 交错推进 | shell 初始化、管道、重定向、等待和信号专项通过；后台完整链与 6D 联合验收 |
| 6D：路径和文件语义 | 与 6C 先定 fd / cwd / 后端引用契约；与 6F 共用路径路由 | 清单文件链、真实命令别名及追加 / rename / 元数据专项通过 |
| 6E：系统信息和设备 | 依 6C / 6D；df 依真实挂载登记与统计来源 | ps/free/df/uptime/dmesg/hwclock 等实际路径有真实数据和错误语义 |
| 6F：basic 挂载 | 资源与设备命名决定先落实，可与 6C—6E 分工推进 | 默认 `/dev/vda2` / `vfat` 实际可挂载、访问、卸载，四组 basic 全通过 |
| 6G：平台整合 | 6A—6F 达标，已有输出修复纳入被测快照 | 双架构完整 basic + BusyBox、参考计分核对、无输入执行和关机全部验收 |

首个建议实施包为 **6A + 6B**：先消除高置信度的入口问题，拿到完整 shell 的实际阻塞
分布。6C—6F 是针对目标的后续路线，具体 syscall 子集和文件划分以 6B 证据细化；
不用当前 ENOSYS 列表一次性扩充全部 ABI。资源决策未落实时，BusyBox 独立工作仍可推进，
但不能把阶段 6 标为全部完成或承诺当前原盘布局下的 basic 64/64。

## 4. 6A：先验证入口 a0 与 glibc 退出故障

当前 `kexec` 在提交新镜像后仍 `return argc`，两条 syscall 分派都会把返回值写入
新 `trapframe->a0`。实际 glibc BusyBox 的 `_start` 从栈读 argc，却将入口 a0 作为
可选 rtld finalizer 保存和注册。echo / basename 已打印正确正文，随后才低地址取指。
RV 的 argc=2/3 经 `jalr` 都得到地址 2，与历史故障相符；LA 的低地址 refill 可能
使最终 ERA 变为 0。**这是强静态假说，尚缺运行时退出目标与 RA 证据。**

拟实施诊断：在固定 Docker、原 RAM 和私有 snapshot 中比较
`linux_run /glibc/busybox true` 与 `linux_run /glibc/busybox true x y`。
若假说成立，RV 故障 PC 预计从 2 变 4；LA 预计由 0 变 4，需同时观察 refill 前后 PC。
再以独立 GDB 端口或私有诊断快照记录入口 a0 / sp / `[sp]`、登记指针、退出间接目标和 RA；
不打印随机种子、AT_RANDOM 字节或 canary。预测不符则回到退出槽、TLS 等真实数据流定位。

确认后修复完整 exec 成功路径；不能只在 `kexec` 写 a0=0 后又被分派返回值覆盖。
分界是标准 ELF 的 `linux_stack`，不能把所有 `ABI_LINUX` 一律改掉：旧私有 0xff/2
与原生 0xff/1 仍采用 a0/a1。主程序和 PT_INTERP 入口均核对，无失败路径副作用。
增加在 `_start` 覆写 a0 **之前**采样的夹具，覆盖 native→Linux、Linux→Linux、
Linux→原生 / 私有、静态 / 解释器入口、argc/argv/envp/auxv 和失败 exec 回滚。
现有 sparse/protect 夹具立即 a0=sp，不能充当这一寄存器契约的证据。

只读分析归档：`<测试记录目录>`。
6A 不因 identity/readlinkat/prlimit64 等 ENOSYS 自动补接口；如证实独立致命依赖，
记录具体调用和失败路径后再纳入对应增量。

## 5. 6B：完整套件身份、启动与失败调查

- 输入以两份官方盘为准；源码参考固定到 `8b58dd16d26d30f7c74d48d5832d870d3051b703`。
  四份清单均 55 行，但盘中第 48/54 行的 rm 没有源码清单的 `-f`，不能用仓库文件覆盖盘内输入。
- 每次结果身份至少含架构、libc、清单 SHA、序号、原始命令、脚本实际回显和 wrapper 判定。
  分开记录可观测的进程退出 / 故障及补充专项的原始退出码；原 wrapper 只输出 success/fail，
  尤其 false 的豁免会丢失真实码，未捕获的退出码记为未知，不能由解析器反推或伪造。
  重复的 `echo "bbbbbbb" >> test.txt` 不能去重；wrapper 的 `read` 未用 `-r`，
  原字符串与回显差异按原 shell 语义处理，不重写官方脚本。
- 原脚本使用相对 `./busybox`，必须建立对应 libc cwd；可显式执行
  `/<libc>/busybox sh ./busybox_testcode.sh`，无需改 `#!/busybox sh`。
  现有 `linux_run` 不设置 cwd，且 PATH 混合 musl/glibc，不能直接冒充完整启动器。
  核对 native `p->cwd` 与 `linux_cwd` 的转换、fork / exec 继承；每组 PATH 仅指向本组安装路径。
- stdin / 终端状态、环境、超时和清理策略明确记录；不因 `more` 可能等待输入而删除它。
  源码配置显示 RV sh=ash、LA sh=hush，standalone applet 查找关闭；盘内实际运行路径仍需确认。
- 扩展现有 `scripts/boot/` 隔离机制；保留小探针作为快速回归，完整套件另列。
  运行器只接管启动、取证与超时，不代替 shell 求值、管道或后台执行。
  缺失组边界 / 命令、重复错序、exec 失败、guest fault、超时必须失败，不能因 wrapper 最后 echo 退出 0 判整组成功。
- 调查时收集真实调用参数和首个错误；每修一个必要机制重跑受影响命令链。解析器用历史日志
  和小型缺项 / 重复 / 错序夹具验证，禁止通过过滤有效失败或补造成功行来凑分。

评分参考固定到合作仓库 `44fa7ac65f292580c3974a8252f533c4484ebe6b` 的
[judge_busybox.py](https://github.com/oscomp/oskernel-testsuits-cooperation/blob/44fa7ac65f292580c3974a8252f533c4484ebe6b/judge/judge_busybox.py)：
54 行、去重后 53 个预期命令身份；它要求盘中没有的 `kill 10`，缺少盘中的 printf 和
后台 sleep/kill 复合命令。字典按完整命令去重、末次覆盖，并保留额外匹配项。
因此逐序号完成与参考计分不是同一分母。不能伪造 `kill 10` 输出；平台版本待核实。

## 6. 6C—6E：按真实 shell 和 applet 补齐语义

### 6C：shell、进程、信号与描述符

现有 clone 仅接受 SIGCHLD / 独立地址空间，wait4 为有限子集；pipe2 / dup3 仅接受 flags=0。
先测 shell 初始化、`ash -c exit` / `sh -c exit`，再测管道、重定向和后台 sleep/kill。
信号需求可能在 shell 初始化即出现，不能等到 kill 那一行才处理。
6C / 6D 可交错推进；后台裸 sleep 的真实查找依赖 6D 命令安装，完整 sleep/kill 链是
两项联合门槛。安装完成前的显式 BusyBox 子进程专项只能验证局部进程语义。

根据轨迹落实信号 action/mask、pending、交付和 sigreturn、普通退出 / 被信号终止的 wait
状态、阻塞调用中断与重启、fork/exec 继承及清理；仅采用真实需要的受支持子集。
权限、非法 PID / 信号、kill(pid,0)、子进程先退出等错误 / 竞争路径要有断言。
保留原生 kill/wait 契约；不能让 Linux kill 仅恒定返回 0，或用普通 exit 状态伪装信号终止。
若 shell 确实走 vfork / CLONE_VM 等当前不支持路径，先验证合法回退；无回退再提出明确方案，
不擅自忽略 clone 标志。

fd 生命周期统一负责：FD_CLOEXEC 属于描述符，O_APPEND 等状态属于 open file description；
fork / dup 共享关系、fcntl、dup3/pipe2 标志、成功 exec 的关闭和失败 exec 的保留一起定义。
管道 EOF、断端写、错误清理和后台进程回收必须真实，不把 wrapper 返回 0 视为无泄漏证据。

### 6D：路径、命令安装与文件操作

围绕第 27—55 行的同次启动文件链实现并验证 append、seek、fstat/newfstatat/statx、
实际需要的访问检查 / 时间戳 / rename；精确 syscall 变体以双 libc 轨迹为准。
追加应在 inode 锁下选择真实 EOF；目录 rename 要处理父目录、`.`/`..`、现有目标、
循环、跨后端 EXDEV、空间不足及失败回滚。不能只移动清单中的特定目录名。

`which ls` 和后台裸 `sleep` 需要真实可执行路径。优先评审**通用符号链接及本组 applet
安装目录**，让 basename 决定 applet；目标指向本组只读 BusyBox，不复制其二进制。
四份 BusyBox 为约 1.39—3.30 MB，而原生单文件上限为 274432 字节，直接复制不可行。
通用链接若采用，必须逐分量解析、限制链接深度、处理相对目标、lstat/readlink/exec 和
权限；现有先折叠 `..` 的词法规范化不能原封不动套在 symlink 上。
不按 ls/sleep 文件名做内核特判，不修改官方盘或引入预编译替身。

路径负责人统一 open/stat/chdir/getdents/exec、dirfd、cwd 与后端引用；6F 的挂载覆盖和
卸载后恢复复用同一解析结果，不再造另一套同名接口。overlay 对下层删除 / rename 等
未支持操作给准确错误；只有实际目标需要时才扩展 copy-up / whiteout，不自动建设完整 overlayfs。
保持 MAXPATH / DIRSIZ 限制可见、用户指针检查及锁序正确。

### 6E：真实系统信息、日志与设备

| 真实命令需求 | 拟接入的数据 / 后端与验收 |
| --- | --- |
| ps、uptime、free | 由当前进程表、内存分配器、启动时钟提供所需 `/proc` / sysinfo；查询时引用稳定，不能用固定 PID/内存文本 |
| df | 实际命名空间的挂载登记和后端容量统计；核对 statfs/statvfs 所用 syscall 及 `/proc/mounts`，不能报告不存在的 FAT 挂载 |
| dmesg | 真实内核日志读取接口，明确缓冲区边界、截断和权限；不能为命令成功返回伪造日志 |
| date、hwclock | 复用真实时钟 / RTC 后端，补所需设备 open/ioctl（RTC_RD_TIME）及错误检查，不改硬件设备画像 |
| more、clear | 核对 isatty、`/dev/tty` 和终端 ioctl；无输入验收不得被分页等待挂住，不能靠删除命令或伪造 TTY 状态绕过 |

和不可支持操作的错误，不按 ENOSYS 列表补空壳。已有时间 / uname 等接口复用并核对语义。
`DISC-001` 的 nanosleep tick 相位风险仅列定点正确性检查；没有测量不做性能或 tickless 扩展。

## 7. 6F：basic 满通过所需的真实资源与挂载

旧[资源说明](../spec/mount-resources.md)描述日常 x0 原生 / x1 官方；当前
`kernel/platform/virtio_transport.h` 在提交模式明确 `VT_TEST_DISK=0`、`VT_NATIVE_DISK=1`，
即官方 x0 / 原生辅助 x1。两种模式均没有第二分区 / FAT。旧说明不是当前提交设备顺序。
盘内默认程序使用 `/dev/vda2`、`vfat`、`./mnt`，runner 不传替换参数。

推荐供后续批准的资源方案：**仅将自有辅助 disk.img / disk-la.img 改为真实 MBR 两分区，
p1 放原生 xv6，p2 放所选 FAT 变体；官方裸 ext4 盘、QEMU 设备数量和顺序保持不变。**
原生分区可用容量不因加入 FAT 而缩水；辅助盘总容量、分区起止 LBA、FAT 变体 / 参数、
构建工具及许可应在动手前固定并记录，不能先承诺任意 FAT 镜像均可用。
生成方式须离线从源码 / 已确认 Docker 工具完成，不能要求修改评分源盘。

同时须批准并实现通用的稳定设备编号契约：若原生辅助盘按角色登记为逻辑 vda，则真实暴露
整盘 vda、vda1、vda2 和一致的 major/minor / 分区边界，跨日常与提交模式映射到实际 transport。
不能仅识别字符串 `/dev/vda2`。这是项目拟议逻辑命名，**不是宣称 Linux 物理枚举会如此命名**；
按物理顺序，提交模式辅助盘通常是 vdb，无法直接满足默认路径。实施前须核对平台对该命名的
约束是否允许；不允许时重新提资源建议，不能伪装设备身份。

| 路线 | 后果 |
| --- | --- |
| 推荐：两分区自有辅助盘 + 真实通用设备登记 | 保持平台两设备参数；需盘格式迁移、原生块偏移和命名契约变更；批准后才能作为新的提交资源验收 |
| 第三块 FAT 盘 | 可做额外画像研究，但增加设备且通常是 vdc；不能直接算原平台默认用例通过 |
| 保持现有整盘资源 | 继续如实保留 basic 60/64；即使增加挂载表，也不能凭空通过默认 FAT 用例 |

后端实现包括：分区解析及越界拒绝、真实块节点、所选 FAT 的必要读写 / 目录访问、挂载表
和路径路由、同步、权限 / 错误语义，以及打开文件、cwd、mmap 的挂载引用。
卸载 busy 返回 EBUSY；失败挂载不能留下路由，卸载后恢复原目录；不同 libc 串行运行不泄漏状态。
若复用第三方 FAT 实现，先审核许可、源码构建、锁和缓存生命周期，不引入预编译依赖。

分区共享同一物理盘 I/O 所有者，不能重复初始化 transport，卸载 FAT 不能 reset 原生根盘。
读写接口须携带真实容量 / 偏移 / 只读策略并返回 EIO；flags=0 的挂载不能被静默降级后
宣称完整读写支持。进入挂载后，ENOENT 等错误不得回退到被覆盖的 overlay；按路径分量
匹配挂点，保护挂点删除 / rename。发布和撤销原子化，卸载写回失败时保留可用挂载。
VMA 若复用 file 引用，应由同一文件对象持有挂载；不支持的 FAT mmap 明确拒绝。

验收除原 mount / umount 外，增加自有受控分区中的读写 / 枚举、错误类型 / 越界、重复挂载、
忙文件 / cwd / mmap、写回与卸载后重挂；根据实际实现范围明确 unsupported。
资源生成和 BPB/FAT 独立格式检查，与内核真实访问验收分别记录。固定 Docker 已只读核对
有 `mkfs.fat`、`fsck.fat`、`sfdisk` 等工具，实施时仍记录实际版本与命令。
原 mount / umount 参考评分器各有 5 条断言，要求正文前四行顺序；现有文本存在性检查
不能代替它们，6G 须补原版评分 / 行序核对。尤其 umount 在前置挂载失败时可能仍退出 0，
不能只按退出码判成功。原测例未访问挂载后文件，上述补充语义检查因此不可省略。
原两整盘画像、扩展实验画像与获准的新辅助盘提交画像分别报告，不能相互借用成绩。
本轮没有改变 2026-11-13 暂缓挂载的执行决定；本节只是为目标 64/64 提交具体调整方案。

## 8. 验证、协作与交付

实施后的所有证据绑定当次源码快照（含必要候选补丁）、Docker 实际 ID、QEMU、架构 / libc、
CPU/RAM、源盘 SHA、辅助盘布局、命令与日志。沿用 `<测试记录目录>` 和已有私有容器快照机制；
官方盘只读，原生 / FAT 可写盘每次独立 snapshot 或副本；端口和容器名独立，不共用可写 fs.img。

以下入口在规划时已核对；当前新增的完整BusyBox入口一并列出，证据另见本阶段续接：

`sh
bash scripts/boot/docker-workloads.sh <profile> <对应官方盘>
bash scripts/boot/docker-busybox.sh <profile> <对应官方盘> --timeout 240
bash scripts/boot/docker-basic.sh <profile> <对应官方盘>
bash scripts/boot/docker-basic.sh <profile> <对应官方盘> --shared
bash scripts/boot/docker-submission.sh <RV官方盘> <LA官方盘>
SUBMISSION_QEMU_VOLUME=whu-qemu-9-2-1 \
  QEMU_RISCV=/submission-qemu/bin/qemu-system-riscv64 \
  QEMU_LOONGARCH=/submission-qemu/bin/qemu-system-loongarch64 \
  bash scripts/boot/docker-submission.sh <RV官方盘> <LA官方盘>
bash scripts/firmware-entry-test.sh
`

profile 为 `riscv-qemu` / `loongarch-qemu`。镜像沿用 `zhouzhouyi/os-contest:20260510`，
最近实测 ID 为 `sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`，
下次执行仍重新记录。日常 RV 128 MiB / LA 256 MiB，提交 1 核 / 1 GiB；
QEMU 9.2.1 / 10.0.2 按平台既有流程验收，LA NX 环境阻塞单列。

每个增量先做定点双架构 / 双 libc 正向、错误与生命周期验证，再保留原 basic 身份。
公共 ABI / fd / proc / 文件后端变更覆盖原生 usertests、ABI/ELF、names/vm 和相关多核专项；
最终候选运行完整入口与平台链路。6G 同时检查完整 BusyBox 每个发生次数、语义、参考计分，
以及新增平台 runner 的超时后后代清理 / 终止策略和自动关机，不把 basic 运行器的超时配置
未经核对直接套给更长的 BusyBox 脚本。

未来并行实施须各自独立持久 worktree / ，先交付接口契约再写共享文件：

| 工作 | 必须明确的负责边界 |
| --- | --- |
| 入口修复 | `exec.c` 与分派成功返回约定；保留已有输出护栏，不能覆盖其候选修改块 |
| 运行器 / 评分 | `scripts/boot/`、用户启动器；平台 contest 整合留给统一整合负责人 |
| 进程 / fd | `proc` / trap / signal / file 结构及继承清理由同一负责人维护 |
| 路径 / 文件 / mount | `linux_fs` / `sysfile` / 路由与后端引用统一负责，系统信息侧消费契约 |
| 总索引 / 整合 | 负责方与依赖提交尚待分配；计划文件不是跨对话锁，不直接改其他源码版本 |

提交仍须明确：按单一目的保留代码、必要测试
与 spec/ADR，原则上不超过 3 文件，不可分割的跨文件变更解释原因；只暂存本批内容，

## 9. 规划起点与实施续接

- 本轮读取目录 / 分支 / HEAD / status / worktree / 最近 5 提交，复核根约束和原六文件差异；
  核对真实调用链、盘内脚本/ELF、既有日志；以下最初条目是规划时只读记录，后续实施结果单列。
- `<测试记录目录>`：四份原样 wrapper / 清单、提取散列、
  逐命令清单、源码差异、固定参考 scorer 与 `scoring-analysis.json`。
- `<测试记录目录>`：入口 / 退出链，
  与历史运行源码 manifest 的对应及可证伪诊断方案。
- 两份官方盘在本轮只读审计中的 SHA 保持既有值：RV
  `95973543db6b84a9a5e70f30da466ce292867aff5b689fb14c88dc9406e378b8`；LA
  `1aa79d03cf41e2a80ae4ed43771101c1e67ec8db41c3c20b77792fe6b1b85b50`。
- 仅新增本计划、拟议 ADR 0014，续写现有 workload spec 的当前核对和拟议验收。
  上述原六文件和模板保留；
- 下一步建议审阅并启动 6A + 6B；6F 动手前落实辅助盘格式和逻辑编号调整，平台计分版差
  另待核实。普通实现选择由阶段负责人推进，不逐步增加审批。
- 文档本地链接（含锚点）、路径、LF / 空白及 `git diff --check` 检查通过；原六文件和
交叉只读评审已校正入口探针分母、原始退出码的
  可观测范围和 6C / 6D 联合门槛。内核、完整 BusyBox 及新资源验收均未运行。
  实施进度和后续证据续写本文件，不另造重复过程日志。

## 10. 实施续接（2026-11-15）

当前基点仍为 `9af2721`，原六文件、模板和规划三文件均保留。实施前补丁、状态及原修改
SHA 保存在 `<测试记录目录>`。6A 先用私有诊断源码快照比较 argc=2/4
并捕获故障目标 / RA，确认后修改成功 exec 的入口返回值；6B 由独立文件实现完整运行器，
共用 `linux_suite <musl|glibc>` 启动接口。初始验收范围为双架构入口契约专项、小探针、
basic 身份回归及完整脚本首次调查，新增后续依赖按实际首阻塞记录和推进。

各子任务只写本轮目标 worktree 中已分配的互不重叠文件；没有跨对话写入或提交。
结果、命令和当前未完成项在完成后续写本节。

### 入口修复与首次完整调查

- 私有诊断 `diagnose-{riscv,loongarch}-qemu/` 的 argc=2/4 确认退出目标随 argc 改变，
  RV RA=0xd585e / s10=2、4，LA RA=0x12018fcf0 / t0=2、4，汇总 `entry-diagnosis.json`。
  主线 `kexec` 现按新标准 ELF 返回 0，原生 / 私有仍返回 argc。
- 双架构小探针各 8/8：`<测试记录目录>`、
  `<测试记录目录>`，原故障消失。
- 新 `linux_entry` 的八条 exec 链及旧 static/dyn/ABI 专项双架构通过，日志
  `<测试记录目录>` / `<测试记录目录>`。
  包装器末尾仅失败诊断的三行后来补入，与被测候选差异另记录，不能默认为同一 manifest。
- 负向 `<测试记录目录>/` 用最终专项文件，私有快照唯一恢复 return argc，
  双架构均在 first==0 断言真实失败并返回 shell。其新增四程序占 RV42 / LA49 块，
  总占用1424 / 1677（容量2000），仍足够 writebig 的269块；后续新增文件须重新核对余量。
- `linux_suite` 标准 Linux 父程序通过 clone/wait4 监督子进程，子进程 chdir 本组目录，
  单 libc PATH，显式 BusyBox 解释原脚本；当前信号终止尚不能从 wait 状态区别普通退出。
  新 `docker-busybox.sh` / `busybox.py` 保留每组55个发生次数、输入 SHA 和未知原始退出码；
  18项解析器测试及四组输入提取通过，见 `<测试记录目录>/`。
- 首次完整脚本均未产生命令记录（0/55）：RV 两组 shell exit=2，LA 两组 exit=127。
  日志 `<测试记录目录>` / `<测试记录目录>`；
  四组均报无法打开脚本、Invalid argument。私有 `fdtrace-*` 确认 openat flags：
  musl=0x88000、glibc=0x80000；现掩码拒绝 O_CLOEXEC / O_LARGEFILE，是下一个实际门槛。
- 因此推进 6C 的描述符标志增量：openat、fcntl 描述符命令、dup3 / pipe2、fork / exec / exit
  生命周期一起实现和验证。暂不扩展 GETFL/SETFL、append 或 nonblocking，后续仍依真实调用选择。
- F7LY 实际目录 `os-companion`，相关六文件与公开固定提交
  `9ce96ce47122a2da6aff9f46c7cf2c415935251e` 一致；其成功 exec 同样返回0。
  参考调用链、散列及不采用的路径特判记录在 `reference-f7ly.txt`；未复制其源码或引入依赖。

本节相对日志目录均位于当前 `<测试记录目录>`，私有 diagnosis / fdtrace / reference 则在
`<测试记录目录>`。每轮源码 manifest 分别保留，不将6A和后续6C快照混为一次测试。

### 6C：描述符完成后的实际进程与阻塞依赖

6C第一增量的fd标志、fork/exec关闭、pipe回滚/EOF专项已通过，四核services及入口/ABI/names/vm
同步验证。RV夹具首轮因自身未初始化gp触发地址gp-1952的store fault；只修新夹具_start，
不改内核gp。另有一轮把usertests命令写成缺少-q，使运行器等待错误标记，已保留日志并用正确
命令重跑；没有为它修改验证器。正确运行：RV `<测试记录目录>` 全过，
LA fd/入口等在 `<测试记录目录>` 通过，正确user全套另在
`<测试记录目录>` 通过。

脚本越过open后，私有 `proctrace-*` 定位 glibc clone flags=0x1200011，即独立mm的
CHILD_SETTID/CLEARTID；LA wait还真实请求WUNTRACED，musl脚本读管道使用ppoll。
四组已经运行到END、顶层shell0，但旧解析器将clear的无换行ANSI前缀误当丢行，暂报54/55；
`<测试记录目录>` / `<测试记录目录>`
保留原始输出。需按真实wrapper报告token修正解析并离线重放，不能称当前整套已通过。

据实际调用继续实现6C：

- raw clone child_tid槽 RV=a4、LA=a3；仅允许SIGCHLD与两个CHILD标志，独立mm不变。
  子forkret当前Linux上下文写4字节tid，坏指针按Linux schedule_tail忽略且不补洞；
  set_tid_address仅登记并返回真实tid，独立mm下clear注册在exec/exit重置，不伪造futex唤醒。
- ppoll读取真实pipe/console/普通文件就绪状态，保留所有fd槽、真实超时、临时signal mask。
  复用现有tick等待，最多一个tick的就绪观察延迟；不增加epoll或新全局框架。
- 信号必须交付真实handler/frame和sigreturn，连同可中断wait/pipe/console/nanosleep、
  SA_RESTART、SIGPIPE、SIGCHLD、STOP/CONT事件与fatal wait状态一起接入，不能只登记handler。
  核心新增linux_signal.c/.h，普通1..31；RT队列和备用栈未实现，不计支持。
- 实际RV musl使用raw32+SA_RESTORER，其余三组raw24。默认standard24；RV明确legacy注册后
  记录方言供仅查询调用，fork继承、exec重置。未声明的legacy首次仅查询与混用歧义如实列限制。
- 新SIGTRAMP=TRAPFRAME-PGSIZE为共享用户RX返回页，不开放内核trampoline；所有用户分配/
  装载/保护上界同步收紧。页表只摘共享页引用，初始化一次，不让用户修改其PTE或内容。
- Linux用户fault由真实SIGSEGV/SIGILL终止/处理，wait4正确编码signal。既有sparse/protect
  专项由旧exit255改为严格SIGSEGV=11，保留原故障操作与数据断言，不以一般非零代替。

进程/ppoll和旧FD/入口初测双架构四核通过：
`<测试记录目录>` / `<测试记录目录>`。
这是signal完整专项接入前的快照，不能外推为全部signal行为已验收。
`<测试记录目录>/` 的双架构单文件编译和59条mock断言为辅助证据，不能替代真实后端。

DISC-001也已先做私有实测：`<测试记录目录>/` 双架构各5次请求100ms均提前，
90/95ms相位实等约10/6ms；内核仍为归档FD基线，只有私有测量夹具。
据此把nanosleep改为真实硬件时钟已逝时间比较，同时保留tick调度等待和准确EINTR剩余；
这是正确性修复，无性能收益结论，修复后相位复验另记。

核心signal专项、最终basic/平台及后续文件/系统信息/挂载尚未完成；继续按门槛推进，不提交。

### 6D实施选择与接口责任

信号/action/mask/context/fork/exec/stop/continue/error/blocking专项与task/fd/sparse已双架构四核通过：
`<测试记录目录>` / `<测试记录目录>`。此后只读review
又修正STOP与原生kill的交付循环、管道partial唤醒和console用户串行锁的中断，需以最终源码复验。
例外/FPcause按双架构Linux v6.6实际处理核对，不从另一架构猜测。

完整脚本旧日志经真实token解析离线重放：四组各55条，wrapper success/fail依次为RV musl29/26、
glibc30/25、LA musl31/24、glibc32/23，仍全部failed。解析修复保留prefix/column/rawline及额外token，
25项测试通过，证据 `<测试记录目录>/`；没有修改原结果或把shell0当PASS。

按这些实际失败继续6D，不批量补ENOSYS。已明确分工：I/O侧负责OFD status、APPEND/NONBLOCK、
seek和vector；metadata侧负责持久inode属性与stat/access/utimens；相关模块负责逐分量路径、symlink、
原子create/rename和源码整合。共享sysfile只按分配函数离散补丁，defs和派发由root统一维护。

原生文件时间选择真实持久字段，不能只缓存mtime后在inode淘汰时丢失。格式因此升级v3：
FSMAGIC=0x10203042，128-byte dinode保存mode、time_valid及秒/纳秒；V1/V2明确拒绝，需要
独立重建原生盘。mkfs对打包文件明确初始化mode0777、Epoch0，运行创建/修改取真实RTC时间，
读取采用noatime，不伪造时钟不可用状态。Linux创建按mode与默认umask022，仍为当前root单用户模型，
该变化对应touch/stat实际调用，不改官方ext4盘，也不扩文件系统后端。

FSSIZE仍2000；128-byte inode预计增加13块元数据，须记录实际容量。仅给新native linux_entry的
最终链接去掉未装载DWARF（其-g0对象仍可能链接ULIB调试），用同源前后ALLOC/LOAD比较保语义，
为writebig269块保余量，不扩大资源掩盖问题。新文件I/O、metadata、路径与并发/错误专项及双架构
完整basic/平台均待最终源码验收；只编译和mock不计客体通过。

### 6D—6F当前整合与资源决定（候选）

6D原生文件/OFD/vector/pipe并发/metadata/namespace专项双架构已实测通过；重启持久化与
V1/V2拒绝在 `<测试记录目录>/` 双架构通过，同源普通/strip-debug包装器
ALLOC/LOAD和原生ff01标记一致。新文件专项后来追加尾斜杠、同名NOREPLACE和断开dirfd/cwd断言，
在 `<测试记录目录>` / `<测试记录目录>` 通过。
这些快照的后续usertests未全过：LA writebig真实缺块；RV iref被Linux绝对cwd缓存128B约束误伤。
现正修正：native cwd保持真实inode及原生深路径，不能表示的Linux缓存标无效；去掉本阶段新ELF
非必要symbol/debug节，不改FSSIZE/有效断言。strip-all对标准ELF的已装载ELF header会改变
e_shoff/e_shnum/e_shstrndx，ALLOC代码/数据与PHDR不变，不能写成原始LOAD逐字节全部相同；
native包装器LOAD可严格相同。最终源码仍需完整回归。

时钟专项15相位/架构、相对/绝对clock_nanosleep与信号剩余通过；初次六项smoke中无官方盘导致
可选lower缺失被误当EIO，已修复并明确“从未存在”与“曾打开后故障”状态。证据
`stage6-clock-reference/`，不借该轮未运行的后续项目宣称整组通过。

6E新增真实null/RTC/terminal设备及proc/sysinfo/内核日志子集；当前仍为整合态，模块host/编译
不是客体通过。PID stat来自进程表和由mm owner发布的实际映射摘要，不在另一个CPU上遍历
正在变化的页表。proc只实现实际ps/free/df需要的文件，cmdline不支持而回退真实comm。

6F按用户“按照plan推进”实施范围落实资源。核对保存的平台官方命令与README后未见guest设备
必须按物理枚举命名的限制，保持官方x0/辅助x1及官方裸ext4不变，采用辅助角色逻辑vda：
整盘minor0、p1 minor1、p2 minor2；名称不冒称Linux物理枚举结果。布局固定为512B sector、
MBR 35MiB/71680 sectors，p1 type0x7f/start2048/count4000（完整2000×1024原生v3），
p2 type0x0e/start6144/count65536（32MiB FAT16）。FAT参数：512B sector、4 sectors/cluster、
reserved1、root512 entries、2 FAT、hidden6144、固定volume-id57485532、label WHU_FAT16，
用固定Docker dosfstools4.2离线格式化并独立fsck。构建排他原子生成新aux文件，不转换旧盘。
具体参数由 `scripts/mkaux.py` 固定，输入和输出边界独立验证。

同一native物理盘owner/queue/IRQ提供minor slice字节IO；不重开transport，fsinit前进程上下文
解析分区，原生bread/bwrite加p1偏移，新raw接口返回EIO。FAT16单组件支持真实8.3路径、文件/
目录读写与空间/链校验；LFN、FAT rename/symlink暂不支持且明确返回错误，不能截断长名。
后端host、11份写后fsck及双架构编译通过：`<测试记录目录>/`；仍待mount/OFD/cwd运行。
挂载采用真实块节点、覆盖目录与引用；开放文件/目录/cwd阻止卸载，当前无deleted-FAT-inode
缓存，打开对象删除返回EBUSY；覆盖有原生dirfd/cwd的目录也先拒绝，防缓存身份误路由。
这些限制不能称为完整Linux VFS，basic原始脚本和新增挂载语义均仍待验收。

新完整BusyBox：`<测试记录目录>` / `<测试记录目录>`
四组54/55，最后find尚未报告即整组240s超时。私有逐文件同源RV测量单find 158.147s正常exit0，
853530个512B读请求、6461次ext4_open；采样持续前进，无相同锁死。仅缓存geometry对照
158.721s、请求840610（减少1.514%），没有时间收益，不采纳为性能解决方案。接着测量有界
只读块缓存，产品尚未据此宣称收益；证据 `<测试记录目录>/`。

总计划索引归属未知，继续不改。6D最终回归、6E/6F客体、四组basic/BusyBox和6G平台整合均未
标完成。恢复时优先闭合当前mount/proc/设备接线与构建，不能把模块mock写成整体验收。

### 6G实测续接：完整链、最终补充与rt_sigsuspend

- 双架构basic同次/独立启动各64/64：`<测试记录目录>/verification.json`，四轮相同
  source archive SHA95b1d477c8965f1cc90df2c75287021b2654ce5a2c7b927a183d475de5d6f41e；
  每libc32身份、原60身份全部保留，host/container源盘hash不变。后来的clock/suite/checker
  修改不借这份成绩；最终平台另外逐项核对当前源码。
- 新设备双架构客体通过：`<测试记录目录>` / `...loongarch-qemu-1mNGIgjD`
  仅devtest通过，随后mounttest因FAT mmap返回19而非已定95失败，保留原日志。
  修后完整mounttest双架构通过：`...riscv-qemu-zX77uYeb` / `...loongarch-qemu-ZMJhgbrH`。
- 原生回归先暴露SIGTRAMP侵占合法native最后heap页，现仅Linux exec/clone映射stub，
  native上界恢复TRAPFRAME，按共享物理页身份释放。RV signal/entry/usertests全部通过
  `...riscv-qemu-7ucOu3Rk`；LA对应 `<测试记录目录>/verification.json`。
- 系统专项先定位新夹具错误依赖PROT_NONE，改用真实munmap hole保留精确copyout边界断言；
  LA VM摘要又纠正硬编码3级为PTLEVELS-1。负载采样移到tick唤醒之前，避免把每个tick等待者
  都算Runnable，并按已逝tick跨度判断5秒采样，避免跳tick漏采样。最终proc/sysinfo/memory/
  Cached/loads/klog/只读/fd快照双架构通过：`...riscv-qemu-1dHjCRtE` / `...loongarch-qemu-ec3VPKhS`。
- 当前full entry候选19/19通过：`<测试记录目录>/firmware-full-5mbkiby5/`，
  包含新版MBR增量构建、双架构1/多核、services、ABI/FP、usertests、negative与性能采样。
  它在下面133新增前，不可自动外推133完成。
- 6E原样BusyBox四组各55/55 wrapper且shell0：`<测试记录目录>` /
  `...loongarch-qemu-uc8bJYuI`，当时补充语义not-run。固定原scorer离线四组均score54/pass54/all55；
  53个去重预期命中52，唯一缺盘内没有的kill10，两个额外观察和重复echo按原dict规则处理。
  `<测试记录目录>/stage6g-replay-nd0_sd1q/`保留原脚本hash、远端固定版本核实与身份，
  不称官方服务器得分。
- 新suite在原脚本后执行真实false raw0x100、三行追加精确读回、双pipe/PID观察/后台kill15/
  wait143/回收/清理；原exit=N仍表示原shell，supplement失败令suite自身非0。新版严格解析器
  要求独立semantics PASS一次，并保留原项raw_exit=null。26 parser+22 basic checker测试通过；
  execve精确护栏和原16断言保留，全局组外token不被外层片段提取丢弃。
- 此新增验收发现真实RV ash缺口：`<测试记录目录>`两libc原55条全success，
  但END后133 ENOSYS循环而无trailer；LA `...loongarch-qemu-k8Ud2VYp`两组含supplement通过。
  GDB `<测试记录目录>/`确认父wait4、ash a7=133、背景子进程Zombie；PID/ack
  管道已完整传输，排除输出缓冲或握手丢wake假说。因此追加真实rt_sigsuspend133为6C必要闭合，
  不改官方脚本或删除wait断言；实现和专项仍在进行，分派不计完成。
- QEMU10.0.2平台 `<测试记录目录>` 与QEMU9.2.1
  `<测试记录目录>/verification.json`均实际LA64basic+55×2及supplement通过并关机；
  RV64basic通过，musl END后watchdog超时，glibc BusyBox未运行，整体失败。源盘/辅助源盘散列均不变。
  修133后两种平台仍须新快照复验，不能只借LA成绩。

basic.py与平台checker现要求所有请求项passed，旧60 baseline只作历史保留检查；旧62/64时的
baseline-green不等于当前完整验收。更严格checker离线重放与后续最终平台须单独记录。
以上为133接入前的历史续接。其后的实现、专项及最终候选见下节；不将早期通过数或待办
当作当前状态。

## 11. 阶段6最终验收与交接

### 当前源码与已闭合问题

6A—6G核心实现已接入：标准ELF入口、描述符/OFD、独立mm的clone与child-TID、ppoll及普通信号、
文件与持久元数据、真实proc/时钟/设备、辅助MBR/FAT16及引用生命周期、完整脚本和平台自动关机。
Linux SIGTRAMP只在Linux exec/clone映射，native保留TRAPFRAME上界及原生懒分配行为。
具体接口和限制分别见[ABI](../spec/syscall-abi.md)、[文件名/格式](../spec/native-filenames.md)、
[挂载](../spec/mount-resources.md)、[负载](../spec/workload-probes.md)和[平台](../spec/platform-submission.md)。

133 rt_sigsuspend已实现514 NOHAND重启规则并通过双架构四核专项及原signal回归：
`<测试记录目录>` / `<测试记录目录>`。
其后完整BusyBox四组各55/55、补充语义通过；QEMU10.0.2的`<测试记录目录>`、
9.2.1的`<测试记录目录>`也通过，但均早于以下统计修复，最终证据另列。

最终文件回归曾在LA4核/256MiB的linux_sparse超过原60秒门槛；旧失败保留于
`<测试记录目录>`。定位为native每次sbrk全扫PTE导致逐页增长的二次成本，
20秒样本105005次扫描共16.401秒；同源无计时插桩对照54.329秒，说明原失败不是必现死锁。
仅将sysproc/syscall两文件改为成功增长发布实际新增页数，lazy fault单独增加RSS，收缩仍按真实PTE
重数，失败/查询不改统计。保留60秒门槛、CPU/RAM、原生盘2000块和全部有效测试。
候选同资源LA sparse10.171秒、RV sparse7.726秒及protect4.780秒；双架构file/fd/entry/ABI/ELF、
完整usertests -q、V1/V2旧盘拒绝全部通过。此单次对照不外推普遍性能倍数。

证据位于`<测试记录目录>`：candidate两架构results、control、profiled、
oracle-verification.json。独立PTE oracle累计263555次无差异，部分页/eager/lazy/fault/shrink/失败/OOM
均真实命中；原生默认测试不改，oracle不进入产品。初次私有probe的ENTRY(main)返回错误已排除，
修为exit(0)后的专项无异常，原有效默认回归单独保留。oracle耗时不用作性能证据。

### 最终冻结与验收

统一最终快照：`<测试记录目录>`，222个构建输入，
source.tar SHA-256 `7a98e4adb2c18540ac3c24eed3db25d60309af416ca0ffeb532623c9bc9c44d0`，
source.sha256.json SHA-256 `53f35e445cca59d1d6d2fbebcb022e27d7b2a7d40adb4c4006faa88fee9eb550`。
所有构建输入与已测性能候选逐字节一致，包含mkfs及未跟踪新增源码；不是单凭HEAD标识。
Docker固定ID仍为`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`。
最终各运行器的manifest需与该快照逐文件对照；官方源盘只读、可写盘各自snapshot/副本。

| 验证 | 本冻结快照结果 | `<测试记录目录>`下证据 |
| --- | --- | --- |
| basic双架构独立/同次启动 | 四轮各64/64，每libc32/32；四runner均exit0 | `<测试记录目录>/verification.json` |
| 系统观察专项 | RV4核128MiB、LA4核256MiB均PASS，双runner exit0 | 同上，包含proc/sysinfo/memory/loads/klog/只读 |
| 完整入口矩阵 | 19/19，双架构SMP/ABI/FP/原生/negative及性能采样通过 | `<测试记录目录>/firmware-full-zi6_baqv/`；`<测试记录目录>/firmware-verification.json` |
| QEMU10.0.2平台链 | 双架构各64 basic、两组各55 BusyBox及补充语义、自动关机；outer exit0 | `<测试记录目录>/verification.json` |
| QEMU9.2.1平台链 | 同上全部通过，真实9.2.1只读工具卷未变；outer exit0 | `<测试记录目录>/verification.json` |

两平台均单核/1GiB，无输入执行；四个导出产物的重复构建散列一致，官方源盘与辅助盘前后
散列不变。两轮source.tar的SHA均为上述7a98e4ad…；运行后222个源码版本构建输入仍全部匹配。
四份新guest.log的完整当前AST校验尾部均通过，含全部64项passed、execve行序与全局BusyBox
token范围，结果在`<测试记录目录>/offline-final/verification.json`。
固定原BusyBox scorer对八组均score/pass/all=54/54/55，去重预期命中52/53；缺盘内不存在的
kill10，原项退出码未知仍为null，不称服务器满分。

basic/system的原始222个输入全部匹配统一快照，私有有效driver仅将mkfs加入两处manifest，
未改validator、内核、用户程序或QEMU参数。basic附带的7个缓存中6个与源码编译字节码相同，
旧mkaux缓存因header失配被Python拒绝；system轮排除全部缓存。细节保存在同目录cache-audit等文件。
原smoke诊断test-programs.txt存在printf换行转成字面n的格式缺陷，实际env、build与guest专项
独立证明选装为linux_systemtest；该诊断文件不作选择依据，原日志不改写。

完整入口的222个实际容器输入也全部匹配，含原脚本manifest未列出的mkfs，由
`<测试记录目录>/firmware-source-check.json`补充证明。它未运行固定LA NX专项。

mount/umount原评分与行序已交叉核对：四轮basic×双libc×两项共16份原始输出，固定testsuits
`8b58dd16d26d30f7c74d48d5832d870d3051b703`的原test_runner.py CLI均5/5，共80条原断言；
正文前四行全部匹配。另一个固定cooperation `44fa7ac65f292580c3974a8252f533c4484ebe6b`
的原judge_basic.py CLI保留readlines的LF，却与无LF常量比较，实际均2/5；不修改该参考脚本。
同一原class按逻辑行调用均5/5、保留LF调用均2/5，仅作为调用数据约定与行序诊断。
原脚本、hash、输入及逐条参数/结果位于`<测试记录目录>/mount-scorer/`，
不把适配逻辑行的结果倒写成cooperation原CLI满分，也不改写测例输出。
四份最终平台日志的同16项也在原testsuits CLI通过80/80，cooperation原CLI仍每项2/5；
证据在该目录`platform-final-postperf/verification.json`。本阶段总证据索引为
`<测试记录目录>/verification.json`。
收尾`git diff --check`通过；16份变更Markdown的106个本地链接目标存在，未声称检查外部URL或
全部fragment。

`9af2721880925808747c6321dd783d018d152d3f`。
总索引负责方未知，因此不改`docs/plans/README.md`。
本阶段无剩余功能或本地验收阻塞；后续提交/整合须沿用上述候选源码和证据，不能只取HEAD。
F7LY参考已核对`os-companion`的`9ce96ce47122a2da6aff9f46c7cf2c415935251e`，记录在
`<测试记录目录>/reference-f7ly.txt`；没有引入其语言、HAL或代码依赖。

固定LA QEMU的NX异常仍为阶段5已知环境限制；LA不将含NX的protect专项写成通过。
FAT仅8.3及已列同步操作，无LFN/rename/symlink/mmap/exec；无完整VFS、实时信号、线程/futex或网络。
完整BusyBox执行/补充语义与参考计分分开：固定参考预期kill10在本盘不存在，服务器版本未知，
不声称官方满分或全部参赛交付材料完成。资源、源码和本地测试结果均不代替服务器成绩。
