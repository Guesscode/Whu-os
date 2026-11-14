# 阶段 5 计划：稀疏 ELF 装载与真实页保护

状态：**5A / 5B 源码完成，公共回归通过；固定 QEMU 的 LA NX 投递仍阻塞该项验收**。
日期：2026-11-14—15。未把辅助 QEMU 成绩当作固定画像全部验收完成。

用户制定本草案时要求先制定计划；
以下验收目标不作为已有结果，完成后分别记录源码与验收状态。

草案最初基于 `0580677` 制定。2026-11-14 与平台修复整合后，
阶段 0—4 的已有成果、平台交付修复一并保留；本轮实施范围来自上述新指令。

本轮基点 `945cef824cc5a15f52846d2f192a3995bfa37b65`。开始时另有上一轮 execve
输出修复的六个候选文件及 `docs/templates/`，范围见[平台续修计划](platform-submission.md)。
保持这些修改；阶段 5 的增量提交只暂存本阶段内容，公共 `kernel/syscall.c` 使用对应修改块。
测试在私有源码快照及 snapshot 盘中进行。

5A 核对：主程序与解释器均可直接复用 `uvmalloc` 的页范围分配、失败回滚及既有
稀疏 fork/释放；Linux 当前页表的 `vmfault` 已拒绝补洞。只改变标准 Linux LOAD 的
分配起点，空段不分配并保留范围/顺序校验，不重写原生 xv6 装载路径。

关联：[阶段索引](README.md)、[阶段 4](stage-4-workload-probes.md)、
[ADR 0012](../adr/0012-sparse-elf-and-page-protection.md)、
[契约与验收](../spec/elf-and-page-protection.md)。

## 1. 从已经存在的实现继续

| 当前事实 | 源码 / 证据 | 对下一步的影响 |
| --- | --- | --- |
| 阶段 0、1、2A、2B 已完成 | 既有阶段计划和提交；两架构 basic 历史结果各 60/64 | 保留已有通过身份，不重新实现长文件名或 mmap |
| 阶段 3 调查完成，挂载实现暂缓 | 阶段选择保持现有盘资源，见挂载计划 | 本阶段不补 FAT 分区、不实现 mount / umount |
| 阶段 4 调查完成，RV 探针 4/8、LA 0/8 | [负载探针](../spec/workload-probes.md)的历史日志 | 先修已经定位的首个阻塞，不承诺整套 BusyBox |
| ELF LOAD 连续分配到段末 | `kernel/exec.c` 的 `kexec` / `loadinterp` 调用 `uvmalloc` | LA `0x120000000` 起始的实际 ELF 会为地址空洞申请大量内存 |
| 稀疏遍历已有基础 | `kernel/vm.c` 的 `walk_span`、`uvmcopy`、`uvmunmap`、`freewalk` | 复用这些路径；不为本阶段增加通用区间树 |
| mprotect 未分派 | `kernel/syscall.c`；RV glibc 日志请求 syscall 226 后退出 127 | 必须修改真实 PTE，且覆盖 ELF / RELRO，不能只处理 mmap 区 |
| mmap 已有 32 项 VMA 和共享页机制 | `kernel/linux_mmap.c/.h` | 权限变化要同步 VMA、文件引用、共享写回和页表 |

本节是启动前核对及历史基线，不代表下述实施后的源码状态。
上述测试数字仅引用 2026-11-13 的既有证据。本草案形成时没有重新运行内核或官方测例；
随后合并平台修复的实际验收见[阶段索引](README.md)。

## 2. 范围与拆分

按 **5A → 5B → 合并候选回归** 顺序实施；

| 增量 | 要解决的问题 | 完成边界 |
| --- | --- | --- |
| 5A：稀疏 ELF | 为 LOAD 前方及段间空洞分配了物理页 | 保留 ELF 原始虚拟地址，仅分配实际段、栈和当前用户 guard 所需页 |
| 5B：mprotect | ELF / RELRO 和既有用户映射不能改变访问权限 | 实际改变 PTE 和相关 VMA，完成必要 TLB / 指令同步，验证错误路径 |

不包含：ASID / 大页优化、内核栈清零、入口重构、独立 HAL、共享地址空间线程、信号、
futex、网络、完整 LTP、完整动态链接器、ASLR、PROT_NONE 或新的文件系统后端。
发现新的 BusyBox 阻塞时记录证据，不把日志中所有 ENOSYS 自动加入本阶段。

## 3. 5A：只为真实 LOAD 分配物理页

