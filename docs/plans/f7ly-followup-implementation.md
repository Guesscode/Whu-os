# 参照 F7LY 节奏的后续代码编写计划

状态：实施中（P1 的 fd 引用与文件上下文共享已提交；P2 已完成 mm 所有权迁移、基础 `CLONE_VM`、共享 sighand 与 `CLONE_SETTLS` 初步接线，完整线程组仍未完成）。决策见[ADR 0007](../adr/0007-follow-f7ly-sequence.md)，
目标行为见[下一阶段规格](../spec/next-stage-functional-contract.md)。
本计划以当前 `xv6-test` 源码为起点；每批开始先核对 HEAD、差异、官方盘与
固定 Docker/QEMU 画像。F7LY 提交只提示推进顺序，不作为可复用测试结果。

## 执行规则

每批先做最小可运行切片，再扩展错误与并发路径，最后回归受影响的原程序。
功能提交应能独立构建；公共接口的定义、声明、全部调用者和对应 spec 同批
更新。测试按故障严重程度分级，避免反复运行只能证明局部行为的低级专项：

1. **一级：会破坏数据或系统正确性。** 涉及磁盘写入、页表、并发锁、资源
   回收和 ABI 公共路径时，先用能触发风险的专项定位，再跑双架构原始负载
   与重启/故障场景；保存完整日志与输入身份。
2. **二级：会使主要程序无法运行。** 涉及 syscall、exec、目录、文件读写时，
   以受影响的 basic、BusyBox、Lua、libctest 或文件原程序为主要验收；专项
   仅用于定位失败，不把专项通过当成功能完成。
3. **三级：局部行为或诊断变化。** 编译、静态检查和一个直接消费者足以验证；
   不重复跑全套低级测试。若发现内存破坏、死锁或数据丢失，立即升为一级。

只有源码与输入相同的原程序实跑可计新成绩，结果统一更新
[状态表](../spec/official-test-status.md)。

### P0：锁定基线和调用需求

1. 冻结当前四组合的原 basic、BusyBox、Lua、libctest 身份与输入散列；核对
   现有 `clone` 拒绝参数、futex 缺号、`pread64`/`readv`/`writev` 已有行为。
2. 从原失败用例提取 pthread/futex 的实际 flags、operation、timeout、
   `set_tid_address`/robust 参数；从 iozone/lmbench/UnixBench 提取文件大小、
   路径、定位写/同步、进程间同步及执行链。形成支持/拒绝矩阵。
3. 将已有 `linux_fd`、`linux_vm`、`linux_pread`、`linux_filetest` 等专项映射到
   后续批次，不新增只检查内核返回常数的空测试。

交付：需求矩阵、基线收据与可复现命令；不改 syscall 行为。

### P1：fd 引用与共享资源接缝

主要文件：`kernel/proc.h`、`proc.c`、`file.h`、`file.c`、`sysfile.c`、
`linux_fs.c`、`linux_mmap.c`、`linux_poll.c`、`exec.c`、`defs.h`。

1. 定义 fdget/fdput、安装和摘槽接口：槽锁内取得 OFD 引用，解锁后读写，
   最后 put 可以睡眠；遍历并迁移所有裸 `ofile[]` 消费者。
2. 把可共享的 files、fs/cwd、sighand 上下文做成独立引用对象，先由普通
   fork/exec/exit 消费。保持当前不支持的 clone 组合拒绝不变。
3. 写明锁序与失败回收；同一个 OFD 的偏移、status flag 和不同 fd 的
   CLOEXEC 维持原语义。

通过门槛：受控 fdget/close/dup 交错，fork/exec 失败回收，原 fd/文件专项、
双架构 basic/BusyBox 无回退。共享 FS/FILES 的 clone 语义须由真实父子生命周期
验证；P1 是 P2/P3 与新后端公共接线的前置。

实施记录：`524627f` 已把 fd 槽和 NOFILE 限额移入独立 files 对象；普通
fork 拷贝，最后引用在 exit 关闭槽位。双架构 `usertests -q` 通过；RISC-V
官方盘的原 basic 清单 64/64、限定的 BusyBox 消费者 8/8 通过，收据在
`logs/run/files-original-GxKqjMkx/`。这 8 项不是完整 BusyBox 套件；这些结果
记录的是 `524627f` 时的状态，不覆盖后续共享语义。

