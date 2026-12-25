# 第 14 讲：逐文件导读

[课程目录](README.md) · [上一讲](13-validation-and-design-boundaries.md)

## 1. 这张表怎样用

先学一个主题，再查相应文件，不必从第一行顺序背文件名。
本表按共同基点 `c2f2dc8` 逐项说明实现文件的前后变化、原因、效果和讲义入口；
生成文件、日志、venv 和磁盘镜像不计入。详细原理、源码案例及数字演算在对应讲义中。
最终设计文档集中列在 A.7，不记录方案迭代文件。

表中“只有 include 变化”表示文件主体算法保持原样；“新增端口”表示原内核没有该架构版本，
不能强行制造一个不存在的旧 LA 实现作对比。被迁移的旧入口在当前路径不存在，需用 Git 查看原文。

例如：

```sh
# 查看原 RV 入口和页表实现（只读）
git show c2f2dc8:kernel/entry.S
git show c2f2dc8:kernel/vm.c
# 查看当前受跟踪文件的实际差异（新增未跟踪文件需直接打开）
git diff -- kernel/sleeplock.c kernel/vm.c
```

## 2. 先判断文件属于哪一种变化

| 类型 | 如何理解 | 例子与入口 |
| --- | --- | --- |
| 依赖调整 | 业务算法不变，改用架构选择头 | sleeplock/bio/fs，见第 02 讲 |
| 真正的机制变化 | 执行顺序、内存或寄存器语义变了 | vm/mm/spinlock，见第 05–07 讲 |
| 新架构后端 | 同一职责在另一套机器上落地 | LA entry/trap/PCI，见第 03、08–11 讲 |
| 构建与测试 | 确保编译并运行的是相应版本 | profile/runner，见第 12–13 讲 |
| 契约与记录 | 解释边界、依据与验证证据 | agent/ADR/spec，见第 13 讲 |

## 3. 全部 132 项

### A.1 根文件、平台画像与 mkfs（6 项）

| 编号与文件 / 类型 | 原来与现在 | 为什么修改 | 修改后的效果与边界 | 从哪一讲理解 |
| --- | --- | --- | --- | --- |

| 1. [.gitignore](../../.gitignore) / 修改 | 原有构建排除规则 → 补充 __pycache__/ 和 *.py[cod]。 | 新增 Python 运行器会产生字节码。 | 避免把验证缓存混入源码/提交；不改变内核行为。 | [12 讲](12-build-and-docker.md) |
| 2. [Makefile](../../Makefile) / 修改 | RV 单配置、根目录对象 → PROFILE 选择、`build/<profile>`、独立配置戳与散列镜像。 | 双工具链不能共享对象；诊断开关变化必须触发正确重编。 | 支持并发/增量/配置往返；保留镜像不覆盖语义，运行时读取实际 run.conf。 | [12 讲](12-build-and-docker.md) |
| 3. [agent.md](../../agent.md) / 修改 | 只有文档维护规则 → 增加 Docker 范围、正确性底线、薄入口和验证证据要求。 | 把用户最新约束固定为后续 AI 工作协定。 | 不再提前堆叠未用平台/功能；保留原贡献规范。 | [13 讲](13-validation-and-design-boundaries.md) |
| 4. [mk/platform/loongarch-qemu.mk](../../mk/platform/loongarch-qemu.mk) / 新增 | 没有可运行 LA 画像 → LA 工具链、软浮点内核/硬浮点用户参数、PCI 源与 QEMU 参数。 | LA 指令、ABI、设备和 RAM 默认值均不同。 | LA 容量 12、默认 4 核/256 MiB，产生独立内核/用户镜像。 | [12 讲](12-build-and-docker.md) |
| 5. [mk/platform/riscv-qemu.mk](../../mk/platform/riscv-qemu.mk) / 新增 | 无画像文件，RV 参数在 Makefile → 集中 RV 编译、架构源文件及 QEMU/SBI/MMIO 参数。 | 将架构和设备选择从公共构建规则分离。 | RV 容量 8、默认 3 核/128 MiB，链接唯一对应后端。 | [12 讲](12-build-and-docker.md) |
| 6. [mkfs/mkfs.c](../../mkfs/mkfs.c) / 修改 | 只特别去掉 user/ 前缀 → 用最后一个斜杠后的 basename。 | 输入程序现在位于 `build/<profile>/user/`。 | 镜像内部仍是 _name 去前缀后的短文件名，不把构建目录写入 inode 名。 | [12 讲](12-build-and-docker.md) |

### A.2 架构入口与机制（24 项）

| 编号与文件 / 类型 | 原来与现在 | 为什么修改 | 修改后的效果与边界 | 从哪一讲理解 |
| --- | --- | --- | --- | --- |

