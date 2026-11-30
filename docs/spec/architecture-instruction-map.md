# 双架构接口与指令映射

本文对应当前实现，方便从公共 C 接口找到 RISC-V / LoongArch 的硬件操作。
关联 [固件与内核契约](boot-firmware-contract.md)和
[ADR 0005](../adr/0005-firmware-dual-architecture-entry.md)。入门背景见
[第 02 讲](../lecture/02-architecture-and-headers.md)。

## 1. 命名规则与前后对照

公共名称表达“需要完成什么操作”；架构内部保留真实寄存器和指令名称。
`intr_on()`、`r_sp()` 等名称能表达两种架构共有的含义，继续保留 xv6 的简洁风格。

| 原接口 | 当前接口 | 含义与改名原因 |
| --- | --- | --- |
| `sfence_vma()` | `arch_tlb_flush_local_all()` | 当前 CPU 全量 TLB 失效；公共名称不再借用 RV 指令名 |
| `plicinit()` | `irq_init()` | 公共 IRQ 初始化；LA 控制器不是 PLIC |
| `plicinithart()` | `platform_irq_init_cpu()` | 平台控制器的每 CPU 初始化；不把所有 CPU 都称为 RV hart |
| `plic_claim()` | `platform_irq_claim()` | 获取待处理外部中断源，细节由平台决定 |
| `plic_complete()` | `platform_irq_complete()` | 完成本次外部中断处理，细节由平台决定 |

这些公共名称只改变名称、声明归属及调用位置，不改变指令、控制器访问顺序或同步算法。
没有保留旧名称别名，也没有引入运行期函数表或独立 HAL。
RV 后端文件仍叫 `kernel/plic.c`，因为该文件操作的硬件确实是 PLIC。

```text
公共调用者：arch_tlb_flush_local_all()
                      │ 编译时选择
           ┌──────────┴──────────┐
           ▼                     ▼
       RISC-V                LoongArch
 sfence.vma zero, zero   invtlb 0x0, $zero, $zero
```

表中的指令是汇编源码；`mv`、`move` 等还可能是汇编伪指令，最终由工具链编码。
一个 C 接口可能对应多条指令、一次固件调用或一组设备访问，不能把每一行都理解成单指令替换。

## 2. 中断、寄存器与本地屏障

实现位置：[RV cpu.h](../../kernel/arch/riscv/cpu.h)、[LA cpu.h](../../kernel/arch/loongarch/cpu.h)。

| 公共接口 | RISC-V 实际操作 | LoongArch 实际操作 | 调用者应理解的含义 |
| --- | --- | --- | --- |
| `intr_on()` | `csrs sstatus, mask`，设置 SIE | `csrrd` / `csrwr CRMD`，设置 IE | 开启当前 CPU 的可屏蔽中断 |
| `intr_off()` | `csrc sstatus, mask`，清除 SIE | `csrrd` / `csrwr CRMD`，清除 IE | 关闭当前 CPU 的可屏蔽中断 |
| `intr_get()` | `csrr sstatus`，检查 SIE | `csrrd CRMD`，检查 IE | 查询当前 CPU 的中断使能状态 |
| `arch_irq_save()` | `csrrc` 读取原 sstatus 并清除 SIE | `csrxchg` 读取原 CRMD 并清除 IE | 在一次 CSR 操作中保存旧中断使能状态并关中断，返回旧状态的 0/1 |
| `r_sp()` | `mv ..., sp` | `move ..., $sp` | 读取当前栈指针 |
| `r_tp()` / `w_tp()` | `mv` 读写 `tp` | `move` 读写 `$tp` | 读写线程指针寄存器；其中保存什么由当前上下文决定 |
| `r_ra()` | `mv ..., ra` | `move ..., $ra` | 读取返回地址寄存器 |
| `r_time()` | `csrr ..., time` | `rdtime.d ..., $zero` | 读取计数器，返回 tick，不能直接当纳秒 |
| `io_fence()` | `fence iorw, iorw` | `dbar 0` | 按当前后端规则约束数据 / I/O 访问顺序 |
| `arch_tlb_flush_local_all()` | `sfence.vma zero, zero` | `invtlb 0x0, $zero, $zero` | 失效当前 CPU 的全部 TLB 翻译；不会通知其他 CPU |
| `icache_fence()` | `fence.i` | `ibar 0` | 当前 CPU 的指令同步，不是跨 CPU 同步 |

