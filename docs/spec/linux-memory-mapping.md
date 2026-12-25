# Linux 内存映射契约

实现位于 `kernel/linux_mmap.c`，RISC-V 与 LoongArch 共用。本文描述代码契约，
实际 Docker 验收结果与被测源码快照另行记录，不能用契约代替运行结果。

- 每mm最多8192个VMA。普通单次映射最多32MiB；匿名PRIVATE/NONE允许最多128MiB的非驻留保留，
  普通匿名 PRIVATE 按需补零，带 MAP_POPULATE 的可访问匿名 PRIVATE 立即分配。支持匿名 PRIVATE 和 SHARED、
  原生普通文件的 PRIVATE/SHARED，以及只读ext4普通文件的PRIVATE和只读SHARED。
  全局原生与官方只读源各有独立128页共享表（各512KiB）。阶段10新增映射已完成双架构专项、
  故障回滚及完整清单验证；libctest仍有其他失败，成绩另见阶段计划。
- 非固定mmap地址参数仍是可忽略提示；MAP_FIXED限mmap arena内真实替换。
  PROT_NONE 和含 R 的 1/3/5/7 保护可用。仅写、仅执行保护返回 EOPNOTSUPP。
  CLONE_VM共享同一mm，THREAD另决定组身份，不合并各task的trapframe。
  MAP_DENYWRITE作已废弃兼容位忽略；MAP_STACK按Linux无操作提示接收，
  不提供栈自动增长。MAP_NORESERVE作为提示接收，不承诺后续物理内存；
  普通映射的32MiB限制保持，NONE保留见下节。其他未知flags拒绝。
  flags/长度/偏移非法返回 EINVAL，
  不支持的保护返回 EOPNOTSUPP，资源不足返回 ENOMEM。
- brk 保留区与 mmap 区分离。首个空洞优先复用，相邻同保护匿名区间可合并。
- munmap 地址页对齐、长度非零，长度向上取整；只允许操作 mmap 区，允许
  无映射区间重复解除。中间解除需要额外区间槽位，不足时原映射保持不变。
- fork 按本契约的私有页规则继承映射。失败 exec 保留旧映射，成功 exec 和退出清理 VMA。
  Linux任意空洞不会触发原生lazy sbrk补页；显式DONTNEED匿名洞的恢复见下节。
  活动页表的批量撤销通过 TLB gather 完成。

普通 `MAP_SHARED|MAP_ANONYMOUS` 在 mmap 时分配清零的后备页，单次上限 32 MiB，
忽略 fd，要求偏移为零。fork 后父子映射同一组页，部分 munmap、mprotect 和 MAP_FIXED
保留其他片段的偏移和引用。最后一个片段释放时归还页。该映射独立于 SysV 段 ID 表，
传给 shmdt 返回 EINVAL。跨 mm 的匿名共享 futex 等待键仍待实现。

## 普通 Linux 私有页的 fork 继承

从只有一个活跃任务持有的 Linux mm 创建独立子 mm 时，已驻留且逻辑可写的 `brk` 私有页采用 COW。
对标准 Linux ELF，同样继承常驻的私有 LOAD 页和可写初始栈页。父子各持物理页引用，LOAD 页保留
只读或 `PROT_NONE` 等逻辑权限，可写共享页完成写保护和 TLB 同步后发布子任务。
共享 mm 的多个任务仍访问同一映射。从这类父 mm 创建独立子 mm 时，常驻普通页沿用复制路径。
未驻留的初始栈页继承预留和权限，首次合法访问再提交零页。文件和匿名 mmap 由 VMA 的原有继承规则处理。

写缺页、`copyout` 和 futex 的直接内核写在页表锁内处理 COW。独占页可恢复硬件写权限，
多引用页复制后更新 PTE，取得相关 CPU 的失效确认再归还旧引用。连续堆页写缺页符合批量条件时，
每批最多拆分 32 页并逐页检查 COW 权限和所有权。`mprotect` 降权保留所有权，恢复写权限时重查页引用，
`PROT_NONE` 仍拒绝访问。缩堆、子 mm 回滚、exec 和退出按映射寿命减持。
最终脱离的页表完成一次全在线 CPU 确认后整体回收，trampoline、trapframe 和信号桩按借用映射处理。
[专项验证](../plans/linux-fork-memory-followup.md)

## VMA容量与准备内存（P4）