| 7. [kernel/arch.h](../../kernel/arch.h) / 新增 | 公共模块直接包含 riscv.h → 统一选择 RV/LA cpu.h，并声明已使用的架构操作。 | 公共 C 内核需要稳定调用入口。 | 编译期绑定，无新增动态 HAL 分派；当前仍保留部分 RV 风格命名。 | [02 讲](02-architecture-and-headers.md) |
| 8. [kernel/arch/loongarch/bootvec.S](../../kernel/arch/loongarch/bootvec.S) / 新增 | 原无 LA 早期向量 → 独立停驻、无栈容量报错、异常栈切换。 | C/正式 trap 设施未就绪时需要最小诊断。 | 向量按 64 字节对齐，直接进入公共 boot_fault。 | [03 讲](03-entry-stack-and-bss.md) |
| 9. [kernel/arch/loongarch/context.h](../../kernel/arch/loongarch/context.h) / 新增 | 原 proc.h 只有 RV 布局 → LA context/trapframe、偏移、GPR/FP/FCSR/FCC。 | 寄存器集合和 ABI 与 RV 不同。 | C/汇编关键偏移静态核对，用户与内核上下文保存各有正确布局。 | [02 讲](02-architecture-and-headers.md)、[11 讲](11-floating-point-context.md) |
| 10. [kernel/arch/loongarch/cpu.h](../../kernel/arch/loongarch/cpu.h) / 新增 | 原无 LA 机制定义 → LA CSR、四级 PTE、DMW 转换、屏障和 ELF/loader 常量。 | 不能把 RV SATP/PTE 和恒等地址转换用于 LA。 | 公共代码按编译期接口执行对应 LA 指令；用户权限/leaf 有独立判断。 | [02 讲](02-architecture-and-headers.md)、[06 讲](06-virtual-memory-and-page-tables.md) |
| 11. [kernel/arch/loongarch/entry.S](../../kernel/arch/loongarch/entry.S) / 新增 | 原主目录无 LA 入口 → DMW/PLV/IRQ 前置设置、CPUID、容量检查、建栈和参数交接。 | 高地址栈访问前必须先建立 LA 地址窗口。 | 37 行，主/次核入口明确；不照搬 RV CSR 或 M/S 状态。 | [03 讲](03-entry-stack-and-bss.md) |
| 12. [kernel/arch/loongarch/kernel.ld](../../kernel/arch/loongarch/kernel.ld) / 新增 | 原只有 RV 链接布局 → LA 高 VA/低 PA、三个权限段与独立栈/BSS。 | DMW 内核地址和 ELF 装载物理地址不同。 | VA 0x9000000000200000、PA 0x200000；栈可在 C 清零前安全使用。 | [03 讲](03-entry-stack-and-bss.md)、[06 讲](06-virtual-memory-and-page-tables.md) |
| 13. [kernel/arch/loongarch/start.c](../../kernel/arch/loongarch/start.c) / 新增 | 原无 LA C 入口 → 栈声明、本地向量、主核 BSS 清零和主次核分流。 | 保持与 xv6 相近的薄入口职责。 | 21 行，固件参数与平台服务委托 QEMU boot.c。 | [03 讲](03-entry-stack-and-bss.md) |
| 14. [kernel/arch/loongarch/swtch.S](../../kernel/arch/loongarch/swtch.S) / 新增 | 原只有 RV swtch.S → 新增 LA callee-saved 内核寄存器切换。 | 调度器需要 LA 上下文切换指令。 | 复用原调度模型；用户 FP 由 trap 边界单独保存。 | [02 讲](02-architecture-and-headers.md)、[11 讲](11-floating-point-context.md) |
| 15. [kernel/arch/loongarch/trap.c](../../kernel/arch/loongarch/trap.c) / 新增 | 原只有 RV trap.c → LA syscall/lazy fault/设备分类与用户返回。 | ECODE/ERA/ESTAT 与 RV scause/sepc 语义不同。 | 单次 ESTAT 快照；允许 pending 撤销，不吞同步异常；含真实分类自检。 | [08 讲](08-interrupts-and-time.md) |
| 16. [kernel/arch/loongarch/trapvec.S](../../kernel/arch/loongarch/trapvec.S) / 新增 | 原无 LA user/kernel/refill 汇编 → 新增保存/恢复、分页切换与 TLB refill。 | LA 异常入口、返回和页表硬件接口不同。 | 保存 GPR/标量 FP/FCSR/FCC；缺目录转普通页故障，避免零目录错误解引用。 | [06 讲](06-virtual-memory-and-page-tables.md)、[11 讲](11-floating-point-context.md) |
| 17. [kernel/arch/riscv/bootvec.S](../../kernel/arch/riscv/bootvec.S) / 新增 | 原主目录无早期向量模块 → 独立越界串口、停驻和异常栈入口。 | 正常 entry 不应混入错误打印；无栈阶段仍需报错。 | 直接调用 boot_fault，嵌套异常停驻，向量对齐可检查。 | [03 讲](03-entry-stack-and-bss.md) |
| 18. [kernel/arch/riscv/context.h](../../kernel/arch/riscv/context.h) / 新增 | 原 proc.h 的 RV context/trapframe → 架构头及关键偏移定义，增加 FP/FCSR。 | RV/LA 保存的寄存器布局不同，汇编必须与 C 一致。 | 静态断言保护布局，FP 状态有持久存储位置。 | [02 讲](02-architecture-and-headers.md)、[11 讲](11-floating-point-context.md) |
| 19. [kernel/arch/riscv/cpu.h](../../kernel/arch/riscv/cpu.h) / 新增 | 原 riscv.h 中的 RV 定义 → 独立 S 态 CSR/PTE、屏障、地址转换和 ELF 常量。 | 与 LA 定义分离，保留公共调用名。 | 公共页表可复用；RV leaf 设置 A/D，物理/内核地址转换在 RV 为恒等。 | [02 讲](02-architecture-and-headers.md)、[06 讲](06-virtual-memory-and-page-tables.md) |
| 20. [kernel/arch/riscv/entry.S](../../kernel/arch/riscv/entry.S) / 新增 | 原 kernel/entry.S 用 mhartid 在 M 态建栈 → 用 SBI a0、取 tp、检查容量并调用 start。 | OpenSBI 交给 S 态，不能再读 M 态 hartid。 | 22 行薄入口，主/次核共用建栈路径；越界先于写栈。 | [03 讲](03-entry-stack-and-bss.md) |
| 21. [kernel/arch/riscv/kernel.ld](../../kernel/arch/riscv/kernel.ld) / 新增 | 原根链接脚本 0x80000000 → 0x80200000、RX/R/RW、独立栈/BSS 边界。 | 给 OpenSBI 留空间，并确保 C 清零不覆盖活跃栈。 | 链接产物有明确权限段和清零范围，拒绝未声明构造函数运行时。 | [03 讲](03-entry-stack-and-bss.md)、[06 讲](06-virtual-memory-and-page-tables.md) |
| 22. [kernel/arch/riscv/sbi.c](../../kernel/arch/riscv/sbi.c) / 新增 | 原无固件代理服务层 → BASE 探测缓存、TIME/IPI/RFENCE/HSM/SRST 及 CPU 服务。 | 启动/同步/电源必须从 M CSR 操作转换为实际 SBI 调用。 | 次核启动检查 STOPPED；错误明确失败；目前封装与 CPU 服务仍合并于此。 | [01 讲](01-firmware-and-privilege.md)、[04 讲](04-smp-and-publication.md) |
| 23. [kernel/arch/riscv/sbi.h](../../kernel/arch/riscv/sbi.h) / 新增 | 原内核无这组现代 SBI 接口 → 六参数 ecall、sbiret、能力与服务声明。 | S 态通过 ABI 请求固件服务。 | 保持有符号错误、双寄存器输出和 memory clobber，不用假成功替代服务。 | [01 讲](01-firmware-and-privilege.md) |
| 24. [kernel/arch/riscv/start.c](../../kernel/arch/riscv/start.c) / 新增 | 原 kernel/start.c 配置 M CSR/PMP 后 mret → S 态本地准备、主核清 BSS、启动交接。 | M 态交由固件，平台服务移到后端。 | 23 行；保留栈声明、FS/stvec/satp 等实际所需设置。 | [03 讲](03-entry-stack-and-bss.md) |
| 25. [kernel/arch/riscv/timer.S](../../kernel/arch/riscv/timer.S) / 新增 | 原无受控 Sstc 探测向量 → 尝试 stimecmp，捕获限定的非法指令。 | 不能凭 ISA 名称或读取 M CSR 推断固件许可。 | 仅预期探测故障返回不可用，其他异常转早期故障路径。 | [08 讲](08-interrupts-and-time.md) |
| 26. [kernel/arch/riscv/timer.c](../../kernel/arch/riscv/timer.c) / 新增 | 原 start/trap 中直接启用/重装 Sstc → 每核选择 Sstc 或 SBI TIME。 | Sstc 许可由 OpenSBI 决定，必须安全回退。 | 默认优先 Sstc、不可用走 TIME；强制不可用配置报错，可选统计默认关闭。 | [08 讲](08-interrupts-and-time.md) |
| 27. `kernel/entry.S` / 原入口移除并迁入架构目录 | 根目录旧文件移除；对应职责迁移/重写到 kernel/arch/riscv/entry.S。 | 单一 RV M 态入口被 OpenSBI S 态与 LA 各自入口替代。 | 不是删除启动能力；Makefile 按画像选择新文件，另有 LA 对应版本。 | [01 讲](01-firmware-and-privilege.md)、[03 讲](03-entry-stack-and-bss.md) |
| 28. `kernel/kernel.ld` / 原入口移除并迁入架构目录 | 根目录旧文件移除；对应职责迁移/重写到 kernel/arch/riscv/kernel.ld。 | 两种架构装载地址、VA/PA 和段布局需要独立定义。 | 不是删除启动能力；Makefile 按画像选择新文件，另有 LA 对应版本。 | [01 讲](01-firmware-and-privilege.md)、[03 讲](03-entry-stack-and-bss.md) |
| 29. [kernel/riscv.h](../../kernel/riscv.h) / 修改 | 大量 RV CSR/PTE/M 态 helper → 兼容头转发 arch.h。 | 机制移到架构目录，S 态内核不应继续携带自行配置 M 态的入口。 | 旧 include 可过渡使用；真正架构定义集中，不是删掉全部 CSR 功能。 | [02 讲](02-architecture-and-headers.md) |
| 30. `kernel/start.c` / 原入口移除并迁入架构目录 | 根目录旧文件移除；对应职责迁移/重写到 kernel/arch/riscv/start.c。 | 原 M 态初始化退出，S 态本地准备与固件服务分别归位。 | 不是删除启动能力；Makefile 按画像选择新文件，另有 LA 对应版本。 | [01 讲](01-firmware-and-privilege.md)、[03 讲](03-entry-stack-and-bss.md) |

