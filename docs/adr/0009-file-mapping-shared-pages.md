# ADR 0009：原生文件映射与共享页

## 状态

实现及双架构针对性 Docker 验收完成；依赖 [ADR 0008](0008-linux-mapping-regions.md)。

## 背景

官方 mmap/munmap 请求文件 MAP_SHARED。将文件复制到各进程私有页只能满足
一次读取，不能提供共享映射、fork 可见性、文件读写一致性或正确写回。

## 决策

- 首版映射可写 xv6 后端的普通文件，支持 PRIVATE 和 SHARED；不映射只读
  ext4、目录、管道和设备。文件偏移必须页对齐，不能跨过文件最后一页；
  EOF 所在页剩余字节清零，写回只覆盖当时文件有效长度。
- 每个 VMA 持独立 file 引用并计入 inode.mmap_refs。关闭 fd 或 unlink
  不撤销映射；存在 VMA 时拒绝截断。拆分/合并/失败回滚必须平衡引用。
- 全局最多缓存 128 个共享物理页，以 inode 身份和文件页偏移索引。相同键
  的映射及 fork 子进程使用相同物理页，最后映射引用释放后回收。
  PRIVATE 立即复制文件内容，并在 fork 时复制；不实现 COW 或按需装入。
- 同 inode 的 sleeplock 保护缓存生命周期；全局短 spinlock 仅保护索引和
  槽位预留，不在其内部执行 I/O、分配或获取 inode 锁。锁序为事务→inode→
  cache 索引，任何持 inode/cache 锁的路径都不能等待 begin_op。
- readi 优先读共享页，writei 同步共享页，覆盖普通读写、exec 与内部读取。
  没有映射的 inode 走快速判断。写回时不能将磁盘缓冲的旧快照再复制回共享页，
  避免覆盖其他进程的并发写入。
- munmap/exec 先以单文件系统块事务写回全部涉及的可写共享范围；失败则
  返回错误，保留原 VMA/PTE。成功后撤销映射，经 TLB 同步才减少缓存页引用。
  exit 无法返回错误，失败时输出诊断、改变退出状态，再释放资源。

## 后果

固定数组避免额外通用页缓存框架，但达到全局页限额会返回 ENOMEM。无需写回
线程或 dirty-bit 软件模拟，代价是可写共享区在解除时按有效范围写回；没有 msync、
SIGBUS、映射中截断、匿名 SHARED 或 CLONE_VM 支持。并发无同步用户写入不提供
额外原子性保证；不同映射间的共享可见性由同一物理页提供。

实现和测试边界见 [映射契约](../spec/linux-memory-mapping.md)，
实施方案见 [阶段 2B](../plans/stage-2b-file-mapping.md)。