同一行对应相同的内核用途，不代表两种指令的全部架构语义相同。
例如 RV 的 `sfence.vma` 还规定地址翻译相关的访存排序；LA 的 `invtlb` 是 TLB 失效指令，
所需的数据发布顺序由调用流程中的屏障保证。`memory` clobber 约束编译器重排，
不能替代硬件屏障，也不能让其他 CPU 自动执行失效操作。

`r_time()` 的频率通过 `clock_frequency()` 获取。`clock_ticks_to_ns()` 负责转换，
不能假设 RV 与 LA 每个 tick 的时长一样。

内核取 CPU ID 使用 `boot_cpu_id()`：RV 内核上下文读取 `tp`；LA 读取 `CSR_CPUID`。
LA 用户态的 `tp` 属于 TLS，因此 `r_tp()` 不能被当成通用 CPU ID 接口。

Linux raw clone 的ABI槽位也有实际区别：`LINUX_CLONE_CHILD_TID_ARG` 在RV为4、LA为3；
RV参数为flags/stack/parent_tid/tls/child_tid，LA为flags/stack/parent_tid/child_tid/tls。
`sys_linux_clone` 消费各架构cpu.h中的常量，其余独立mm算法共享，不能从同一调用号推断
参数槽位也完全相同。信号用户帧同样按真实架构GPR/FP布局转换，见[ABI契约](syscall-abi.md)。

## 3. 虚拟内存与跨 CPU 同步

实现位置：[boot/vm.c](../../kernel/boot/vm.c)、[mm.c](../../kernel/mm.c)。

| 公共接口 | RISC-V 后端 | LoongArch 后端 | 范围与注意事项 |
| --- | --- | --- | --- |
| `arch_vm_activate(root)` | 本地全量失效，`csrw satp`，再次本地失效 | `csrwr` 配置 PWCL/PWCH、STLBPS、TLBREHI、ASID、TLBRENTRY、PGDL/PGDH，再本地失效 | 当前 CPU 的页表使用准备，不是单纯把两个寄存器改成同名 |
| `arch_tlb_flush(root, va, size)` | 本地按范围执行 `sfence.vma`，通过 SBI RFENCE 确认其他在线 CPU | 本地 `invtlb`，通过邮箱和 IPI 确认其他在线 CPU | ASID 0 的通用同步，撤销和最终拆表均可使用 |
| `arch_tlb_flush_mask(mask, va, size)` | 同一本地失效，SBI RFENCE 等待指定远端 | 同一本地失效，邮箱和 IPI 等待指定远端 | COW 写保护和拆页在页表锁内取当前 mm 的 `user_active` 掩码，仅在非零时调用。两架构在切换到内核页表时执行本地失效，再清除用户活跃位 |
| `arch_icache_sync()` | 数据屏障、当前 CPU `fence.i`，通过 SBI RFENCE 同步其他在线 CPU | 数据屏障、当前 CPU `ibar 0`，通过邮箱 / IPI 同步其他在线 CPU | 指令修改发布与跨 CPU 确认 |
| `arch_tlb_poll()` | 检查 `sip` 中的软件中断并处理 IPI | 检查 ESTAT 中的 IPI，并轮询同步请求 | 在等待路径协助完成同步，不是直接广播 TLB 失效 |

尤其要区分下面两个接口：

```c
// 只处理当前 CPU，没有远端通知和确认。
arch_tlb_flush_local_all();

// 按虚拟地址范围失效，并等待其他在线 CPU。
arch_tlb_flush(root, va, size);
```

其他 CPU 可能仍持有旧翻译时，不能用前者替代后者后立刻回收物理页。
页面回收顺序见 [第 07 讲](../lecture/07-tlb-reclamation-and-locks.md)。

## 4. CSR 的职责对照，不是位编码对照

以下名称保留在架构内部，不为 LA 伪造 `r_sstatus()` 等 RV 寄存器访问函数。

| 用途 | RISC-V 寄存器 / 指令 | LoongArch 寄存器 / 指令 | 差别 |
| --- | --- | --- | --- |
| 当前状态与中断使能 | `sstatus`，`csrr` / `csrw` / `csrs` / `csrc` | `CRMD`，`csrrd` / `csrwr` / `csrxchg` | 状态字段与权限编码不同 |
| 异常前的部分状态 | `sstatus.SPP/SPIE` | `PRMD.PPLV/PIE` | LA 使用单独的 PRMD 保存相应状态 |
| 中断源使能 | `sie` | `ECFG` | 使能位位置不同，异常处理还需结合原因寄存器 |
| 中断待处理状态 | `sip` | `ESTAT.IS` | LA 的 ESTAT 同时包含异常原因字段 |
| 异常返回地址 | `sepc` | `ERA` | 都保存返回 PC，访问方式和寄存器编号不同 |
| 异常原因 | `scause` | `ESTAT.ECODE/ESUBCODE` | 数值不能直接互换，例如 syscall 原因分别为 8 和 11 |
| 异常相关地址 | `stval` | `BADV` | 有效含义取决于异常类型，不是每次都表示缺页地址 |
| 普通异常入口 | `stvec` | `EENTRY` | LA 还单独设置 TLBRENTRY、MERRENTRY 等入口 |
| 页表相关配置 | `satp` | `PGDL/PGDH`、`ASID`、`PWCL/PWCH` 等 | LA 将页表根、ASID 和页表遍历格式拆到多个 CSR |
| 正常异常返回 | `sret` | `ertn` | 在各自的汇编返回路径恢复执行状态 |