P3的64项和P4诊断中间版本的128项，分别满足原libctest与50并发线程；原RV libcbench的
2500个未join线程仍需5000个guard/stack区间。当前上限8192项，`linux_vma`现为56字节，包含SysV附接及可写ext4页源引用。
每页存64项，最多128个独立普通页；表按实际区间数准备，不要求连续物理页。
`mm_context`只保存指针、页数和实际区间数，仍由静态断言限制在一页。
区间有序、紧凑，查询二分查找，找洞及相邻匿名合并作线性扫描；不宣称实测性能收益。

mm创建只分配一张空表页。每次事务在VM串行化之后，按当前区间数加至多两个边界片段
预分配完整新表；任何失败都反向归还准备页，保留旧内容、权限与引用。
提交时旧表所有权移入局部头，新表移入mm；引用/PTE及TLB处理完成后释放旧表。
头在8KiB内核栈上，描述符始终位于分配页。fork按源表大小独立准备，CLONE_VM共享mm。
满容量时持久描述符页最多512KiB，事务同时保留新旧两张表最多1MiB；OOM仍真实失败。

匿名PRIVATE/NONE保留最多128MiB，初始不分配驻留页、不授予读写权限。
mprotect改变片段权限后，合法访问或用户复制才能沿既有匿名缺页路径取得零页；
NONE访问仍SIGSEGV。fork、DONTNEED、部分替换及解除沿用真实私有页和区间边界，
不将ELF/栈guard、普通空洞或文件EOF转成匿名页。新容量与资源验收记录见P4计划，未完成项不计PASS。

退出、成功exec的最终撤映射及失败fork回滚不申请VMA快照页。持VM事务和用户暂停门槛，
先在PT锁内撤销全部叶映射并完成TLB确认，同时关闭匿名DONTNEED恢复资格；再逐槽于PT锁内
取出并清空记录，锁外释放共享页和文件引用。这样即使物理页耗尽，最终回收也不依赖新的
快照分配；正常可失败写回仍遵守下文的预检与错误合同。

## 私有匿名写缺页

单核且地址空间独占时，普通可读写匿名私有 VMA 的用户写缺页若前四页为有效、可写、
非 COW 的用户叶，可在已存在的同一末级页表内连续补零，含需求页最多 8 页。
批次在 VMA 边界、非空槽或叶表末尾停止。分配器为批量路径保留 1024 页空闲余量，
允许只返回部分页面。分不到时走单页路径。所有获得的页在发布前清零，按实际页数计入 RSS。
这会提前占用至多 7 个未访问的相邻页，前四页驻留不能保证后续一定会访问。
多核、共享地址空间、受保护的页和内核复制缺页不走此分支。

## MADV_DONTNEED匿名内容丢弃

233仅支持advice=4及匿名PRIVATE VMA。地址必须页对齐，长度按页向上取整；合法零长度成功，
未知advice、地址/长度溢出及文件映射返回EINVAL，无VMA范围返回ENOMEM。
先对完整范围预检，失败不修改有效前缀；成功保留VMA/保护及虚拟大小，撤PTE并在远端TLB确认后
释放数据页/RSS。页表层可作为缓存保留到后续清理，不承诺立即减少所有页表开销。

DONTNEED撤页或上节NONE保留产生的匿名VMA洞才可按当前R/W/X权限补零；
仍为NONE的片段与未登记洞不能获得权限。
用户load/store/取指及内核copyin/out共用PT短锁恢复，copy路径不等待VM事务或FS锁。
两个CPU同时首次访问时，后到者核实已有PTE权限后重试，不重复计RSS或误报SIGSEGV。
RX页公开前同步指令缓存；fork继承非驻留洞，mprotect及部分FIXED替换保留各片段语义。
`linux_vma`的内部discard标记与flags共用原有32位存储，结构的flags字段仍32位；加入对象指针后整体56字节；整表快照使用上节的分配页。

## 共享mm同步（P2已完成约定验收）

`mm_context`持可睡眠VM事务锁与独立PT短锁。VMA/brk及文件引用准备由VM事务串行化，
期间临时暂停该mm的用户执行；事务结束后多个CPU可同时运行同一mm。用户trap入口在任何
PT锁等待前清除本CPU用户位，远端TLB/IPI应答不等待PT锁或调度锁。

