# Linux 内存映射契约

实现位于 `kernel/linux_mmap.c`，架构共同使用；Docker 验收由主代理记录。
目前本文件对应阶段 2A，文件映射扩展将随 2B 同步，不把计划写成已测事实。

- 每进程最多 32 个 VMA，单次映射最多 32 MiB；立即分配，可读匿名 PRIVATE。
- mmap 地址参数是可忽略提示；不支持 MAP_FIXED、PROT_NONE、仅写保护、
  匿名 SHARED 和共享地址空间线程。flags/长度/偏移非法返回 EINVAL，
  不支持的保护返回 EOPNOTSUPP，资源不足返回 ENOMEM。
- brk 保留区与 mmap 区分离。首个空洞优先复用，相邻同保护匿名区间可合并。
- munmap 地址页对齐、长度非零，长度向上取整；只允许操作 mmap 区，允许
  无映射区间重复解除。中间解除需要额外区间槽位，不足时原映射保持不变。
- fork 复制私有页；失败 exec 保留旧映射，成功 exec 和退出清理 VMA。
  Linux 空洞不会触发原生 lazy sbrk 补页。PTE 撤销与回收经过 TLB gather。

测试程序：标准 Linux ELF `user/linux_vmtest.c`，原生包装器 `linux_vm` 检查
真实子进程退出状态。覆盖参数、空洞、部分解除、权限、fork、失败 exec、
区间表耗尽和反复分配回收；尚无本轮 Docker 结果时不能称其已通过。

设计见 [ADR 0008](../adr/0008-linux-mapping-regions.md)。

## 阶段 2A Docker 验收

2026-11-13 在本阶段冻结源码中，两架构四核均通过 services、linux_names、linux_vm、
abi_test、linux_p0、linux_static、linux_dyn、fp_test 和 usertests -q。镜像为总体计划
固定版本；日志及源码散列在当前 worktree 的 logs/run/stage2a/ 中，运行目录为
smoke-docker-riscv-qemu-VVMqVi4X 与 smoke-docker-loongarch-qemu-xtI0T7oK。
该结果尚不包含文件共享映射。
