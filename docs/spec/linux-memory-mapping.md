# Linux 内存映射契约

实现位于 `kernel/linux_mmap.c`，RISC-V 与 LoongArch 共用。本文描述代码契约，
实际 Docker 验收结果与被测源码快照另行记录，不能用契约代替运行结果。

- 每进程最多 32 个 VMA，单次映射最多 32 MiB；立即分配，可读匿名 PRIVATE，
  原生普通文件的 PRIVATE/SHARED。全局最多 128 个不同文件共享页（512 KiB）。
- mmap 地址参数是可忽略提示；不支持 MAP_FIXED、PROT_NONE、仅写保护、
  匿名 SHARED 和共享地址空间线程。flags/长度/偏移非法返回 EINVAL，
  不支持的保护返回 EOPNOTSUPP，资源不足返回 ENOMEM。
- brk 保留区与 mmap 区分离。首个空洞优先复用，相邻同保护匿名区间可合并。
- munmap 地址页对齐、长度非零，长度向上取整；只允许操作 mmap 区，允许
  无映射区间重复解除。中间解除需要额外区间槽位，不足时原映射保持不变。
- fork 复制私有页；失败 exec 保留旧映射，成功 exec 和退出清理 VMA。
  Linux 空洞不会触发原生 lazy sbrk 补页。PTE 撤销与回收经过 TLB gather。

## 文件映射

文件映射要求有效且可读 fd；可写 SHARED 还要求 fd 可写，权限不匹配返回
EACCES，非法 fd 返回 EBADF。只读 ext4、目录、设备和管道返回 ENODEV。
偏移必须页对齐；空文件或映射超过文件最后一页返回 EINVAL，尚不提供 Linux
越过 EOF 后产生 SIGBUS 的机制。EOF 页剩余字节初始为零且不会导致文件扩展。

VMA 独立持有 file 引用。fd 关闭和 unlink 不使映射失效；最后 VMA 释放时
才归还对应引用。存在 PRIVATE 或 SHARED 映射时，Linux O_TRUNC 返回 EBUSY，
原生 O_TRUNC 返回 -1；这是首版明确边界，不支持映射中截断。

同 inode、同页偏移的 SHARED 映射共享一个物理页，包括 fork 后的映射。
PRIVATE 在 mmap 时复制当前可见内容，在 fork 时继续复制，修改不写回。
readi 会读取共享页的最新数据，writei 会更新缓存，因此普通 read/write 和
exec 读取都能看到共享映射内容；不只在 syscall 外层补一个孤立缓存。
writei 将源片段限制在单用户页内，校验失败不回填磁盘旧数据到共享页；在
当前无 CLONE_VM 的模型下，无需额外中转拷贝。Linux write 返回已写前缀，
原生 xv6 对 inode 短写仍返回 -1，管道与设备的既有返回契约不变。

可写 SHARED 在 munmap、成功 exec 或退出时写回，逐个原生文件系统块进入
日志事务，写回长度截断到当前 EOF。只读 SHARED 不触发额外写回。munmap/exec
写回失败返回错误并保留旧映射；exec 的旧 a1 也仅在提交后改变。exit 写回
失败输出诊断并以失败状态退出，再释放资源。没有实现 msync 或后台回写，
不能宣称完整 Linux 持久化语义。

操作顺序：先写回→撤销 PTE→TLB gather 完成→减少共享引用→最后引用释放物理页。
同一 inode 的 sleeplock 保护其缓存项，cache spinlock 仅短暂保护全局索引；
锁序为事务→inode→cache，不允许反向等待事务。用户并发写入本身需要应用同步。

测试程序：标准 Linux ELF `user/linux_vmtest.c`，原生包装器 `linux_vm` 检查
真实子进程退出状态。覆盖参数、空洞、部分解除、权限、fork、失败 exec、
区间表耗尽和反复分配回收；文件部分覆盖双重映射、共享与私有 fork、普通
文件 I/O 可见性、关闭 fd、unlink、EOF 尾页、加载器读取未写回 ELF 字节、
成功 exec/exit 清理，以及全局共享页表耗尽后的失败回滚与容量恢复。
还覆盖无效 write 源不得覆盖未写回共享数据、跨用户页部分写的精确返回值、
跨不同保护区间和空洞的解除，以及内存压力下失败 fork 的私有页和共享引用回收。
压力测试按当前 128/256 MiB 画像设计，不作为更大 RAM 配置的验收承诺。
共享缓存容量测试只读映射现有原生程序文件，不另外创建半 MiB 数据盘负载；
仍要求实际占满 128 个不同的 inode/页偏移键，并验证第 129 项失败及解除后恢复。