`csrr`、`csrw` 属于 RV 汇编写法；LA 对应写作 `csrrd`、`csrwr`。
这些只是操作形式的对照，不能据此照抄寄存器编号、权限位或异常原因数值。

## 5. 页表与地址辅助：有些内容没有专用指令

实现位置同样在两套 `cpu.h`。这些宏和内联 C 运算通常编译成移位、与、或等普通指令。

| 接口 / 常量 | RISC-V 当前实现 | LoongArch 当前实现 |
| --- | --- | --- |
| `PTLEVELS` | 3，Sv39 | 4，当前四级页表配置 |
| `PA2PTE()` / `PTE2PA()` | 在物理页地址与 PTE 的 PPN 编码之间移位 | 用 `PAMASK` 提取 / 保留页对齐物理地址字段 |
| `PTE_R` / `PTE_X` | 对应硬件原生 R / X 位 | 位 10 / 11 是软件权限标记，由 `pte_leaf()` 转成硬件 NR / NX 位 |
| `pte_leaf(pa, perm)` | 组合 PPN、权限、V / A，写页增加 D | 组合物理地址、V / P / MAT、权限，写页增加 D，并生成 NR / NX |
| `pte_reprotect(pte, rwx)` | 保留PPN；普通保护替换R/W/X/D；NONE保留R叶并清U，恢复仅认NONE标记 | 保留PA/MAT；普通保护替换软件R/W/X及D/NR/NX；NONE清用户PLV并保留合法叶，恢复仅认NONE标记 |
| `PTE_NONE` | bit8软件标记，区分驻留PROT_NONE与不可恢复guard | bit9软件标记；保持本架构页表编码，不复制RV原始位值 |
| `pte_is_leaf()` | 检查 R / W / X 位 | 检查 P 位 |
| `pte_is_user()` | 检查 U 位 | 检查 PLV 是否为用户级 |
| `kva_to_pa()` | 当前支持的内核 RAM 地址转换为恒等形式 | 去除当前 DMW 高地址别名部分 |
| `pa_to_kva()` | 当前支持的内核 RAM 地址转换为恒等形式 | 添加 `0x9000000000000000` cached DMW 别名 |

例如公共代码请求一个可读、可执行页：

```c
pte_t entry = pte_leaf(pa, PTE_R | PTE_X);
```

RV 直接设置硬件 R / X；LA 保留软件 R / X 标记，并清除硬件 NR（不可读）、NX（不可执行）。
公共名称表达权限请求，最终 PTE 的硬件编码由后端产生，不能跨架构复制原始 PTE 数值。
阶段10的NONE必须同时使硬件用户访问及内核copy拒绝，并由munmap/fork/统计保持驻留页
生命周期；具体契约和实测状态见[映射契约](linux-memory-mapping.md)与
[阶段10](../plans/README.md)。

LA 当前仅使用 4 KiB leaf。TLB refill 沿原四级目录 walker 找到叶表后，从 TLBRBADV
的 bits 20:13 计算偶数项偏移，完整读取偶 / 奇两个 64 位项并写入 TLBRELO0/1。
SAVE1 只在 refill 中暂存 t1，SAVE0 仍归 uservec；不改变 PA、PLV 或 MAT。
这避免已确认 QEMU 9.2.1 / 10.0.2 的 `ldpte` 裁切 NR/NX 高位。
这两版 QEMU 另外存在 PNX 异常投递递归，完整 NX 故障验收目前受环境阻塞，
详见[阶段 5 计划](../plans/README.md)，不以返回 0 代替执行故障证据。

## 6. 外部中断控制器：主要是设备访问

声明统一在 [irq.h](../../kernel/irq.h)；公共初始化在 [irq.c](../../kernel/irq.c)。
RV 控制器后端是 [plic.c](../../kernel/plic.c)，LA 后端是 [平台 irq.c](../../kernel/platform/loongarch/qemu/irq.c)。