copyin/out/instr在逐页检查PTE、权限与复制期间持PT锁。持有自旋锁、睡眠锁或VM事务的
调用者只使用驻留页或非睡眠匿名补页。若可能接触未驻留 p3 共享页，文件缓冲、路径及
wait 状态参数在取得相应锁之前准备。无这些锁的用户复制可释放PT锁，从公共文件慢路径补页后重试。
内核copyout增加PT锁保护的copy_seq。写回在锁外I/O，返回PT锁后复核序号；变化则重写回，
稳定后同临界区提交PTE/VMA。PT锁内不取task、wait、inode、OFD或VM锁，也不做可睡眠I/O。
解除映射先撤PTE、等待相关CPU真实TLB确认，再在锁外减少缓存与文件引用。

VM/RSS发布值归mm，多个共享者读取同一对受PT锁保护的快照；观察者先在task锁内pin mm，
再解关系/task锁读取统计，不扫描他人可变页表。exec在task锁内发布根与ABI之前，
先离线准备新根统计；旧mm的最后put保持锁外。

各task的supervisor trapframe槽位于保留区`[TF_BANK_BASE,TRAMPOLINE)`，
native用户上界为TF_BANK_BASE，Linux分配上界为其下方的SIGTRAMP。exec换mm及task最终
回收先卸本task槽，不能让槽复用者在旧共享页表里继续映射先前trapframe。

## 固定替换与失败回滚（阶段10）

MAP_FIXED的地址必须页对齐，整个取整后范围位于`[linux_mmap_base(p), SIGTRAMP)`。
ELF、初始栈/guard、brk保留区和内核特殊页保持受保护；不提供任意地址覆盖或NOREPLACE。
普通hint仍可忽略。最终VMA片段数先预检，槽不足返回ENOMEM且不改变旧映射。

新物理页和文件内容先放私有staging页表，预建目标页表层级，所有旧SHARED写回成功后才
提交：持有最终各片段引用、撤销旧PTE并完成失效/页回收、移入新PTE、发布最终VMA，
最后同步新映射及新增X的指令缓存。此提交阶段不再执行可能失败的分配或文件I/O。
准备失败只释放新页/引用；`uvmprune`先detach空分支，TLB失效后回收空页表，旧页和VMA保持。
已完成的文件写回不可回滚；失败返回仍不得安装半个新映射。

`linux_protect mapping`覆盖独立mm下NONE、固定替换、槽耗尽/OOM及ext4/EOF生命周期；
具体实测与补充故障注入以[阶段10](../plans/README.md)为准，
不把新增测试程序存在当验收完成。决策见[兼容性决策](../adr/0006-linux-compatibility.md)。

## 文件映射

文件映射要求有效且可读 fd；可写 SHARED 还要求 fd 可写，权限不匹配返回
EACCES，非法 fd 返回 EBADF。目录、设备和管道返回ENODEV；FAT/proc仍返回EOPNOTSUPP。
可写 ext4 的 PRIVATE 和 SHARED 各自采用下文的页源和所有权规则。
偏移必须页对齐。原生文件仍要求映射不超过EOF末页，越界/空文件返回EINVAL。
源码展开库仍是普通native文件，不享有特殊EOF规则。资源构建器按真实LOAD跨度在ELF末尾
必要补零，使原文件页数覆盖加载器的首次预留映射；PHT、LOAD/ALLOC和CFI原字节保持，
不修改这里的native越EOF拒绝或ext4空洞合同，也不按库路径更改内核行为。
官方只读ext4支持PRIVATE及NONE/R/RX的SHARED，持有真实file引用，
使用ext4_ro_pread按显式偏移读取，不改fd偏移、不写官方盘。SHARED写权限及升W返回EACCES；
EOF末页剩余字节清零且不扩文件，
其后整页仅保留VMA、不分配PTE，允许原loader作占位及固定重映射。
访问先检查VMA保护，不许可为SIGSEGV/ACCERR；许可但位于EOF后整页为SIGBUS/ADRERR。
copyin/out/instr对该洞返回EFAULT，不替用户态产生SIGBUS。

VMA 独立持有 file 引用。fd 关闭和 unlink 不使映射失效；最后 VMA 释放时
才归还对应引用。存在 PRIVATE 或 SHARED 映射时，Linux O_TRUNC 返回 EBUSY，
原生 O_TRUNC 返回 -1；这是明确边界，不支持映射中截断。ext4本身只读，不存在映射中截断。

