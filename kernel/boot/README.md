# kernel/boot 目录说明

本文对应[最终入口决策](../../docs/adr/0005-firmware-dual-architecture-entry.md)和
[固件与启动契约](../../docs/spec/boot-firmware-contract.md)。本目录是两种架构
共享的启动协调层，也提供运行期时钟和页表同步；RISC-V 的 M 态由外部 OpenSBI 管理。

## 目录与文件

| 位置 | 职责 |
| --- | --- |
| `kernel/arch/<arch>/entry.S`、`start.c` | 安全建栈、本地寄存器状态和公共启动交接 |
| `kernel/boot/` | 解析资源、保留内存、协调上线、时钟和同步 |
| [kernel/main.c](../main.c) | 唯一公共初始化顺序，随后进入 scheduler |
| `kernel/platform/<arch>/qemu/` | QEMU 中断控制器和 VirtIO transport |

当前 boot 目录有 1 个头文件、7 个 C 文件：

| 文件 | 内容 | 使用阶段 |
| --- | --- | --- |
| [boot.h](boot.h) | 资源结构、容量、每核状态和公共接口 | 编译及运行期 |
| [runtime.c](runtime.c) | 资源校验/发布、CPU 上线门、参数、CPU 查询和时间换算 | 启动为主，查询持续使用 |
| [fdt.c](fdt.c) | 有界 FDT 解析、RAM/保留区/CPU/IRQ 资源整理 | 启动、解析器测试 |
| [fault.c](fault.c) | 每核早期异常栈、故障记录和串口报告 | 早期异常 |
| [vm.c](vm.c) | 页表激活、TLB/指令缓存同步、LA 跨核确认 | 启动及运行期 |
| [clock.c](clock.c) | 每核 deadline、全局 ticks 和中断累计 | 运行期 |
| [realtime.c](realtime.c) | RTC 校准后用恒定计数器推进 Unix 时间 | 初始化及运行期 |
| [selftest.c](selftest.c) | 显式自检、微基准、客体关机/重启 | 选择诊断时 |

当前直接永久保留原 DTB，不提供复制、借用计数和搬迁。
IDE 中的 `build/.../start.d` 是编译器生成的头文件依赖清单，不能作为启动源码修改。
实际架构源码位于 `kernel/arch/`，依赖产物位于 `build/<profile>/kernel/arch/`。

## 主核和次核的交接

OpenSBI HSM 或 LA QEMU slave boot ROM 保持其它核等待；只有一个主核进入冷入口。
主核先建栈，再由 `start.c` 调用公共 `boot_clear_bss()` 清普通 BSS 一次；全部栈段排除在清零区间之外。
硬件 ID 必须连续为 `0..cpu_count-1`，
每核按硬件 ID 直接取得 8 KiB 启动栈和 2 KiB 早期异常栈，取栈前检查容量。
不再进行内核冷启动选举，也不在汇编里搜索拓扑或解析 C 描述符。

```mermaid
flowchart TD
    A[主核 entry / start] --> B[boot_primary：解析、校验、保留资源]
    B --> C[kernel_main：公共初始化、主核 ONLINE]
    C --> D[发布 core_ready；启动次核]
    D --> E[等待全部 ONLINE；可选自检]
    E --> F[打印 scheduler-ready；释放调度门]
    F --> G[scheduler]
    D --> H[次核 entry / start]
    H --> I[boot_secondary：检查发布门及 CPU ID]
    I --> J[本地 VM / trap / timer / IRQ；ONLINE]
    J --> K[等待调度门]
    F -. 放行 .-> K
    K --> G
```

`core_ready` 用 release/acquire 发布公共资源。`scheduler_ready` 为 0 时等待，1 时放行，
-1 时表示启动失败。`boot_panic()` 将其标为失败，不能再开放；迟到核停驻。
普通次核上线超时为 30 秒；late-cpu 自检把一个非主核延迟 3 秒、超时设为 2 秒。

每核仅有 OFFLINE、REQUESTED、ENTERED、ONLINE 四种启动状态。主核 OFFLINE→ONLINE；
次核 REQUESTED→ENTERED→ONLINE；没有降级上线、启动代际、停核再启动或运行期热插拔协议。

`cpuid()` 就是硬件 ID：RV 从内核 tp 取号，LA 从 CPUID 取号；用户 tp 仍属于 TLS。
**主核 ID 由 `boot_hartid` 单独保存，可以非零。** 主核初始化、全局 ticks 和设备路由
都使用该 ID。FDT 节点顺序不影响 `boot_cpus[id]`；PLIC 使用原始 context，不能拿 CPU ID 替代。

## 数据与内存

| 类型/变量 | 含义 |
| --- | --- |
| `boot_range` | 左闭右开的物理区间 `[start,end)` |
| `boot_resources` | RAM、保留区、CPU、console/IRQ、initrd 和命令行 |
| `boot_info` | DTB 物理地址、资源、CPU 数、timer 和自检选项、LA 命令行 |
| `boot_cpus[id]` | 该硬件 CPU 的启动状态、PLIC context、timer 后端和统计 |
| `boot_online_mask` | 已上线的硬件 CPU 集合，bit 下标即硬件 ID |
| `boot_hartid` | 本次启动的主核硬件 ID |

