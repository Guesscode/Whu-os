# Linux 内存映射契约

实现位于 `kernel/linux_mmap.c`，RISC-V 与 LoongArch 共用。本文描述代码契约，
实际 Docker 验收结果与被测源码快照另行记录，不能用契约代替运行结果。

- 每进程最多 32 个 VMA，单次映射最多 32 MiB；驻留页立即分配，匿名 PRIVATE、
  原生普通文件的 PRIVATE/SHARED，以及只读ext4普通文件的PRIVATE。
  全局最多 128 个不同原生文件共享页（512 KiB）。阶段10新增映射已完成双架构专项、
  故障回滚及完整清单验证；libctest仍有其他失败，成绩另见阶段计划。
- 非固定mmap地址参数仍是可忽略提示；MAP_FIXED限mmap arena内真实替换。
  PROT_NONE和含R的1/3/5/7保护可用；不支持仅写/仅执行保护、
  匿名 SHARED 和共享地址空间线程。MAP_DENYWRITE作已废弃兼容位忽略，其他未知flags拒绝。
  flags/长度/偏移非法返回 EINVAL，
  不支持的保护返回 EOPNOTSUPP，资源不足返回 ENOMEM。
- brk 保留区与 mmap 区分离。首个空洞优先复用，相邻同保护匿名区间可合并。
- munmap 地址页对齐、长度非零，长度向上取整；只允许操作 mmap 区，允许
  无映射区间重复解除。中间解除需要额外区间槽位，不足时原映射保持不变。
- fork 复制私有页；失败 exec 保留旧映射，成功 exec 和退出清理 VMA。
  Linux 空洞不会触发原生 lazy sbrk 补页。PTE 撤销与回收经过 TLB gather。

## 固定替换与失败回滚（阶段10）

MAP_FIXED的地址必须页对齐，整个取整后范围位于`[linux_mmap_base(p), SIGTRAMP)`。
ELF、初始栈/guard、brk保留区和内核特殊页保持受保护；不提供任意地址覆盖或NOREPLACE。
普通hint仍可忽略。最终VMA片段数先预检，槽不足返回ENOMEM且不改变旧映射。

新物理页和文件内容先放私有staging页表，预建目标页表层级，所有旧SHARED写回成功后才
提交：持有最终各片段引用、撤销旧PTE并完成失效/页回收、移入新PTE、发布最终VMA，
最后同步新映射及新增X的指令缓存。此提交阶段不再执行可能失败的分配或文件I/O。
准备失败只释放新页/引用；`uvmprune`先detach空分支，TLB失效后回收空页表，旧页和VMA保持。
已完成的文件写回不可回滚；失败返回仍不得安装半个新映射。

`linux_protect mapping`覆盖独立mm下NONE、固定替换、槽耗尽/OOM及ext4/EOF生命周期；
具体实测与补充故障注入以[阶段10](../plans/README.md)为准，
不把新增测试程序存在当验收完成。决策见[兼容性决策](../adr/0006-linux-compatibility.md)。

## 文件映射

文件映射要求有效且可读 fd；可写 SHARED 还要求 fd 可写，权限不匹配返回
EACCES，非法 fd 返回 EBADF。目录、设备和管道返回 ENODEV；FAT/proc仍不支持。
偏移必须页对齐。原生文件仍要求映射不超过EOF末页，越界/空文件返回EINVAL。
ext4只支持PRIVATE，持有真实file引用，使用ext4_ro_pread按显式偏移读取，不改fd偏移、
不写官方盘；ext4 SHARED返回EOPNOTSUPP。EOF末页剩余字节清零且不扩文件，
其后整页仅保留VMA、不分配PTE，允许原loader作占位及固定重映射。
访问先检查VMA保护，不许可为SIGSEGV/ACCERR；许可但位于EOF后整页为SIGBUS/ADRERR。
copyin/out/instr对该洞返回EFAULT，不替用户态产生SIGBUS。

VMA 独立持有 file 引用。fd 关闭和 unlink 不使映射失效；最后 VMA 释放时
才归还对应引用。存在 PRIVATE 或 SHARED 映射时，Linux O_TRUNC 返回 EBUSY，
原生 O_TRUNC 返回 -1；这是明确边界，不支持映射中截断。ext4本身只读，不存在映射中截断。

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

设计理由见[兼容性决策](../adr/0006-linux-compatibility.md)。

## mprotect 页保护

Linux syscall 226 已接入 `linux_mprotect()`。支持 NONE/R/RW/RX/RWX，范围包括 mmap、
ELF、已映射堆和栈；长度按页向上取整，必须全部为有效用户叶页或合法ext4 EOF映射洞。
guard和未登记空洞返回ENOMEM；仍不支持非零且不含R的保护。

NONE驻留页使用独立的软件PTE_NONE标记并撤销用户位，保留合法叶和物理页所有权；
RV标记为bit8，LA为bit9，不把RV有效但RWX全清的条目误作叶。恢复仅认NONE标记，
不能把原stack guard升级；内核拷贝统一检查叶/用户/读权限和NONE，copyout另查W。
fork复制NONE页并保留EOF空页；RSS包含NONE驻留页，VM大小包含EOF虚拟洞。

先预检完整范围、文件写许可和拆分槽位，再写回撤销 W 的 SHARED 区间，最后提交
VMA 与 PTE，并发布 mm generation 和 TLB 失效；新增 X 时同步指令。写回失败返回
EIO，PTE / VMA 权限不变，已完成的磁盘写入不能撤销。拆分保留文件偏移，每个新增
片段持有自己的 file 引用，不增加物理共享页引用；关闭 fd 后仍检查该 file 的写许可。

`linux_protect` / `user/linux_protecttest.c` 覆盖实际写入及执行故障、copyout 拒绝、
权限升级、拆分容量、共享写回及 fork/exec/exit 回收。跨核与 EIO 使用记录补丁的
私有诊断快照取证，不能把四核启动等同于已经迁移。完整错误码和当前验收状态见
[阶段 5 契约](elf-and-page-protection.md)与[阶段计划](../plans/README.md)。

## 验证

运行linux_vm、linux_sparse、linux_protect mapping及相关错误/生命周期专项；
原官方mmap/munmap另由双架构双libc basic原断言验证，不能由项目PASS代替。
当前源码绑定、30次私有故障回滚和完整脚本/入口回归统一见[测试表](official-test-status.md)。