同文件身份、同页偏移的SHARED映射共享一个物理页，包括独立open、独立mm及fork后的映射。
官方不可变只读卷以read回调、ctx、capacity、UUID及inode号标识文件；此身份只承诺当前boot的
固定lower卷，不提供热换盘或可写卷缓存一致性。官方盘由`virtio_ro`持有，
[辅助盘raw接口](../../kernel/disk.h)不开放官方盘写入。独立128项表用一把可睡眠锁串行冷读和引用操作，
不持PT/cache spinlock进行读盘。每项另持一个file引用保护身份，每个准备中/已安装PTE持页引用；
NONE仍持驻留帧，EOF整页洞不持缓存引用。最后PTE撤销并完成TLB确认后，锁内摘项，锁外释放页及file。
Cached通过原子页计数读取该表，不在统计路径获取睡眠锁；计数是瞬时快照，不是可回收内存承诺。
容量耗尽或分配失败返回ENOMEM，实际页读取失败返回EIO，未支持的盘格式返回EOPNOTSUPP；
部分准备失败释放已取得引用，FIXED旧映射、权限与VMA保留。fork只取得父映射已持有的缓存页引用。
PRIVATE 在 mmap 时复制当前可见内容，在 fork 时继续复制，修改不写回。
原生readi会读取共享页的最新数据，writei会更新原生缓存，因此普通read/write和
exec 读取都能看到共享映射内容；不只在 syscall 外层补一个孤立缓存。
writei 将源片段限制在单用户页内，用户复制由PT短锁保护；校验失败不回填磁盘旧数据到共享页。
Linux write 返回已写前缀，
原生 xv6 对 inode 短写仍返回 -1，管道与设备的既有返回契约不变。

原生可写 SHARED 在 munmap、成功 exec 或退出时写回，逐个文件系统块进入
日志事务，写回长度截断到当前 EOF。只读 SHARED 不触发额外写回。munmap/exec
写回失败返回错误并保留旧映射；exec 的旧 a1 也仅在提交后改变。exit 写回
失败输出诊断并以失败状态退出，再释放资源。原生可写 SHARED 暂无 MS_SYNC 或后台回写。

组exec在可恢复安全点静止peer后，持整个旧mm的VM事务完成可失败flush与native现有块预检。
提交后peer及执行者按真实旧mm.live规则清TID，再用lookup-only块查找及内核缓冲覆盖写回，
逐BSIZE事务并按当前EOF裁切；不分配文件块、不访问用户指针、不改OFD位置。
VMA pin与映射中禁止截断保证预检块不会消失；并发append只增已分配前缀，新尾页按新EOF写回。
稀疏文件先由可失败的普通flush为映射范围分配块，再做已分配块预检；提交后不再分配。
该提交协议限当前native后端及既有物理I/O错误模型，不适用于尚未接入的可写ext4。

`fsync`/`fdatasync`通过`linux_mmap_sync_inode`覆盖同inode的跨mm缓存，而非只flush调用者VMA。
缓存页引用与临时`mmap_refs`租约在inode锁内取得、在所有返回路径释放；它们保证写回期间
最后VMA退出后缓存仍可由普通I/O更新，截断仍被禁止。共享缓存的sticky `may_dirty`在创建
可写映射、fork继承及mprotect升W前置位，仅供保守写回筛选，不提供并发写的原子快照。
提交后写回也复核copy_seq：锁外I/O后若有内核copyout则重刷，稳定复核、mm_live_put与
last时撤VMA/PTE在同一PT临界区完成。仅暂停用户态不能阻止已进入内核的外组退出清TID；
若把复核和live归属分开，该清零可能落在最后写回之后而被漏掉。非last只脱离本task，
其他独立组继续持映射；last先撤映射并完成TLB确认，再锁外释放缓存及文件引用。

操作顺序：先写回→撤销 PTE→TLB gather 完成→减少共享引用→最后引用释放物理页。
原生同一inode的sleeplock保护其缓存项，cache spinlock仅短暂保护原生全局索引；
锁序为事务→inode→cache，不允许反向等待事务。用户并发写入本身需要应用同步。

