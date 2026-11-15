# 下一步：共享mm线程、futex与本机socket

状态：**规划，尚未实施**。更新：2026-11-16。
前置成果及当前代码见[阶段总结](README.md)；当前成绩只维护在[测试表](../spec/official-test-status.md)。
本方案尚未实施新模型，线程与socket属于下一阶段。

## 1. 已有能力与剩余缺口

当前仍是每task独立地址空间、单线程进程。clone只支持既有fork形态，gettid等于pid；
set_tid_address登记地址但没有futex消费者，exit_group没有真正线程组。不能只放宽CLONE_VM
标志就声称线程可用。真实文件、匿名/文件映射、普通信号、阻塞等待和双架构TLB服务已存在，
但不能假定它们已经支持多个task同时访问同一mm或fd表。

musl每组合剩25个失败为23线程/futex与2socket。glibc另有额外futex消费者、libc契约/
locale资源与会话模型差异。完整清单原5秒超时及细分身份保留；不能按名字跳过或加时取得PASS。
LA printf窄复核4次通过不覆盖原整轮timeout；RV setvbuf串行8次仍有1次timeout，
后者反复ungetc到耗尽且无循环次数上限，需独立测量实际耗时路径。

## 2. 建议阶段11：先建立真实线程模型

继续使用当前C/汇编与调度算法，复用现有架构接口。以下为拟议契约，实施时应补充对应spec/
决策，不提前将设计写成当前能力。按阶段决定，后续在项目继续，可在该目录建立独立
功能；有并行对话时再为并行任务分配独立worktree，不操作其他任务源码版本。

| 增量 | 必要工作 | 通过门槛 |
| --- | --- | --- |
| 11A：共享mm基础 | 将页表、VMA、brk、ELF/栈等权威状态集中到可引用mm；定义锁序、copy/PTE访问、fork/exec/exit所有权与真实远端TLB完成；前置每task独立trapframe及RV supervisor alias，LA维持自身CSR/DMW路径 | 双task共享读写/映射，坏指针/权限/失败回滚、最后引用回收、双架构多核无泄漏 |
| 11B：task/线程组 | 在11A独立trapframe基础上完善每task内核栈/TLS、线程组及共享files/fs/sighand引用/锁、fdget/fdput并发close保护；区分TID/TGID、TLS、clone parent/child TID、exit/exit_group、wait与exec边界 | 普通进程与线程身份、TLS、join所需清TID、一个线程退出和整组退出、exec失败保持/成功清理均真实 |
| 11C：futex | 在11B共享资源契约上完成futex原子比较→发布等待→唤醒、超时/中断/时钟及clear_tid | create/join、mutex/cond/sem真实原断言；等待登记与唤醒竞态、地址错误/重用、OFD和fd生命周期专项 |
| 11D：robust/取消 | 明确robust链用户拷贝边界、OWNER_DIED、取消信号与普通信号/清TID/退出顺序 | robust、detach、cancel、once等原用例和错误路径，无锁/引用遗留 |
| 11E：全量回归 | 固定最终源码和输入重新执行原static107/dynamic110、平台入口、basic/BusyBox/Lua及SMP/失败路径 | 逐身份对照，旧通过不退、剩余失败重新分类；源码完成和验收通过分别记录 |

先明确CLONE_VM/FILES/FS/SIGHAND/THREAD各flag的合法组合及拒绝顺序；futex首批的
PRIVATE/跨mm范围和支持命令也必须按真实调用确定。没有实现的组合返回真实错误。
调度性能、CPU放置和新时间片不在本功能阶段自动实施。

## 3. 建议阶段12：有界真实IPv4回环socket

在上述进程/文件等待契约稳定后，单独实现原functional/socket的本机消费者：
UDP bind/send/recv及TCP bind/listen/connect/accept、收发、关闭与引用；处理NONBLOCK、
CLOEXEC、接收超时、poll、信号中断和端点资源耗尽。两个架构/两套libc均需原断言与错误专项。

首批范围是本机IPv4回环。VirtIO网卡驱动、外部网络、路由及完整socket API需另行决定；
不以假连接、空返回或按测例分支代替真实数据传输。具体syscall/协议参数先对照原调用，
F7LY只作源码参考，不能自动迁入其C++/HAL、全部网络模型或历史成绩。

## 4. 平行但不混淆的工作

- glibc的24个契约差异及locale/gconv资源先核对原ELF、原断言、参考Linux行为及实际文件，
  不一律当成内核错误，也不改官方盘补造。当前只读调查证据仍保留。
- daemon/会话用例兼有setsid157真实缺口和musl特定不fork假设；如支持需定义真实session/
  process-group生命周期，不加固定成功stub。
- 两项未明超时单独测量，保持原runner5秒。资源/工具准备超时与测例超时分别记账。
- [讨论簿](discussion-issues.md)的channel索引、Pipe零等待省唤醒、伙伴分配器与调度候选，
  等功能基线稳定后用相同负载测收益，再决定是否实施。

## 5. 实施前与交付门槛

先读根agent/contribute/TEAM及项目真实状态；明确公共mm/fd/信号接口负责人和依赖，
不依赖另一worktree未交付接口。核对官方盘SHA、固定Docker、QEMU/CPU/RAM和脚本实际参数。

公共机制改动先做双架构最小复现、并发/错误/生命周期专项，再执行完整入口与官方基线。
使用私有源码/构建/日志、只读源盘和独立snapshot，原测例/有效断言/5秒界限保持。
证据绑定当前源码（包括源码差异），分别记录通过、失败、未运行、未支持和环境阻塞。
每批同步必要契约、决策、状态表及本计划，不恢复一份小修正一份计划的流水体系。