1. 核对主程序与解释器的 LOAD 处理。对标准 Linux ELF 仅为
   `[PGROUNDDOWN(vaddr), PGROUNDUP(vaddr + memsz))` 建立新页；保留现有零大小段、
   同余、对齐、溢出、文件边界、机器类型和入口检查，避免把不承载内存的段误分配为一页。
2. 继续限制 LOAD 按地址升序且互不共享页；本阶段不扩展重叠段的合并权限语义。
   保留 ET_EXEC 地址及现有 ET_DYN / PT_INTERP 基址规则，不搬低 BusyBox 地址绕过问题。
3. 新分配页清零，再读取文件内容，保持 BSS 及部分页的初始化正确。`sz` 仍记录地址上界，
   不再用它推断区间内每一页都存在。栈与 guard 仍在已加载内容末端安排。
4. 复用现有 `walk_span` 完成高地址、段间洞的 fork 和释放。检查分配失败时新增页、
   空页表和文件引用均可回收；失败 exec 不更换旧页表、用户现场或已有 mmap。
5. 核对 `copyin/copyout/copyinstr`、`vmfault` 和 Linux brk / mmap 边界。
   未映射洞不能被原生 lazy-sbrk 逻辑补成有效用户页，用户 guard 不能变为可访问。
6. 保留原生 xv6 装载路径及旧测试。新增最小高地址 / 空洞 ELF 夹具及回归，名称和构建规则
   在实施时确定，不把尚未创建的测试程序写成当前可运行命令。

预期涉及：`kernel/exec.c`；必要的公共 VM 辅助函数放在 `kernel/vm.c` / `kernel/defs.h`；
对应自有 ELF 测试及 Makefile 的测试构建项。现有 fork / 释放算法先验证，不无故重写。

5A 验收：在原 RV 128 MiB / LA 256 MiB 配置下，高地址 LOAD 能进入受控用户代码；
实际页分配量与映射内容有关，不随前方 4.5 GiB 空洞增长。验证 BSS、段间洞拒绝、guard、
fork 内容与权限、失败 exec 回滚及重复运行后的资源回收。对真实 LA BusyBox 记录其是否
已越过原 exec 阻塞；若暴露 mprotect 或其他依赖，明确归类，不把它记成已全部通过。

## 4. 5B：有明确边界的 mprotect

1. 为 Linux syscall 226 建立真实实现，覆盖 ELF、已映射堆 / 栈和 mmap 用户页。
   首版支持 R、RW、RX、RWX；PROT_NONE、仅写、仅执行等未定义组合明确拒绝，
   不允许改变 trampoline、trapframe、用户 guard 或内核映射。
2. 修改前完整检查对齐、长度、溢出、每页有效性 / 用户权限、文件可写许可，以及 VMA
   拆分需要的空槽。预检失败不能留下部分权限变化；具体错误语义见拟议 spec。
3. mmap 部分区间修改同步拆分 / 更新 VMA，保持文件 offset、引用计数和私有 / 共享关系。
   不把普通 ELF 段强行纳入当前专用于 mmap 的 VMA 表。
4. 共享文件 RW 降 R 前先按现有写回路径完成目标区间写回，再提交权限变化。当前
   `flush_range` 按 `v->prot` 判断是否写回，不能先清 WRITE 导致最后解除时丢失内容。
   写回失败保持 PTE / VMA 权限不变；不承诺已经完成的磁盘写入可以撤销。
5. SHARED 升 W 检查 VMA 持有的 file 是否可写；fd 已关闭也必须遵守原映射权限来源。
   多 VMA 拆分后的 file / inode 引用及最终写回保持现有锁序。
6. 公共算法表达 R/W/X，架构编码放在现有架构接口附近。LA 需要同步 D、NR、NX 等
   硬件位，不能只改逻辑 PTE_R/W/X；RV 不生成保留的 W=1、R=0 叶项。
7. 通过现有 mm generation / TLB 接口发布变化；当前同一用户 mm 不并行执行，不能把
   普通用户权限修改误写成必须广播全内核根。新增执行权限时完成必要的指令同步。
8. 检查 fork 保留权限、exec / munmap / exit 回收、系统调用对只读目标的 copyout 拒绝。
   首版不撤销读权限；以后若支持仅执行或 PROT_NONE，必须另外配套用户拷贝与叶项识别。

预期涉及：`kernel/syscall.c/.h`、`kernel/sysproc.c`、`kernel/linux_mmap.c/.h`、
`kernel/vm.c`、`kernel/mm.c` 及必要架构头文件和回归程序。以实际依赖为准，
不为符合文件列表而改动无关模块。

