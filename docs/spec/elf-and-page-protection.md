# ELF 稀疏装载与 mprotect：契约及验收

状态：稀疏LOAD与真实mprotect已交付，阶段10进一步支持NONE/EOF洞；固定QEMU的LA完整NX仍有环境限制。
本文维护ELF/页保护契约，文件映射/固定替换的事务另见[映射](linux-memory-mapping.md)，
随机初始栈见[ELF](linux-dynamic-elf.md)，实测及版本只见[测试表](official-test-status.md)。
决策归并于[兼容性决策](../adr/0006-linux-compatibility.md)。

## 1. 5A 当前行为：高地址不等于需要大量物理内存

- 标准 Linux ELF 的非空 LOAD 仅映射其覆盖的页，段前和段间没有 LOAD 的完整页保持未映射。
  例如 `0x120000000` 起始的段可以映射到低物理 RAM，不为之前的 4.5 GiB 空洞分配数据页。
- 保留页内偏移同余、升序、不共享页和原有有效 ELF 校验；部分页未被文件内容覆盖的字节
  由清零初始化提供，BSS 为零。空段不产生额外物理页，不放宽越界或非法入口检查。
- 主程序和解释器都使用同一稀疏原则，保留现有 ET_DYN bias、解释器选择。
  auxv 补充真实 AT_RANDOM，源及失败语义见 [ELF 契约](linux-dynamic-elf.md)。
- 栈与用户 guard 仍沿用当前布局；用户 guard 是已分配但无用户权限的页，不与进程
  内核栈的未映射 guard 间隔混淆。
- `p->sz` 仍是地址上界，不能用 `addr < p->sz` 推断页面存在。Linux 空洞不会自动补页。
  fork 只复制实际映射页，释放跳过空洞；失败 exec 的临时页和页表可回收，旧镜像保持有效。

## 2. 5B 实现：mprotect 修改真实访问权限

Linux syscall 226：`mprotect(addr, len, prot)`，仅修改当前进程地址空间。

| 输入 / 场景 | 实现结果 |
| --- | --- |
| 页对齐地址、非零有效长度、NONE/R/RW/RX/RWX | 长度向上按页取整，完整预检后修改对应用户页；NONE为阶段10扩展 |
| 地址页对齐且低于 SIGTRAMP、保护组合合法，len 为 0 | 无操作成功，不要求该地址已映射，不发生页表修改 |
| 地址不对齐、长度 / 取整溢出、非法 prot 位、越过允许的用户范围 | EINVAL |
| 合法范围内包含未登记空洞、用户guard或非用户页 | ENOMEM；范围内所有原权限不变；已登记ext4 EOF洞按VMA改保护 |
| 非零且不含R，例如仅W、仅X | EOPNOTSUPP；不伪装为已支持 |
| VMA 拆分需要更多槽位但容量不足 | ENOMEM；原 PTE、VMA 和引用不变 |
| 文件 SHARED 映射申请 W，但持有的 file 不可写 | EACCES |
| 撤销共享写权限前写回失败 | EIO；权限保持原状，已完成的文件写入不保证回滚 |

具体范围包括真实 ELF / RELRO、有效堆 / 栈和已建立的 mmap；不能只允许 mmap arena。
不得把 guard、SIGTRAMP、TRAPFRAME、TRAMPOLINE 或内核页变为用户可访问页面。
阶段10的驻留NONE页另用PTE_NONE标记并撤销用户位；只有该标记可恢复，不能解锁普通guard。
文件映射和内核拷贝的具体行为见[最新映射契约](linux-memory-mapping.md)，
阶段5的历史成绩保留，不借来宣称阶段10新增机制已验收。
阶段 6 加入信号返回页后，当前检查上界已由 TRAPFRAME 收紧为 SIGTRAMP；该变化可在
`linux_mprotect()` 与 `memlayout.h` 核对。错误码是本阶段
明确子集，不声称覆盖全部 Linux 参数优先级和扩展标志。

先完整检查映射、权限来源与拆分容量，再执行可能失败的写回；最后统一提交元数据和
PTE 权限。失败路径不得留下部分页已降权、其余仍旧权限的结果。

### 页表与架构边界

| 事项 | 要求 |
| --- | --- |
| RISC-V | 保留页物理地址，形成合法叶子 R/W/X 编码；不产生 W=1、R=0 的保留组合 |
| LoongArch | 正确派生 D、NR、NX、用户权限和内存属性；撤销 W 时不能遗留允许写入的 D 状态 |
| TLB | 使用已有地址空间版本 / 本地失效接口；迁移后不能复用旧权限；共享内核根协议保持原样 |
| 指令 | 新增 X 权限时进行必要的指令同步，复用现有架构接口 |
| 用户拷贝 | 向只读页 copyout 必须拒绝；首版保持 R，不以本功能假称已经支持撤销读权限 |

当前同一用户 mm 不在多个 CPU 同时执行；不同 mm 共享物理页时，各自 PTE 权限独立。
更改一个映射的权限不应悄悄改变另一个映射。未来 CLONE_VM 或仅执行页需要独立完善契约。

### VMA 与共享文件

部分范围修改应拆分 VMA，保持地址、文件偏移、prot、flags 和引用准确；新增片段持有
正确的 file / inode 引用，不额外复制或释放仍由映射引用的共享物理页。

