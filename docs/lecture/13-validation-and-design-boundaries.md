# 第 13 讲：怎样知道改对了，又该怎样理解复杂性

[课程目录](README.md) · [上一讲](12-build-and-docker.md) · [逐文件导读](14-file-by-file-guide.md)

## 1. 不同测试回答不同问题

```mermaid
flowchart TD
    A["源码与构建检查"] --> Q1["能否得到正确架构的 ELF？"]
    B["入口/多核/服务测试"] --> Q2["机器是否按约定启动并同步？"]
    C["ABI/ELF/FP 与 usertests"] --> Q3["进程/内存等已有行为是否保持？"]
    D["官方 basic"] --> Q4["真实测试盘上的这些程序是否符合判定？"]
    E["微基准"] --> Q5["被测局部操作在当前环境花多久？"]
```

“编译通过”“能看到 shell”“某项退出 0”“输出也通过验证”分别是不同证据。
它们不能互相替代，更不能把其中一个概括成“全部官方评测通过”。

## 2. 当前已有结果是什么

以下是合并候选在 `zhouzhouyi/os-contest:20260510` 中的实际结果；镜像 ID、
工具版本、日志和复现口径见[双架构验收记录](../spec/firmware-dual-entry-validation.md)。

| 测试 | 结果 | 它说明什么 |
| --- | --- | --- |
| 入口汇总 | 18 个汇总组全部通过 | 每组内部仍包含多个检查，不是只有 18 个底层测试 |
| FDT ASan/UBSan | 25/25 | 构造的解析边界和资源用例通过 |
| 故障/电源 | 27/27 | 已测非法配置、早期故障、超时、迟到核、客体关机/重启符合预期 |
| RV 多核 | 1/3/8 核，Sstc 开启/禁用 | 这些实际启动配置通过 |
| LA 多核 | 1/4/12 核 | 这些实际启动配置通过 |
| 原生快速组 | RV 与 LA 均通过 | `usertests -q` 输出 `ALL TESTS PASSED` |
| RV 官方 basic | 64 项：60 通过、2 非零退出、2 验证失败 | 这批程序的逐项状态 |
| LA 官方 basic | 64 项：60 通过、2 非零退出、2 验证失败 | 单独运行 LA 盘得到同样数量，不是复制 RV 结论 |

原生 ABI、Linux 静态/动态 ELF 和标量 FP 也在矩阵里实际运行。
非零 RV 主核专项和后续四核 smoke 均通过，说明主核身份不是只在文档里说可以变化。

6 个启用的慢测试 `bigdir/manywrites/badwrite/execout/diskfull/outofinodes` 不在 quick 组中。
`linkoverflow` 被注释，不是额外启用的第 7 个慢测试。
独立 grind/stressfs/logstress、ext4 专项及其他官方组也不能因 quick 通过就计为已运行。

## 3. 60/64 不能只看除法

每个架构分别统计 musl 目录 32 项、glibc 目录 32 项，各有 30 项通过。
合计 `60/64=93.75%`，但这不是整个比赛全部测例的通过率。原入口阶段是 54/64；
2026-11-13 的长文件名和文件映射增量补齐了 openat、mmap、munmap，未放宽断言。
还要区分官方目录标签与具体二进制内容；RV 两目录同名 ELF 哈希相同，不能据此宣称覆盖了两套不同 libc 的所有实现。

下表为2026-11-13当时的每目录未通过情况；阶段6后来交付真实FAT16挂载，最新状态另见状态表：

| 程序 | 当前状态与主要边界 |
| --- | --- |
| mount | 当时非零退出，尚无默认请求的FAT分区及对应后端 |
| umount | 前置 mount 失败后跳过卸载，虽退出 0，新 validator 仍正确判失败 |

validator 是根据预期输出和行为判断结果的程序。
退出 0 只是程序自报成功，尤其对不支持的功能，不能代替有效验证。
LTP、libctest、Lua、网络及完整 BusyBox 等官方套件没有因此变成已运行。
另行运行的四个 BusyBox applet 探针，RV 为 4/8、LA 为 0/8，分别暴露页保护和
高虚拟地址 ELF 连续分配的问题，详情见[负载探针](../spec/workload-probes.md)。

## 4. 为什么回归要比较“身份”，不只比较“总数”

教学例子：旧版本 A、B、C 三项通过，新版本 A、B、D 三项通过。
都是 3 项，却把原能用的 C 弄坏了。新增 D 掩盖不了这个回退。

[basic-compare.py](../../scripts/boot/basic-compare.py) 对照
[basic-baseline.json](../../scripts/boot/basic-baseline.json)，按磁盘散列、架构、libc 和测例身份比较。
已有结果保留原通过身份，并把新增能力纳入基线，目前保护各架构 60 项。
`basic.py` 默认每项独立单核启动；`--shared` 则在同一客体中连续运行以检查残留状态。
两种方式分别报告结果，不能用其中一种替代另一种。

## 5. 性能数字怎样读

