# 双架构 Linux 动态 ELF 装载契约

本文描述当前 `kernel/exec.c` 的最终行为及限制。syscall 能力见
[ABI 契约](syscall-abi.md)，镜像实际通过范围见 [basic 兼容性](basic-compatibility.md)。
两架构共享装载算法，ELF machine、解释器名称及用户返回路径由架构定义提供。

## 文件与格式校验

装载器从可写 xv6 或受限只读 ext4 打开真实文件，读取 ELF64 小端头。校验机器
类型、ELF 版本、文件 / 程序头大小、程序头表及 LOAD 的文件范围；文件超过当前
32 位读取偏移可表达范围时拒绝。长度及范围先检查，再转换读取参数。

主程序 ET_EXEC 使用指定地址；标准 Linux ET_DYN 固定 bias=0x200000，且必须有
PT_INTERP。解释器只能有一个，路径必须为绝对路径、以 NUL 结尾且无内嵌 NUL；
解释器须为匹配机器的 ET_DYN，不允许嵌套 PT_INTERP。含 PT_DYNAMIC 却无
PT_INTERP 的主程序也会被拒绝，尚未支持静态 PIE 等通用装载方式。

## LOAD、入口与权限

LOAD 要求 `filesz <= memsz`，虚拟地址与文件偏移的页内偏移相同，`p_align`
有效且同余。当前只接收按地址升序、虚拟页互不重叠的 LOAD；入口须位于可执行 LOAD，
主程序的程序头表必须落在已装载的文件内容中。

解释器基址为主程序映射末端向上 2 MiB 对齐后再加 2 MiB，避免相互覆盖。
解释器装载后，初始 PC 指向解释器入口；auxv 中的 `AT_ENTRY` 仍指向主程序入口。
内核负责装载和交接，动态重定位由用户态解释器执行。

标准 Linux 主程序及解释器仅映射非空 LOAD 的实际页范围，段前和段间
完整空洞保持未映射。空段仍检查文件、地址、同余和顺序，但不分配页或抬高栈/堆起点；
旧私有 ABI / 原生 xv6 路径保持连续布局。`sz` 是地址上界，fork/释放跳过不存在的页，
Linux 用户访问和用户拷贝不会用原生 lazy-sbrk 规则补洞。

官方只读 ext4 上的非可写 LOAD 可为完整、对齐的文件数据页直接持有设备缓存页引用。
部分页、BSS 或无法直接映射的块走清零分配及按需复制，可写 LOAD 和其他后端也使用私有清零页。
缓存页保持不可变，后续 `mprotect` 授予私有写权限时通过 COW 隔离。
LOAD 读取在 exec 提交前完成，读错返回 EIO 并释放候选页表及文件引用。LOAD 继续使用已有可读权限集合，
ASLR 和完整动态链接器接口尚未支持。
阶段10在原生普通文件映射上补充只读ext4 PRIVATE、受限MAP_FIXED、PROT_NONE和真实EOF
整页SIGBUS；仍为当前独立mm/eager模型，不是F7LY式通用缺页框架。
mprotect已接入真实用户页及登记的EOF洞，完整边界见[映射契约](linux-memory-mapping.md)，
当前架构验收状态分别查阶段5历史与[阶段10](../plans/README.md)。
初始 auxv 已加入 AT_RANDOM。此前未补该项的稀疏候选使解释器读取空随机源指针，
导致 basic 回退；失败记录保留，补充后的实测结果另见阶段计划。

## 初始栈与事务

