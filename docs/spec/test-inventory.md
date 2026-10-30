# 初赛镜像部分测例清单

`scripts/inventory-image-cases.sh <镜像>` 使用 `debugfs` 只读读取 ext4，
输出 TSV：libc、组别、组内序号、测例；序号保留脚本中的重复命令。
LTP 序号只标识目录枚举位置，不保证与 shell glob 的执行顺序相同。
BusyBox 项为命令表原始行，不是 `read` 处理转义和空白后的实际命令。它提取 `/musl`、`/glibc` 的 basic 清单、
LTP 测试目录普通文件、libctest static/dynamic 脚本及 BusyBox 命令表。

输出是**部分候选清单**，不包含 lua、网络、lmbench、iozone、cyclictest
等组，不能用作总体覆盖率分母，更不代表任何测试已启动或通过。后续须
结合完整测试入口和实际执行日志，区分启动、通过、失败和未支持。

LTP 目录出现符号链接时工具拒绝继续，避免把与脚本 `[ -f ]` 语义不同的
枚举误当成完整清单。它不挂载、不写入源镜像；需要宿主机 `debugfs`。

`scripts/basic-image-inventory.sh <镜像>` 单独提取两套 basic 脚本中的
入口，检查每个文件可读取且可由 `readelf` 解析，输出路径、SHA-256 和
ELF 解释器。它需要 `debugfs`、`readelf` 和 `sha256sum`，不执行测例，
也不验证解释器是否存在。解析或读取出错时返回非零，输出可能不完整。
对当前 RISC-V 评测盘，两套各 32 项，同名程序哈希均一致，64 项均请求
`/lib/ld-linux-riscv64-lp64d.so.1`；盘根没有该路径。测试执行仍须单独统计。

原始基线（`logs/run/basic-getpid-attempt.txt`）中，ext4 探针可读文件但
`exec` 失败。之后已接入受限 ext4 exec 及 Linux ABI；最新逐项结果、
运行口径和未支持项见 `docs/spec/basic-compatibility.md`。

例如，将输出保存到忽略的日志目录：

```sh
mkdir -p logs/run
./scripts/inventory-image-cases.sh images/oscomp-preliminary-riscv64.img \
  > logs/run/inventory_partial.tsv
```
