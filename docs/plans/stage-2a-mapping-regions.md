# 阶段 2A：有界映射区间与解除映射

状态：实现及本阶段双架构 Docker 验收完成，具体范围见文末。

当前 mmap 只把匿名页追加到 p->sz，不能表示洞或独立解除映射。
本阶段增加每进程 32 个 VMA，用线性扫描在镜像、栈及预留 32 MiB 堆之后
寻找首个空洞。p->sz 继续提供地址上界，VMA 记录 mmap 区间与权限。
立即分配、匿名 PRIVATE 和可读权限保持现有范围；不支持 MAP_FIXED、
PROT_NONE、匿名 SHARED 和 CLONE_VM，明确返回错误。

munmap 要求起点页对齐、长度非零，长度向上取整；不存在的 mmap 区间允许
重复解除，但不允许影响 ELF、guard、栈和堆。先预检拆分所需槽位，再修改页表，
通过现有 TLB gather 确认旧映射失效后回收页面。部分解除留下的区间可复用，
相邻且同权限的匿名 VMA 可合并。

fork 复制区间及私有页；exec 仅在新镜像完全准备成功后清理旧区间；退出在进入
ZOMBIE、获取 wait_lock 之前清理。失败 fork 的清理不得在持进程自旋锁时执行
可睡眠操作。Linux 空洞继续拒绝原生懒分配。

影响 linux_mmap.[ch]、proc、exec、sysproc/syscall 与 VM 接口。测试使用真实
Linux ABI ELF，覆盖参数拒绝、部分解除、空洞复用、fork、失败 exec、重复回收
和用户权限；由主代理执行双架构 Docker 构建及回归。

## 阶段 2A Docker 验收

2026-11-13 在本阶段冻结源码中，两架构四核均通过 services、linux_names、linux_vm、
abi_test、linux_p0、linux_static、linux_dyn、fp_test 和 usertests -q。镜像为总体计划
固定版本；日志及源码散列在当前 worktree 的 <测试记录目录> 中，运行目录为
<测试记录目录> 与 <测试记录目录>。
该结果尚不包含文件共享映射。
