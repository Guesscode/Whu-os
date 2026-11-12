# 阶段 2B：文件映射与共享页

状态：实现、双架构语义 / basic 回归、连续运行和完整入口矩阵验收完成。

支持可读原生普通 inode 文件的 PRIVATE 与 SHARED 映射。VMA 独立持有 file
引用，关闭 fd 不撤销映射。只读 ext4、设备和管道暂不映射，返回真实错误。
文件偏移页对齐；映射不能超过文件最后一页，尾页 EOF 后清零且不写回。
这避免在没有 SIGBUS 支持时承诺完整越过 EOF 映射语义。

共享页采用有界全局表，以 inode 身份及文件页偏移索引。同一文件的多个映射
和 fork 子进程引用相同物理页；PRIVATE 映射复制内容并在 fork 时独立复制。
每个缓存页持有映射引用计数。单个 inode 的 sleeplock 保护缓存内容与引用操作，
全局短自旋锁只保护槽位查找/预留，不在锁内执行 I/O 或获取 inode 锁。

锁序为文件系统事务 → inode sleeplock → 缓存短自旋锁；不得持 inode/cache
锁再 begin_op。readi 优先读取共享页，writei 成功写入后同步对应缓存字节，
因此普通 read/write 与 exec 读文件遵守同一一致性规则。解除映射先按日志事务
允许的块大小写回，失败则保留原映射；成功后撤销 PTE、完成 TLB 同步，再减少
共享页引用；其他映射引用阻止物理页释放。
文件截断在存在 VMA 时返回 EBUSY，不能使缓存悄悄失效。没有新增 msync、
页回写线程、共享地址空间线程或完整页缓存框架。

验收检查内容、双重映射、文件 I/O 可见性、关闭 fd、fork 共享/私有区别、
部分解除和写回、unlink 后引用存活、失败回滚以及 exec/exit 回收。
普通官方 mmap/munmap 只覆盖其中一部分，必须另外运行项目语义测试。

2026-11-13 Docker 结果：两架构各 60/64 basic，原 56 项保留，musl / glibc 的
mmap 和 munmap 新增通过。四核 services、linux_names、linux_vm、ABI / ELF / FP
和 usertests -q 全部通过。测试修复了无效用户源写入覆盖脏共享页的问题，并保持
原生 xv6 inode 短写返回 -1 的原有断言；Linux 仍返回实际已写前缀。
共享容量测试使用已有原生文件，无需扩展磁盘。详细结果见映射 spec。
