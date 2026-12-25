# ADR0006：Linux兼容性阶段0—10的决策汇总

状态：下列已交付决策保留；线程/futex/socket仍为下一阶段规划。整理：2026-11-16。
本页归并旧ADR0006—0020，旧原文已备份，已提交旧文另可查Git历史；数值成绩仅维护于
[状态表](../spec/official-test-status.md)，阶段演进见[总结](../plans/README.md)。

## 验证与实现边界

决定按真实盘、原脚本和断言验证，原生退出、harness完整、功能通过及参考计分分别记录。
原因是早期umount未走成功分支却exit0，libctest原runtest即使Pass也可exit1；只看返回或
分派表会误判。后果是错误、缺项、超时、未运行和资源差异必须显式保留。

保留GNU11 C/汇编、共享公共算法和当前架构/平台分工，不因F7LY参考引入独立HAL或重写。
所有新接口有真实调用者、错误路径和生命周期；未支持的能力返回真实错误。

## 文件系统、映射与ELF

- 原生名称扩至62字节并显式升级盘格式，避免截断同前缀文件和静默误读旧盘。
  ext4作为只读lower、原生作为可写层，维持有限联合视图；无完整copy-up/whiteout。
- 用有界VMA和eager页管理匿名/原生PRIVATE/SHARED，独立持file引用；共享页与read/write
  一致，写回后撤PTE、完成TLB失效再放引用。避免把共享映射实现成各自复制。
- 高地址ELF仅分配真实LOAD/栈页并保持原VA；空洞不因Linux fault自动补页。
  标准ELF入口寄存器与原生/私有ABI分开，不能将exec的argc覆盖glibc退出回调。
- mprotect先完整预检、必要SHARED写回，再提交VMA/PTE及TLB/I-cache；guard和用户拷贝
  同样受保护。NONE驻留叶用独立软件标记，恢复不得将guard变为用户页。
- glibc loader需要ext4 PRIVATE、DENYWRITE兼容、NONE和受限FIXED。固定替换先完成
  staging/页表/VMA预检/旧SHARED写回，所有可失败步骤结束才无失败提交；失败保持旧映射。
  ext4 EOF末页零尾，之后整页留VMA无PTE，合法访问SIGBUS，保护拒绝优先SIGSEGV。
- 真实FAT16挂载到已核对辅助盘分区，持打开文件/cwd引用拒绝忙卸载；不伪造/dev/vda2
  字符串或将资源调查当功能已实现。

精确错误、容量和不支持项见[映射](../spec/linux-memory-mapping.md)、
[ELF](../spec/linux-dynamic-elf.md)、[挂载](../spec/mount-resources.md)与[名称](../spec/native-filenames.md)。

## exec、文件身份与位置

exec保留路径/权限/格式/I/O/内存错误；Linux解析有界shebang，让真实解释器消费原脚本。
无shebang文本的回退属于实际shell，不向内核加入任意文本解释。普通AT_EXECFN保留既有
规范化operand；proc magic另保留展开前请求。

当前执行文件持真实file pin，fork继承、成功exec替换、失败保持、退出锁外释放；proc
self/自身PID exe的open/exec不按旧路径重开，所以rename/unlink/同名替换不改变对象身份。
其他PID exe及普通proc/FAT exec仍受限制，不能用固定BusyBox链接冒充执行身份。

OFD位置扩为64位，合法seek范围0..INT64_MAX且算术先检查溢出。pread在同一OFD锁内
保存位置、真实读取并恢复；内核现有无共享线程模型下这个直接方案满足实际调用，不新增
无人消费的异步I/O框架。不扩展后端文件容量或稀疏洞写入。zero设备实际填零/丢弃写入，
不是随机源，不扩展zero seek/pread/mmap。

## 信号、资源与随机

沿用canonical普通信号及sleep_prepare的原子登记，137在proc锁内选择并消费wanted pending，
有限超时按真实单调时间判定。它补普通同步等待，不把单bit当成实时信号队列。
固定STACK查询只报告真实64KiB策略上限；NOFILE有真实soft/hard状态、fork复制/exec保留，
分配和dup受约束，copyout旧值成功后才提交新限制。固定root查询反映现有单用户身份，
不新增未用的可变凭据、capability或完整资源管理模型。

AT_RANDOM依赖真实DTB种子和ChaCha20，保持nonce0及独立计数；278复用provider但使用
nonce1和独立计数，最多256真实字节，按页copyout/短读、锁外用户拷贝、擦除暂存、拒绝
计数回绕。坏指针可以烧掉已生成block，不能回滚复用。没有熵池、重播种或固定种子随机性
承诺；不仿照参考内核的固定seed序列，也不以清errno代替所缺调用。

## 等待热点的有限优化

实测线上RV BusyBox240秒超时后，匹配插桩定位inode/buffer释放锁后的空wakeup全表扫描。
决定只增加prepared-waiter计数，guard内登记/撤销/零判断，保留原wakeup与锁序。
计数包含尚未sleep和已runnable的登记者，允许保守多扫；不能漏唤醒或绕过两个获取入口。

channel索引、Pipe计数、伙伴分配器与新调度策略缺少本任务收益证据，列入
[讨论簿](../plans/discussion-issues.md)，不一并迁入。锁的长期不变量见[睡眠锁](../spec/sleep-locks.md)。

## 完整脚本与提交

无输入提交按basic→BusyBox→Lua→libctest后关机。完整libctest使用同libc真实BusyBox ash，
原static107→dynamic110及每项5秒不变。借用/创建的链接与目录按身份和拥有权清理。
完整脚本可派生/关闭fd，采用独立负载、单调PID和稳定controller下的多轮proc证明；
不确定即defer停止，不能沿用五项小集合的继承fd假设。未来PID复用/线程模型须重设计。

默认盘仅去掉linux_vmtest的DWARF，entry/PHT/全部ALLOC不变，保留writebig有效断言和
既有FSSIZE；所有新增专项并非全部默认安装。原盘217身份与参考220、BusyBox54/55的
资源差异保留。源码交付、构建入口与外部规则见[提交契约](../spec/platform-submission.md)。
