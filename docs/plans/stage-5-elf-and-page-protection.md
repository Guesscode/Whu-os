# 阶段 5 计划：稀疏 ELF 装载与真实页保护

状态：**待审阅，未实施**。日期：2026-11-14。

用户制定本草案时要求先同步该源码版本，再制定下一阶段计划，暂不修改内核。本文件不表示已获准
实施阶段 5，也不把以下验收目标写成已有结果。

草案最初基于 `0580677` 制定。2026-11-14 与平台修复整合后，
阶段 0—4 的已有成果、平台交付修复一并保留；合并授权不等于阶段 5 实施范围。

关联：[阶段索引](README.md)、[阶段 4](stage-4-workload-probes.md)、
[拟议 ADR 0012](../adr/0012-sparse-elf-and-page-protection.md)、
[拟议契约与验收](../spec/elf-and-page-protection.md)。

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
