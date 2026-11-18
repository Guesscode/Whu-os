# Linux 内存映射契约

实现位于 `kernel/linux_mmap.c`，RISC-V 与 LoongArch 共用。本文描述代码契约，
实际 Docker 验收结果与被测源码快照另行记录，不能用契约代替运行结果。

- 每mm最多 64 个 VMA，单次映射最多 32 MiB；初次映射的驻留页立即分配，匿名 PRIVATE、
  原生普通文件的 PRIVATE/SHARED，以及只读ext4普通文件的PRIVATE。
  全局最多 128 个不同原生文件共享页（512 KiB）。阶段10新增映射已完成双架构专项、
  故障回滚及完整清单验证；libctest仍有其他失败，成绩另见阶段计划。
- 非固定mmap地址参数仍是可忽略提示；MAP_FIXED限mmap arena内真实替换。
  PROT_NONE和含R的1/3/5/7保护可用；不支持仅写/仅执行保护、
  匿名 SHARED。CLONE_VM共享同一mm，THREAD另决定组身份，不合并各task的trapframe。
  MAP_DENYWRITE作已废弃兼容位忽略；MAP_STACK按Linux无操作提示接收，
  不提供栈自动增长，保留真实分配、guard/mprotect和32MiB限制。其他未知flags拒绝。
  flags/长度/偏移非法返回 EINVAL，
  不支持的保护返回 EOPNOTSUPP，资源不足返回 ENOMEM。
- brk 保留区与 mmap 区分离。首个空洞优先复用，相邻同保护匿名区间可合并。
- munmap 地址页对齐、长度非零，长度向上取整；只允许操作 mmap 区，允许
  无映射区间重复解除。中间解除需要额外区间槽位，不足时原映射保持不变。
- fork 复制私有页；失败 exec 保留旧映射，成功 exec 和退出清理 VMA。
  Linux任意空洞不会触发原生lazy sbrk补页；显式DONTNEED匿名洞的恢复见下节。
  PTE撤销与回收经过TLB gather。

## VMA容量与准备内存（P3扩展）

阶段2A交付时的上限为每进程32项；P2将所有权移入共享`mm_context`，P3将每mm容量扩为64项。
`linux_vma`保持40字节，64项表为2560字节；包含该表的`mm_context`仍由静态断言限制在
一个4096字节分配页内。brk保留区和单次mmap的32MiB上限不随区间数改变。

进入区间准备的mmap、munmap和mprotect各使用两页临时内存，分别保存候选表和旧表；
每份2560字节表独占一个分配页，不再把整表数组放在内核栈上。当前task内核栈由
`KSTACK_PAGES=2`提供，共8KiB；这不是单页4KiB栈，也不意味着可以让5120字节的表数组
挤占调用链所需栈空间。两次准备分配都发生在取得新文件引用或改变VMA/PTE之前：
第一次失败直接返回ENOMEM，第二次失败先归还第一页，均保留原映射及其权限、内容和引用。
后续成功或失败路径均释放两页临时内存；同mm事务串行，不同mm可各自持有准备页。

退出、成功exec的最终撤映射及失败fork回滚不申请VMA快照页。持VM事务和用户暂停门槛，
先在PT锁内撤销全部叶映射并完成TLB确认，同时关闭匿名DONTNEED恢复资格；再逐槽于PT锁内
取出并清空记录，锁外释放共享页和文件引用。这样即使物理页耗尽，最终回收也不依赖新的
快照分配；正常可失败写回仍遵守下文的预检与错误合同。

## MADV_DONTNEED匿名内容丢弃

233仅支持advice=4及匿名PRIVATE VMA。地址必须页对齐，长度按页向上取整；合法零长度成功，
未知advice、地址/长度溢出及文件映射返回EINVAL，无VMA范围返回ENOMEM。
先对完整范围预检，失败不修改有效前缀；成功保留VMA/保护及虚拟大小，撤PTE并在远端TLB确认后
释放数据页/RSS。页表层可作为缓存保留到后续清理，不承诺立即减少所有页表开销。

仅显式discard过的匿名VMA洞可按原R/W/X权限补零；NONE与未登记洞不能获得权限。
用户load/store/取指及内核copyin/out共用PT短锁恢复，copy路径不等待VM事务或FS锁。
两个CPU同时首次访问时，后到者核实已有PTE权限后重试，不重复计RSS或误报SIGSEGV。
RX页公开前同步指令缓存；fork继承非驻留洞，mprotect及部分FIXED替换保留各片段语义。
`linux_vma`的内部discard标记与flags共用原有32位存储，结构仍40字节；整表快照使用上节的分配页。

