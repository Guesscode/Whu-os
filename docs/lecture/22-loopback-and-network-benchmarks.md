# 第 22 讲　回环网络、iPerf 与 Netperf

WHU-OS 跑 iPerf 和 Netperf 时，客户端和服务端在同一台 QEMU 客体里，通过 `127.0.0.1` 通信。一次测试能跑起来，靠的是内核及时建立连接、收发数据和唤醒进程。平台拿多少分，还要看评分器能否从应用的输出里读到相应数值。

## 客户端什么时候可以连接

以 iPerf 为例。服务端先创建 TCP socket，绑定到 5001 端口并开始监听。客户端这时调用 `connect`，内核才找得到对应的监听端点。服务端随后用 `accept` 或 `accept4` 接下这个连接，两端就能在同一条连接上收发。

如果把服务端丢到后台便立刻启动客户端，客户端可能先执行 `connect`。正式入口让 `linux_netbench` 监督前台服务端。iPerf 每场都要等到相应的监听就绪行，再启动客户端。Netperf 等 `netserver` 首次就绪，后面五场使用该服务端，逐场执行。[启动器和就绪检查](../../user/linux_netbench.c) · [正式提交契约](../spec/platform-submission.md#网络测试)

## 同一个 fd 怎样走到回环后端

fd 是程序用来读写的文件描述符。公共文件层把 socket 端点保存在打开文件对象里。对 fd 执行 `dup` 后，两个 fd 仍指向同一个打开文件对象。关闭其中一个，另一个还能通信。最后一个引用关闭时，文件层才调用 `linux_socket_close`。同一个对象也让 `read`、`write`、向量 I/O 和 `poll` 各自找到后端操作。

A 维护这些公共文件和等待接口。B 的回环后端负责匹配端点、维护收发队列、判断哪些操作可以继续，以及回收端点。TCP 一个方向的缓存最多 64 KiB。UDP 按地址和端口投递，每条数据报保留边界，接收队列最多 32 个包且不超过 256 KiB，队列满时可以丢报。当前实现支持 IPv4 本机回环以及 ANY（任意本地地址）绑定。基准客户端用的是回环地址。[公共文件层](../../kernel/file.c) · [回环后端](../../kernel/linux_socket.c) · [网络接口契约](../spec/next-stage-functional-contract.md#loopback-network-contract) · [后端交付 PR #15](https://github.com/sevailen/Whu-os/pull/15)

## iPerf 和 Netperf 各测什么

iPerf 看数据流能传多快，也能观察 UDP 丢包。提交入口中，TCP 和 UDP 各要跑三场，每场 2 秒。

| iPerf 场景 | 程序怎样跑 |
| --- | --- |
| 普通 | 单路传输 |
| 并行 | 5 路同时传输 |
| 反向 | 调换数据流方向 |

Netperf 一共跑五场，每场 1 秒。STREAM 连续发送，看吞吐量。RR 在请求和响应之间往返，看一秒完成多少笔事务。TCP_CRR 每笔事务都重新建立 TCP 连接。

| Netperf 场景 | 看什么 |
| --- | --- |
| `UDP_STREAM`、`TCP_STREAM` | 持续发送的吞吐 |
| `UDP_RR`、`TCP_RR`、`TCP_CRR` | 每秒完成的请求响应事务 |

正式入口在 iozone 后依次运行 iPerf musl、iPerf glibc、Netperf musl、Netperf glibc。每组跑完，启动器先收回客户端、服务端和新增后代，再清理自己创建的路径，并尝试重新绑定刚才使用的端口。重新绑定成功，下一组才有干净的监听环境。[提交顺序](../../user/contest.c) · [退出与端口回收验证](../../scripts/boot/netbench.py)

## 从日志判断本机传输和平台得分

候选 `cbbec0a` 的双架构本地复测中，iPerf 24 场和 Netperf 20 场都通过宿主验证。后续线上截图里，iPerf 得 16 分，Netperf 得约 22.1531 分。

iPerf 有一个能说明差别的例子。此前两场 TCP 测试都跑完了，接收速率以 `Kbits/sec` 输出。公开评分器的接收速率规则只匹配 `Mbits/sec` 和 `Gbits/sec`，所以这两条输出对应的字段得 0 分。[复测与线上回执](../spec/official-test-status.md#ltp-新框架初始化回归) · [iPerf 公开评分器](https://github.com/oscomp/autotest-for-oskernel/blob/d1bb3a3c4b27274e196a2648518525c1a304e339/kernel/judge/judge_iperf-musl.py)

定位一次失败时，从 `iperf-<libc>.log` 或 `netperf-<libc>.log` 找首个出问题的场景，看服务端是否已监听、客户端输出了什么，以及退出码是多少。再用同名 JSON 核对原参数和端口回收。端点查找、队列和回收归 B 排查。fd 引用、公共等待、信号和默认入口归 A 排查。交接时把失败场景、最后一条监听记录、退出码和端口重绑结果一起带上。[网络集成与验收记录](../plans/loopback-network-public-integration.md)
