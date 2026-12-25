# TCP 与块层写回四组合复测

[11 套件得分](icount-tcp-io-20261221.tsv)及[网络和 iozone 逐项测量](icount-tcp-io-metrics-20261221.tsv)均为本地回放，尚无新线上回执。使用 QEMU 9.2.1、单核、1 GiB、`-icount shift=3,align=off,sleep=off -rtc base=utc,clock=vm`。构建入口为 make all，运行 RV 和 LA 各自的 musl 与 glibc。用 d1bb3a3 裁判和 scripts/boot/historical_scores.py 折算，LTP 按 libc 跨架构合并后每项最高 500 分，libctest 只计 musl。表中保留四格原始分数。

## 版本与机制

- vme21 和 vmconfirm21 为同一内存版本，分别为 2669.9006 和 2670.1711 分。远端 b3c819a 包含该实现和评测记录。
- tcp21 仅修改 TCP，得分 2676.0487。对齐的 IPv4 回环大块收发在单核上每批最多处理 32 页。复制首页，后续页由队列持有独立引用，以写时复制隔离发送方和接收方。窥读和分段读取保留队列引用，短写复用共享槽前先复制旧内容，避免覆盖仍在排队的后缀。槽位复用或关闭时释放引用。多核、非对齐、非驻留、多向量和已有连续块等情况继续走复制路径。
- fullnet21 将上述入口收紧至超过 16 KiB 的整页批次，保留小块内存压力下的短写行为。块层使用哈希链查找脏页，写入时追加槽号，仅在乱序排空时按块号做稳定基数排序。整批写回成功才清除索引。p3 和 p4 仍各保留 320 和 64 页。

## 专项证据

RV musl 单独运行原始 iozone，内存版 35.202545，合并版 35.239192，把 p3 增至 1280 页后为 35.239205。额外 3.75 MiB 未带来可观收益，未采用。探针在后段 4096 次 1 KiB 写入中记录到等待挂载锁约 256 万时钟刻度，lwext4 调用约 129 万刻度。等待时间包含调度和其他进程执行，不能直接折算为可消除的 CPU 开销。

两架构单核和四核均通过 linux_socktest tcp-blocks 与 linux_socktest。单核两架构通过 linux_ext4test interfaces。宿主机从 virtio_disk.c 提取索引、记录和排空函数，用内存后端在压力排空的第三次请求注入失败，验证原索引和重试内容。每个分区另做 30000 次随机写，对照最终字节。测试使用 ASan 和 UBSan，因运行环境限制关闭泄漏检测。此项模拟不覆盖真实设备故障。

本地证据位于 logs/run/fs-decision-1220 下的 mix21、netmap21.log、wbcheck.sh、io21.log、netwb21.log 及各轮同名目录。

## 验收结果

fullnet21 实测 2675.9575 分，较 vmconfirm21 增加 5.7864 分，距 2687.75 仍差 11.7925 分，距 2710 差 34.0425 分。iperf 增加 5.9027，iozone 增加 0.1451，netperf 降低 0.0582。相较 tcp21 总分低 0.0912，cyclictest 降低 0.1752，iozone 增加 0.1452。单轮结果不足以判定写回改动能稳定增加整机总分。

44 组均结束并计分，两架构正常关机，镜像与构建产物前后散列一致。与 vmconfirm21 对比没有正分项归零，LTP 逐项得分一致，3310 项退出码为零。两架构 musl 的 sigtimedwait01 和 sigwaitinfo01 共超时 4 次。严格验证仍返回 1，涉及 libctest 未全通过及 iozone 原始向量模式不受支持。
