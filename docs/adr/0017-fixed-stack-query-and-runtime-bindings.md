# ADR0017：以固定栈查询和真实运行库绑定继续原runner验收

状态：用户已批准阶段8 A+B，查询/绑定机制及相关保基线验收通过；阶段8小集合static19/20，glibc dynamic仍受阻。日期：2026-11-15。

## 背景

137轮已恢复普通信号等待，四组合原static argv主体Pass，但仍有getrlimit初始化错误。
dynamic两musl exec返回ENOENT，两glibc进入loader后缺libm.so.6而exit127。真实库资源、
ELF machine/flags及musl入口=_dlstart已核验，原盘脚本不设置LD_LIBRARY_PATH。
证据和批准范围见[阶段8第10节](../plans/stage-8-libctest-runner-and-dynamic-entry.md)。

## 决策

1. 261仅支持当前进程的只读STACK查询。cur/max反映标准Linux ELF的固定16页/64KiB
   策略上限，exec/guard及Linux不补洞实际执行此边界。旧私有ABI一页栈继续保留；查询
   不是分配量、剩余SP空间或任意mmap栈容量。不引入无人执行的可变rlimit表。
2. pid:int32/resource:uint32规范化后，非法资源/负PID先EINVAL；其他有效资源、他PID、
   任何new非NULL先EOPNOTSUPP且不访问指针。old=NULL允许no-op，否则16字节copyout。
   Linux完整new-copy/权限/查找优先级不同；这里只保证内核策略不变，不保证失败copyout
   的用户缓冲原子不变。原helper的100KiB要求仍高于真实cap，不能伪称已设置成功。
3. 用户态选装linux_libctest保留原runtest参数/cwd。musl仅为精确PT_INTERP建普通链接到
   同架构同浮点ABI的真实/musl/lib/libc.so；glibc dynamic显式提供/glibc/lib查库环境。
   它们是本项目新增环境适配，不冒充官方脚本原设置，不改官方盘或重编译原测例。
4. 新建对象保留类型/dev/ino/目标及拥有权；已有正确对象借用，冲突明确失败，只回收本方
   拥有且身份未变的对象。新launcher用继承管道的EOF监督当前固定负载的继承者，记录
   新增的非CLOEXEC保活fd。它依赖原runner及五entry不主动关闭该fd；不外推任意程序。
   异常runner或不能证明继承者结束时不清理别名，明确失败/deferred，由私有VM终止收束。
   EOF表示继承者已关闭保活fd/终止，不保证init已经wait回收全部孤儿zombie。
5. 原runner的1、launcher的0、清理和原Pass!/FAIL分别判断。保留旧baseline运行入口，
   不过滤setup或拼接诊断来通过，不把失败层前进当作dynamic通过。不新增subreaper、
   进程组、ext4 mmap、MAP_FIXED、PROT_NONE或通用loader模型。

## 依据与后果

标准栈与guard见exec.c，Linux eager fault边界见vm.c；无需新增proc状态，fork/exec
沿用固定策略。Linux v6.12 sys.c:1693—1733及do_prlimit原文/hash保存于
`logs/run/stage8-prlimit-review-8u4gcf4p/`，其中负PID实际可能ESRCH，完整设置先读new。
本项目的明确子集不同，不能仅因返回16字节结构就声称完整资源限制已完成。

运行库布局及F7LY参考见[源码对照](../spec/f7ly-comparison.md)。不复制其按特定负载选择
库的规则，不迁移C++/HAL/VMA架构。新机制仍以双架构专项、原static20、绑定正反例及
保基线回归取证；实现完成和验收完成分别登记于[状态表](../spec/official-test-status.md)。

接口细节见[ABI](../spec/syscall-abi.md#只读固定栈上限查询)，新启动器只选装、不接入contest。
