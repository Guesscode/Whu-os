# OpenSBI 与双架构入口总览

本文描述合并后的最终状态。设计决策见
[ADR 0005](../adr/0005-firmware-dual-architecture-entry.md)，精确接口见
[启动契约](boot-firmware-contract.md)，双架构硬件操作对照见
[指令映射](architecture-instruction-map.md)。

## 从原内核到当前内核

| 主题 | 原单架构内核 | 当前实现 | 效果 |
| --- | --- | --- | --- |
| 特权级 | `-bios none`，内核先在 M 态设置硬件 | RV 由 OpenSBI 管理 M 态，内核从 S 态接手；LA 从 PLV0 接手 | 固件与内核职责分开 |
| 入口 | 单套 RV 入口混合建栈和 M 态设置 | 每架构薄 `entry.S/start.c`，最终进入 `kernel_main()` | 保留 xv6 式短入口，硬件语义不混用 |
| 主核 | 默认 hart 0 | 固件提供的 `boot_hartid` 可非零 | 全局初始化跟随真实主核 |
| 次核 | 所有 hart 同时进入，主核发布后自旋 | RV HSM、LA IOCSR 显式启动并确认 ONLINE | 启动请求不再冒充上线成功 |
| 内存 | `KERNBASE..PHYSTOP` 固定范围 | FDT RAM 减内核、固件、DTB、initrd、保留区 | 不分配不存在或被占用的页 |
| 页表与 TLB | RV Sv39，本地失效后立即回收 | RV Sv39、LA 四级页表；gather 后同步再回收 | 双架构并避免旧 TLB 指向复用页 |
| 定时器 | 内核自行配置 RV 机器态 timer | RV Sstc 优先/SBI TIME 回退；LA TCFG | 热路径可避开 timer ecall |
| IRQ/块设备 | PLIC + VirtIO MMIO | 公共 IRQ owner；RV PLIC/MMIO，LA ExtIOI+PCH/PCI | 公共队列逻辑与传输分离 |
| 用户上下文 | RV GPR 为主 | 双架构 GPR、标量 FP、FCSR，LA 另含 FCC | fork/抢占/exec 间 FP 状态隔离 |
| 构建产物 | 共享对象与固定输出 | `build/<profile>/` 独立对象、镜像和配置戳 | 两架构可并行构建且不串产物 |

## 启动流程

```mermaid
flowchart TD
  F[OpenSBI 或 LA QEMU boot ROM] --> E[架构 entry.S]
  E --> S[按硬件 CPU ID 选择 8 KiB 启动栈]
  S --> C[start.c 本地准备]
  C -->|主核| B[清普通 BSS 一次]
  B --> R[解析 FDT/资源并建立 boot_info]
  R --> M[kernel_main 公共初始化]
  M --> P[发布 core_ready]
  P --> W[HSM 或 IOCSR 启动次核]
  C -->|次核| N[boot_secondary 获取已发布状态]
  W --> N
  N --> L[每核 VM/trap/timer/IRQ]
  L --> O[确认 ONLINE]
  O --> G[全部上线后自检并开放调度门]
  G --> Q[scheduler]
```

启动栈让 `start()`、资源解析、公共初始化和 `scheduler()` 本身能够调用 C 函数。
调度器切到进程时，`swtch` 改用该进程的内核栈；CPU 回到调度器上下文时仍可能
回到启动栈，因此它不是“初始化结束即可释放”的临时内存。

## 代码边界

```text
kernel/arch.h                 公共内核选择一个架构头
kernel/arch/<arch>/           入口、CSR/PTE、trap、上下文和链接脚本
kernel/platform/<arch>/qemu/  QEMU 控制器与设备后端
kernel/boot/                  固件交接、资源、CPU 生命周期、时钟与同步
kernel/main.c                 唯一公共初始化顺序
```

公共接口按操作命名，例如 `arch_tlb_flush_local_all()`、`irq_init()`、
`platform_irq_claim()`。RISC-V 的 `sfence.vma` 与 LoongArch 的 `invtlb` 只在
各自头文件中出现；跨 CPU 同步继续由 `arch_tlb_flush()` 负责。这里没有独立
HAL 层，是因为当前只有两个编译期画像，小接口已经能隔离差异，额外运行期分派
只会增加目录和理解成本。

## 与 F7LY/os-companion 的关系

| 参考思路 | WHU-OS 采用方式 | 适配与简化 |
| --- | --- | --- |
| 固件交接与分架构入口 | `kernel/arch/*` + `kernel/boot/runtime.c` | 保持 C/xv6 调用链，不复制 C++ 启动框架 |
| SBI 服务 | `kernel/arch/riscv/sbi.{h,c}` | 保留当前调用的 BASE/TIME/IPI/RFENCE/HSM/SRST |
| boot info 与 DTB | 静态有界 `boot_info` + `fdt.c` | 原 DTB 常驻，不实现复制/借用生命周期 |
| SMP 与 TLB shootdown | 硬件 ID 直接索引、ONLINE 门、RV RFENCE、LA sequence/ack | 只支持连续 QEMU CPU ID，不建逻辑槽和热插拔代际 |
| 平台设备 | RV PLIC/MMIO；LA ExtIOI/PCH/PCI | 只提供当前 QEMU 后端，不提前放实机空接口 |
| 性能优化 | Sstc、稀疏遍历、gather、批量页分配 | ASID、页缓存、tickless 等留到有调用者和 A/B 证据时实现 |

## 构建和运行

```sh
make build PROFILE=riscv-qemu
make build PROFILE=loongarch-qemu
make all
make qemu PROFILE=riscv-qemu BOOT_ARGS='boot.selftest=services'
make qemu PROFILE=loongarch-qemu BOOT_ARGS='boot.selftest=services'
```

`make build/qemu` 是交互开发模式；`make all` 为平台生成两套根目录 ELF 与辅助盘，
默认自动执行basic→BusyBox→Lua→完整libctest后关机，详见[平台提交契约](platform-submission.md)。

Docker 回归入口为 `scripts/firmware-entry-test.sh`，单画像冒烟为
`scripts/boot/docker-smoke.sh`，官方盘逐项验证为
`scripts/boot/docker-basic.sh`。环境、已通过范围和日志见
[验收记录](firmware-dual-entry-validation.md)。

## 支持边界

当前只声明 Docker 镜像中的 QEMU virt：RV 最多 8 核、LA 最多 12 核，CPU ID
连续为 `0..cpu_count-1`，由固件保证唯一冷入口。尚未验收 VisionFive2、2K1000、
EFI/U-Boot、实机设备、稀疏 CPU ID、运行期热插拔、suspend/resume、共享用户 mm、
向量/LSX/LASX、网络栈、完整 Linux VFS 或 F7LY 全部 syscall。
