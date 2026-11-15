# WHU-OS 与当前 F7LY 源码的实现对照

本页回应阶段8的源码对照请求，比较实际机制与本阶段取舍，不给两内核作总分或性能排名。
WHU-OS最新测试统一见[状态表](official-test-status.md)，本页不维护另一套成绩。

## 1. 对照版本与证据边界

- WHU起点：`fix/platform-submission`、HEAD9af2721加阶段6/7未提交源码，阶段7冻结227输入。
  本轮137候选为231输入归档`2f18b8f88231b1c1f8da3fcbea26299578aad93f819d5ffacf5174aff7820ad7`，
  已完成双架构4CPU定点验证，其约定保基线及平台验收随后收口，见状态表的137轮历史证据。
  只checkout HEAD不包含这些实现。
  后续A+B轮新增261只读固定栈策略查询及运行库绑定，机制/专项已完成。各次源码清单
  分别记录，不能把137轮231清单冒充含A/B的新候选。
  A+B之后，用户先要求核对F7LY278，再明确批准第10.7节真实getrandom方案。最新234输入
  `f50a1776...`的278/旧机制双架构专项、原static20及约定保基线/两版平台验收通过。
- F7LY：实际目录`/mnt/d/os-companion`，README/AGENTS标识为F7LY；本地无.git，HEAD、remote
  与历史未知。只读审阅21个参考文件（含源码、构建和说明）并逐文件SHA固定，未构建/运行F7LY，未借用其成绩表。
- 材料：`logs/run/stage8-dynamic-f7ly-UY2Ww0AO/f7ly-source-manifest.json`、同目录只读副本
  `f7ly-source/`、`f7ly-comparison.json`及`verification.json`。函数/行号属于该快照，不当作永久接口。

关键参考文件SHA：

| F7LY文件 | SHA-256 |
| --- | --- |
| kernel/sys/syscall_handler.cc | 7a1bb31d5b075fc381df8f42d57bc5998f2e74b0665be462c25e258cbbbc3a69 |
| kernel/proc/proc_manager.cc | fe46a7a6812383b589ae6f3f19b5728d8b0e706ca59a5f974787f0c07e92d966 |
| kernel/proc/signal.hh | 94cc045ee802cf5ad14b23341fbf0f0ea80fb2034068dc3f903d2f1522bb6370 |
| kernel/proc/futex.cc | bd5ef8c1efc3bb8d80447b0d5fc83702757ef416cbf6ad9241d3495b5e4d7d4c |

## 2. 实现范围与模型

| 主题 | WHU当前机制 | F7LY所读实际路径 | 本阶段处理 |
| --- | --- | --- | --- |
| 语言/分层 | GNU11 C/汇编，共享内核及arch/platform窄接口 | C++23、EASTL、独立hal/platform和资源对象 | 保持现有语言/架构，不因参考项目覆盖广而迁移HAL |
| 137同步等待 | 本轮在proc.lock内选择/消费/登记；保留mask，普通信号子集，真实超时/EINTR/info | syscall137→sys_rt_sigtimedwait→pending位消费；无目标时sleep_n_ticks(1)轮询 | 借鉴真实pending消费含义；锁、唤醒、错误和ABI按WHU契约实现 |
| 信号表示 | 普通1—31合并、首info保留；normalized数据与128B wire结构分离 | 64位信号集合及每类单bit/info；重复发送可覆盖info | 不把64位集合等同实时队列，保持明确不支持范围 |
| 资源限制 | 新增当前进程只读STACK查询，反映标准Linux exec的64KiB固定cap；设置及其他资源不支持，双架构专项客体通过 | prlimit64有校验/写入_rlim_vec/输出old，NOFILE分配与FSIZE写入有消费者 | 固定策略无可变表，旧私有一页栈保留；不复制没有执行者的可变限制 |
| 278随机字节 | 真实DTB boot key/ChaCha20，public nonce1/独立counter；旧AT_RANDOM nonce0不变；flags0/1、单次至多256、真实copyout前缀 | 每次固定seed的局部LCG、64字节分块copyout；同长度请求重复序列，NONBLOCK/INSECURE就绪语义unused | 借鉴真实fill/copyout调用链，不照搬固定seed；来源与ABI限制分别核对 |
| exec/ELF | eager稀疏LOAD、初始栈/AT_RANDOM、单次提交；拒绝共享页/无序LOAD与静态PIE | execve注册FileVmObject/VMA，含shebang、PT_INTERP、动态bias及同组线程退出 | 保留WHU已有装载模型；只修真实输入要求，不重写通用loader |
| 文件/挂载 | 原生可写、只读ext4、真实FAT16；文件mmap限原生inode | VFS分派、lwext4读写、FAT32/虚拟文件和FileVmObject缺页路径 | 可写ext4/通用VFS属于新目标，本轮不因参考路径存在而自动加入 |
| 线程/futex | clone为独立mm的fork形态，无CLONE_VM/futex | share_for_thread、共享fd/sighand引用、futex bucket、child_tid清零/唤醒与robust清理 | 属实际源码机制但未运行其并发验收；不纳入五项static所需范围 |
| 证据 | 版本/源码清单绑定的Docker/QEMU回归，原脚本、补充和评分分开 | 本轮仅只读源码审查，未验证其所有后端或负载 | 不用类名、README、分派或历史通过数推导当前正确性 |