实施记录：`9c88215` 接通 `CLONE_FILES` 与 `CLONE_FS` 的引用共享，并把 cwd
状态访问移到 `fs_context` 锁下；`user/linux_task` 用子进程关闭父表 fd、子进程
切换 cwd 后由父进程观察的场景验证共享语义。RV 与 LoongArch 的 `linux_task`
和完整 `usertests -q` 通过，收据分别在
`logs/run/smoke-docker-riscv-qemu-fShlnGvM/` 与
`logs/run/smoke-docker-loongarch-qemu-FMnZ1bhi/`。目前未共享 sighand，且
该提交当时仍拒绝 `CLONE_VM`；这是 P1 共享文件上下文切片的历史状态，不代表当前行为。

### P2：共享 mm、独立 task 与 clone

主要文件：`kernel/proc.*`、`vm.c`、`linux_mmap.*`、`exec.c`、`trap.c`、
`kernel/arch/` 两侧现场与 `sysproc.c`。

1. 将页表、VMA、brk 和用户映射所有权集中到有引用的 mm；每 task 独立
   内核栈、trapframe、TLS、TID。先做双 task 共享读写和明确的最后引用回收。
2. 对 `CLONE_VM/FILES/FS/SIGHAND/THREAD` 建立合法组合与拒绝顺序，
   再开放实际组合。先保持普通 fork 的独立 mm 语义，再做共享线程组。
3. 更新 fork/exec/exit、信号、wait、getpid/gettid 和 clear-child-tid 生命周期；
   PTE 撤销与远端 TLB 确认后才能释放物理页。共享 mm 下的 mmap/munmap/
   mprotect 与用户拷贝用真实并发验证。

通过门槛：两架构单核及多核共享数据/TLS、坏地址、OOM、fork/exec/exit
交错、映射拆分与回收；既有内存和 ELF 回归不退。P2 稳定后开放 P3。

实施记录：`7f32391`、`d5099a4` 与 `e42f27f` 将 TLB 状态、页表根、`sz`、brk
和 VMA 集中到引用对象 `mm_context`。`11aa971` 开放独立 task 之间的
`CLONE_VM`，保留普通 fork 独立地址空间；共享 mm 的用户执行通过公平 ticket
入口串行化，并在切换时重绑固定地址 TRAPFRAME。`linux_task` 四轮父子共享写入
让父子同时 runnable 并显式 yield；随后 RV 与 LoongArch 的 `usertests -q`
均通过，日志为 `logs/run/smoke-docker-riscv-qemu-s6tT0RZl/` 与
`logs/run/smoke-docker-loongarch-qemu-cUtpG6dM/`。

实施记录：`13cae64` 为共享 mm 的 clone 增加引用计数 sighand，并在 exec 前准备
私有副本，只有 exec 成功才替换；`linux_task` 覆盖 handler 跨 task 可见，以及
共享 sighand 的子 task exec 不改父 task handler。随后接通 `CLONE_SETTLS`：按
RV/LA 各自 syscall 参数槽读取 TLS，并只为带 flag 的子 task 初始化 trapframe TP。
`linux_task` 检查子 task 看到指定 TP、父 task TP 保持不变。最终无诊断输出源码快照
双架构执行 `linux_task,usertests -q` 均通过，收据为
`logs/run/smoke-docker-riscv-qemu-I07p0nGB/` 与
`logs/run/smoke-docker-loongarch-qemu-aXakpc1X/`。调试迭代中曾出现等候
`linux_task: PASS` 的超时；移除阶段诊断输出后，两架构最终整合回归通过。

目前仍缺 `CLONE_THREAD`/TGID、`exec`/`exit_group` 对同组 task 的语义、并行执行
同一 mm（当前以 ticket 串行化）、坏指针与 OOM 交错的原始 pthread 负载门槛；
P2 尚未完成，P3 暂不开放。

后续集成复核定位到共享 mm ticket 等待与 wait4 的锁依赖：调度器原先持有排队 task
的 `p->lock` 等 ticket，正在运行的父 task 若检查该 child 会阻塞，无法离开当前 mm。
现已改为先释放 task 锁再等 ticket，获得轮次后重新检查 task 状态；取消失效预留时
推进队列。task 返回调度器时按当前 `p->mm` 释放轮次，兼容运行期间成功 exec 换 mm。
两架构多核 guest 均连续运行两次 `linux_task` 和完整 `usertests -q` 通过，收据：
`logs/run/smoke-docker-riscv-qemu-kudkuvUZ/`、
`logs/run/smoke-docker-loongarch-qemu-axM7PKBq/`。初次重构验证曾捕获 `panic: mm leave`，
修正 exec 换 mm 后离场对象后，最终双架构回归通过。

### P3：futex、robust 与 pthread 原用例

主要文件：新增有实际调用者的 futex 模块，`kernel/syscall.*`、`sysproc.c`、
`proc.*`、信号与等待路径。