### A.3 公共启动与持续服务（10 项）

| 编号与文件 / 类型 | 原来与现在 | 为什么修改 | 修改后的效果与边界 | 从哪一讲理解 |
| --- | --- | --- | --- | --- |

| 31. [kernel/boot/README.md](../../kernel/boot/README.md) / 新增 | 原无目录导读 → 逐文件职责、调用图、数据、参数、测试与阅读顺序。 | boot 中含长期服务，不能仅凭目录名整体回收。 | 便于导航及理解 .d 依赖文件与源码区别。 | [02 讲](02-architecture-and-headers.md)、[03 讲](03-entry-stack-and-bss.md) |
| 32. [kernel/boot/boot.h](../../kernel/boot/boot.h) / 新增 | 原没有统一启动数据契约 → 资源区间、CPU 状态、boot_info 和实际使用接口。 | 减少固件信息在公共内核中的隐式假设。 | 约束容量与数据布局；不再包含逻辑槽、DTB 搬迁和运行期重启接口。 | [04 讲](04-smp-and-publication.md)、[05 讲](05-fdt-and-physical-pages.md) |
| 33. [kernel/boot/clock.c](../../kernel/boot/clock.c) / 新增 | 原 ticks/clockintr 在 RV trap.c → 公共每核 deadline 与 elapsed/ticks 累计。 | LA 也需要一致的时钟语义，主核可能非零。 | 实际主核推进全局 ticks，保持 100 ms 量子，延迟按经过间隔累计。 | [08 讲](08-interrupts-and-time.md) |
| 34. [kernel/boot/fault.c](../../kernel/boot/fault.c) / 新增 | 原无统一早期异常记录 → 每核异常栈、cause/PC/address 记录与有界输出。 | 早期异常不能依赖用户栈或常规打印锁。 | BOOT-FAULT 能定位启动错误；记录位于 data.boot，栈不被普通 BSS 清零。 | [03 讲](03-entry-stack-and-bss.md) |
| 35. [kernel/boot/fdt.c](../../kernel/boot/fdt.c) / 新增 | 原没有该有界解析器 → FDT block/属性/区间校验及 RAM/CPU/console/PLIC/initrd 提取。 | 固件交接信息必须校验后再用于内存/路由。 | 无堆解析、超限失败；25 个 ASan/UBSan fixtures 通过。 | [05 讲](05-fdt-and-physical-pages.md) |
| 36. [kernel/boot/realtime.c](../../kernel/boot/realtime.c) / 新增 | 原 sysproc 直接读 RV goldfish → RV/LA RTC 初始化校准和计数器推进。 | LA RTC 来源不同，运行期无需反复解析日历。 | gettimeofday/clock_gettime 使用真实来源，失败返回错误。 | [08 讲](08-interrupts-and-time.md) |
| 37. [kernel/boot/runtime.c](../../kernel/boot/runtime.c) / 新增 | 原 main/start 固定 RV 假定 → DTB/资源校验、保留区、参数、CPU 启动门及单位换算。 | 两入口需要一致的资源与生命周期。 | 唯一公共交接，真实主核 ID，严格上线；共用 boot_clear_bss，资源只解析一次。 | [03 讲](03-entry-stack-and-bss.md)、[04 讲](04-smp-and-publication.md)、[05 讲](05-fdt-and-physical-pages.md) |
| 38. [kernel/boot/selftest.c](../../kernel/boot/selftest.c) / 新增 | 原无启动服务自检/微基准 → 资源、零页、DTB、时钟、IPI/fence、LA IRQ、timer/page。 | 启动基础机制需要可重复验证。 | 只在显式选择时运行；默认无后台诊断，不保留已退出的搬迁/重启自检。 | [13 讲](13-validation-and-design-boundaries.md) |
| 39. [kernel/boot/vm.c](../../kernel/boot/vm.c) / 新增 | 原 VM 激活固定 RV，缺双架构同步层 → 激活、TLB/指令同步和 LA 请求确认。 | 架构实现不同，但发布/确认/回收顺序必须统一。 | RV RFENCE、LA IPI ack；当前归属仍含运行期逻辑，不是独立 HAL。 | [06 讲](06-virtual-memory-and-page-tables.md)、[07 讲](07-tlb-reclamation-and-locks.md) |
| 40. [kernel/main.c](../../kernel/main.c) / 修改 | 原按 cpuid()==0 做 RV 全局初始化 → kernel_main 统一流程并按 boot_hartid 区分。 | OpenSBI 不保证主核 0，LA 需接入同一公共内核。 | 主核只初始化一次，次核仅本地准备，全部就绪后开放调度门。 | [04 讲](04-smp-and-publication.md) |

### A.4 公共内核、内存与设备平台（39 项）

| 编号与文件 / 类型 | 原来与现在 | 为什么修改 | 修改后的效果与边界 | 从哪一讲理解 |
| --- | --- | --- | --- | --- |

