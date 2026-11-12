# 阶段 0：校正 Linux ABI 能力与 basic 结果判定

状态：验证器与文档已完成，Docker 验证器复验通过；内核运行回归随实现阶段执行。日期：2026-11-13。
起始版本：`cbfd840`。

## 目标与范围

本阶段先明确已有能力和失败证据，不修改内核接口。后续文件系统、VM 和挂载阶段
继续使用双架构、两套 libc、按测例身份记录的 basic 基线。

1. 基于 `kernel/syscall.c`、处理函数及 `kernel/exec.c` 修订 ABI / ELF 契约，
   区分已分派、受限实现和未实现。
2. 为 `mmap`、`munmap`、`mount`、`umount` 补充输出判定；必须检查真实成功路径，
   拒绝 `mount` 失败后跳过卸载却退出 0 的日志。
3. 使用已归档的两套 64 项旧日志回放，保留原有 108 个通过身份，并说明四个
   `umount` 结果从“无验证器”变为“输出验证失败”的原因。
4. 补充正例、错误返回、缺失内容、失败后跳过、错误标记等验证器回归。
5. 增加双画像 `--shared` 连续运行模式，以独立输出片段判定，超时后停止后续测例；
   Docker basic / smoke 保存镜像 ID 和私有源码快照散列。

## 设计与交付

决策见 [ADR 0006](../adr/0006-linux-compatibility-validation.md)。最终契约维护在
[syscall ABI](../spec/syscall-abi.md)、[动态 ELF](../spec/linux-dynamic-elf.md)及
[basic 兼容性](../spec/basic-compatibility.md)，不创建重复能力表。

验证器只判断官方用例实际输出的证据，不能证明文件共享、卸载引用释放等内部语义；
这些语义由后续阶段的内核回归验证。退出码仍由 `scripts/boot/basic.py` 独立检查。

`<测试记录目录>`。归档不代表本阶段重跑 QEMU。

## 验收

- 执行 `python3 scripts/test-basic-validate.py`，正反例均符合预期。
- 用同一脚本的 `--archive <日志根>` 回放两架构旧结果，原已通过身份不回退。
- 核对文档中的 syscall 名称、ELF、栈和映射限制与起始代码一致。
- 检查 Markdown 链接、LF 与 `git diff --check`；Docker 内复验由阶段整合统一记录。

## 执行记录

已在该 worktree 执行：

`sh
python3 scripts/test-basic-validate.py \
`

12 组验证器测试通过，包含两架构正例、CRLF、错误返回、跳过卸载、错误内容、
错误长度、缺失标记、跨测例混用输出及断言 / 异常等反例。回放每架构 64 项历史
结果，均得到 54 项通过、8 项非零退出、2 项输出验证失败，原通过身份全部保留。
两项失败均为原先因缺少验证器而标记未验证的 umount；没有新增内核失败。

另在 `zhouzhouyi/os-contest:20260510` 的私有目录和 venv 中运行同一脚本，并将上述
归档只读挂载到 `/archive`；12 组测试和两套 64 项回放全部通过。容器内命令为
`python scripts/test-basic-validate.py --archive /archive`，日志：
`<测试记录目录>`。镜像 ID 与总体计划相同。

这些是验证器测试及历史日志回放，没有重新运行 QEMU。ABI 表逐项核对阶段起点的
30 个已分派 Linux syscall，并明确记录 mmap、writev、clone、wait4 等限制。

连续运行模式随后随阶段 2B 候选完成 Docker 验证：两架构同一次启动各执行 64 项，
均 60 项通过、2 项挂载非零退出、2 项卸载验证失败。按新 60 项基线对照无回退。
这与上述旧日志回放是不同证据，命令及日志见 basic spec。