| 当前接口 | RISC-V QEMU：PLIC | LoongArch QEMU：ExtIOI / PCH PIC |
| --- | --- | --- |
| `irq_init()` | 注册 UART owner，调用平台初始化并开放已注册中断源 | 同一公共流程，选择 LA 平台后端 |
| `platform_irq_init()` / `platform_irq_enable()` | 全局初始化无额外动作；开放中断源时写 PLIC priority / enable MMIO | 通过 IOCSR 与 PCH PIC MMIO 配置路由、使能及屏蔽 |
| `platform_irq_init_cpu()` | 写当前 CPU 的 PLIC enable / threshold MMIO | 当前控制器后端无额外每 CPU 操作；ECFG 等 CPU 设置由 trap / timer 初始化完成 |
| `platform_irq_claim()` | 读取当前 PLIC context 的 claim MMIO，取得 IRQ ID | `iocsrrd.d` 读取 pending，选中源后 `iocsrwr.d` 写 1 清除该 pending |
| `platform_irq_complete(irq)` | 将 IRQ ID 写回 PLIC complete MMIO | 执行 `io_fence()`；控制器 pending 已在 claim 阶段清除 |

LA 在分发 handler **之前**确认控制器 pending，这是现有实现为避免误清新事件而采用的顺序。
不能因为接口统一，就把它改成 RV 的“handler 之后写回 IRQ ID”。
两种后端均由设备 handler 处理设备本身的中断状态。

## 7. CPU 服务与定时器

| 接口 | RISC-V 当前实现 | LoongArch 当前实现 |
| --- | --- | --- |
| `arch_idle()` | `wfi` | `idle 0` |
| `arch_start_cpu()` | `ecall` 请求 SBI HSM hart start | `iocsrwr.d` 写 mailbox，再用 `iocsrwr.w` 启动目标 CPU |
| `arch_cpu_kick()` | `ecall` 请求 SBI IPI | `iocsrwr.w` 发送定向 IPI |
| `arch_timer_set_deadline()` | Sstc 可用时写 `stimecmp`（CSR `0x14d`）；否则 `ecall` 请求 SBI TIME | 用 `rdtime.d` 获取当前值，将截止时间转成相对间隔，再写 TICLR / TCFG |

源码：[RV sbi.c](../../kernel/arch/riscv/sbi.c)、[RV timer.c](../../kernel/arch/riscv/timer.c)、
[LA 平台 boot.c](../../kernel/platform/loongarch/qemu/boot.c)。RV 的 `ecall` 由 OpenSBI
代为完成固件服务；LA 的这些服务走当前平台的 CSR / IOCSR，不采用 RV SBI。

## 8. 验证方式

公共架构接口的验收使用 `zhouzhouyi/os-contest:20260510` 中的双架构工具链和 QEMU。
每个命令均在容器私有源码副本中重新构建，磁盘使用 QEMU snapshot：

```sh
bash scripts/boot/docker-smoke.sh riscv-qemu --cpus 4 \
  --bootargs boot.selftest=services \
  --commands 'abi_test,linux_p0,linux_static,linux_dyn,fp_test,usertests -q'
bash scripts/boot/docker-smoke.sh loongarch-qemu --cpus 4 \
  --bootargs boot.selftest=services \
  --commands 'abi_test,linux_p0,linux_static,linux_dyn,fp_test,usertests -q'
```

services 自检覆盖跨 CPU TLB / 指令同步与 IPI；用户测例覆盖异常返回、页表、
浮点上下文以及磁盘 IRQ 路径。此处列出的验收不等于重新运行官方 basic 盘或其他官方套件。

2026-11-12 实测结果：两架构均重新构建成功，启动与六项用户命令均通过。
实际 Docker 镜像 ID 为 `sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`。

| 画像 | CPU 数 | 结果 | 证据 |
| --- | --- | --- | --- |
| `riscv-qemu` | 4 | 7/7 分组通过；services、ABI/ELF/FP 与 quick 集合通过 | `logs/run/smoke-docker-riscv-qemu-nQDMz8jP` |
| `loongarch-qemu` | 4 | 7/7 分组通过；包含 spurious IRQ 分类自检 | `logs/run/smoke-docker-loongarch-qemu-BRpKmDfu` |

分组指启动和 `abi_test`、`linux_p0`、`linux_static`、`linux_dyn`、`fp_test`、`usertests -q`。
`usertests -q` 各自执行完整 quick 集合并输出 `ALL TESTS PASSED`，并非只运行其中一个子测例。