| 41. [kernel/bio.c](../../kernel/bio.c) / 修改 | 仅把 riscv.h 引用换为 arch.h，其余文件内容相同。 | 公共代码/用户辅助代码需要选择 RV 或 LA 机制，而非固定 RV 头。 | 原算法与业务逻辑不变；这项变更本身不代表独立压力/专项已运行。 | [02 讲](02-architecture-and-headers.md) |
| 42. [kernel/console.c](../../kernel/console.c) / 修改 | 仅把 riscv.h 引用换为 arch.h，其余文件内容相同。 | 公共代码/用户辅助代码需要选择 RV 或 LA 机制，而非固定 RV 头。 | 原算法与业务逻辑不变；这项变更本身不代表独立压力/专项已运行。 | [02 讲](02-architecture-and-headers.md) |
| 43. [kernel/exec.c](../../kernel/exec.c) / 修改 | RV machine/loader 和 1 页栈 → 架构 ELF/loader、Linux 64 KiB 栈、FP 清零及 mm/指令同步提交。 | 双架构 loader 与 exec 状态切换有不同需求。 | 静态/动态 ELF 可执行；保留真实 ELF/权限/范围校验，原生栈不变。 | [07 讲](07-tlb-reclamation-and-locks.md)、[10 讲](10-elf-syscalls-and-statx.md)、[11 讲](11-floating-point-context.md) |
| 44. [kernel/ext4_probe.c](../../kernel/ext4_probe.c) / 修改 | 仅把 riscv.h 引用换为 arch.h，其余文件内容相同。 | 公共代码/用户辅助代码需要选择 RV 或 LA 机制，而非固定 RV 头。 | 原算法与业务逻辑不变；这项变更本身不代表独立压力/专项已运行。 | [02 讲](02-architecture-and-headers.md) |
| 45. [kernel/file.c](../../kernel/file.c) / 修改 | 仅把 riscv.h 引用换为 arch.h，其余文件内容相同。 | 公共代码/用户辅助代码需要选择 RV 或 LA 机制，而非固定 RV 头。 | 原算法与业务逻辑不变；这项变更本身不代表独立压力/专项已运行。 | [02 讲](02-architecture-and-headers.md) |
| 46. [kernel/fs.c](../../kernel/fs.c) / 修改 | 仅把 riscv.h 引用换为 arch.h，其余文件内容相同。 | 公共代码/用户辅助代码需要选择 RV 或 LA 机制，而非固定 RV 头。 | 原算法与业务逻辑不变；这项变更本身不代表独立压力/专项已运行。 | [02 讲](02-architecture-and-headers.md) |
| 47. [kernel/irq.c](../../kernel/irq.c) / 新增 | 原设备按固定 IRQ 分支 → 每源最多 4 owner、启动期注册、上线冻结和分发。 | PCI INTx 可共享 IRQ，未注册源必须屏蔽。 | 仅开放已有 owner，避免运行期无界注册与堆分配。 | [08 讲](08-interrupts-and-time.md) |
| 48. [kernel/irq.h](../../kernel/irq.h) / 新增 | 原无 owner 公共头 → handler/context 注册、分发与平台控制器接口。 | 公共 trap 不应硬编码全部设备类型。 | 给当前 UART/块设备共享线提供窄接口。 | [08 讲](08-interrupts-and-time.md) |
| 49. [kernel/kalloc.c](../../kernel/kalloc.c) / 修改 | 固定区间 freelist 和默认填充 → RAM 减保留区、页归属、ZERO/DMA32/batch 和统计。 | 不能释放 DTB/固件，也需支持 LA 地址转换。 | 合法页分配/回收，有效批量接口；poison 变显式诊断，高阶页未实现。 | [05 讲](05-fdt-and-physical-pages.md)、[07 讲](07-tlb-reclamation-and-locks.md) |
| 50. [kernel/linux_fs.c](../../kernel/linux_fs.c) / 修改 | 仅把 riscv.h 引用换为 arch.h，其余文件内容相同。 | 公共代码/用户辅助代码需要选择 RV 或 LA 机制，而非固定 RV 头。 | 原算法与业务逻辑不变；这项变更本身不代表独立压力/专项已运行。 | [02 讲](02-architecture-and-headers.md) |
| 51. [kernel/log.c](../../kernel/log.c) / 修改 | 仅把 riscv.h 引用换为 arch.h，其余文件内容相同。 | 公共代码/用户辅助代码需要选择 RV 或 LA 机制，而非固定 RV 头。 | 原算法与业务逻辑不变；这项变更本身不代表独立压力/专项已运行。 | [02 讲](02-architecture-and-headers.md) |
| 52. [kernel/memlayout.h](../../kernel/memlayout.h) / 修改 | 固定 RV 地址/PHYSTOP → 架构 KERNBASE、平台资源变量、公共 guard/trampoline 布局。 | OpenSBI 占用低区，LA DMW/RTC 与 RV 不同。 | 分配不再靠 PHYSTOP 扩张；已知平台地址仍由对应契约提供。 | [05 讲](05-fdt-and-physical-pages.md)、[06 讲](06-virtual-memory-and-page-tables.md) |
| 53. [kernel/mm.c](../../kernel/mm.c) / 新增 | 原无地址空间同步层 → 调度进入/离开、代际失效、gather 完成后回收。 | 防止旧映射还可用时页已被归还。 | 持进程锁串行执行 mm；必须先确认失效再 kfree。 | [07 讲](07-tlb-reclamation-and-locks.md) |
| 54. [kernel/mm.h](../../kernel/mm.h) / 新增 | 原无 aspace/gather 数据结构 → root/active/generation/seen 和 32 页 gather。 | 页表失效与页回收需要显式状态。 | 当前 ASID=0，结构存在不等于已支持 ASID tag 或 CLONE_VM。 | [07 讲](07-tlb-reclamation-and-locks.md) |
| 55. [kernel/page.h](../../kernel/page.h) / 新增 | 原仅有 kalloc/kfree 声明体系 → 单页/批量分配标志、接口和统计定义。 | 调用者需要表达清零或 DMA32，而非重复隐含处理。 | 只保留现有可执行接口；不提供页缓存 drain 占位。 | [05 讲](05-fdt-and-physical-pages.md) |
| 56. [kernel/param.h](../../kernel/param.h) / 修改 | NCPU 固定 8、所有用户栈 1 页 → NCPU 可由画像覆盖，Linux 栈 16 页。 | LA 容量与动态 loader/libc 的栈需求不同。 | RV 8/LA 12 的容量分开；原生用户栈仍为 1 页。 | [04 讲](04-smp-and-publication.md)、[10 讲](10-elf-syscalls-and-statx.md) |
| 57. [kernel/pipe.c](../../kernel/pipe.c) / 修改 | 仅把 riscv.h 引用换为 arch.h，其余文件内容相同。 | 公共代码/用户辅助代码需要选择 RV 或 LA 机制，而非固定 RV 头。 | 原算法与业务逻辑不变；这项变更本身不代表独立压力/专项已运行。 | [02 讲](02-architecture-and-headers.md) |
| 58. [kernel/platform/loongarch/qemu/boot.c](../../kernel/platform/loongarch/qemu/boot.c) / 新增 | 原无 LA 平台启动后端 → direct-ELF 参数、IOCSR 次核/IPI、TCFG timer 和 GED 电源。 | 这些是当前 QEMU 实现细节，不应放入薄 start.c。 | 物理 0 命令行正确读取，次核无描述符，服务仍为静态直接调用。 | [03 讲](03-entry-stack-and-bss.md)、[04 讲](04-smp-and-publication.md)、[08 讲](08-interrupts-and-time.md) |
| 59. [kernel/platform/loongarch/qemu/irq.c](../../kernel/platform/loongarch/qemu/irq.c) / 新增 | 原只有 RV PLIC → IOCSR/ExtIOI/PCH 初始化、路由、claim/complete。 | LA 中断控制链不同。 | 路由到真实主核，父 pending 在 handler 前确认，避免新事件丢失。 | [08 讲](08-interrupts-and-time.md) |
| 60. [kernel/platform/loongarch/qemu/virtio.c](../../kernel/platform/loongarch/qemu/virtio.c) / 新增 | 原无 LA transport → ECAM/BAR/capability、VERSION_1、物理队列和 INTx。 | LA virt 的块设备呈现为 PCI。 | 两块盘可接入；范围有界，不提供 MSI-X 或任意平台 PCI 框架。 | [09 讲](09-virtio-and-dma.md) |
| 61. [kernel/platform/riscv/qemu/virtio.c](../../kernel/platform/riscv/qemu/virtio.c) / 新增 | 原 MMIO 代码散在两个磁盘驱动 → 集中探测/协商/队列/通知/复位。 | 避免原生盘与只读盘重复实现 transport。 | 支持平台默认 legacy 与本地 modern，保留设备写权限及容量检查。 | [09 讲](09-virtio-and-dma.md) |
| 62. [kernel/platform/virtio_transport.h](../../kernel/platform/virtio_transport.h) / 新增 | 原上层队列直接用 MMIO → 定义设备状态和窄 vt_* 函数。 | 分离队列语义与平台寄存器。 | 编译时恰选一份实现，没有每次 I/O 的平台搜索。 | [09 讲](09-virtio-and-dma.md) |
| 63. [kernel/plic.c](../../kernel/plic.c) / 修改 | 固定 hart*2 等 context/IRQ 假定 → 读取 boot_cpus 中真实 context 并开放已注册源。 | DTB 的 M/S context 序号不能由 CPU 数组下标猜测。 | 设备路由真实主核，支持非零 boot hart；LA 链接其平台控制器实现。 | [08 讲](08-interrupts-and-time.md) |
| 64. [kernel/printk.c](../../kernel/printk.c) / 修改 | 仅把 riscv.h 引用换为 arch.h，其余文件内容相同。 | 公共代码/用户辅助代码需要选择 RV 或 LA 机制，而非固定 RV 头。 | 原算法与业务逻辑不变；这项变更本身不代表独立压力/专项已运行。 | [02 讲](02-architecture-and-headers.md) |
| 65. [kernel/proc.c](../../kernel/proc.c) / 修改 | RV tp/wfi/用户返回及纯 pagetable 状态 → CPU 接口、idle/user-return、trapframe 清零与 mm enter/leave。 | LA 指令和取号不同，FP/地址空间需跟进程生命周期一致。 | 调度位置维护 mm active，避免新进程带旧 FP/寄存器残留。 | [04 讲](04-smp-and-publication.md)、[07 讲](07-tlb-reclamation-and-locks.md)、[11 讲](11-floating-point-context.md) |
| 66. [kernel/proc.h](../../kernel/proc.h) / 修改 | RV context/trapframe 直接定义于此 → 引入架构 context.h，proc 增加 aspace mm。 | 寄存器布局应归架构，进程要携带地址空间同步状态。 | 公共 proc/调度模型保留；GPR/FP 布局可按架构核对。 | [02 讲](02-architecture-and-headers.md)、[07 讲](07-tlb-reclamation-and-locks.md)、[11 讲](11-floating-point-context.md) |
| 67. [kernel/sleeplock.c](../../kernel/sleeplock.c) / 修改 | 仅把 riscv.h 引用换为 arch.h，其余文件内容相同。 | 公共代码/用户辅助代码需要选择 RV 或 LA 机制，而非固定 RV 头。 | 原算法与业务逻辑不变；这项变更本身不代表独立压力/专项已运行。 | [02 讲](02-architecture-and-headers.md)、[07 讲](07-tlb-reclamation-and-locks.md) |
| 68. [kernel/spinlock.c](../../kernel/spinlock.c) / 修改 | 自旋空循环且 push_off 直接 RV CSR → 自旋 poll 同步请求，关 IRQ 使用架构接口。 | 关中断持锁等待时远端 shootdown 也必须能得到确认。 | 降低锁/跨核同步互等风险，原 acquire/release 所有权语义保留。 | [07 讲](07-tlb-reclamation-and-locks.md) |
| 69. [kernel/syscall.c](../../kernel/syscall.c) / 修改 | Linux 分发表无 statx → 声明并登记真实实现，改用 arch.h。 | 将 syscall 号连到可调用实现。 | LA/RV 都能通过通用号访问 statx。 | [10 讲](10-elf-syscalls-and-statx.md) |
| 70. [kernel/syscall.h](../../kernel/syscall.h) / 修改 | 无 statx 号 → 增加 LINUX_SYS_statx=291。 | LA libc 需要该通用 Linux ABI 入口。 | 只新增实际实现的 syscall，不伪造其它缺失系统调用。 | [10 讲](10-elf-syscalls-and-statx.md) |
| 71. [kernel/sysfile.c](../../kernel/sysfile.c) / 修改 | fstat 内联填元数据 → 抽取 linux_file_stat 并新增路径/fd statx。 | 复用真实 ext4/原生 inode 信息，满足 LA libc。 | 检查布局、flags、缓冲和错误路径；不补齐 mount/长文件名等独立功能。 | [10 讲](10-elf-syscalls-and-statx.md) |
| 72. [kernel/sysproc.c](../../kernel/sysproc.c) / 修改 | RV RTC、固定 10 MHz 换算及 riscv64 uname → 公共时钟/RTC 与 ARCH_NAME。 | 两架构频率和墙钟设备不同。 | 时间和 uname 与实际架构一致，来源不可用时返回错误。 | [08 讲](08-interrupts-and-time.md)、[10 讲](10-elf-syscalls-and-statx.md) |
| 73. [kernel/trampoline.S](../../kernel/trampoline.S) / 修改 | 原主要保存 RV GPR → 增加 32 FP/FCSR 的保存恢复和对应状态设置。 | 用户程序在 syscall/抢占后必须保留完整标量 FP。 | 配合 FP 测试验证进程隔离；不包含向量状态。 | [11 讲](11-floating-point-context.md) |
| 74. [kernel/trap.c](../../kernel/trap.c) / 修改 | ticks/timer 与 UART/VirtIO 分支固定 RV → 公共 clock、IRQ owner、IPI 确认、架构返回。 | 时钟/设备逻辑要被 LA 复用，通知与 fence 需分开。 | RV 正式 trap 语义保留，正式本地 timer 在 trapinithart 接入。 | [08 讲](08-interrupts-and-time.md)、[11 讲](11-floating-point-context.md) |
| 75. [kernel/types.h](../../kernel/types.h) / 修改 | 无 include guard → 增加 WHU_TYPES_H 保护。 | 新架构/公共头组合会重复包含 types。 | 避免重复定义，不改变基础整数类型宽度。 | [02 讲](02-architecture-and-headers.md) |
| 76. [kernel/uart.c](../../kernel/uart.c) / 修改 | 仅把 riscv.h 引用换为 arch.h，其余文件内容相同。 | 公共代码/用户辅助代码需要选择 RV 或 LA 机制，而非固定 RV 头。 | 原算法与业务逻辑不变；这项变更本身不代表独立压力/专项已运行。 | [02 讲](02-architecture-and-headers.md) |
| 77. [kernel/virtio_disk.c](../../kernel/virtio_disk.c) / 修改 | 直接 RV MMIO 配置/通知/ack → vt_* transport、IRQ owner 和显式 DMA PA。 | LA 使用 PCI，不应复制上层块队列。 | 复用原异步读写队列，两种平台链接不同 transport。 | [09 讲](09-virtio-and-dma.md) |
| 78. [kernel/virtio_ro.c](../../kernel/virtio_ro.c) / 修改 | RV 第二盘 MMIO 和固定计数超时 → transport、RO IRQ ack、DMA PA、按频率算超时。 | 官方盘保护和 LA PCI 接入需要同一只读语义。 | 保留 RO/容量/完成检查与复位；没有第二盘仍可原生启动。 | [09 讲](09-virtio-and-dma.md) |
| 79. [kernel/vm.c](../../kernel/vm.c) / 修改 | 固定 RV 三层/编码/恒等地址与逐页遍历 → 架构 PTE/PA-KVA、真实 RAM、walk_span 与 gather。 | LA 四级和 DMW 不同，lazy 巨大空洞不能逐页扫描。 | 复用公共 VM，减少空洞扫描；解除映射遵守同步回收，不声称全内核 W^X。 | [06 讲](06-virtual-memory-and-page-tables.md)、[07 讲](07-tlb-reclamation-and-locks.md) |

