# ADR 0006：以调用语义和实际成功路径判定 Linux 兼容性

状态：已采纳，验证器和契约已落实。日期：2026-11-13。

## 背景

双架构入口验收已建立，但 basic 每架构仍有 54/64 通过。旧 ABI 文档仍描述早期
单架构少量 syscall，和当前分派表、真实 libc 测试结果不符。旧验证器缺少文件映射
与挂载四类检查，特别是 `umount` 用例会在 `mount` 失败时跳过卸载并退出 0。

## 决策

- syscall 能力依据分派、处理函数及底层资源的实际语义记录，不以入口存在判断完整支持。
- basic 同时要求子进程成功退出和测例自己的成功证据；已知失败或跳过不得算通过。
- 增加 `mmap` 内容、`munmap` 返回值、`mount` 成功及清理、`umount` 成功路径检查。
  不修改官方 ELF，不添加假成功或按测例名定制内核行为。
- 回放历史日志保护所有旧通过身份；重新分类的旧日志保留来源与口径说明，不能伪装成新运行。
- 现有 ABI / ELF / basic spec 作为能力和支持边界的维护位置；阶段计划记录实施与验证。

## 后果

补充验证器不会增加内核能力。之前标为 `unverified` 的卸载日志现在会准确地成为
`validation-failed`，通过数不变。输出验证也不能证明完整文件共享和卸载资源语义，
后续阶段仍须提供专项测试。

相关实现：`scripts/basic_validate.py`、`scripts/test-basic-validate.py`。
相关文档：[阶段计划](../plans/stage-0-validation.md)、
[basic 契约](../spec/basic-compatibility.md)、[ABI 契约](../spec/syscall-abi.md)。