1. 实现 WAIT/WAKE 的 key、原子比较和等待登记，处理唤醒/超时/信号/退出
   竞争；先验 PRIVATE，同 mm/跨 mm 的共享 key 按实际映射身份推进。
2. `clear_child_tid` 清值并唤醒；再实现 robust 链与 OWNER_DIED，最后处理
   原 cancel/detach/once 用例需要的信号和退出顺序。
3. 原 libctest 四组合逐身份重跑，记录仍缺的 socket、glibc 契约、locale
   与超时；不能用单个 pthread 探针代替完整原断言。

通过门槛：create/join、mutex、cond、sem、robust/cancel 原身份及丢唤醒
压力测试；无 task/mm/等待节点泄漏。F7LY 的 `1b03e5a0` 是历史起点，
不作为本批实现模板或验收门槛。

### P4：文件接口与 libcbench

主要文件：`kernel/file.*`、`sysfile.c`、`syscall.*`、`fs.c`、`fat16.c`，
必要时 `linux_mmap.c`；用户专项在 `user/`，运行入口在 `scripts/boot/`。

1. 保留并回归现有 `pread64`、`readv/writev`、原生 rename；实现需求矩阵中
   确有消费者的 `pwrite64`、truncate/ftruncate 和同步接口。只对具备真实
   后端语义的组合开放；FAT16/只读 ext4 仍按各自能力返回错误。
2. 将位置 I/O 改成内核缓冲与有界分段，保证坏用户指针、短写、追加、
   OFD 偏移与 mmap 一致性；截断与现有映射冲突先按规格拒绝。
3. 运行 libcbench 原入口，定位非文件瓶颈；不因后端容量不足而删除原负载。

通过门槛：位置与链接/重命名专项、重启读回、故障注入、双架构原 ABI 回归。
同步能力须核实设备 flush 才能计为实现。

### P5：lwext4 后端与真实辅助盘

主要文件：新增上游 C 源码及专用配置/许可清单、适配模块；
`kernel/disk.h`、`virtio_disk.c`、`linux_mount.*`、`linux_fs.c`、`file.*`、
`sysfile.c`、`scripts/mkaux.py`、`Makefile`。

1. 固定上游版本、SHA、许可与特性矩阵；先用独立内存/文件块设备验收
   长名、目录、读写、链接、rename、截断、ENOSPC 和 open-unlink。
2. 在辅助盘新增 p3：镜像生成、MBR 解析、slice/minor、raw 写忙保护与
   `/dev/vda3` 一起交付；保留 p1/p2 字节和官方盘只读性。
3. 后端对象以挂载实例+inode 标识；公共层接入 mount/open/stat/getdents/
   cwd/dirfd、定位 I/O 与卸载引用。先接基本文件接口，再分别接 exec/mmap
   的写互斥、映射可见性与 EOF 规则。

通过门槛：双架构 guest 真实块 I/O、重启读回、4 MiB 与两份 8000 KiB 文件、
open-unlink、忙卸载、故障/回滚和默认 FAT/native 回归。宿主 lwext4 测试
不算 guest 接线通过。

### P6：原文件负载与本机 socket

1. 按原路径与资源运行 iozone、lmbench、UnixBench；每个脚本核对真实内容、
   子进程状态、容量、耗时和未运行项。写入目录与官方只读执行文件分离。
2. socket 另立独立规格与代码批次，先按原 functional/socket 调用表实现
   本机 IPv4 回环 UDP/TCP，再处理 NONBLOCK、poll、信号、关闭及耗尽。
3. 固定最终源码与输入，运行双架构平台无输入提交链、basic、BusyBox、Lua、
   完整 libctest、原生/SMP/文件故障回归；逐身份对照原基线。

P6 不把 iozone 的完成等同于网络或 libctest 完成；不同套件分别记账。

## 接口与批次依赖

```text
P0 需求/基线 → P1 fd/上下文引用 → P2 共享 mm/clone → P3 futex/robust
                           └────────→ P4 文件接口 ─────→ P5 lwext4 → P6 文件负载
P2/P3 的稳定等待与生命周期 ───────────────────────────────→ P6 socket
```

P5 的上游源码调研与独立后端测试可与 P2/P3 同时准备；公共文件接线遵守
P1/P4 的所有权合同。原[两线合作草案](next-stage-linux-compatibility.md)中的
C0、11A—11E、B0—B5 提供细节；冲突时以本计划的批次顺序和
[目标规格](../spec/next-stage-functional-contract.md)为准。教学背景见
[第21讲](../lecture/21-libctest-futex-and-lwext4.md)。