### A.5 构建/运行/测试脚本（21 项）

| 编号与文件 / 类型 | 原来与现在 | 为什么修改 | 修改后的效果与边界 | 从哪一讲理解 |
| --- | --- | --- | --- | --- |

| 80. [scripts/basic-baseline.sh](../../scripts/basic-baseline.sh) / 修改 | 只构建 RV 根目录目标、直接 docker/python3 → WHU_PROFILE、新产物、脚本快照和 venv。 | 构建布局变化，运行器需要知道实际画像。 | 保留旧入口用途；此次主要验收使用 docker-basic.sh，不把更新旧脚本当执行证据。 | [12 讲](12-build-and-docker.md)、[13 讲](13-validation-and-design-boundaries.md) |
| 81. [scripts/basic-runner.py](../../scripts/basic-runner.py) / 修改 | 独立 RV runner 实现 → 转调 scripts/boot/basic.py，默认补 RV profile。 | 消除重复运行/校验代码。 | 旧调用有兼容入口；新 runner 的参数/日志成为实际口径。 | [12 讲](12-build-and-docker.md)、[13 讲](13-validation-and-design-boundaries.md) |
| 82. [scripts/basic_validate.py](../../scripts/basic_validate.py) / 修改 | uname 固定 riscv64 → validate 可传 machine，选择对应 uname 正则。 | LA 正确输出不能被 RV 文本条件误判。 | 其余保守输出校验保留，无 validator 仍是 unverified。 | [12 讲](12-build-and-docker.md)、[13 讲](13-validation-and-design-boundaries.md) |
| 83. [scripts/boot/basic-baseline.json](../../scripts/boot/basic-baseline.json) / 新增 | 原无固定身份基线 → 保存两画像盘散列及 64 项旧结果。 | 通过总数可能掩盖一项退步被另一项新增通过抵消。 | 比较原 54 个通过项；新盘必须明确更新基线，不能冒用旧结论。 | [12 讲](12-build-and-docker.md)、[13 讲](13-validation-and-design-boundaries.md) |
| 84. [scripts/boot/basic-compare.py](../../scripts/boot/basic-compare.py) / 新增 | 原仅总数底线 → 检查盘散列、测例身份、原通过项和 timeout/exec-failed。 | 必须逐项不回退。 | 生成 regression.json，明确丢失哪些通过项。 | [12 讲](12-build-and-docker.md)、[13 讲](13-validation-and-design-boundaries.md) |
| 85. [scripts/boot/basic.py](../../scripts/boot/basic.py) / 新增 | 原 RV basic runner → 双架构每项独立 QEMU，真实 ELF 输出/退出状态/validator。 | 两架构盘和 uname 不同，需要同一保守统计口径。 | 每架构完整执行 64 项；失败和未验证不计通过。 | [12 讲](12-build-and-docker.md)、[13 讲](13-validation-and-design-boundaries.md) |
| 86. [scripts/boot/binary-check.py](../../scripts/boot/binary-check.py) / 新增 | 原无链接产物检查 → ELF 段、无 M CSR/mret、栈/BSS 隔离与向量对齐。 | 入口改 C 清零后仍须证明正在使用的栈不会被清掉。 | 检查实际地址/大小；与客体 smoke 互补。 | [03 讲](03-entry-stack-and-bss.md)、[13 讲](13-validation-and-design-boundaries.md) |
| 87. [scripts/boot/build-check.py](../../scripts/boot/build-check.py) / 新增 | 原无双画像隔离检查 → 并发构建、登记产物、mtime 增量、诊断开关散列往返。 | 防止混架构对象或错误配置缓存。 | 各画像 35 个登记产物；不把对象数量当测例数。 | [12 讲](12-build-and-docker.md)、[13 讲](13-validation-and-design-boundaries.md) |
| 88. [scripts/boot/docker-basic.sh](../../scripts/boot/docker-basic.sh) / 新增 | 原无此双架构官方盘包装 → 私有源码快照、只读盘/卷、前后哈希与逐项比较。 | WSL 路径与测试盘完整性需明确核对。 | 两架构均退出 0，但表示基线无回退，不表示 64 项全部通过。 | [12 讲](12-build-and-docker.md)、[13 讲](13-validation-and-design-boundaries.md) |
| 89. [scripts/boot/docker-smoke.sh](../../scripts/boot/docker-smoke.sh) / 新增 | 原无单画像快照 smoke 包装 → 镜像内独立构建和运行，回收日志。 | 单独诊断不要求跑全部矩阵。 | 可指定 CPU、bootargs 和用户命令；不依赖宿主 QEMU。 | [12 讲](12-build-and-docker.md)、[13 讲](13-validation-and-design-boundaries.md) |
| 90. [scripts/boot/fdt-probe.c](../../scripts/boot/fdt-probe.c) / 新增 | 原无 FDT host 探针 → 读取 fixture 调解析器并输出资源/错误/可用页。 | 解析器需脱离客体运行 sanitizer 和坏输入。 | 为 Python fixture runner 提供真实 C 执行入口。 | [05 讲](05-fdt-and-physical-pages.md)、[13 讲](13-validation-and-design-boundaries.md) |
| 91. [scripts/boot/fdt-test.py](../../scripts/boot/fdt-test.py) / 新增 | 原无这些 fixtures → 构造合法/非法 FDT，ASan/UBSan 编译并检查 25 项。 | 边界、保留区、console/CPU 等不宜只靠正常 QEMU 启动覆盖。 | 稀疏输入解析可通过，但启动层另外拒绝不支持拓扑。 | [05 讲](05-fdt-and-physical-pages.md)、[13 讲](13-validation-and-design-boundaries.md) |
| 92. [scripts/boot/negative.py](../../scripts/boot/negative.py) / 新增 | 原无这组契约失败测试 → 电源/早期异常/严格超时/退出参数/容量/Sstc/坏资源。 | 简化也必须覆盖真实失败与迟到隔离。 | 故障/电源汇总组通过；坏 DTB 来自真实 QEMU，缺资源不是任意错误就算 PASS。 | [13 讲](13-validation-and-design-boundaries.md) |
| 93. [scripts/boot/perf.py](../../scripts/boot/perf.py) / 新增 | 原无重复 timer/page/syscall 统计 → 配置各 7 次、原样本及 median/min/max。 | 不能拿最快单次或代码行数声称提速。 | 只支持当前 QEMU 组件结论，不是官方 lmbench/UnixBench。 | [13 讲](13-validation-and-design-boundaries.md) |
| 94. [scripts/boot/smoke.py](../../scripts/boot/smoke.py) / 新增 | 原 runner 主要针对 RV → 按 run.conf 构造两 QEMU、检查 CPU/主核/服务和用户命令。 | 需要真实运行，不以启动请求或 ELF 编译成功代替 ONLINE/用户态。 | 记录实际命令、boot_hwid、mask 和结果；usertests -q 仅 quick 组。 | [12 讲](12-build-and-docker.md)、[13 讲](13-validation-and-design-boundaries.md) |
| 95. [scripts/build-matrix.sh](../../scripts/build-matrix.sh) / 修改 | 旧逐目标成功比例并编译两项 host ext4 → 源码快照中调用双画像 build-check。 | 新画像应验证隔离、增量和配置往返。 | 旧 pass_percent 输出退出；host ext4 编译覆盖不再附带，需独立执行。 | [12 讲](12-build-and-docker.md)、[13 讲](13-validation-and-design-boundaries.md) |
| 96. [scripts/docker-build.sh](../../scripts/docker-build.sh) / 修改 | docker 命令固定 → 支持 DOCKER_BIN 覆盖。 | WSL 可能必须调用 Windows docker.exe。 | 构建命令仍是 make 参数转发；该包装不等于私有快照完整回归。 | [12 讲](12-build-and-docker.md)、[13 讲](13-validation-and-design-boundaries.md) |
| 97. [scripts/docker-run.sh](../../scripts/docker-run.sh) / 修改 | 拒绝 LA、快照不含 mk/scripts → 接受双画像、带 profile 和完整构建输入。 | 交互运行要使用与 build 相同画像。 | Docker 可交互启动两架构；仍保护只读源码和官方盘挂载。 | [12 讲](12-build-and-docker.md)、[13 讲](13-validation-and-design-boundaries.md) |
| 98. [scripts/firmware-entry-test.py](../../scripts/firmware-entry-test.py) / 新增 | 原无这套汇总矩阵 → 组织构建/二进制/FDT/SMP/ABI/quick/negative/perf。 | 将已确认 Docker 契约变成可复现回归。 | 当前 18 个汇总组全部通过；不包含所有官方测试组。 | [13 讲](13-validation-and-design-boundaries.md) |
| 99. [scripts/firmware-entry-test.sh](../../scripts/firmware-entry-test.sh) / 新增 | 原无完整双架构 Docker 入口 → 流式快照、镜像 ID/source hash、运行并拷回日志。 | 验证不能混入宿主旧对象或工具链。 | 容器私有构建、清理、真实退出码和日志保存。 | [12 讲](12-build-and-docker.md)、[13 讲](13-validation-and-design-boundaries.md) |
| 100. [scripts/xv6-ro-build-switch-test.sh](../../scripts/xv6-ro-build-switch-test.sh) / 修改 | 旧 ext4_probe.o 路径 → 新 build/riscv-qemu 路径，补 mk/scripts 快照。 | 原对象位置已变化。 | 专项可指向新产物；当前验收未将该专项单列为通过。 | [12 讲](12-build-and-docker.md)、[13 讲](13-validation-and-design-boundaries.md) |

