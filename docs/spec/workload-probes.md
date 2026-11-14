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

## 阶段 4 已识别依赖（历史）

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

## 阶段 5A 初次复验（2026-11-14，补 AT_RANDOM 前）

`fix/platform-submission / 945cef8` 加稀疏 LOAD 实现和本轮未提交工作区快照，使用
`zhouzhouyi/os-contest:20260510`（ID `sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d`）。
通过上述 `docker-workloads.sh` 分别传入 `/home/sevailen/whu-os/images/` 下的
`oscomp-preliminary-riscv64.img` / `oscomp-preliminary-loongarch64.img`，单核、RV 128 MiB / LA 256 MiB。
两架构 musl 各 4/4；glibc 各 4 项用户故障，合计各 4/8，运行器均返回 1。
官方盘前后散列保持一致；没有改变 RAM 或重写测试 ELF。

LA 已越过原连续分配导致的 exec 阻塞。两架构 glibc 的当前首个故障均读取虚拟地址 1，
尚未到 mprotect：实际 ELF 的 auxv 分发表把 AT_RANDOM(25) 写入全局指针，随后读取
该指针的 16 字节生成 canary；现有 auxv 未提供 25，全局初值为 0。稀疏前错误覆盖页 0
的连续分配掩盖了此访问，现在保持空洞如实失败。随后两架构 shared basic 的 64 项
也全部在地址 1 故障，原 60 项身份全部回退，见 `basic-docker-riscv-qemu-p6JK59YV`
和 `basic-docker-loongarch-qemu-NyliBEsA`。因此随机源/AT_RANDOM 已成为保持阶段 5
验收基线的必要前提，需要具体范围调整；不能以伪造随机内容、恢复页 0 或降低基线绕过。

当前工作树中的证据（每轮含源码散列、镜像散列及真实命令）：

- `logs/run/workloads-docker-riscv-qemu-2Go4sRef/`。
- `logs/run/workloads-docker-loongarch-qemu-4YzO0yUz/`。
- `logs/run/stage5-glibc-triage-48mlPx2k/`：只读提取 ELF、故障指令和 auxv 指针数据流；
  RV PC `0xd0db2`、LA PC `0x12018e15c`，详见 `auxv-dataflow.txt`。

这些是 5A 的局部负载结果，5B 和完整阶段验收另记于[阶段 5 计划](../plans/stage-5-elf-and-page-protection.md)。

## AT_RANDOM 与 mprotect 接入后的复验

同日、同 Docker ID、单核 RV 128 MiB / LA 256 MiB 和同一只读官方盘，运行器仍正确
返回 1：musl 各 4/4，glibc 各 4 项 guest-error，合计各 4/8。源码包含稀疏 LOAD、
真实 AT_RANDOM 及 syscall 226；每次运行的 `source.sha256` 记录完整未提交快照。

- RV：`logs/run/workloads-docker-riscv-qemu-k6Xyf3FE/`。
- LA：`logs/run/workloads-docker-loongarch-qemu-GoKOVh26/`。

glibc 已越过旧 canary 空指针和 RELRO 的 ENOSYS 阻塞，但现在在更后的启动路径
发生低地址取指故障：RV `sepc=stval=2`，LA `ecode=3, era=badv=0`。
日志包含身份、readlinkat、prlimit64、getrandom 等未支持调用；仅凭出现 ENOSYS
不能证明其中哪一个导致最后故障。本轮不新增这些 syscall，也不把原 4/8 误写成
全 BusyBox 通过。两架构 shared basic 则各恢复 60/64，原 60 个身份全部保留。

上面 glibc 故障发生在未映射低页，并非 LoongArch 专项的 QEMU PNX 异常递归；
两个问题分别记录，不把用户 ABI 缺口归为模拟器问题。官方盘测试前后散列一致。
