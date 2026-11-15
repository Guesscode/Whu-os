# 阶段成果与继续开发入口

## 已完成的阶段

| 阶段 | 实际修改 | 当前边界 |
| --- | --- | --- |
| 0：判定与ABI | 按原正文验证mmap/munmap/mount/umount，补双架构连续运行，核对真实调用链 | exit0、存在分派或打印success都不能单独证明通过 |
| 1：长名 | 原生目录项支持62字节名称，升级文件系统格式，协调mkfs/查找/getdents | 不静默读取旧格式，不声称完整Linux文件名模型 |
| 2A：映射区间 | 独立VMA、匿名PRIVATE、munmap拆分/空洞复用和回滚 | 每进程32项，保留ELF/堆/栈边界 |
| 2B：文件映射 | 原生PRIVATE/SHARED、共享物理页、read/write可见性与写回引用 | 全局128个共享页；无msync、后台写回或共享mm线程 |
| 3：挂载调查 | 核对官方设备、分区和FAT资源，当时暂缓实施 | 后来由阶段6交付真实FAT16，不再把调查状态写成现状 |
| 4：实际负载 | 用真实BusyBox发现LA高地址连续分配及glibc页保护/入口问题 | 小探针成绩属于历史，不代替完整脚本 |
| 5：ELF与保护 | 稀疏LOAD、真实DTB种子/ChaCha20的AT_RANDOM、页保护与拷贝权限 | 保持原虚拟地址、真实guard、失败回滚与架构同步；LA完整NX仍有环境限制 |
| 6：basic/BusyBox | 修复标准ELF入口寄存器、共享OFD/CLOEXEC、进程/信号/等待、时间、文件/设备/真实FAT16挂载；原脚本与补充语义接通 | basic四组合各32程序/102原断言；BusyBox55记录完整，参考评分54/55 |
| 7：Lua/exec | 细分exec错误、有界shebang、真实运行库路径、时钟与嵌套脚本 | Lua各9/9；shell回退由实际BusyBox决定 |
| 8：原libctest入口 | 137同步信号等待、固定64KiB栈查询、资源生命周期、有界真实getrandom278 | AT_RANDOM与278独立随机域；无熵池/重播种；不是完整资源限制模型 |
| 9：线上热点 | 实测inode/buffer锁释放后的空wakeup扫描；增加prepared-waiter计数 | 私有匹配find54.483→10.746秒；不是新线上成绩，不迁入全局channel/Pipe优化 |
| 10：完整libctest | ext4 PRIVATE、NONE/受限FIXED/EOF SIGBUS、真实proc exe、NOFILE/身份查询、pread64/64位OFD、zero、完整脚本及提交接线 | 原868次全部执行；独立691通过，平台两版692/691；线程/futex/socket仍未支持 |

阶段6的mount、阶段10的glibc映射已经实现，旧计划中的“仅规划/待实施”不是当前状态。

## 必要文档各负责什么

- [最新测试表](../spec/official-test-status.md)：唯一的当前官方套件成绩、线上/本地差别、源码和证据绑定。
- [ABI](../spec/syscall-abi.md)、[ELF](../spec/linux-dynamic-elf.md)、[内存映射](../spec/linux-memory-mapping.md)：真实接口、错误、生命周期与限制。
- [设备与挂载](../spec/mount-resources.md)、[原生名称](../spec/native-filenames.md)、[睡眠锁](../spec/sleep-locks.md)：各主题必须维持的不变量。
- [提交契约](../spec/platform-submission.md)、[测试资源](../spec/test-inventory.md)、[运行入口](../spec/workload-probes.md)：如何复现；官方外部要求另外保留来源。
- [Linux兼容性决策](../adr/0006-linux-compatibility.md)：合并后的决策、理由和后果，不再复制每轮通过数。
- [讲义](../lecture/README.md)：面向新手的解释，16—20讲覆盖阶段0—10。
- [下一步计划](next-stage-linux-compatibility.md)：线程/futex与随后本机socket的拟议功能阶段；[讨论簿](discussion-issues.md)保留性能研究方向。

## 当前测试如何理解

最近内核实测发生于2026-11-15，固定Docker镜像与真实官方盘，阶段10产品为B240。
本轮发布C240只清理两个选装专项的EOF空行，并对双架构实际构建产物与B比较；
无新guest实跑，不借此声称在项目重新执行整轮QEMU。
完整libctest及平台为A实际运行，最终B仅改未被原脚本执行的项目filetest断言；
B另有专项/入口实跑，并有实际内核/调用ELF重建及平台资源布局绑定，范围详见状态表。

## 接续约束
