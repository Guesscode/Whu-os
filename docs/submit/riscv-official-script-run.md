# RISC-V 官方脚本执行检查

## 最新复测：BusyBox

在 `xv6-test` 工作区补上文件到管道的 `sendfile`（71）和管道读取端使用的 `ppoll`（73）后，官方 musl BusyBox 脚本输出了完整的 55 条测例结果：**30 条 success，25 条 fail**，起止标记均出现。glibc BusyBox 仍在 `clone(0x1200011, ...)` 处失败，未进入测试组。独立 basic ELF 复测为 **58/64 通过**，无已通过项回归。

这次复测使用临时目录中的测试启动器向 BusyBox 传入脚本路径；内核源码与当前 `xv6-test` 工作区一致。详细结果在 `/tmp/xv6-test-run-80ATIx/final-busybox-result.json`，客体输出在同目录的 `all-scripts.log`。

## 首次检查（修复前）

镜像：`images/oscomp-preliminary-riscv64.img`；环境：`zhouzhouyi/os-contest:20260510`。通过镜像内 BusyBox shell 尝试运行每个 `*_testcode.sh`。

| 测试组 | musl 退出码 | glibc 退出码 | 组标记/测例 |
|---|---:|---:|---|
| basic | 2 | 127 | 均未出现 |
| busybox | 2 | 127 | 均未出现 |
| cyclictest | 2 | 127 | 均未出现 |
| netperf | 2 | 127 | 均未出现 |
| lmbench | 2 | 127 | 均未出现 |
| iperf | 2 | 127 | 均未出现 |
| libcbench | 2 | 127 | 均未出现 |
| libctest | 2 | 127 | 均未出现 |
| ltp | 2 | 127 | 均未出现 |
| iozone | 2 | 127 | 均未出现 |
| lua | 2 | 127 | 均未出现 |
| unixbench | 2 | 127 | 均未出现 |

24 个入口均未进入测试组，测例执行数为 0。musl BusyBox 报 `can't open ...: Invalid argument`；glibc BusyBox 动态加载时报 `cannot apply additional memory protection after relocation: Function not implemented`（系统调用 226，`mprotect`）。

独立的 basic ELF 逐项测试已通过 58/64；该结果不代表官方脚本成功运行。完整尝试数据见 `/tmp/whu-localtest-55e3Zz/all-scripts-result.json`。
