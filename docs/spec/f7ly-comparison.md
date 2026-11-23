# WHU-OS与F7LY的实现差异

更新：2026-11-22。阶段8—10的历史表与本轮LM2-R补充分开，不维护第二份阶段流水或成绩表。
WHU当前能力见[ABI](syscall-abi.md)及[测试表](official-test-status.md)。

## 来源与证据

F7LY来源为os-companion只读源码快照，未提供可核验的HEAD/remote。历史表根据阶段8—10
已固定的只读源码快照，未在本轮重新审阅它的全部变化，未构建/运行或借用其成绩。

- logs/run/stage8-dynamic-f7ly-UY2Ww0AO/f7ly-source-manifest.json：21份参考文件、原字节及逐文件SHA。
- logs/run/stage8-f7ly-getrandom-review-sbr0k3uo/verification.json：实际278调用链。
- logs/run/discussion-performance-review-ltny2czd/source-provenance.json：36份参考/14份WHU文件及性能候选。

所读syscall_handler.cc SHA为7a1bb31d5b075fc381df8f42d57bc5998f2e74b0665be462c25e258cbbbc3a69，
proc_manager.cc为fe46a7a6812383b589ae6f3f19b5728d8b0e706ca59a5f974787f0c07e92d966。
函数位置属于该快照，不当成永久接口或整体正确性结论。

## 阶段8—10机制对照（历史）

下表保留当时的WHU实现边界；其中待补的线程/futex等描述不能当作当前未实现。
当前合同与验收沿页首链接查询。

| 主题 | WHU-OS | 所读F7LY | 后续意义 |
| --- | --- | --- | --- |
| 语言/分层 | GNU11 C/汇编，共享内核及arch/platform窄接口 | C++23/EASTL、独立HAL和资源对象 | 保持WHU模型，不按覆盖面重写 |
| 普通信号137 | proc锁内选择/消费与原子睡眠登记，真实超时/EINTR | pending消费，无目标时tick轮询 | 参考语义；锁、字段位置和错误序须按本ABI复核 |
| rlimit | 真实固定64KiB STACK只读；NOFILE有分配消费者、fork复制/exec保留 | rlim向量、NOFILE/FSIZE消费者、exec栈限制调整等 | 存在setter不等于继承、执行与回滚均正确 |
| 随机278 | 真实DTB/ChaCha20，public与AT_RANDOM独立域/计数，最多256真实字节 | 每次调用局部固定seed LCG再copyout | 不照搬重复序列；随机源和copyout分别验证 |
| ELF/映射 | eager稀疏LOAD、真实pin，ext4 PRIVATE/NONE/arena内FIXED及EOF SIGBUS | FileVmObject/VMA缺页、动态bias、共享mm、可写ext4/VFS | WHU补真实消费者所需子集，未迁入完整缺页/可写ext4模型 |
| 线程/futex | 独立mm的fork形态，无CLONE_VM/futex/robust | share_for_thread、共享资源引用、futex bucket、child_tid/robust清理 | 新功能要先定义mm、TID/TGID、fd、信号与退出生命周期 |
| 唤醒 | 通用全表扫描，sleeplock用prepared-waiter省空扫描 | 通用channel bucket筛候选，Pipe零等待门槛 | 后续测收益，当前不整套迁入 |

所读F7LY LinuxSigInfo虽总长128，其连续三个int32后pid落在12；WHU wire显式padding后
pid在16、uid在20。结构大小一致不能证明两libc读取字段正确，也不据一处观察断言参考全部路径失败。
F7LY运行库路径别名是其布局政策；WHU按真实PT_INTERP/库文件和LD路径准备，不按测例名分支。

## LM2-R只读共享页补充

本批参考10份源码及SHA位于`logs/run/lmbench-followup-20261122/final/f7ly-reference.json`。
所读F7LY沿共享文件对象、FileVmObject源页及PTE引用维护独立open/fork的共享；
它的全局clean页缓存用于PRIVATE候选，明确绕过SHARED，不能把两者混为一套机制。
WHU沿现有GNU11和eager填页，为固定官方只读源使用独立128页表及file身份pin，
支持NONE/R/RX与真实同帧、失败回滚和TLB确认后的回收；保留原生共享表及B可写后端的合同。
代价是冷读全局串行且容量有界，未迁入F7LY的C++对象、HAL或文件按需缺页。
当前实现、范围及证据见[映射契约](linux-memory-mapping.md#文件映射)和[LM2-R计划](../plans/lmbench-original-workload.md#lm2-r-proposal)，
不借用参考内核成绩，也不宣称性能收益。

## 后续使用方式

先核对实际定义、调用者、锁和失败/退出路径，再对照两架构参数槽、PTE/TLB及用户拷贝。
类名、syscall分派或README不是可用依赖接口。实际批次进度与剩余项见
[合作计划](../plans/next-stage-linux-compatibility.md)；channel/Pipe、伙伴分配器及调度
性能的具体取舍保留在[讨论簿](../plans/discussion-issues.md)，先完成所需功能与同条件测量。
