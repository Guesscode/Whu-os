# ADR 0005：采用 OpenSBI 代理与双架构入口

状态：已接受并实施。日期：2026-11-12。

## 背景

共同基线是面向 RISC-V QEMU 的 xv6 内核：QEMU 使用 `-bios none` 将内核装入
`0x80000000`，`start.c` 在 M 态配置 PMP、异常委托和定时器，再用 `mret`
进入 S 态。页表、trap、上下文、用户入口和设备访问均直接依赖 RISC-V。
这种结构既让内核承担了固件职责，也不能仅靠增加一个 LoongArch 汇编标签变成
双架构内核。

项目当前的验收对象是固定 Docker 镜像中的两个 QEMU 画像。设计参考了
F7LY/os-companion 的固件交接、主次核入口分离和平台画像，但 WHU-OS 仍是
GNU11 C 与汇编内核，不引入其 C++23 运行时、独立 HAL、完整 VFS 或实机后端。

## 决策

1. RISC-V 的 M 态由 OpenSBI 管理。内核链接到 `0x80200000`，以 S 态接收
   `a0=hartid`、`a1=DTB`，使用 SBI TIME/IPI/RFENCE/HSM/SRST；内核不再读写
   M 态 CSR，也不执行 `mret`。
2. LoongArch 使用 QEMU virt 的 direct-ELF/PLV0 契约、DMW、IOCSR、ExtIOI、
   PCH PIC 和 PCI VirtIO。OpenSBI 与 M/S 态是 RISC-V 概念，不为 LoongArch
   伪造 SBI 层。
3. `PROFILE=riscv-qemu|loongarch-qemu` 在编译期选择工具链、入口、链接脚本和
   平台后端。两套入口最终汇入唯一的 `kernel_main()`，共享调度、文件系统、
   syscall 和大部分 VM 算法。
4. 保持 xv6 式薄入口：`entry.S` 只关闭早期中断、安装兜底向量、核对 CPU ID
   并按 CPU 建栈；`start.c` 只做本地架构准备和主/次核分流。FDT、CPU 生命周期、
   时钟、同步及诊断分别归入 `kernel/boot/`、SBI 或平台后端。
5. 不建立独立的大 HAL。公共名称描述操作，架构头实现 CSR、PTE、屏障和上下文
   差异，平台目录实现控制器和设备差异；接口必须有当前调用者和可验证语义。
6. 以真实 RAM 减保留区作为页分配边界，以 ONLINE 确认而非启动请求作为 SMP
   完成条件；映射失效在物理页回收前完成。运行效率优先采用已有实测收益的 Sstc、
   稀疏页表遍历、批量页分配和有界同步，不预置无调用的 ASID、页缓存或热插拔框架。
7. 当前支持契约限定为 `zhouzhouyi/os-contest:20260510` 中的 RISC-V/LoongArch
   QEMU 画像。实机、EFI/U-Boot、稀疏 CPU ID、运行期热插拔和共享用户 mm 须另行
   设计、实现和验证。

## 理由

OpenSBI 将 RISC-V 固件职责移出内核，避免重复实现 M 态服务，并允许 Sstc 与
SBI TIME 按能力选择。编译期架构选择保留直接函数调用和短小源码，不引入运行期
虚表成本。薄入口接近原 xv6 阅读方式，同时把不能共享的硬件语义留在各架构中。
固定当前测试画像可以删除 DTB 搬迁、启动代际和未使用固件服务等过度泛化，仍保留
内存边界、跨核发布、异常分类和 TLB 回收等正确性底线。

## 后果

- 固件选择的主核不一定是 CPU 0；`boot_hartid` 与 CPU 数组下标必须分开表达。
- 每个 CPU 的 8 KiB 启动栈常驻内核映像，异常另有 2 KiB 早期栈；进程运行时
  使用自己的内核栈。常驻启动栈换取次核、故障和调试路径的简单可靠。
- RISC-V 内核依赖 OpenSBI BASE v0.2+；多核还依赖 IPI、RFENCE 和 HSM。
- LoongArch 与 RISC-V 的 PTE、异常和中断控制器不是一一对应关系，公共算法不能
  直接传递某一架构的位编码。
- ASID 当前为 0，页表根切换仍需本地失效；QEMU 微基准只能说明该环境中的组件
  成本，不能证明实机或整个 OS 等比例加速。

当前结构见[双架构入口总览](../spec/firmware-dual-entry.md)，精确契约见
[固件与启动契约](../spec/boot-firmware-contract.md)，验证证据见
[验收记录](../spec/firmware-dual-entry-validation.md)。