测试程序：标准 Linux ELF `user/linux_vmtest.c`，原生包装器 `linux_vm` 检查
真实子进程退出状态。覆盖参数、空洞、部分解除、权限、fork、失败 exec、
区间表耗尽和反复分配回收；文件部分覆盖双重映射、共享与私有 fork、普通
文件 I/O 可见性、关闭 fd、unlink、EOF 尾页、加载器读取未写回 ELF 字节、
成功 exec/exit 清理，以及全局共享页表耗尽后的失败回滚与容量恢复。
还覆盖无效 write 源不得覆盖未写回共享数据、跨用户页部分写的精确返回值、
跨不同保护区间和空洞的解除，以及内存压力下失败 fork 的私有页和共享引用回收。
压力测试按当前 128/256 MiB 画像设计，不作为更大 RAM 配置的验收承诺。
8192项容量专项分别构造匿名与原生SHARED满表，检查mmap、munmap、mprotect及FIXED失败后
内容和权限保持、释放槽位后的拆分恢复，以及VM/RSS/空闲物理页和文件映射引用的回收；
测试源码存在不表示已经通过，当前运行结果仍以测试状态表的源码快照为准。
共享缓存容量测试只读映射现有原生程序文件，不另外创建半 MiB 数据盘负载；
仍要求实际占满 128 个不同的 inode/页偏移键，并验证第 129 项失败及解除后恢复。

运行 `linux_vm`；官方 mmap/munmap 仍需另行运行两架构/两套 libc 的 basic，
不能把项目测试的 PASS 当成官方程序已通过。

设计理由见[兼容性决策](../adr/0006-linux-compatibility.md)。

## mprotect 页保护

Linux syscall 226 已接入 `linux_mprotect()`。支持 NONE/R/RW/RX/RWX，范围包括 mmap、
ELF、已映射堆和栈；长度按页向上取整，必须全部为有效用户叶页、合法ext4 EOF洞或匿名discard洞。
guard和未登记空洞返回ENOMEM；仍不支持非零且不含R的保护。

NONE驻留页使用独立的软件PTE_NONE标记并撤销用户位，保留合法叶和物理页所有权；
RV标记为bit8，LA为bit9，不把RV有效但RWX全清的条目误作叶。恢复仅认NONE标记，
不能把原stack guard升级；内核拷贝统一检查叶/用户/读权限和NONE，copyout另查W。
fork复制NONE页并保留EOF/匿名discard洞；RSS包含NONE驻留页，VM大小包含非驻留VMA范围。

先预检完整范围、文件写许可和拆分槽位，再写回撤销 W 的 SHARED 区间，最后提交
VMA 与 PTE，并发布 mm generation 和 TLB 失效；新增 X 时同步指令。写回失败返回
EIO，PTE / VMA 权限不变，已完成的磁盘写入不能撤销。拆分保留文件偏移，每个新增
片段持有自己的 file 引用，不增加物理共享页引用；关闭 fd 后仍检查该 file 的写许可。

`linux_protect` / `user/linux_protecttest.c` 覆盖实际写入及执行故障、copyout 拒绝、
权限升级、拆分容量、共享写回及 fork/exec/exit 回收。跨核与 EIO 使用记录补丁的
私有诊断快照取证，不能把四核启动等同于已经迁移。完整错误码和当前验收状态见
[阶段 5 契约](elf-and-page-protection.md)与[阶段计划](../plans/README.md)。

## 验证

运行linux_vm、linux_sparse、linux_protect mapping及相关错误/生命周期专项；
原官方mmap/munmap另由双架构双libc basic原断言验证，不能由项目PASS代替。
当前源码绑定、30次私有故障回滚和完整脚本/入口回归统一见[测试表](official-test-status.md)。

## iozone公共接线

`linux_shm.c`提供最小SysV IPC_PRIVATE：64段、每段1字节至32MiB、按页取整并清零，
以真实独立普通页保存数据。段表和RMID由短锁保护，分配/释放在锁外；ID为正int单调增长，
不复用已销毁身份，耗尽返回ENOSPC，分配失败返回ENOMEM并回滚全部页/元数据。
当前只有固定root凭据，无命名key、IPC_STAT/SET、命名空间、消息或信号量。

shmat只接受NULL自动选址和READONLY，NULL上的RND兼容接收；其他地址/SHM_REMAP/EXEC拒绝。
段表、附接对象与VMA各持明确引用；同段的别名和fork是真实同物理页，CLONE_VM沿同mm共享。
RMID只标记，仍有附接时可继续凭ID附接；标记后最后引用归还才撤ID并回收页。
未标记的段不会因创建者退出自动销毁。exec成功/退出在最后mm清理释放本方引用，失败exec保留。
部分munmap、mprotect及FIXED留下的片段延续原附接，shmdt按原起始地址撤其全部存活片段，
不删除中间已替换的私有映射。NONE不释放段帧，READONLY不能升级W，段不授予X。
准备新VMA表失败时shmat/shmdt返回ENOMEM并保留原映射；最终mm清理仍不依赖分配。
跨mm共享段上的非PRIVATE futex暂不支持，明确EOPNOTSUPP；不错误退化成mm地址key。

