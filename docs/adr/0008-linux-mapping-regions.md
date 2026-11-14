# ADR 0008：有界 Linux 映射区间

## 状态

实现及双架构 Docker 验收完成；文件映射扩展另见 ADR 0009。

## 背景与决策

旧 mmap 只增加 p->sz，不能表示解除后的空洞。每进程增加 32 项 VMA，
记录页对齐区间、保护、类型及未来文件引用。映射区位于 ELF/栈及 32 MiB
堆保留区之后，首次适配复用空洞；继续立即分配，不引入区间树或缺页装入。

munmap 预检拆分容量，撤销 PTE 后通过既有 TLB gather 同步，再释放物理页。
fork 分开复制普通用户区及 VMA；exec 只在新镜像准备成功时清理旧映射，退出
在可睡眠阶段清理。保留 CLONE_VM 禁止和 Linux 空洞不自动补页的契约。

## 后果

数量与单次长度有界；未支持的 flags 和 protection 明确拒绝。表满时可能返回
ENOMEM，即使物理内存尚有剩余。结构保持直接，后续可替换查找策略。
参见 [阶段方案](../plans/stage-2a-mapping-regions.md)及
[映射契约](../spec/linux-memory-mapping.md)。

## 阶段 2A Docker 验收

2026-11-13 在本阶段冻结源码中，两架构四核均通过 services、linux_names、linux_vm、
abi_test、linux_p0、linux_static、linux_dyn、fp_test 和 usertests -q。镜像为总体计划
固定版本；日志及源码散列在当前 worktree 的 logs/run/stage2a/ 中，运行目录为
smoke-docker-riscv-qemu-VVMqVi4X 与 smoke-docker-loongarch-qemu-xtI0T7oK。
该结果尚不包含文件共享映射。
