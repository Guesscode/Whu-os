# ADR 0013：分离交互构建与平台提交构建

状态：已实施并完成 Docker 验证，结果见[平台提交契约](../spec/platform-submission.md)。
本记录保留首次平台接入及输出续修的范围；阶段6将运行清单和辅助盘扩充为完整basic/BusyBox及
MBR原生/FAT16，相关决策由[ADR0014](0014-basic-and-busybox-roadmap.md)补充，历史成绩不追改。

## 背景

平台执行 `make all` 后只按根目录约定名称启动内核。现有构建只提供内部路径，
本地运行器还会注入命令、使用不同磁盘顺序并强制 modern VirtIO，因此本地通过
不能证明平台能够开始测试。评测日志已证实两个架构都在加载内核前失败。

## 决策

保留 `make build` 的日常交互模式；`make all` 调用 `SUBMISSION=1` 的双架构构建，
输出 `kernel-rv`、`kernel-la`、`disk.img`、`disk-la.img`。两种模式的对象、用户程序
和磁盘全部隔离，切换时不借用旧的 init 或内核。

平台磁盘角色由已知配置决定：x0 官方 ext4，x1 原生可写文件系统。只读后端仅发送
读请求，不再要求设备必须宣告 RO feature；本地 snapshot/只读卷保护原始测试资源。
RV 根据真实 MMIO version 使用 legacy 或 modern 寄存器，公共队列采用两者都接受的
两页布局；LA 继续使用 PCI transport。

提交 init 启动简短的原生 runner，按已核实脚本顺序运行 musl/glibc basic 的真实 ELF。
输出 `basic-musl` / `basic-glibc` 分组；保留非零退出；单项超时中止剩余测试。
init 收集退出状态、同步原生盘，然后通过仅 PID 1 可调用的原生 poweroff 接口关机。
该接口不冒充 Linux reboot；此任务也不补 BusyBox、mount 或新的 Linux ABI 能力。

2026-11-14 输出适配续修：已有 `PLATFORM_SUBMISSION` 同时控制未实现 Linux syscall
的通用诊断打印。提交模式静默，交互模式保留，ENOSYS 返回不变。原因是动态装载器
在 execve 正文间发出可选调用，通用诊断会改变官方按行检查的输入，即使真实程序已成功。
统一按构建模式处理全部未实现 Linux 调用，不按程序名或 syscall 白名单绕过评分。

## 后果

提交模式与开发模式有明确的磁盘/启动约定，不能交换命令使用。固定 basic 清单对应
已核验的官方版本，测试盘变化时必须检查脚本及分组，不静默声称兼容所有年份。
双架构队列改为静态常驻两页以满足 legacy 连续物理布局：有两盘时共 16 KiB，
没有官方盘时只读队列仍保留 8 KiB。没有引入通用磁盘自动发现或完整 shell 解释器。

新增源码快照端到端检查，直接使用导出文件、平台顺序、1 GiB/单核和默认设备参数；
本地额外 `-snapshot` 仅保护源盘，不能替代对真实输出的断言。

提交日志不再提供未实现 Linux 调用的参数，需要在交互模式复现以定位后续依赖。
提交回归增加 execve 正文行位置检查，保留原有语义验证和失败分类；既有成功内容搜索
不能单独证明官方断言通过，也不能将静默误认为新增了对应 syscall 支持。

源码：`Makefile`、`kernel/platform/*/qemu/virtio.c`、`kernel/virtio*.c`、
`user/init.c`、`user/contest.c`、`kernel/sysproc.c`、`kernel/syscall.c`。
验证：`scripts/boot/docker-submission.sh`、`scripts/boot/submission.py`。