可写ext4的 PRIVATE保持eager、真实尾页补零和整页EOF洞（访问SIGBUS）。
使用B的`whu_lwext4_mapping_pin`和独立页源，不用fd号或路径作身份。
每个原映射的范围pin由分片/fork引用共享，所有片段消失才unpin；fd关闭/路径删除不撤映射，
fork复制私有数据。尾页由B读取真实字节后补零；映射准备错误不提交半张页表。
B保守阻止截断越过任何仍pin的原范围（页边界），不是完整Linux可截断页缓存模型。
为保持真实EOF，在任何原范围pin含EOF洞时，公共卷锁下禁止改变该对象大小：越过EOF的write/pwrite、append和改变大小的truncate返回EBUSY；同一对象的其他fd也不能绕过。原pin所有分片释放后恢复允许增长。此为有界eager模型的明确限制，不是支持增长/截断后按需重载的完整Linux页缓存。

专项为`linux_shmtest`、`linux_shmtest oom`与`linux_ext4test interfaces`；后者只做新exec/PRIVATE
公共边界，原`linux_ext4test`的完整大文件/ENOSPC/冷启动验证仍单独保留。
公共专项、原入口与六组平台的实际快照及保留边界见[iozone计划](../plans/iozone-public-integration.md)。

<a id="p3-shared-mapping"></a>

## p3 共享文件映射

p3 普通文件的 SHARED 支持 NONE/R/RW。有效 fd 须可读，偏移按页对齐，
授予写权限要求 fd 可写。此类映射及 mprotect 的 X 请求返回 EOPNOTSUPP。
同挂载代际、inode、页偏移的映射共享最多 1024 个物理页槽位。VMA 及可能待写回的页由范围
pin 保证生命周期，覆盖独立打开、fork、关闭 fd、别名及 unlink。非 PRIVATE futex 的 p3 共享键尚未接通。

mmap 建立范围和权限。首次缺页用 VM 事务稳定 VMA 及范围 pin，PT 锁外从现有 lwext4 页源读取，
然后在 PT 锁内安装页及更新 RSS。页内尾部补零，EOF 后整页或页源故障以 SIGBUS 报告。
fork 只复制已驻留叶引用，继承未驻留区间。替换、拆分和最终退出释放实际安装的叶，
失效确认后才释放页引用。VMA 非驻留页包含在虚存统计中。

只读文件的只读共享映射在非固定地址且已确认区间为空时，可直接插入有空间的 VMA 表，
插入失败归还文件和映射引用。没有 SysV 映射且 VMA 表仅一页时，恰好解除一整个此类区间
可以直接移除描述符。拆分、固定替换和可写映射走通用路径。
只读缺页在卷锁内按至多 32 页的窗口核对一次文件身份和完整页范围，逐页检查覆盖、代际和共享写者。
解除映射时同一轮遍历记录至多 64 个有效叶的位图，TLB 确认后按 16 页分组归还引用，
保留写者持有的页。最后一次引用释放在共享页锁外完成。

普通读和 PRIVATE 的页读取可以看到已驻留的共享写入。普通 write 和 append 仅更新实际接受的前缀。
页填充、普通 I/O 与写回通过卷锁排序，短锁只保护页项与引用。写回裁切到有效 EOF，
持可写映射且包含尾页未用部分时固定原文件长度，避免旧尾部存储在文件增长后变成有效数据。
munmap、换映射及 exec 前置阶段可报告写回失败并保留原映射。最后叶拆除后，可能脏的页仍持后端写 pin，
能在已提交 exec 或异常退出后由同步路径继续处理。容量回收与卸载也会处理这些待写回页，
确认完成后释放页及 pin，失败时保留重试所需数据。

`msync` (227) 校验地址和 flag，非法参数返回 EINVAL，未映射洞返回 ENOMEM。
在同页一致的映射上支持 MS_INVALIDATE 与异步提示，调用本身不触发页调入。
p3 SHARED 的 MS_SYNC 只写回请求相交的文件页，再执行后端卷同步。
原生可写文件 SHARED 的 MS_SYNC 仍返回 EOPNOTSUPP。
两架构原负载、错误注入、整链和专项证据见[实施计划](../plans/lmbench-original-workload.md#lm2-mapping-implementation)。