1. 每个增量先跑对应双架构构建和专项：高地址 ELF、权限切换、错误回滚及共享写回。
2. 继续运行四核 services、`linux_names`、`linux_vm`、ABI、静态 / 动态 ELF、FP 和
   `usertests -q`。跨核测试要实际覆盖迁移 / 重复运行，不能仅凭 `--cpus 4` 宣称必定迁移。
3. 使用既有 `docker-workloads.sh` 重跑每架构 8 项 BusyBox 探针，按 libc、参数、
   输出和预期退出状态判定；`false` 退出 1 属于预期成功。
4. 两架构 basic 独立启动与 `--shared` 连续启动都运行，保护各 60 个已有身份。
   mount / umount 继续如实标记资源 / 实现缺口，不要求本阶段达到 64/64。
5. 最终候选运行 `scripts/firmware-entry-test.sh`，记录真实镜像 ID、源码快照、
   CPU / RAM、命令、只读盘散列、结果和日志；不能复用旧日志当本轮通过。
6. 整合后的开发基线同时含平台提交修复，最终候选还须运行
   `scripts/boot/docker-submission.sh`，保护 `make all`、无输入串行 basic 及自动关机。
   配置、复现方法和官方计分边界见[平台提交契约](../spec/platform-submission.md)。

源码、测试、spec 组成可独立验证的增量；若同一目的超过 3 个文件，在提交正文解释
不可分割的依赖。

## 7. 本轮 5A 证据与前提调整

源码已按 LOAD 稀疏分配；双架构四核 services、`linux_sparse,linux_names,linux_vm,abi_test,linux_p0,linux_static,linux_dyn,fp_test,usertests -q`
通过。RV 128 MiB / LA 256 MiB 中，高地址 `0x120000000` 夹具运行，真实 OOM、
失败/成功 exec 循环后可分配页数分别保持 31813 / 64592 不变。证据：
`<测试记录目录>`、`<测试记录目录>`。
RV 首轮夹具因额外 RISCV_ATTRIBUTES 程序头失败，测试专用链接脚本修正后通过，
没有放宽内核校验；双架构 readelf 取证见 `<测试记录目录>`。

但两架构 `docker-basic.sh <profile> <原官方盘> --shared` 均为 64 项非零退出，
原 60 个通过身份全部回退，日志 `<测试记录目录>` 与
`<测试记录目录>`。真实解释器从缺失的 AT_RANDOM
指针读取 canary 随机源；旧连续映射错误覆盖零页，曾掩盖空指针访问。BusyBox 也有
同类故障，详见[负载记录](../spec/workload-probes.md)。这是原计划遗漏的必要前提，
不能降低 60 项基线、恢复零页映射或提供固定/时钟拼接的伪随机数据。

### 已批准的最小补充方案

阶段选择“同意补充 AT_RANDOM，继续完整阶段 5”。以下范围纳入本阶段，
此前 basic 回退及调查证据保留，不用后续结果改写失败记录。

- 将 **真实 AT_RANDOM 初始栈支持**加入 5A 前置：仅消费现有 QEMU `/chosen/rng-seed`，
  不新增设备、固件、syscall 或改变平台命令。四种组合（9.2.1/10.0.2 × RV/LA）初始
  DTB 都含 32 字节 seed，重复启动散列不同；取证 `<测试记录目录>`。
  RV 还需验证经 OpenSBI 后的实际交接，不能将 dumpdtb 当作已完成接入。
- 在现有有界 FDT 解析中提取/检查种子；用有明确测试向量的小型 ChaCha20 生成器
  为每次标准 Linux exec 派生 16 字节，复制到新用户栈，auxv 的 AT_RANDOM 指向它。
  保持失败 exec 回滚；缺失/无效随机源时明确拒绝需要该契约的 exec，不静默填零。
- 预计涉及 `kernel/boot/` 种子交接、一个有当前调用者的随机生成模块、`kernel/exec.c`
  和必要初始化/声明；不做通用熵池、`getrandom`、ASLR、线程或其他 libc syscall。
- 验收增加标准算法向量、种子长度/缺失边界、真实双架构启动后 AT_RANDOM 可读
  且各次 exec 不同、失败路径与栈对齐，再复验原 60 项及阶段 5 全部既定检查。
  两项增量完成后再执行最终候选的完整回归。

