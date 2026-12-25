# 固件、启动数据与双架构运行契约

本文是当前实现的技术契约，关联
[ADR 0005](../adr/0005-firmware-dual-architecture-entry.md)和
[入口总览](firmware-dual-entry.md)。

## 1. 入口与早期异常

- RV `_entry` 以 S 态接收 a0=hartid、a1=DTB，链接在 `0x80200000`；
  `_secondary_entry` 由 HSM 进入。内核不得包含 M 态 CSR 或 `mret`。
- LA 内核 VA=`0x9000000000200000`、PA=`0x200000`；入口建立 uncached DMW0
  与 cached DMW1。使用 QEMU direct-ELF，DTB PA=`0x100000`；已验证 10.0.2 的
  原有多核矩阵及 9.2.1 的单核平台提交配置。
  a1 是物理命令行地址而不是 argv，地址 0 也可能有效。
- `entry.S` 在取栈前检查硬件 ID `< NCPU`，按 ID 选择 8 KiB 启动栈；越界走
  无栈串口诊断。`start.c` 安装正式早期向量，只有主核调用 `boot_clear_bss()`。
  `.bss.stack` 与每核 2 KiB 早期异常栈不在普通 BSS 清零区间。
- OpenSBI HSM 或 LA QEMU slave boot ROM 保证唯一冷入口。链接器拒绝构造函数；
  早期异常切换独立栈、有界输出 CPU/cause/PC/address，嵌套异常停驻。

源码：`kernel/arch/*/{entry.S,start.c,bootvec.S,kernel.ld}`、
`kernel/boot/{runtime.c,fault.c}`。

## 2. 启动数据和 FDT 所有权

`boot_info` 保存 DTB 物理地址、规范化资源、CPU 数、时钟和启动选项；
`boot_cpus[id]` 保存每个硬件 CPU 的状态、PLIC context、timer 和统计；
`boot_hartid` 独立保存固件选择的主核。

`fdt.c` 无堆分配，校验 header、block 边界/重叠/终止、字符串、节点深度、
重复关键属性、cells 和整数溢出；解析 RAM、reservation map、reserved-memory、
CPU/status、timebase、initrd、bootargs、stdout/alias、MMIO 和 PLIC context。
限额为 DTB 1 MiB、深度 32、RAM 32 段、保留区 128 段、CPU 64 个；画像容量
另限制 RV 8、LA 12。超限失败，不能静默截断。

原 DTB 在固件地址永久保留，启动只解析一次；没有复制、搬迁、借用计数或释放
接口。`dtb.relocate`、未知 `sync.backend` 等退出配置明确失败。资源在启动次核前
通过 release/acquire 的 `core_ready` 发布。

`/chosen/rng-seed` 是固定 QEMU 画像提供的 32 字节二进制种子，仅接收根级 chosen
的直接属性；错误长度和重复种子拒绝，缺失以零偏移表示。解析器只保留经过边界检查的
相对偏移；runtime 在 RAM、重叠和保留区检查之后初始化 exec 专用 ChaCha20 状态，
用 volatile 写擦除原 DTB 中的种子并清零偏移，然后才进入内核主初始化和启动次核。
不复制 DTB，也不保留额外原始种子。缺失种子允许原生启动，标准 Linux exec 明确
失败；生成器与初始栈边界见[ELF 契约](linux-dynamic-elf.md)。

## 3. RAM 与页分配

可分配页是页对齐后的真实 RAM 减去固件低区、内核 LOAD/BSS/全部栈、FDT、
initrd、固件保留区与分配器元数据。内核、DTB、initrd 的非法重叠在建 freelist 前拒绝。
`kinit()` 完成区间减法后，在最大可用区间预留紧凑的页引用数组。数组只为 RAM 页计数，
物理地址之间的保留洞不占条目。

`page_alloc()` 当前只支持 order 0 与 `PAGE_ZERO|PAGE_DMA32`；高阶或未知 flag
返回 `-95`，OOM 返回 `-12`。批量接口一次取得全局锁并在锁外清零。
分配取得一个引用，`page_get()` 为已持有的物理页增持。
`kfree()` 核对地址与区间后减持，最后一个引用归还空闲链表。
批量归还接口接收独占页。页表撤销路径在旧翻译失效后减持。
`PAGE_POISON` 和性能统计均为显式诊断开关，默认不增加热路径输出。

## 4. 固件服务、时钟和电源

RISC-V `sbi_ecall(eid,fid,a0..a5)` 保留六参数、有符号 error、a0/a1 输出和
memory clobber。BASE v0.2+ 必需；当前封装 TIME、IPI、RFENCE、HSM start/status
及 SRST。RV 始终要求 RFENCE，多核还要求 IPI/HSM；缺失能力直接失败。
无调用者的 DBCN、HSM stop/suspend 不提供占位接口。

每个 RV CPU 在 IRQ 关闭和早期异常兜底下探测 Sstc；auto 优先写 `stimecmp`，
不可用时使用 SBI TIME，显式强制不可用后端会失败。LA 从 CPUCFG4/5 获得恒定
频率并使用 TCFG/TICLR。两架构均使用绝对 deadline，100 ms 调度量子不因性能
比较而改变。RV 墙钟来自 goldfish RTC，LA 来自 LS7A TOY。

