# ADR 0014：完整 basic / BusyBox 的验收与资源路线

状态：**已按用户批准路线实施，6A—6G源码与约定本地验收完成**。日期：2026-11-15。

## 背景

用户要求规划通过 basic 和 BusyBox 的下一步路线。阶段 5 已交付稀疏 ELF、真实
AT_RANDOM 和 mprotect；历史 basic 为两架构各 60/64，BusyBox 小探针各 4/8。
盘内完整 BusyBox 清单每 libc 55 行，包含 shell、文件依赖和重复命令；参考 scorer
与盘清单不同。basic 默认 FAT 挂载还缺真实资源及后端，不能只增加 syscall 分派。

## 决策

1. 延续 [ADR 0011](0011-workload-driven-abi.md) 的实际负载原则：先证实标准 ELF
   入口 a0 与 glibc 退出故障的因果，再处理完整 shell 的实际依赖；不按 ENOSYS 表补空壳。
   保留原生 / 私有入口 ABI，标准 ELF 入口寄存器不能沿用 xv6 的 argc 返回约定。
2. 以盘内原样脚本为完整执行目标，结果按架构 / libc / 清单散列 / 序号记录；保留重复项
   和顺序依赖。脚本退出、语义检查与固定参考计分分开，服务器版本未知时不宣称官方满分。
   逐项 exec 仅用于定位，最终必须由真实 BusyBox shell 执行管道、后台任务及重定向。
3. 按实际调用建立 cwd、fd 标志、信号、路径及挂载引用的一致生命周期。命令安装优先评审
   通用链接到本 libc 的原 BusyBox；不复制超出原生单文件上限的 ELF，不按命令名内核特判。
   系统信息、日志、RTC 和文件元数据必须来自真实状态。
4. 延续 [ADR 0010](0010-mount-resource-boundary.md) 的真实性边界，核对平台约束后，
   按用户批准路线将自有辅助盘改为真实 MBR 原生 / FAT 两分区，官方盘和平台两设备参数不变；
   按设备角色稳定登记逻辑 vda、vda1、vda2。该命名不是物理枚举顺序的宣称。
   原生分区容量仍为2000块，新增容量只属于真实FAT；不以空成功接口满足basic挂载测试。
5. 固定 QEMU 的 LA NX 异常问题继续单列。既有辅助 QEMU 证据不替换正式验收，也不把
   更换模拟器设为普通 BusyBox 兼容工作的无条件前置。

## 理由与后果

入口寄存器假说经argc=2/4的运行时目标 / RA实验证实，标准ELF入口现不再误传退出回调。
先完整调查 shell，再处理实际依赖，避免为非致命可选调用扩大范围。
逐序号记录避免参考 scorer 的去重行为掩盖重复命令失败；补充语义也避免官方 wrapper
豁免 false、最终 echo 返回 0 等行为掩盖真实错误。

两分区辅助盘可以利用现有平台允许的自有盘，但涉及原生块偏移、格式迁移、设备命名和
FAT 后端，并非“补 mount 返回值”的小修。第三盘只能提供额外画像证据；把 ext4 改名
vfat、特判 `/dev/vda2` 或修改官方脚本均不能满足目标。新增容量和构建依赖须显式记录。

本文件最初为路线提议，随后用户要求“按照 plan 推进”，并允许参考 F7LY 源码。
实施从 6A / 6B 开始；6F 的资源与命名细节已按路线核对并落实，当前FAT/挂载能力以
实际后端和专项验证为依据。源码行为变化同步 syscall / ELF / 文件契约与验收记录；
阶段进度见[路线计划](../plans/stage-6-basic-and-busybox.md)，不由总索引旧状态推断。

6A 首轮私有诊断确认：argc=2/4 时，RV 退出目标 s10=2/4、RA=0xd585e；LA
退出目标 t0=2/4、RA=0x12018fcf0，故障地址分别为 2/4 和 0/4。这与原 ELF
退出回调链一致。共享装载器仅将标准 `linux_stack` 的成功返回改为 0，避免两条分派
将 argc 写入新 a0；原生 / 私有入口仍返回 argc，不改初始栈内容。
诊断、被测源码补丁与后续复验分开保存于 `logs/run/stage6-evidence-y3qaswtc/`。

6C按原样脚本进一步实测确定：先接真实描述符标志，再处理glibc独立mm的child-TID标志、
musl ppoll和shell信号，不引入共享mm或futex。信号采用普通1—31的完整action/mask/frame/
返回和STOP/CONT生命周期，实时队列与备用栈仍不支持。实际RV musl明确SA_RESTORER的
raw32与其余三组raw24分别转换；默认standard24，进程在明确legacy注册后声明方言，
fork继承/exec重置。无长度信息的首次仅查询及混用歧义写入限制，不猜libc名称或越界写出。

标准返回stub仅在Linux exec/clone映射独立共享用户RX页SIGTRAMP，Linux保护和装载上界
同步收紧，避免开放内核trampoline；native不预占该页，保留TRAPFRAME堆上界。
释放时按共享物理页身份摘除stub，避免误摘native同址堆页。阻塞接口用现有channel和tick机制
实现真实中断/超时，不新增全局poll框架。
DISC-001先以双架构相位实测证实提前返回，再改真实已逝时间判断；不据此宣称性能提升。
具体范围及逐快照验收见阶段6计划与[ABI契约](../spec/syscall-abi.md)。

6D元数据选择持久原生v3 dinode，拒绝旧v1/v2，运行时间取实际RTC服务、读取noatime。
为保护原生深cwd，Linux字符串缓存不能反过来限制原生inode路径；不可表示时显式失效。
6E进程映射统计由当前mm owner在变更完成时发布给观察者，避免跨CPU读正在释放的页表。
最终原生回归测得每次sbrk全扫在逐页增长中产生二次成本；仅将成功增长改为按已分配页差
发布，lazy fault另计，混合resident/lazy的收缩仍从实际PTE重数，失败/查询保持原统计。
独立PTE oracle验证部分页、lazy/fault、收缩和OOM，不把计时插桩或oracle带入产品热路径。
真实sysinfo loads采用已有100ms主tick每5秒采样的1/5/15分钟EMA；没有swap/shmem/highmem
机制的字段为模型上的0，不用固定进程/内存数值伪造。klog仅捕printk，不收集用户stdout。

6F已核对并固定35MiB自有MBR盘和按角色的逻辑vda契约，细节及证据见阶段计划。
原生p1容量保持2000块，新增空间全部属于真实FAT16 p2，官方裸ext4和两个平台设备不动。
先实现单个真实FAT分区所需后端，不建设无当前调用者的通用VFS/HAL。FAT16仅8.3与同步IO，
无LFN/rename/symlink/deleted-inode缓存；受支持操作与明确拒绝边界进入spec，不外推任意vfat。
挂载覆盖遇到原生cwd/dirfd先EBUSY，FAT打开对象的删除也先EBUSY，以真实引用保护身份。

6G真实ash wait需要rt_sigsuspend，采用Linux ERESTARTNOHAND514；有用户handler时EINTR
不随SA_RESTART，无handler的STOP/CONT或临时mask恢复边界重启原syscall。先恢复调用现场
再恢复旧mask，避免把仅旧mask解屏蔽的新信号误当作临时等待的中断。复用既有mask/frame/
interruptible channel，不引线程/futex或替换shell；具体源码快照和测试见阶段6计划。