### A.6 用户程序、ABI 和测试汇编（17 项）

| 编号与文件 / 类型 | 原来与现在 | 为什么修改 | 修改后的效果与边界 | 从哪一讲理解 |
| --- | --- | --- | --- | --- |

| 101. [user/abi_test.c](../../user/abi_test.c) / 修改 | 硬编码 RV 寄存器名/ecall → 使用 syscall_arch.h。 | 同一 ABI 切换测试应能在 LA 编译执行。 | 两架构原生/Linux syscall 标记路径均有运行验证。 | [10 讲](10-elf-syscalls-and-statx.md) |
| 102. [user/basic_prep.S](../../user/basic_prep.S) / 修改 | 只有 RV 初始化辅助汇编 → 新增 LA 同等 syscall/返回序列。 | 官方 basic 准备工作不能依赖 RV 指令。 | 保持原辅助行为，双架构独立构建。 | [10 讲](10-elf-syscalls-and-statx.md) |
| 103. [user/bench.c](../../user/bench.c) / 新增 | 原无此微基准 → 100×1000 次 getpid、monotonic 测量和 batch p95。 | 验证真实 syscall 工作负载，避免只测启动代码。 | 输出原操作次数与时间；不等于官方性能套件。 | [13 讲](13-validation-and-design-boundaries.md) |
| 104. [user/dyninterp.S](../../user/dyninterp.S) / 修改 | 只有 RV 最小动态解释器 → 增加 LA 初始栈/auxv/入口跳转逻辑。 | 动态 ELF 用户入口需要实际可执行的对应 ISA。 | linux_dyn 能验证 LA 动态交接；不是新增完整动态链接器。 | [10 讲](10-elf-syscalls-and-statx.md) |
| 105. [user/dyninterp.ld](../../user/dyninterp.ld) / 修改 | 固定 OUTPUT_ARCH(riscv) 且 text 未显式对齐 → 去固定架构、text ALIGN(16)。 | 链接器由画像选择，LA 指令入口必须有正确对齐。 | 一个链接布局可被双工具链使用。 | [10 讲](10-elf-syscalls-and-statx.md) |
| 106. [user/dynmain.S](../../user/dynmain.S) / 修改 | 只有 RV 动态主程序 → 增加 LA 调用/退出汇编。 | 不能拿 RV 二进制证明 LA 用户态可运行。 | 两画像生成并运行各自动态测试程序。 | [10 讲](10-elf-syscalls-and-statx.md) |
| 107. [user/dynmain.ld](../../user/dynmain.ld) / 修改 | 固定 RV 输出架构 → 去固定架构、text ALIGN(16)。 | 与 LA 动态程序及解释器布局匹配。 | 保留 PT_INTERP/动态测试用途。 | [10 讲](10-elf-syscalls-and-statx.md) |
| 108. [user/fp_test.c](../../user/fp_test.c) / 新增 | 原无 FP 隔离压力程序 → 父子模式、syscall/抢占、fork/exec 检查。 | 保存代码存在不代表浮点状态真的隔离。 | 两架构运行通过；仅覆盖标量 FP，不覆盖向量。 | [11 讲](11-floating-point-context.md) |
| 109. [user/fpstate.S](../../user/fpstate.S) / 新增 | 原无 FP 模式种子/核对汇编 → 各架构写读 32 FP 和控制状态。 | C 编译器无法稳定保留特定全寄存器模式作为测试条件。 | 为 fp_test 提供可重复检查，包含 LA FCC。 | [11 讲](11-floating-point-context.md) |
| 110. [user/grind.c](../../user/grind.c) / 修改 | 仅把 riscv.h 引用换为 arch.h，其余文件内容相同。 | 公共代码/用户辅助代码需要选择 RV 或 LA 机制，而非固定 RV 头。 | 原算法与业务逻辑不变；这项变更本身不代表独立压力/专项已运行。 | [02 讲](02-architecture-and-headers.md) |
| 111. [user/linux_elf.c](../../user/linux_elf.c) / 修改 | RV 静态 Linux 初始栈/auxv 测试 → 双架构入口、syscall 宏及 statx 正反向校验。 | 用户入口与真实 LA libc 元数据需求都需覆盖。 | 验证路径/fd、无效缓冲/flags/文件；不能只凭返回码判断 ABI 完整。 | [10 讲](10-elf-syscalls-and-statx.md) |
| 112. [user/linux_probe.c](../../user/linux_probe.c) / 修改 | 直接 RV ecall → 通用寄存器/指令宏。 | 同一探针需能构建为 LA 程序。 | 两架构可编译；当前验收未将其作为独立用户命令执行。 | [10 讲](10-elf-syscalls-and-statx.md) |
| 113. [user/syscall_arch.h](../../user/syscall_arch.h) / 新增 | 原无该用户侧公共头 → UREG/USER_SYSCALL 选择寄存器拼写和指令。 | 多个 ABI 探针/基准不应重复硬编码 RV。 | 只做编译期选择，无运行期分派。 | [10 讲](10-elf-syscalls-and-statx.md) |
| 114. [user/ulib.c](../../user/ulib.c) / 修改 | 仅把 riscv.h 引用换为 arch.h，其余文件内容相同。 | 公共代码/用户辅助代码需要选择 RV 或 LA 机制，而非固定 RV 头。 | 原算法与业务逻辑不变；这项变更本身不代表独立压力/专项已运行。 | [02 讲](02-architecture-and-headers.md) |
| 115. [user/user.ld](../../user/user.ld) / 修改 | 固定 RV OUTPUT_ARCH → ENTRY(main)，架构由实际链接器选择。 | 共享原生用户链接布局不能锁定 RV。 | 保持 main 为原生入口，各画像产出正确 ELF machine。 | [10 讲](10-elf-syscalls-and-statx.md) |
| 116. [user/usertests.c](../../user/usertests.c) / 修改 | 仅把 riscv.h 引用换为 arch.h，其余文件内容相同。 | 公共代码/用户辅助代码需要选择 RV 或 LA 机制，而非固定 RV 头。 | 原算法与业务逻辑不变；这项变更本身不代表独立压力/专项已运行。 | [02 讲](02-architecture-and-headers.md)、[13 讲](13-validation-and-design-boundaries.md) |
| 117. [user/usys.pl](../../user/usys.pl) / 修改 | 总是生成 RV stub → 按 arch 生成 RV ecall 或 LA syscall 0/jirl。 | 原生用户库的所有系统调用都要有对应指令。 | 同一用户 C 程序可静态生成不同架构入口。 | [10 讲](10-elf-syscalls-and-statx.md) |