运行 `linux_vm`；官方 mmap/munmap 仍需另行运行两架构/两套 libc 的 basic，
不能把项目测试的 PASS 当成官方程序已通过。

设计见 [ADR 0008](../adr/0008-linux-mapping-regions.md)与
[ADR 0009](../adr/0009-file-mapping-shared-pages.md)。

## mprotect 页保护

Linux syscall 226 已接入 `linux_mprotect()`。支持 R/RW/RX/RWX，范围包括 mmap、
ELF、已映射堆和栈；长度按页向上取整，必须全部为有效用户叶页。guard 和空洞返回
ENOMEM。首版不支持 PROT_NONE 或撤销读权限，未改变 mmap 的保护组合边界。

先预检完整范围、文件写许可和拆分槽位，再写回撤销 W 的 SHARED 区间，最后提交
VMA 与 PTE，并发布 mm generation 和 TLB 失效；新增 X 时同步指令。写回失败返回
EIO，PTE / VMA 权限不变，已完成的磁盘写入不能撤销。拆分保留文件偏移，每个新增
片段持有自己的 file 引用，不增加物理共享页引用；关闭 fd 后仍检查该 file 的写许可。

`linux_protect` / `user/linux_protecttest.c` 覆盖实际写入及执行故障、copyout 拒绝、
权限升级、拆分容量、共享写回及 fork/exec/exit 回收。跨核与 EIO 使用记录补丁的
私有诊断快照取证，不能把四核启动等同于已经迁移。完整错误码和当前验收状态见
[阶段 5 契约](elf-and-page-protection.md)与[阶段计划](../plans/stage-5-elf-and-page-protection.md)。

## 阶段 2B Docker 验收记录（历史）

2026-11-13，固定镜像 `zhouzhouyi/os-contest:20260510`（ID 见总体计划）。最终候选
源码逐文件与开发 worktree 的 kernel/user/mkfs/scripts/mk/Makefile/README 核对一致；
私有容器保存实际 `source.sha256`，文档更新与运行后基线晋升不改变被测内核。

| 项目 | RISC-V | LoongArch |
| --- | --- | --- |
| 四核 services / ABI / ELF / FP / usertests -q | 全部通过 | 全部通过 |
| linux_vm | 匿名、共享、文件一致性、128 页容量恢复及 OOM fork 回滚通过 | 同左 |
| 官方 basic | 60/64，musl / glibc 各 30/32 | 同左 |
| 原阶段 1 基线 | 56/56 保留 | 56/56 保留 |

命令：

```sh
bash scripts/boot/docker-smoke.sh <profile> --cpus 4 --bootargs boot.selftest=services \
  --commands linux_names,linux_vm,abi_test,linux_p0,linux_static,linux_dyn,fp_test,'usertests -q'
bash scripts/boot/docker-basic.sh <profile> <对应官方盘>
```

日志位于当前 worktree `logs/run/final/`：

- `smoke-docker-riscv-qemu-WTwEdddq`、`smoke-docker-loongarch-qemu-BrKijKep`。
- `basic-docker-riscv-qemu-VKYNFMwJ`、`basic-docker-loongarch-qemu-YLAvfcWz`。

两架构官方盘在宿主 / 容器及测试前后散列一致。新增通过身份已纳入基线，后续保护
各 60 项；剩余 mount / umount 的资源边界见[挂载说明](mount-resources.md)。
同一内核候选又通过完整入口矩阵 18/18：包括 FDT 25/25、负向及电源 27/27、
RISC-V 1/3/8 核 auto/SBI、LoongArch 1/4/12 核，以及两架构高核数 usertests 和
性能检查。日志：`logs/run/final/firmware-validation-i1lqO8Qu/firmware-full-f6bwnn6d`。
性能组通过不等于整个 OS 相比旧版本加速，此处不作跨负载性能推断。

同次启动顺序运行全部 basic，两架构也各 60/64，并用晋升后的基线再次确认各
60 个身份全部保留。日志：`logs/run/final/basic-docker-riscv-qemu-ezCXvkJX`、
`logs/run/final/basic-docker-loongarch-qemu-DZN0rNmC`。该模式为单核，不替代上面的
多核语义和原生压力检查。
