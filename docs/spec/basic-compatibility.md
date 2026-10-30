# RISC-V basic 测试兼容性（阶段结果）

运行：

```sh
./scripts/basic-baseline.sh images/oscomp-preliminary-riscv64.img
# 按清单顺序在同一台三核 QEMU 和同一个可写快照中重复：
./scripts/basic-shared-runner.py images/oscomp-preliminary-riscv64.img
```

该脚本从只读镜像提取 `run-all.sh` 的入口，在 Docker 临时源码副本中构建，
每项使用独立 QEMU（单核、独立 xv6 磁盘快照、只读评测盘）和超时。启动器
先切换到测例所在目录，再执行真实 ELF；记录子进程退出状态和完整串口日志。
`scripts/basic-runner.py` 对已知程序检查具体成功输出，错误、超时、无验证器
及缺少证据都不会计入通过；分母包含全部入口。可用 `BASIC_CASE_TIMEOUT`
设置每项超时秒数，用正则 `BASIC_CASE_FILTER` 选择子集。返回码按当前运行
集合是否达到 80% 计算；筛选子集不能代表完整覆盖率。

## 实测

2026-10-30，`logs/run/basic-baseline-pGP79Fqb/results.json`：
`/musl/basic` 27/32，`/glibc/basic` 27/32，合计 54/64（84.375%）。
两套同名程序当前字节相同，分别运行不表示不同 libc 实现均已覆盖。
每项日志在同一目录。单 VM 顺序运行结果：
`logs/run/basic-shared-_wiyat92/results.json` 中每套 26/32，总计
52/64（81.25%）。`pipe` 的两个并发输出发生交错，无法满足严格输出
校验，虽退出 0 仍不计通过；独立单核运行通过。通过判定依赖程序输出和
退出码，不等价于完整的 Linux syscall 一致性测试；尤其部分测例自身断言
不充分。

两种运行均未计通过：`mmap`、`munmap`（缺少文件映射）、`mount`、`umount`
（没有挂载实现；后者即使退出 0 也不计通过），`openat`（当前 xv6 可写层
不支持超过 14 字节的路径分量）。不应依赖这些测试的返回值推断内核已实现
相关能力。

## 环境与限制

- 评测盘根没有 ELF 请求的 `/lib/ld-linux-riscv64-lp64d.so.1`，只有
  `/glibc/lib/ld-linux-riscv64-lp64d.so.1`。对 `/musl/`、`/glibc/` 下程序，
  `exec` 显式将该解释器路径映射到后者；其余路径不做此映射。
- 只读 ext4 和可写 xv6 层是受限联合视图，不支持通用 copy-up、白化、符号
  链接、长可写文件名和完整 mount；未覆盖操作可能返回错误。评测盘不会
  被写入，QEMU 使用快照；xv6 可写层内容不代表评测盘内容被修改。
- mmap 当前只支持受限的私有匿名映射；clone 仅支持不共享地址空间且
  带 SIGCHLD 的形式。未实现的 syscall 返回 `-ENOSYS`。时间接口依赖
  QEMU virt 的 RTC 和 10 MHz timebase。
- ext4 inode、目录和 extent 的 metadata checksum 尚未完整验证；目前只可
  用可信测试镜像，不能安全地执行不可信或损坏镜像。
- `scripts/test-ext4-sparse.sh <镜像>` 在临时 ext4 副本上验证稀疏 loader
  的逐字节读取和目录枚举；不修改原镜像。