可写 SHARED 降为只读前，先按当前日志事务 / inode / 缓存锁顺序写回对应范围，再修改
VMA.prot 和 PTE。否则原 `flush_range()` 在看到只读 prot 后会跳过最后写回。
其他仍可写映射继续沿用其原有生命周期；并发用户写入仍要求应用同步，不承诺原子文件快照。

## 3. 必须验证的场景

| 增量 | 自有回归必须证明的内容 |
| --- | --- |
| 稀疏 LOAD | 双架构高地址段、段间洞、BSS、页内偏移、合法入口与非法范围拒绝 |
| 稀疏生命周期 | fork 内容 / 权限、失败 exec 保留旧镜像、重复成功 / 失败装载后的页与文件引用回收 |
| 用户访问边界 | 对洞的用户读写不能成功，copyin/copyout/copyinstr 不能把洞当成可用内存；guard 仍拒绝用户访问 |
| 权限 | R/RW、RW/RX 等转换，用户写只读页失败、执行权限生效、copyout 拒绝只读目标 |
| 事务性 | 跨映射 / 空洞、无效参数、拆分容量耗尽，失败后原范围权限和引用保持一致 |
| 文件 SHARED | RW 写入后降 R、最后解除后重新读取内容；只读文件不能升级 W；fd 关闭后检查仍有效 |
| 进程 / SMP | fork 保留权限，exec / exit / munmap 正常回收，迁移后的 CPU 不能继续使用旧权限 |

阶段 5 验收时违反页权限沿旧故障路径终止进程。当前阶段 6/7 的 Linux 用户故障已接入
`linux_signal_force()`，按故障类型交付 SIGSEGV 等普通信号；无 handler 时按默认行为处理，
原生 xv6 仍沿其终止路径。信号帧与范围见[ABI 契约](syscall-abi.md)，不表示完整 POSIX 信号已实现。
测试应使用子进程的实际退出 / 故障证据；不只检查 mprotect 返回 0。

### 固定 QEMU 的 LoongArch 限制

9.2.1 / 10.0.2 的 `ldpte` 会裁掉 NR/NX，当前 refill 用完整 64 位 leaf pair 保留
硬件权限。但这两版 QEMU 在处理 PNX 时再次从 NX 页取指，重复触发异常，无法进入
内核。因此完整 `linux_protect` 在固定画像仍受环境阻塞，不能记为通过。
只回移上游 PNX 修复的独立 QEMU 上，同一内核已通过实际 NX 故障、权限升级和
全部生命周期专项；该辅助证据不替代固定版本验收。上游依据为
[PNX db2325f](https://github.com/qemu/qemu/commit/db2325f79481fab87211e5a287580d753f582cb8)及
[LDPTE 2d877bc](https://github.com/qemu/qemu/commit/2d877bc02a3b94998cbdd784d194c173d308a98a)。
历史补丁/二进制/日志仍保留于原worktree的logs/run/stage5-qemu1002-pnx-aux-9dw48hg1/；
不把它变更为正式QEMU画像。

## 4. 运行器与验收方式

以下是总体验收入口，实际执行结果见测试表，不能将命令清单当作通过证据。
两项专项已接入 smoke：`--commands linux_sparse,linux_protect`。
`linux_protect io-fail` 只用于归档了注入补丁的私有故障快照，不能对产品构建声称通过。

```sh
# 双架构分别执行；指定本 worktree 的实际源码。
bash scripts/boot/docker-smoke.sh riscv-qemu --cpus 4 --bootargs boot.selftest=services --commands 'linux_names,linux_vm,abi_test,linux_p0,linux_static,linux_dyn,fp_test,usertests -q'
bash scripts/boot/docker-smoke.sh loongarch-qemu --cpus 4 --bootargs boot.selftest=services --commands 'linux_names,linux_vm,abi_test,linux_p0,linux_static,linux_dyn,fp_test,usertests -q'

bash scripts/boot/docker-workloads.sh riscv-qemu /home/sevailen/whu-os/images/oscomp-preliminary-riscv64.img
bash scripts/boot/docker-workloads.sh loongarch-qemu /home/sevailen/whu-os/images/oscomp-preliminary-loongarch64.img

bash scripts/boot/docker-basic.sh riscv-qemu /home/sevailen/whu-os/images/oscomp-preliminary-riscv64.img
bash scripts/boot/docker-basic.sh loongarch-qemu /home/sevailen/whu-os/images/oscomp-preliminary-loongarch64.img
# 两条 basic 命令还需分别追加 --shared，验证同次启动连续执行。
bash scripts/firmware-entry-test.sh
```

运行前核对 Docker daemon、客户端路径、镜像 ID、官方盘及脚本的只读挂载方式。
WSL 使用 Windows 客户端时，`DOCKER_BIN` 传可执行文件路径；需要已有只读卷时先核对
各脚本实际支持的参数，不能假定 workloads 与 basic 支持完全相同的卷传递方式。

现有 workloads 每项单核独立启动，只覆盖 musl / glibc 各四个 applet，不代表多核迁移
或完整 BusyBox。已有 basic 60/64、入口 18/18 是历史基线，只有新快照实测后才能记为新通过。
环境与工作负载参数保持一致，阶段 5 不通过提高 RAM 或修改官方程序来改变验收问题。