### A.7 最终文档、决策与验收记录

| 文件 | 原来与现在 | 作用 |
| --- | --- | --- |
| [ADR 0005](../adr/0005-firmware-dual-architecture-entry.md) | 原无统一决策 → 记录 OpenSBI、双架构、薄入口和 Docker/QEMU 边界 | 说明为什么选择当前结构及其后果 |
| [入口总览](../spec/firmware-dual-entry.md) | 单 RV 状态 → 按模块对照双架构最终状态 | 提供启动图、F7LY 适配关系和源码导航 |
| [固件与启动契约](../spec/boot-firmware-contract.md) | 分散的入口假设 → 一份当前契约 | 固定参数、资源、CPU、同步、IRQ、ABI 与性能边界 |
| [指令映射](../spec/architecture-instruction-map.md) | 公共名曾偏向 RV → 公共操作到 RV/LA 指令的对照 | 防止把 LA 操作误解成 RV CSR/PLIC |
| [验收记录](../spec/firmware-dual-entry-validation.md) | 原无双架构证据 → 固定环境、结果、日志和未测范围 | 区分实际通过、失败和未验证 |
| [basic 兼容性](../spec/basic-compatibility.md) | 主要描述 RV → 双架构逐项结果 | 说明当前 60/64 的真实含义、原通过保护与剩余 ABI 缺口 |
| [测试资源清单](../spec/test-inventory.md) | 只有部分盘内枚举 → 双架构资源散列和执行入口 | 区分镜像完整性、盘内存在与内核运行 |
| [本讲义目录](README.md) | 原无新手导读 → 14 讲及 SVG 图 | 用前后对比、例子和源码链接解释最终实现 |

## 4. 如何把索引和真正代码连起来

以 `kernel/vm.c` 为例：先在第 06 讲理解“页表项存 PA、内核用 KVA 访问”；
再在源码里找到 `pa_to_kva(PTE2PA(*pte))`；最后到第 07 讲看 `uvmunmap` 怎样加入 gather。
同一文件同时承担多个相关机制，不能只读第一处 include 就结束。

以 `kernel/sleeplock.c` 为例：第 02 讲给出完整等待思路，Git diff 只有头文件替换；
因此本次并没有改写 sleep/wakeup 协议。也不能据此推断所有锁文件都没有行为变化。

上表只列最终保留的长期文档；方案迭代材料没有进入当前设计文档集合。

## 5. 本表没说“全部测试都跑过”

文件修改、测试入口存在、测试实际执行、用例输出验证通过，是四个不同事实。
各行的边界描述仍然有效，例如改了 `grind.c` 的 include，不代表当前验收单列运行了 grind 压力。
统一的实际结果、剩余失败和未运行组见 [第 13 讲](13-validation-and-design-boundaries.md)。