标准 Linux 初始栈默认预留 512 KiB 并保留 guard。降低 `RLIMIT_STACK` 后，下一次 exec 按 soft limit
确定预留范围。装载时提交初始参数访问的页，其余页在首次合法访问时提交。字节边界与限制继承见
[ABI](syscall-abi.md#有界栈上限p4)。sp 保持 16 字节对齐。栈布局为 argc、argv、
NULL、envp、NULL、auxv，相关字符串和指针位于新地址空间。提供的 auxv 项及
未提供项以[ABI 契约](syscall-abi.md)为准，不伪造随机数或硬件能力。

通过 Linux ABI 调用 `execve` 时，空参数向量和空向量指针都生成一个空字符串 `argv[0]`。
ELF 主程序从初始栈看到 `argc=1`，随后是 `argv` 的 NULL 终止项及原环境。
脚本仍按解释器规则重组参数。[Linux v6.12 实现](https://github.com/torvalds/linux/blob/adc218676eef25575469234709c2d87185ca223a/fs/exec.c#L1939-L1952)

内核进入标准 ELF 主程序或解释器时，`a0=0`（空 rtld finalizer），`a1=0`；argc/argv
只从初始栈读取。exec 的共享成功返回路径按新镜像的 `linux_stack` 选择这一 a0 值，
不受旧调用者使用 xv6 或 Linux syscall 表的影响。旧私有与原生 ELF 保留 argc/argv
寄存器入口；失败 exec 保留旧镜像和原有错误返回。用户态解释器可自行向主程序提供
真实退出回调，内核不伪造或代为注册该指针。

AT_RANDOM 指向新栈中 16 字节随机数据。启动时仅消费当前 QEMU 提供的 32 字节
`/chosen/rng-seed`；有界解析和 RAM / 保留区检查完成后初始化 ChaCha20，擦除 DTB
内的种子并清除记录的偏移。每次标准 Linux exec 尝试分配一个新的 RFC 8439 block，
取前 16 字节并擦除临时缓冲，不把种子暴露给用户。nonce 固定为零，计数器唯一；
达到 2^32 个 block 后拒绝继续生成，避免回绕复用。

缺失 seed 时保留原生启动，但标准 Linux exec 返回失败；错误长度 / 重复种子使 FDT
解析明确失败。没有固定值、时间戳或其他弱源回退，没有通用熵池或ASLR。阶段8新增
getrandom仅在独立nonce1/counter域使用同一真实boot key，旧AT_RANDOM nonce0/counter及
16字节路径不变，细节见[ABI](syscall-abi.md#有界boot-seeded随机字节)。
失败 exec 可以消耗一个 block，但不能更换旧栈、映射或 ABI；fork 继承既有
用户栈内容，下一次成功 exec 才取得新值。该机制依赖可信固件实际提供随机种子，
不把手工固定 DTB 或虚拟机整机状态克隆后的随机性算入当前支持范围。

装载期间准备独立新页表、参数和文件引用；失败释放临时资源，保留旧镜像。
成功时切换页表、ABI、PC 和 sp，初始化标量浮点状态，并回收旧页表。`execve`
已支持参数和环境；Linux保留分层错误，原生exec/execve仍折为-1，详见下节。

## 脚本与错误返回

native/ext4执行目标须为普通文件且至少一个0111执行位；proc/FAT不支持执行。
Linux主路径先在exec_common规范化，再由kexec锁内检查后端并打开；这是既有的两阶段路径
模型，不能保证主路径整次lookup原子。shebang解释器与PT_INTERP则在同一namespace锁内
完成解析、后端检查和打开。后端检查先于native log reservation，解释器解析前释放主inode
及事务，避免卸载锁反序。
原生相对cwd不可完整缓存时仍继承既有路径模型，不等于完整VFS原子查找。

文件首两字节为#!时解析首行：含LF至多256字节，短EOF可无LF，首行NUL、空解释器或
无LF的256字节首部均ENOEXEC。解释器路径小于MAXPATH=128；最多4层，第5层ELOOP。
空格/tab分隔解释器；可选余串裁去首尾空格/tab后作为单个argv，保留内部空白。
argv重组为`[解释器, 可选参数, 本层脚本路径, 原argv[1...], NULL]`，MAXARG仍32含NULL。
envp不变，AT_EXECFN保留最初装载路径（Linux沿用已有namespace规范化）；成功只提交一次镜像，失败不改变旧进程状态。
按需的一页脚本参数记录在全部出口释放；这是有限shebang支持，不含binfmt_misc等机制。

Linux execve区分ENOENT、ENOTDIR、ENOEXEC、EACCES、EIO、ENOMEM以及参数的EFAULT、
ENAMETOOLONG、E2BIG；底层namespace未细分的错误仍继承原返回，不承诺全部Linux errno。
字符串正常用copyinstr，失败后按页辨别坏地址与可读但过长，不检查NUL后的无关地址。
成功exec关闭CLOEXEC，失败保留fd及共享偏移、旧mm与信号状态。决策见
[兼容性决策](../adr/0006-linux-compatibility.md)。

## 官方盘解释器路径适配

普通路径按 ELF 内字符串精确打开。脚本重定向按最终ELF路径判断；只有主程序位于 `/musl/` 或 `/glibc/`，且
PT_INTERP 精确匹配当前架构的已知名称时，才使用下表中的镜像位置：

| 架构 | PT_INTERP | 官方盘位置 |
| --- | --- | --- |
| RISC-V | `/lib/ld-linux-riscv64-lp64d.so.1` | `/glibc/lib/ld-linux-riscv64-lp64d.so.1` |
| LoongArch | `/lib64/ld-linux-loongarch-lp64d.so.1` | `/glibc/lib/ld-linux-loongarch-lp64d.so.1` |

该规则仅描述已核验官方盘布局，不是任意缺失解释器的回退策略，也不等于通用挂载
或 VFS 已完成。切换镜像时须重新核对 ELF、实际文件及散列。

阶段8的选装`linux_libctest`另在用户态建立精确musl链接：RV
`/lib/ld-musl-riscv64-sf.so.1`、LA`/lib64/ld-musl-loongarch-lp64d.so.1`均指向本盘
`/musl/lib/libc.so`。目标machine/flags及入口=_dlstart已逐架构核验，不是新增内核通配alias。
glibc dynamic显式以`LD_LIBRARY_PATH=/glibc/lib`启动原runner，这是新增运行环境。
对象身份/拥有权及继承者EOF后清理见[负载契约](workload-probes.md#完整libctest与窄回归)。
官方盘和原测例不改；阶段8当时两架构musl dynamic五项通过，glibc有真实mmap首阻塞。
阶段10已补真实映射并运行完整原libctest清单，不能将历史失败当作
当前仍未实现。逐版本/资源的真实结果见[状态表](official-test-status.md)，仍非完整Linux loader。

## 当前执行文件与无shebang回退

进程持有真实只读exe file引用，native pin inode、ext4 pin实际volume/inode；fork共享该引用，
成功exec在旧mm清理前准备候选并于提交后替换，失败保持旧身份，退出锁外释放。
候选file对象受NFILE容量约束，满时ENFILE且原mm/fd/身份不变。
最终ELF（脚本的解释器）才是exe对象，PT_INTERP不替换主程序身份；路径仅用于展示。

`/proc/self/exe`或自身数字PID/exe由open/exec直接取得该对象，rename/unlink/同名新inode
不能把它改指到另一个文件；open有独立位置，readlink短缓冲按真实字节截断而不补NUL。
原名失效时显示` (deleted)`，未能表达native规范路径时显示操作EOPNOTSUPP；对象操作仍可用。
其他PID/exe、O_PATH和完整proc权限模型未实现。此引用保证对象生命周期，不是原生文件
历史内容快照，也未扩展为全局执行文本写入互斥。

原有普通/相对/普通symlink路径保留既有规范化AT_EXECFN与脚本operand，仅proc magic
执行保留展开前operand，避免把`/proc/self/exe`污染成当前数字PID路径。
BusyBox ash遇真实ENOEXEC后可以exec自身来解释原无shebang脚本；内核仍拒绝任意非ELF/
非shebang文本，不按测例文件名决定解释方式。LA盘内sh选择hush且不具同一回退，完整
libctest启动器明确选同libc已核验ash，原脚本/原runner/原5秒均不变。
设计修订见[兼容性决策](../adr/0006-linux-compatibility.md)，专项为选装linux_exe/exetest。

## 验证

`linux_sparse` 覆盖高地址/空段/BSS/页内偏移、洞与 guard、fork、失败/OOM exec
回滚及可分配页数前后对照，详见[阶段 5 契约](elf-and-page-protection.md)。
`linux_dyn` 覆盖受控主程序 / 解释器的装载、入口交接及失败回滚；`abi_test` 和
`linux_static` 覆盖相关 ABI、畸形 ELF 与初始栈；`fp_test` 检查标量浮点状态。
选装`linux_execerrtest errno/script/oom`覆盖错误、脚本边界/argv/env/AT_EXECFN、
CLOEXEC/信号/旧mm保留和OOM恢复，第三轮双架构4核通过；证据见阶段7。
真实动态 basic 运行与这些自有测试分别报告，具体环境及历史结果见
[双架构验收](firmware-dual-entry-validation.md)。

后续文件映射和页保护扩展须保持旧镜像失败回滚、栈 / guard 保护、机器类型检查
及解释器路径边界，并同步本页。文档校正依据见
[兼容性决策](../adr/0006-linux-compatibility.md)。

### 可写ext4装载接线

`execfile`分别持有native事务或可写ext4执行句柄，不再把native日志预留跨入lwext4锁。
可写后端先检查普通文件/执行权限并取得B的exec pin，再固定大小与读取内容；已有可写打开返回ETXTBSY。
候选失败释放pin，成功的主程序句柄转交`exe_file`，fork/组内task沿既有file引用保留；
最后exe/相关打开引用消失后解pin。解释器读取期也持临时执行pin。
`/proc/self/exe`按对象引用复制读取、显示删除后缀并重新执行，不重开旧路径指向的替代对象。
仅接已有B对象接口，不加入新的文件系统后端。PRIVATE库映射边界见[映射合同](linux-memory-mapping.md)。
公共接缝专项、原动态入口与六组提交证据及剩余限制见[计划](../plans/iozone-public-integration.md)。