候选代码与失败证据保留于当前源码；`<测试记录目录>`
保存原六文件修复补丁、模板散列及 5A 私有源码归档。此处记录首次发现回退时的状态，
后续交付与验收见第 9 节。

## 8. 当前实现与必要修正

### 5A：稀疏 LOAD 和已批准的 AT_RANDOM

主程序 / 解释器按实际非空 LOAD 分配；测试保留高地址、空段、页内偏移、BSS、
洞 / guard、fork、失败及真实 OOM exec 和重复回收。`linux_sparse` 还验证 AT_RANDOM
唯一、16 字节可读且在 64 KiB 栈内、sp 对齐、fork 独立复制、失败 exec 保持旧值、
成功 exec 更新；不把所有字节非零作为随机性的断言，也不打印随机值。

`boot_fdt_parse` 只保留经过长度 / 边界检查的 32 字节 seed 偏移；runtime 完成
RAM / 重叠 / 保留检查后初始化 exec 专用 ChaCha20，擦除 DTB seed 并清零偏移，
再进入内核初始化。锁串行分配每次 exec 的 block，计数器溢出前停止；缺源无回退。
RFC 8439 两个向量通过，加入全套入口运行器；FDT sanitizer 从原 25 项扩为 37 项，
原断言全部保留。缺源注入双架构各重复 8 次 Linux exec 拒绝，旧 PID / 栈保持，
之后原生 exec 成功。QEMU 9.2.1 / 10.0.2 × 双架构实际交接都验证 seed 存在、
长度 32、消费后全零且 offset 清零，RV 包含真实 OpenSBI 交接。

随机源证据：`<测试记录目录>`；
解析及算法证据：`<测试记录目录>`、`<测试记录目录>`。
这些测试使用固定 Docker 镜像，不把 dumpdtb 调查代替实际执行。

### 5B：真实 mprotect 和 LA refill

syscall 226 已接入全用户页预检、文件写许可、拆分容量、撤销 SHARED W 前写回、
VMA/file 引用提交、架构 PTE 改权、mm generation / TLB 失效和新增 X 的指令同步。
支持 R/RW/RX/RWX，错误码及失败原子性见 spec；没有添加 PROT_NONE 或线程机制。

私有通用 EIO 注入在 RV/LA 都证明权限不变和成功重试 / 最后写回，LA refill 修正后
也复验通过。迁移专项没有改调度器，通过并发独立 mm、自然 yield 和计时制造竞争；
RV/LA 各有 40 条降权→迁移→实际写故障链，其中 29 / 24 条最终故障发生在已有旧
seen=1 的迁入 CPU，进入时实际执行 generation=2 的失效。只运行 memory 阶段的
私有夹具不冒充完整 `linux_protect`。补丁、源码散列、命令和精确行号见
`<测试记录目录>`，
同一父目录保存独立 EIO 和其他诊断快照。