## 共享mm同步（P2已完成约定验收）

`mm_context`持可睡眠VM事务锁与独立PT短锁。VMA/brk及文件引用准备由VM事务串行化，
期间临时暂停该mm的用户执行；事务结束后多个CPU可同时运行同一mm。用户trap入口在任何
PT锁等待前清除本CPU用户位，远端TLB/IPI应答不等待PT锁或调度锁。

copyin/out/instr只在逐页检查PTE、权限与复制期间持PT锁，绝不等待VM事务或用户gate。
它们的调用者可能持wait、pipe、OFD或inode锁；在这里睡眠会与VM文件写回形成锁环。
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
EACCES，非法 fd 返回 EBADF。目录、设备和管道返回 ENODEV；FAT/proc仍不支持。
偏移必须页对齐。原生文件仍要求映射不超过EOF末页，越界/空文件返回EINVAL。
源码展开库仍是普通native文件，不享有特殊EOF规则。资源构建器按真实LOAD跨度在ELF末尾
必要补零，使原文件页数覆盖加载器的首次预留映射；PHT、LOAD/ALLOC和CFI原字节保持，
不修改这里的native越EOF拒绝或ext4空洞合同，也不按库路径更改内核行为。
ext4只支持PRIVATE，持有真实file引用，使用ext4_ro_pread按显式偏移读取，不改fd偏移、
不写官方盘；ext4 SHARED返回EOPNOTSUPP。EOF末页剩余字节清零且不扩文件，
其后整页仅保留VMA、不分配PTE，允许原loader作占位及固定重映射。
访问先检查VMA保护，不许可为SIGSEGV/ACCERR；许可但位于EOF后整页为SIGBUS/ADRERR。
copyin/out/instr对该洞返回EFAULT，不替用户态产生SIGBUS。

VMA 独立持有 file 引用。fd 关闭和 unlink 不使映射失效；最后 VMA 释放时
才归还对应引用。存在 PRIVATE 或 SHARED 映射时，Linux O_TRUNC 返回 EBUSY，
原生 O_TRUNC 返回 -1；这是明确边界，不支持映射中截断。ext4本身只读，不存在映射中截断。

同 inode、同页偏移的 SHARED 映射共享一个物理页，包括 fork 后的映射。
PRIVATE 在 mmap 时复制当前可见内容，在 fork 时继续复制，修改不写回。
readi 会读取共享页的最新数据，writei 会更新缓存，因此普通 read/write 和
exec 读取都能看到共享映射内容；不只在 syscall 外层补一个孤立缓存。
writei 将源片段限制在单用户页内，用户复制由PT短锁保护；校验失败不回填磁盘旧数据到共享页。
Linux write 返回已写前缀，
原生 xv6 对 inode 短写仍返回 -1，管道与设备的既有返回契约不变。

可写 SHARED 在 munmap、成功 exec 或退出时写回，逐个原生文件系统块进入
日志事务，写回长度截断到当前 EOF。只读 SHARED 不触发额外写回。munmap/exec
写回失败返回错误并保留旧映射；exec 的旧 a1 也仅在提交后改变。exit 写回
失败输出诊断并以失败状态退出，再释放资源。没有实现 msync 或后台回写，
不能宣称完整 Linux 持久化语义。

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
同一 inode 的 sleeplock 保护其缓存项，cache spinlock 仅短暂保护全局索引；
锁序为事务→inode→cache，不允许反向等待事务。用户并发写入本身需要应用同步。

测试程序：标准 Linux ELF `user/linux_vmtest.c`，原生包装器 `linux_vm` 检查
真实子进程退出状态。覆盖参数、空洞、部分解除、权限、fork、失败 exec、
区间表耗尽和反复分配回收；文件部分覆盖双重映射、共享与私有 fork、普通
文件 I/O 可见性、关闭 fd、unlink、EOF 尾页、加载器读取未写回 ELF 字节、
成功 exec/exit 清理，以及全局共享页表耗尽后的失败回滚与容量恢复。
还覆盖无效 write 源不得覆盖未写回共享数据、跨用户页部分写的精确返回值、
跨不同保护区间和空洞的解除，以及内存压力下失败 fork 的私有页和共享引用回收。
压力测试按当前 128/256 MiB 画像设计，不作为更大 RAM 配置的验收承诺。
64项容量专项分别构造匿名与原生SHARED满表，检查mmap、munmap、mprotect及FIXED失败后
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