## 3. 不能直接照搬的具体细节

### 同步信号等待

F7LY `syscall_handler.cc:7144—7246`有真实消费及消费后copyout EFAULT路径，但本函数和
所读invoke_syscaller中未见PCB锁保护该检查/消费，也未见检查条件与睡眠登记的原子序列。
没有本函数内的非目标EINTR、KILL/STOP剔除或Linux同步信号优先集合；绝对deadline相加未见
显式溢出保护。其轮询能表达“等pending”，不足以直接成为WHU已批准的完整普通等待契约。

WHU复用现有入队清chan和sleep复查，有限等待锁序为tickslock→proc.lock；不为这个syscall
引入第二套队列。时间按经过秒/纳秒比较，输出EFAULT后的消费顺序与wait4区别写入
[ADR0016](../adr/0016-synchronous-signal-wait.md)。没有做同资源性能比较，不宣称更快。

### siginfo大小相同，不保证字段位置相同

所读F7LY `signal.hh:226`的LinuxSigInfo是连续三个int32后接si_pid，按该自然布局pid在12、
uid在16；总大小仍assert128。WHU的Linux wire有显式padding，pid在16、uid在20，
SIGCHLD还编码status和时间字段；本轮raw探针检查实际字节及guard。
不能复制总大小正确的结构后就认为RV/LA libc会读到正确sender。这是所读结构的具体差异，
不外推F7LY所有信号/架构路径都已测试失败。

### prlimit的字段要有真实执行者

F7LY wrapper先读new，管理器修改限制，再输出old；old输出EFAULT可能发生在提交后。
所读代码有NOFILE/FSIZE消费者，但全文搜索未见fork继承_rlim_vec，alloc_proc先初始化无限、随后将NOFILE收窄到实际表容量；
exec中又按sp-stackbase重置STACK，固定栈VMA未按既有限制决定，DATA还有TODO。
这些观察说明需要逐项核对生命周期，不能由prlimit64函数存在推导完整rlimit。
WHU现只查询真实固定STACK策略，不增加设置；fork/exec保持同一策略，旧私有一页栈仍小于
该cap。拒绝路径不访问new/old，与Linux完整设置的错误顺序不同，详见
[ADR0017](../adr/0017-fixed-stack-query-and-runtime-bindings.md)。

### 运行库别名要有ABI和真实路径证据

F7LY的运行库解析有musl-sf→libc.so、/lib64→/glibc/lib等适配，另含指定lmbench路径的选择。
这些是该项目的实际布局政策，不自动变成WHU通用接口，也不采用按测例名字分支的做法。

WHU本轮保持旧cwd/argv和空env的rawexec诊断已分清：两musl在缺精确PT_INTERP路径时返回ENOENT；
两glibc解释器实际运行，因找不到libm.so.6退出127。盘中库确实存在，不能把两类失败都归因缺loader。
musl候选libc.so已核验machine/flags和入口=_dlstart；glibc主程序无RPATH/RUNPATH，12份原脚本
均未设置LD_LIBRARY_PATH。新增链接/环境明确记录为本项目适配；A+B已实测musl dynamic
两架构各5/5，glibc已找到libm并阻塞于mmap，最新278快照复验结果相同，见状态表E41。
资源、flags、符号、原始错误及方案见同目录`results/resources.json`、
`outer-script-resources.json`和`dynamic-analysis-and-proposal.json`。