LA refill 的完整 leaf pair 加载避免固定 QEMU 的 LDPTE 高位裁切；随后两版模拟器
都出现 PNX 异常递归，尚未进入内核。上游已修复：
[PNX 投递 db2325f](https://github.com/qemu/qemu/commit/db2325f79481fab87211e5a287580d753f582cb8)、
[LDPTE 2d877bc](https://github.com/qemu/qemu/commit/2d877bc02a3b94998cbdd784d194c173d308a98a)。
源码和实际异常循环证据位于 `<测试记录目录>`、
`<测试记录目录>`；循环日志条数不用于声称性能。

辅助复现只对官方 QEMU 10.0.2 源码移动 PNX 的一个 case，签名 / tar 散列、唯一
补丁、构建依赖和独立二进制散列保存在 `<测试记录目录>`。
同一份原故障内核通过完整权限专项，真实 ecode=6 进入内核。现成 Docker 镜像、
QEMU 二进制和只读 9.2.1 卷均未修改；辅助版本明确不替代固定画像验收。

### 保持固定原生盘容量

新增两个标准 ELF 专项的 DWARF 曾让 LA 初始镜像占用 1743/2000 块，仅剩 257 块，
不足 `writebig` 的 268 数据块及 1 间接块。首轮四核及完整入口均在此失败，日志
`<测试记录目录>`、`<测试记录目录>` 保留。
仅给新增 `linux_sparsetest` / `linux_protecttest` 两条构建规则加 `-g0`：RV 使用块
1472→1382，LA 1743→1628，后者剩余 372 块。入口、程序头、LOAD 布局及 ALLOC
section 内容一致，变化只有 ELF 节表元数据和不装载的 DWARF。证据：
`<测试记录目录>`。
没有改变 FSSIZE、RAM、官方盘或任何测试断言；修正后双架构四核 usertests 均通过。

## 9. 本轮验收与续接

固定镜像 `zhouzhouyi/os-contest:20260510`，ID
`sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`。
日常 RV 128 MiB / LA 256 MiB；官方盘来源及散列保持已有契约，源盘只读。
所有运行目录保存实际命令 / 源码 manifest，私有注入另保存精确补丁；HEAD 不能单独
标识这些候选源码。最终快照和核对汇总继续存放在 `<测试记录目录>/`。

| 检查 | 本轮结果与日志 |
| --- | --- |
| 最终四核 services、稀疏、names/vm/ABI/ELF/FP/usertests | 双架构通过；RV 还含完整 linux_protect。`<测试记录目录>`、`<测试记录目录>` |
| 最终 LA 完整权限及其余回归 | 固定版本 NX 投递阻塞；辅助 QEMU 4 核 services + 十组命令全过，`<测试记录目录>` |
| 官方 basic 独立启动 | 两架构 60/64，原 60 身份全部保留；`<测试记录目录>`、`<测试记录目录>` |
| 官方 basic 同次启动 | 两架构 60/64，无回退；`<测试记录目录>`、`<测试记录目录>` |
| BusyBox 探针 | 两架构各 4/8；`<测试记录目录>`、`<测试记录目录>`，新 glibc 低地址取指故障见 workload spec |
| 完整入口矩阵 | 19/19，含 FDT 37/37、ChaCha20 向量、故障/电源 27/27、RV 1/3/8 核 auto/SBI、LA 1/4/12 核、高核 usertests 和性能组；`<测试记录目录>/firmware-full-jhq9p5k5` |
| 平台提交 9.2.1 / 10.0.2 | 最终源码两版本均双架构 60/64、输出校验与自动关机通过；10.0.2 `<测试记录目录>`，9.2.1 `<测试记录目录>` |

basic 和 workloads 的上述专项发生在 `-g0` 修正前；内核和官方程序输入不变，最终
四核 / 入口 / 平台验收另覆盖修正后的完整源码。不能把不同快照默认为同一份 manifest。
mount / umount 仍为既有 2 项非零退出、2 项语义失败；不属于本阶段扩展范围。

最终四核、完整入口与两版本平台运行的 5 份 source manifest 均与源码树 191 个源码
文件一致；`<测试记录目录>/final-source-check.json` 记录逐文件核对，
同目录 `stage5-final-source.tar.gz` 绑定含前轮候选输出修复的整合候选。
完整入口没有执行 NX 故障专项，19/19 不能覆盖该环境阻塞。

5A 独立快照 `<测试记录目录>` 已剥离全部 5B 和前轮输出修复，保留
原 -g sparse 规则；双架构四核上述九组命令及 shared basic 均通过，原 60 身份保留。
本地交付 `2b06f2bf515419cf187921e0eb681b8d56f84e5a`，23 个同目的文件不可分割：
稀疏装载、必要的随机源/初始栈、构建夹具与测试及相应契约。该提交的 189 个源码
文件逐字匹配已测独立快照，不依赖候选功能。

5B 本地交付 `5878cd90282f408d35419cddecaf5c7e5163573e`，21 个同目的文件包含
分派/映射/架构权限、专项及固定容量构建调整、契约和验收记录。相对于完整源码树
候选，191 个源码文件只有前轮保留的 `kernel/syscall.c`、`scripts/boot/submission.py`、
`scripts/test-basic-validate.py` 不同。双架构普通模式的 syscall 预处理输出已逐字核对
相同，5B 的交互 / 页保护验收不依赖前轮护栏；仅平台整合成绩明确包含前轮修复。
索引核对和预处理命令保存在 `<测试记录目录>/staging-5b/` 及对应 JSON 中。

保留前轮六文件 execve 输出修复与 `docs/templates/new-conversation.md`，
不纳入阶段 5 提交；尤其 `kernel/syscall.c` 的 PLATFORM_SUBMISSION 日志护栏单独保留。
因此上述平台评分结果属于完整源码树候选，不能只 checkout 阶段提交就声称含前轮护栏。
总索引归属未明确，本轮不修改 `docs/plans/README.md`。
固定 QEMU 的 LA PNX 阻塞没有通过提高版本或放宽断言消除；后续若要改变正式验收
画像，需要独立决定。本轮不自动开始新的 BusyBox syscall 或下一阶段。
