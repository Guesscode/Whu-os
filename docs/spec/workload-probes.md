# 小型实际负载探针

状态：运行器及双架构 Docker 调查完成；存在明确的能力限制。

`linux_run /absolute/path [args ...]` 是原生 xv6 包装程序：fork 后以实际路径 execve，
传递参数并等待，输出 `linux-run: <path> exit=<status>`。它不截获 Linux 程序调用，
也不伪造被测程序的输出。

`scripts/boot/workloads.py` 选择官方盘的 `/musl/busybox` 和 `/glibc/busybox`，按画像
独立启动 QEMU 客体。预期如下：

| 参数 | 预期退出 | 必须出现的完整输出行 |
| --- | --- | --- |
| `true` | 0 | 无 |
| `false` | 1 | 无 |
| `echo whu-workload` | 0 | `whu-workload` |
| `basename /aaa/bbb` | 0 | `bbb` |

每项输出保存真实串口日志、命令和状态，并记录未实现 syscall。程序退出符合预期不代表
记录到的可选 syscall 已实现。超时、exec 失败和用户异常另行标记。

仅报告这 8 项 / 架构；官方完整 BusyBox 脚本包含 shell、管道、文件操作等更多能力，
不在此通过率中。

## 2026-11-13 Docker 结果

使用总体计划指定的镜像及两份只读官方盘：

```sh
bash scripts/boot/docker-workloads.sh riscv-qemu <RISC-V 官方盘>
bash scripts/boot/docker-workloads.sh loongarch-qemu <LoongArch 官方盘>
```

| 画像 | musl | glibc | 合计 |
| --- | --- | --- | --- |
| RISC-V | 4/4 通过 | 4 项均退出 127 | 4/8 |
| LoongArch | 4 项 exec 失败 | 4 项 exec 失败 | 0/8 |

两次运行器均返回 1，正确报告未通过项；这属于新增负载的能力调查，不是 basic
回归失败。宿主 / 容器和测试前后官方盘散列均一致。当前 worktree 的日志目录为：

- `logs/run/final/workloads-docker-riscv-qemu-zB6D8hxz`。
- `logs/run/final/workloads-docker-loongarch-qemu-F1Ca46S9`。
- `logs/run/final/elf-audit` 保存实际提取 ELF 的 SHA-256 及 readelf 头 / 段信息。

## 已识别依赖

**RISC-V glibc：缺少真实页保护。** 实际 BusyBox 是静态 ET_EXEC，无 PT_INTERP，
并非缺少解释器。四项日志均显示 syscall 226 请求
`mprotect(0x1b1000, 0x7000, PROT_READ)`，随后报告
`cannot apply additional memory protection after relocation` 并退出 127。
这是 ELF / RELRO 初始化需求；实现必须覆盖 ELF 区域，不能只保护 mmap VMA。

RISC-V musl 的成功项中也出现 79、96、135、144、146、174、176 的部分 ENOSYS
探测，不能因此把这些调用全部当成此次运行的致命依赖。

**LoongArch：连续 ELF 分配耗尽内存。** 两份 ELF 都是 machine=258、ELF64 小端、
ET_EXEC、flags=0x43，无 PT_INTERP / PT_DYNAMIC；LOAD 有序且不共享页，偏移同余合法。

| 文件 | 段 | 文件偏移 | 虚拟地址 | FileSiz | MemSiz |
| --- | --- | --- | --- | --- | --- |
| musl BusyBox | RX | 0 | 0x120000000 | 0x1f7888 | 0x1f7888 |
| musl BusyBox | RW | 0x1f7e48 | 0x1201fbe48 | 0x4e2 | 0x1d50 |
| glibc BusyBox | RX | 0 | 0x120000000 | 0x2bc9f6 | 0x2bc9f6 |
| glibc BusyBox | RW | 0x2bd130 | 0x1202c1130 | 0x690a0 | 0x6ff80 |

`kernel/exec.c` 首段以 `uvmalloc(pagetable, 0, ph.vaddr + ph.memsz, ...)` 装载，
而 `kernel/vm.c` 对整个区间逐页分配。由真实 ELF 和此算法可确定首段分别要求约
1,180,152 / 1,180,349 个物理页，超过该画像 256 MiB RAM。实际文件只约 2 / 3 MiB。
运行日志没有额外插桩区分 exec 内部失败分支；根因定位来自上述输入与源码对应。

后续应按实际 LOAD 稀疏映射，保留静态 ELF 编码的地址；不能搬低地址或增加内存
掩盖缺口。后续范围见阶段 4 计划，本次没有顺带实施这些新能力。

关联[阶段计划](../plans/stage-4-workload-probes.md)及
[ADR 0011](../adr/0011-workload-driven-abi.md)。