比赛成绩页里，lmbench 的 `Pipe bandwidth` 同一行可以同时出现 `baseline = 127.244 MB/sec` 和 `score = 0.0`。前者是平台的参考带宽，后者是该项得分。这两列都没有给出客体实际传了多少数据。判断管道快慢，需要在对应架构的原始日志中找到 lmbench 分组标记和程序打印的带宽。当前默认入口只调用六个套件，已保存的双架构日志里都没有这个分组。[线上分组回执与入口核对](../spec/official-test-status.md#lmbench-与-ltp-线上分组回执)

每配置独立启动 7 次，保存原始数据，报告 median/min/max。
median 是中位数，不是挑一个最好看的最快值。以下为 2026-11-12 入口合并候选的
ns/op 中位值；不是此次 Linux 兼容性增量的性能提升数据：

| 测量 | 对照 | 候选 | 可以支持的结论 |
| --- | --- | --- | --- |
| RV timer 设置 | SBI 2004.600 | Sstc 188.200 | 当前组件测试中直接 Sstc 路径成本更低 |
| RV ZERO 页取还 | global 7805.850 | batch 6354.350 | 当前批量微基准中锁合并有效 |
| LA ZERO 页取还 | global 5995.812 | batch 5286.320 | 当前批量微基准中位数降低 |

教学算法：若一次操作从 100 ns 变成 80 ns，耗时减少 `(100-80)/100=20%`。
若该操作只占应用总时间的 1%，即使局部省 20%，也不能把整个应用直接说快了 20%。

当前没有“原内核对新内核”或“F7LY 对当前”的受控 A/B。
QEMU TCG 的宿主计时还会受调度和模拟开销影响，不能直接当成实机 CPU 周期。
入口变短、目录更少、接口已存在，都不是性能实测。

## 6. 哪些复杂性是在防止真实错误

| 当前保留机制 | 删除后可能发生什么 |
| --- | --- |
| 栈/BSS 隔离 | 清零擦掉当前函数现场 |
| RAM 减保留区 | 把固件/DTB/内核当空闲页分配 |
| 独立主核 ID | 非零主核无法正确完成公共初始化 |
| 资源发布门/调度门 | 次核使用未准备对象，或失败后继续运行 |
| TLB 同步后回收 | 旧映射写入已分配给别人的页面 |
| LA ESTAT 分类 | 正常撤销中断被误判故障，或真实异常被吞 |
| 标量 FP 保存与 exec 清零 | 进程间计算状态互相污染 |
| DMA PA 转换 | LA 设备读写错误地址 |

这部分代码可以改写得更容易读，但不能仅为缩短入口而删除其效果。
而固件参数解析、平台电源服务不需要都挤在 `entry.S/start.c`，所以当前把职责分到对应模块。

## 7. 哪些能力当前没有提供

这是最终范围说明，不是在说原单 RV 内核曾经具备这些功能：

| 没有提供的机制 | 当前采用的简单做法 |
| --- | --- |
| 任意稀疏硬件 ID→逻辑槽映射 | 连续硬件 ID 直接索引，主核 ID 单列 |
| 多 CPU 并发进入冷入口的选举 | 使用已核对的固件唯一冷入口契约 |
| DTB 副本搬迁、引用计数 | 保留原 DTB，不归还给分配器 |
| 热插拔、stop/restart、休眠恢复、降级启动 | 一次严格启动，有界等待 |
| 旧 RV 固件没有 RFENCE 时的备用后端 | 当前要求已验收的 RFENCE；LA 必需同步仍保留 |
| ASID 标签分配、按 CPU 页缓存、高阶页、懒 FP、tickless | 不承诺空接口；保留实际使用的小接口 |
| 完整 PCI 框架、MSI-X、任意实机支持 | 仅已确认 QEMU/VirtIO/INTx 路径 |
| 完整 Linux/可写 ext4 | 保持真实已实现的子集及错误返回 |

tickless 指不再依赖固定周期 tick、按下个实际事件安排 timer 的设计；当前仍保持 100 ms 语义。
退出的 `dtb.relocate`、`sync.backend` 和 allow-degraded 等配置会明确拒绝，避免用户误以为已生效。

## 8. 文档和 AI 协定为何也算改动

源码说明“怎样执行”，契约说明“调用者可以依赖什么”，验证记录说明“哪些行为实际检查过”。
ADR 记录设计选择，spec 记录接口与实现映射，`agent.md` 限定后续修改的边界。

当前协定要求只按已确认 Docker 条件实现、保持薄入口、保留正确性，不用空成功或删测试掩盖缺口。
课程帮助理解最终代码，不构成另一套设计契约；发生矛盾时以源码、ADR 0005 和最终 spec 为准。

## 9. 复现命令和证据在哪里

以下是当前复现方式的示例，路径应替换为本机实际资源：

```sh
export DOCKER_BIN=/path/to/docker.exe
bash scripts/firmware-entry-test.sh
bash scripts/boot/docker-basic.sh riscv-qemu /path/to/oscomp-preliminary-riscv64.img
bash scripts/boot/docker-basic.sh loongarch-qemu /path/to/oscomp-preliminary-loongarch64.img
```

若 Docker Desktop 不能 bind WSL 路径，可设置实际的只读来源容器和镜像目录；
它们不是内核固定依赖。换机器须保存镜像 ID、源码散列、QEMU 命令、退出码和日志。

已有证据根目录：

- `logs/run/firmware-validation-dRm4WnhF/`
- `logs/run/basic-docker-riscv-qemu-cbDQKcG4/`
- `logs/run/basic-docker-loongarch-qemu-0DDjB4jY/`

日志被 Git 忽略，别的克隆不一定存在；带具体结果和源码映射的当前说明见
[双架构验收记录](../spec/firmware-dual-entry-validation.md)。
如果未来代码改变，要重新检查相关行为，不能仅因为旧日志还在就沿用“已通过”。