### F7LY如何避免本次getrandom的ENOSYS

用户要求查询后，实际重读`syscall_handler.cc:8074—8148`及其参数/用户copy链，
并复核原21份参考文件的hash未变。独立固定27文件的随机链证据为
`logs/run/stage8-f7ly-getrandom-review-sbr0k3uo/verification.json`；没有运行F7LY。

它的278有真实处理函数：每次从常量`0x42494C474B435546`初始化局部状态，按
`random = random * 1103515245 + 12345 + generated + i`递推，64字节分块填充并走真实
`copy_out`后返回长度。普通合法8字节NONBLOCK请求可以返回8，避免这次调用新产生
ENOSYS/errno38；它没有通过clock成功时清errno，也不清除更早错误留下的errno。
这只解释源码中的兼容路径，不是F7LY实测通过该原断言的证据。

这个局部LCG每次重新固定播种，跨调用/进程的同长度序列可预测且重复；没有调用真正
随机seed或全局熵池。NONBLOCK/INSECURE变量明确unused，RANDOM仅改变512字节上限。
其length还经signed32参数读取再赋size_t，零长先于flags校验，后来copy失败即使已有
前缀也报EFAULT。独立的rand/srand、urandom和固定entropy_avail路径没有为278播种，
不能把其他随机类名或接口存在当作这个函数的真实源。

WHU现在复用真实DTB种子与ChaCha20，公共域与AT_RANDOM域分离；不复用它的固定seed，
不靠“返回成功”替代随机字节。旧AT_RANDOM函数体未改、OpenSSL独立oracle及两架构
真实用户页表专项已验证，完整限制见[ADR0018](../adr/0018-dtb-seeded-getrandom.md)。

### F7LY如何接住两架构不同的mmap首调用

A+B实测RV先请求libm文件映射（flags0x802/prot5），LA先请求匿名PROT_NONE预约
（flags0x822/prot0）。WHU当前精确flags白名单先拒两者为EINVAL，尚未走到ext4拒绝，
也没观察MAP_FIXED。F7LY的22文件只读追踪见
`logs/run/stage8-f7ly-mmap-review-c8f9eu5y/verification.json`（8份原参考相同、14份新固定文件）：

- `mem.hh:19`将DENYWRITE声明为compat ignored；mmap按低两位识别PRIVATE，不对整个
  flags作精确等值，所以这两种请求可通过相应参数层，不能据此声称后续一定成功。
- 文件路径持真实OFD引用，FileVmObject/VMA按需从lwext4文件读取，PRIVATE写用overlay/COW；
  关闭fd不会提前释放VMA/对象持有的引用，不用猜测路径重开另一个文件。
- 匿名prot0只登记VMA和必要LA页表骨架，不populate可访问数据页；fault按权限拒绝，
  不是给预约区偷偷分配RW页。
- FIXED有真实旧范围拆分/替换，但所读路径先拆旧映射，再分配新层级/对象/VMA，后续失败
  没有恢复旧映射的完整事务保证；unmap错误还可能记录后继续。不能由覆盖广度推导完备回滚。

这些是值得参考的地址空间/生命周期设计，不是WHU已经具备的接口。mmap新机制仍仅规划，
不因用户批准278自动加入，也不把C++ FileVmObject直接搬成另一套HAL/VMA体系。

## 4. 本轮取舍

本轮优先在WHU原机制内完成137及原runner的小集合闭环。F7LY的共享mm、futex、FileVmObject、
可写ext4提供后续问题的参考入口，但引入它们需要独立的锁、引用和验收契约。
资源限制和动态绑定只按[阶段8具体范围](../plans/stage-8-libctest-runner-and-dynamic-entry.md)推进，
不借源码覆盖广度扩大本轮目标。正式记录以同一快照实测和明确未支持项为准。