FDT 校验 header、block、字符串、token、cells、深度、重复项、区间溢出和容量；
解析 RAM、reservation map/reserved-memory、CPU/status、timebase、initrd、console/alias
以及已消费的 MMIO/PLIC 信息。解析器能识别稀疏 CPU 输入，启动层随后明确拒绝。

限额：DTB 1 MiB、RAM 32 段、保留区 128 段、解析 CPU 64 个；画像容量 RV 8、LA 12。
`kinit()` 对真实 RAM 做区间减法，排除内核、全部栈、固件、DTB 和 initrd；不盲目释放到 PHYSTOP。
`kfree()` 检查页归属。访问 DTB、页表和 DMA 使用架构 PA/KVA 转换，不能混同 LA DMW 地址。

RV 接受 S 态 a0=hartid/a1=DTB；LA 仅接受 QEMU direct-ELF，固定 DTB PA=`0x100000`。
LA 的 a1 是物理命令行地址，当前为 0，**物理 0 有效**；复制有界字符串后才判断是否为空。
次核从 hartid/CPUID 取号，HSM opaque/LA mailbox1 为 0，不再传 CPU 对象地址。

## 同步与时钟

本目录 [vm.c](vm.c) 负责架构寄存器和跨核缓存状态；[kernel/vm.c](../vm.c) 负责公共
页表遍历、映射、复制和释放，[mm.c](../mm.c) 负责地址空间代际和 gather 回收。

- RV 固定 SBI RFENCE，连续硬件 ID 直接形成一个 mask；普通 IPI 只做通知和确认。
- LA 使用 IOCSR 请求/确认，接收方执行本地屏障、发布 ack，不取 mm/调度/分配锁。
  持锁关闭 IRQ 或等待调度门时主动 poll，避免互等。
- 顺序始终是 PTE 写入 → 全局发布屏障 → 必要失效/确认 → 回收页面。
- 当前无 CLONE_VM，同一用户 mm 只有一个执行 CPU；ASID=0 切换时仍必须刷新。
  删除的是未用的 ASID/页缓存占位接口，地址空间 active/generation 与 gather 保留。

RV 每核安全探测 Sstc，auto 优先直写 stimecmp，否则走 SBI TIME；LA 使用本地 TCFG/TICLR。
`clock.c` 的全局 ticks 由 `boot_hartid` 推进，量子仍为 100 ms，延迟按 elapsed 累计。
`realtime.c` 从 RV goldfish RTC / LA LS7A TOY 校准后按恒定计数器推进墙钟。

早期异常向量和无栈越界诊断位于 `arch/*/bootvec.S`；向量切换到本核异常栈，直接调用
`boot_fault()` 记录 CPU/cause/PC/address 并有界输出，嵌套异常直接停驻。
正常 trap 仍由架构代码处理；LA 保留单次 ESTAT 快照及 pending 撤销/同步异常分类修复。

## 诊断与验证

| 参数 | 行为 |
| --- | --- |
| `boot.selftest=services` | 资源/零页/DTB 保留/时钟/IPI/fence；RV BASE/HSM，LA IRQ 分类 |
| `boot.selftest=perf` | timer、单页/batch 分配微基准 |
| `boot.selftest=poweroff` / `reboot` | 仅关闭/重启 QEMU 客体 |
| `boot.selftest=early-fault` | 早期非法指令与异常报告 |
| `boot.selftest=late-cpu` | 严格超时、失败调度门和迟到核隔离 |
| `timer.backend=auto` / `sbi` / `sstc` | RV 后端选择；LA 只接受 auto |
| `smp.policy=strict` | 默认行为，不提供其它上线策略 |

`dtb.relocate`、`sync.backend`、allow-degraded 已退出并明确报错。普通启动不运行诊断。
RV 的 CPU/复位服务位于 `arch/riscv/sbi.c`，LA 的参数/IOCSR/timer/电源服务位于
`platform/loongarch/qemu/boot.c`，均不再放在 `start.c`。
接口、源码和测试映射见[固件契约](../../docs/spec/boot-firmware-contract.md)。

- [Docker 全套](../../scripts/firmware-entry-test.sh)：双画像构建、二进制、FDT、多核、ABI/FP、压力、故障/电源及性能。
- [smoke](../../scripts/boot/smoke.py)：核对每核 ID、online 集合、主核和服务自检真实完成。
- [negative](../../scripts/boot/negative.py)：严格失败、退出参数、容量和真实 QEMU DTB 的坏资源输入。
- [官方盘](../../scripts/boot/docker-basic.sh)：两层只读、快照、前后哈希及原通过测例逐项比较。

不能在启动后整体释放本目录：时钟、CPU 查询、同步代码和持久数据仍被运行期使用。
