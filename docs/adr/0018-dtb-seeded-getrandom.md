# ADR0018：以独立ChaCha20域提供有界getrandom

状态：用户已明确批准，机制/双架构专项、原static20及约定保基线/两版平台验收通过。
日期：2026-11-15，关联[阶段8第10.7/10.9节](../plans/stage-8-libctest-runner-and-dynamic-entry.md)。

## 背景

A+B补齐真实固定栈查询和运行资源后，原static为19/20。原RV glibc ELF硬件断点证明
getrandom278 ENOSYS使libc写errno38，随后clock113内核/libc均返回0却保留errno，原
clock断言失败。清errno、改原断言或返回假成功都不能提供所需随机字节。

用户先要求查F7LY；其实际278每次固定seed的LCG填充字节并copyout，可避免一次ENOSYS，
但序列重复且不由真实熵源播种。随后用户明确批准本项目的最小278方案。参考及版本边界见
[F7LY对照](../spec/f7ly-comparison.md)，不借用参考内核成绩或假定其所有路径正确。

## 决策

1. 复用已有真实DTB boot key/ChaCha20和spinlock；AT_RANDOM保持nonce0、原counter及
   16字节函数体不变。公共字节改用nonce1和独立counter，不复用两域的相同block，不因
   public调用推动AT_RANDOM计数。每域有界32位block计数，显式拒绝回绕。
2. user_random仅接收kernel buffer、最多256字节，先检查完整ceil(n/64)余量后生成。
   278支持flags0/NONBLOCK1，已知其他flags不支持、未知bits错误，length保留size_t64。
   零长不触buffer/状态，长请求短读最多256；按页copyout失败返回已成功前缀或EFAULT。
3. 生成/计数在锁内，用户copyout在锁外；坏指针可以烧掉已分配block，不能回滚造成
   重复。provider block及syscall临时缓冲擦除，ChaCha20本身继续擦除其密钥展开副本。
4. 仅提供boot-seeded子集：无种子时NONBLOCK EAGAIN、普通请求EIO，耗尽EIO；不新增
   熵采集、就绪等待/唤醒、重播种、GRND_RANDOM池或随机设备。不伪称完整Linux熵服务。
5. 新probe只选装，不进入默认/提交NAMES，不改变FSSIZE或官方盘。通用接口没有按case
   分支、固定8字节或修改libc errno；原runner和clock断言不变。

## 验证与后果

私有Docker host直接核对真实provider/精确syscall函数，OpenSSL独立oracle、旧路径
逐字函数体、两个nonce域、计数最后block/耗尽、no-seed、flags/zero拒绝不消费、按页
partial及锁外copyout通过；O2和ASAN/UBSAN均814910项、RFC8439两向量通过。host stubs
只证明被测算法/边界，不替代架构和真实用户页表。证据为
`logs/run/stage8-getrandom-host-review-tekATO8h/verification.json`。

234输入冻结`f50a1776...`下，双架构4CPU random/rlimit/137/133/signal/clock均真实PASS
及launcher0，原static20/20、musl dynamic10/10通过；glibc dynamic仍为两argv映射失败、
余8未运行。跨进程样本不重复仅是复用回归，不是熵质量证明；随机性仍依赖可信固件
提供真实种子，不支持固定种子DTB/整机状态克隆的随机性声明。

旧AT_RANDOM和本项目GNU11 C架构保留，glibc mmap后续范围不因278完成自动获批。
最新环境、源码及全部回归证据统一见[状态表](../spec/official-test-status.md)。
