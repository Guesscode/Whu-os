# ADR0015：exec错误、脚本解释器与Lua启动

状态：已实施并完成阶段7定点、回归与两版QEMU双架构平台验收。日期：2026-11-15。

## 背景

[阶段7](../plans/stage-7-lua-and-libctest-discovery.md)真实基线中，四组Lua直跑均exit0，
显式BusyBox解释test.sh各9条success；原wrapper嵌套调用却全部失败，0/9条记录，外层shell
仍exit0。证据为`logs/run/stage7-lua-baseline-3yqd7a4h/verification.json`。
原Linux execve把装载失败统一折为ENOENT，确有错误分类缺口，但仅修为ENOEXEC仍不足：
私有跟踪证明盘内BusyBox随后exec `/proc/self/exe`，得到ENOENT；未执行其预期的shell回退。
跟踪见`logs/run/stage7-exec-trace-tr00ysng/verification.json`。

盘内嵌套test.sh实际有`#!/bin/busybox sh`、mode0755，而lower没有/bin/busybox。
因此按已批准阶段7的通用shebang分支实现有界解释器解析；无需扩展/proc可执行身份与引用机制。
独立Lua语义又发现glibc time()实际调用clock_gettime(5)，未支持时读到无效时间，见
`logs/run/stage7-lua-time-l_bveokk/verification.json`。

## 决策

1. kexec/exec_common传播具体负错误，Linux execve保留；原生exec/execve折叠为-1。
   缺失路径ENOENT、路径中间非目录ENOTDIR、格式ENOEXEC、权限EACCES、读失败EIO、
   本调用分配失败ENOMEM；用户参数另区分EFAULT/ENAMETOOLONG/E2BIG。
   namespace未细分的底层错误仍沿用原接口，不宣称完整Linux errno兼容。
2. 保持MAXPATH=128、MAXARG=32含末尾NULL、每字符串PGSIZE及既有新栈容量。
   正常走copyinstr，失败后按页检查可读性；NUL后不再探测。所有参数页在失败后释放。
3. native/ext4执行文件须为普通文件、至少有一个0111执行位。main、shebang解释器和
   PT_INTERP均遵守proc/FAT执行限制。主路径沿用exec_common先规范化、kexec再锁内检查后端并打开
   的两阶段模型，不能宣称整次lookup原子；其间rename/symlink变化可能影响查找结果。shebang与
   PT_INTERP解析、后端检查及打开在同一namespace锁内。后端检查在native log reservation之前；
   PT_INTERP先释放主inode与事务，
   再解析并打开解释器，避免FAT卸载锁序反转。原生相对路径仍受既有cwd缓存边界限制，
   不宣称实现完整VFS原子路径模型。
4. 通用shebang最多4层，第5层/循环ELOOP。首行含LF至多256字节；短文件允许无LF，
   过长/首行NUL/空解释器ENOEXEC，解释器路径超界ENAMETOOLONG。可选余串作为单个参数，
   裁去首尾空格/tab，保留内部空白；argv变为解释器、可选参数、脚本路径、原argv[1...]，
   env不变，AT_EXECFN保留最初装载路径（Linux沿用已有namespace规范化）。参数记录按需占一页，最终装载后或任何失败均释放。
   PT_INTERP镜像路径适配按最终ELF的位置判断。
5. 新镜像成功准备后才清旧映射、关闭CLOEXEC、重置信号和切换mm；失败保留原mm、fd偏移、
   CLOEXEC及信号状态。/init直接调用者检查所有负错误；原Linux非ELF断言精确期待-8，原生-1。
6. 独立选装linux_lua由用户态建立到当前libc真实BusyBox的普通/bin/busybox链接；冲突不覆盖，
   等子进程回收后，仅清理自身创建且dev/ino/目标未变的对象。原官方脚本/测试盘保持原样。
   linux_suite原接口与二进制不变；SUBMISSION安装linux_lua，日常需TEST_PROGRAMS显式选装。
7. clock_gettime(5)提供CLOCK_REALTIME_COARSE的真实realtime读取；允许与clock0共享精度，
   不实现缓存或声称更低读取成本。clock_nanosleep仍仅0/1，clock5睡眠返回EINVAL。

## 理由与后果

正确errno、通用shebang与真实时钟均沿实际接口实现，没有按Lua文件名改变内核行为。
启动器运行原9项及独立assert/os.exit补充语义；原wrapper未采集的逐项退出码仍未知。
四组第三轮已全部wrapper9/9、补充语义通过、shell及launcher0；不能用外层0替代逐项验证。
最终证据与回归状态见阶段7和[状态表](../spec/official-test-status.md)。

保持FSSIZE=2000及默认盘原有回归。LA默认余270块、writebig需269块；新clocktest仍占5块，
新增Lua仅在选装/提交盘安装，这些盘不跑写满盘大组。Lua约5.89MB的ELF始终从官方ext4读取。
容量见`logs/run/stage7-lua-alias-f3fg8rj_/verification.json`。

F7LY仅作错误传播和解释器边界参考；本轮/mnt/d/os-companion无Git元数据，HEAD未知。
所读proc_manager.cc SHA为`fe46a7a6812383b589ae6f3f19b5728d8b0e706ca59a5f974787f0c07e92d966`，
syscall_handler.cc SHA为`7a1bb31d5b075fc381df8f42d57bc5998f2e74b0665be462c25e258cbbbc3a69`；
具体路径和选段见`logs/run/stage7-script-exec-audit-kpcDSypo/reference.json`。
不复制其C++/VFS模型、测试名特判或首行截断规则。

实现：kernel/exec.c、kernel/sysfile.c、kernel/proc.c、kernel/sysproc.c；验证：
user/linux_execerrtest.c、user/linux_clocktest.c、user/linux_lua.c、scripts/boot/lua.py；
实际契约见[ELF](../spec/linux-dynamic-elf.md)、[ABI](../spec/syscall-abi.md)。