## 5. CPU 生命周期与同步

CPU ID 必须连续为 `0..cpu_count-1`。RV 用内核 `tp`，LA 从 CPUID CSR 取号；
用户 `tp` 始终可作为 TLS，不能用作 CPU ID。主核可以不是 0。

状态只有 OFFLINE、REQUESTED、ENTERED、ONLINE。主核完成公共初始化后发布
`core_ready`，用 HSM/IOCSR 启动次核；次核完成本地 VM/trap/timer/IRQ 后发布
ONLINE。主核等待全部 CPU，运行可选自检，再用单向调度门释放所有 scheduler。
正常上线超时 30 秒；失败将调度门锁定为失败，迟到 CPU 只能停驻。

RV 的远端 TLB/I-cache 同步使用 SBI RFENCE，普通 IPI 不附带隐式 TLB flush。
LA 使用 IOCSR IPI 与 sequence/ack 邮箱；接收者不取得 mm/进程/分配锁，等待
路径主动 poll，避免 IRQ 关闭或持锁时互等。`arch_tlb_flush_local_all()` 只影响
本 CPU；跨 CPU 和范围语义属于 `arch_tlb_flush()`。

当前拒绝 CLONE_VM，因此同一用户 mm 只在一个 CPU 执行。`aspace` 的 generation/
seen 处理迁移后的本地失效；共享内核根向 online CPU 同步。删除映射时先发布
PTE，再完成本地/远端失效，最后由 gather 释放物理页。

## 6. 页表、异常与浮点上下文

RV 使用 Sv39；PTE leaf 显式设置 A 和必要的 D。LA 使用四级 4 KiB 页表、
`MAXVA=1<<46`、ASID=0、PGDL/PGDH 与 TLB refill。公共 R/W/X 是软件权限表达，
架构头分别编码真实 PTE；不得把 RV 位直接写入 LA PTE。

LA trap 只读取一次 ESTAT 快照。ECODE=0 表示异步中断，即使 pending 已撤销也
安全返回；非零 ECODE 始终按同步异常处理，不能被同时到达的 IRQ 吞掉。两架构
trapframe 保存用户 GPR、32 个标量 FP 寄存器和 FCSR，LA 另保存 FCC；fork、
抢占、syscall 与 exec 必须保持进程间状态隔离。当前不支持 RVV/LSX/LASX。

## 7. IRQ、VirtIO 与 DMA

`irq_register()` 在启动阶段登记 owner，每个 source 最多 4 个；控制器只开放
已有 owner 的源。RV 使用 PLIC 与 legacy/modern VirtIO MMIO；LA 使用 ExtIOI/PCH PIC
及 PCI INTx。LA 父中断在 dispatch 前确认，以免完成路径误清新事件。

`kernel/platform/virtio_transport.h` 隔离两种传输；公共块驱动保留异步原生
队列与独立只读队列。所有 DMA 地址执行 KVA→PA；只读、容量、完成长度、请求 ID、
status 与超时错误不得被吞掉。官方盘后端只发送读请求，但允许设备未声明 RO；
可写原生后端仍拒绝 RO 设备。本地测试用只读源卷和 QEMU snapshot 保护官方盘。
平台提交模式的磁盘顺序及 MMIO 1/2 约定见[平台提交契约](platform-submission.md)。

## 8. 用户 ABI、ELF 与构建

生成脚本按架构选择 syscall 指令；ELF machine 严格检查 RV=243、LA=258。
标准 Linux ELF 获得 argc/argv/envp/auxv，默认预留 512 KiB 用户栈并保留 guard。
栈页按需提交，原生 xv6 仍使用一页栈。[初始栈契约](linux-dynamic-elf.md#初始栈与事务)
解释器别名只对官方盘的已知路径精确映射。LA libc 的 statx 使用真实 inode/ext4
元数据并验证 path/fd/flags/error，不代表实现完整 Linux VFS。

`mk/platform/*.mk` 在编译期选择唯一实现。对象、用户程序、kernel.elf、配置戳、
镜像和 `run.conf` 在日常模式位于 `build/<profile>/`；跨画像不共享可写对象。
`make all` 使用隔离的 `build/submission/<profile>/`，导出平台要求的根目录 ELF
及辅助盘；该模式自动运行 basic 并关机。默认镜像名
由用户输入、头文件、工具参数和 mkfs 输入散列决定，已存在镜像不被截断；`clean`
保留镜像和日志。

## 9. 效率边界与后续接口

已启用的运行期机制包括 Sstc、缓存后的时钟/资源、稀疏页表遍历、32 页 gather、
批量页分配以及只通知相关 online CPU 的同步。ASID 标签、每 CPU 页缓存、懒 FP、
tickless、更大 gather 和块队列合并尚未实现；未来可沿 `arch_timer_*`、`aspace_*`、
`tlb_gather_*`、`page_batch_*` 和 transport 接口替换，并必须补充正确性压力与
同条件 A/B 结果。QEMU TCG 数据不能外推为实机或整个 OS 的性能结论。

双架构实际指令见[接口与指令映射](architecture-instruction-map.md)，复现命令和
实测边界见[验收记录](firmware-dual-entry-validation.md)。
