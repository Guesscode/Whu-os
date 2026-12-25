# 第 10 讲：CPU 能运行内核，还不等于能运行应用

[课程目录](README.md) · [上一讲](09-virtio-and-dma.md) · [下一讲](11-floating-point-context.md)

版本提示：本讲保留双架构入口阶段的讲解。末节关于长名、文件映射和挂载尚未实现的描述
属于当时基线；后续阶段 0—7 已扩展这些能力，请从[第 16 讲](16-linux-compatibility-roadmap.md)
继续阅读，实际最新结果查[状态表](../spec/official-test-status.md)。

## 1. 用“在 LA 上执行 ls”看完整路径

机器已经启动到 shell 后，执行 `ls` 仍需要：能读取文件、识别可执行格式、
建立页表和初始栈、跳进正确机器指令、接受系统调用、返回用户态。
只打印一行启动文字，远远证明不了这些路径正确。

```mermaid
flowchart TD
    S["shell 请求 exec"] --> R["读取文件并检查 ELF"]
    R --> M["建立代码/数据映射与用户栈"]
    M --> D{"是否需要解释器？"}
    D -->|静态程序| U["用户态入口"]
    D -->|动态程序| I["先进入动态解释器"]
    I --> U
    U --> C["发起 syscall"]
    C --> K["内核按 ABI 分派，检查用户地址"]
    K --> U
```

原内核已经有 RV Linux 静态/动态 ELF 和部分系统调用。本次是把已有路径适配到双架构，
并补上真实 LA libc 需要的缺口，不是从零实现完整 Linux。

## 2. ELF 文件首先告诉内核“我是给哪种 CPU 的”

ELF 是可执行文件格式，包含入口位置、各段的文件偏移/内存位置/权限、目标架构等信息。
相同 C 源码编译成 RV ELF 和 LA ELF 后，里面的指令字节不同，不能互换执行。

原 `exec.c` 检查固定 machine=243，即 RISC-V。
现在用架构头中的 `ELF_MACHINE`：RV 243，LA 258。

当前 [exec.c](../../kernel/exec.c) 检查条件的一部分：

```c
elf.machine != ELF_MACHINE || elf.version != 1
```

教学例子：把 RV 编译的 `/ls` 放进 LA 文件系统。即使文件名和源码一样，
LA 内核也应在 ELF 检查时拒绝，不能跳到 RV 指令后再把非法指令当正常执行。

## 3. ABI 是“如何交接”的详细约定

API 是源码层能调用的函数接口；ABI 规定编译后的二进制怎样协作。
它包括参数在哪些寄存器、返回值在哪、栈怎样对齐、结构体字段偏移、系统调用号等。

例如 C 写 `getpid()`，真正到内核前需要汇编 stub 把编号放到约定寄存器并执行陷入指令。
stub 是一小段“把普通函数调用翻译成系统调用”的代码。

原 `usys.pl` 总生成 RV；当前 [usys.pl](../../user/usys.pl) 按架构生成不同机器指令。
下面是生成结果的形式，保留符号编号：

```asm
# RV
li a7, SYS_getpid
ecall
ret
```

```asm
# LA
li.w $a7, SYS_getpid
syscall 0
jirl $zero, $ra, 0
```

目的相同，指令写法和返回方式不同。
[syscall_arch.h](../../user/syscall_arch.h) 也给手写探针提供寄存器拼写和指令宏，避免重复硬编码 RV。

内核仍区分原生 xv6 ABI 与 Linux ABI。给已有系统调用号换个名字，
不代表它自动满足 Linux 的参数、返回值和错误码约定。

## 4. 用户程序第一次得到什么栈

普通函数可以由调用者传参，但程序刚开始时还没有普通调用者。
Linux ELF 需要内核按约定摆好初始栈：

```text
初始 sp 指向：argc
              argv[0] 指针
              argv[1] 指针 ...
              空指针
              envp 指针数组 ...
              空指针
              auxv：类型/数值对 ...
              终止项
另一些栈内位置保存实际字符串，如 "/musl/basic/ls"
```

argc 是参数个数，argv 指向参数字符串，envp 是环境变量，auxv 是内核补充的信息，
例如程序入口、程序头位置、页大小。原内核已有这些逻辑，本次保留并适配机器入口。

当前 `LINUX_USERSTACK=16`，按标准 Linux 初始栈进入的 ELF 使用 64 KiB 栈外加 guard 页；
原生 xv6 用户栈仍为 `USERSTACK=1`，即 4 KiB。
guard 页不是可用空间，访问它应被权限检查挡住，帮助暴露越界。
这里按装载器的初始栈约定分类，不是说所有带 Linux syscall 标记的原生探针都改成 16 页。

| 原来 | 现在 | 原因 |
| --- | --- | --- |
| 共同使用较小的原有用户栈配置 | 原生 1 页，Linux 16 页 | 动态 loader/libc 的真实栈需求更大 |
| RV machine/解释器写死 | 根据架构选择 | LA 二进制使用不同规则和 loader 路径 |
| 用户测试汇编只有 RV | 两种指令分支 | 测试要实际运行本架构代码 |

## 5. 动态解释器不是脚本解释器

ELF 的 `PT_INTERP` 指向动态加载器。它负责让依赖共享库的程序完成启动准备，
与 shell 的 `.sh` 脚本解释是两回事。

RV ELF 常请求 `/lib/ld-linux-riscv64-lp64d.so.1`，
LA ELF 常请求 `/lib64/ld-linux-loongarch-lp64d.so.1`。
当前官方测试盘中的 loader 放在特定 glibc 目录，未按 ELF 请求的位置直接出现。

当前仅对 `/musl/`、`/glibc/` 下的官方程序和精确匹配的已知解释器路径，映射到对应盘内路径。
例如 LA 映射到 `/glibc/lib/ld-linux-loongarch-lp64d.so.1`。
其他程序仍按原路径查找；不把任何缺失 loader 都静默替换成一个能跑的文件。

`dyninterp.S/dynmain.S` 是用于测试动态交接的最小程序，不是本次自写了完整 glibc 动态链接器。
共享链接脚本去掉固定 RV 输出架构、保证 text 对齐，由所选链接器生成对应机器 ELF。

## 6. 为什么还要新增 statx

stat/fstat/statx 都与文件元数据查询有关，元数据包括大小、类型、权限、inode 编号和时间等。
应用调用 libc 的 `fstat()`，libc 内部不一定发同名 syscall；当前 LA 测试盘中的 libc 会使用 statx 路径。
所以“系统调用陷入指令已经能执行”还不够，内核也要实现它真实请求的服务。

当前新增 Linux syscall 291，并在 [syscall.h](../../kernel/syscall.h)、
[syscall.c](../../kernel/syscall.c) 和 [sysfile.c](../../kernel/sysfile.c) 接线。
`linux_file_stat()` 复用原生 inode、ext4 inode 或管道的真实信息，再填 statx 返回结构。

```mermaid
flowchart LR
    A["应用调用 libc fstat"] --> L["libc 请求 statx"]
    L --> T["syscall 分派：291"]
    T --> M["读取真实文件元数据"]
    M --> X["按 Linux statx 布局打包"]
    X --> C["copyout 到用户缓冲"]
```

教学例子：文件实际有 1234 字节，返回结构中的 size 就应是 1234；
传入不存在的路径应得到错误。写一个永远 `return 0` 的空函数不能让应用正确理解文件。

## 7. 为什么结构体大小也要测试

内核与 libc 都认为“结果缓冲的第几个字节代表什么”。
若内核把 atime 放到偏移 56，而 libc 按 64 读，就会把别的字段当时间。

当前真实编译期断言：

```c
_Static_assert(sizeof(struct linux_statx)==256,"Linux statx ABI size");
_Static_assert(__builtin_offsetof(struct linux_statx,atime)==64,"Linux statx time ABI");
```

`_Static_assert` 在编译时检查，不是每次 statx 运行都比较一次。
代码还处理路径查询、`AT_EMPTY_PATH` 对应 fd 查询、flags、用户地址和缺失文件等分支。
AT_EMPTY_PATH 可以先理解成“路径为空时，按已打开的文件描述符查询”，不是允许随便忽略路径。
尚不支持的策略返回错误，不伪造完整语义。

## 8. 用户地址不能直接当内核可信指针

应用给 statx 一个结果地址，内核要经过 `copyout` 等受控路径检查映射与可写性。
教学错误示例：`*(struct linux_statx *)user_address = result;` 直接强转写入，
可能访问无效地址或破坏隔离。当前实现不是这样处理。

同样，时间 syscall 改用公共时间源，uname 根据 `ARCH_NAME` 返回 riscv64 或 loongarch64。
这让报告的机器身份与实际程序架构一致，不是把字符串换掉就完成整个端口。

## 9. 如何判断这些修改有效

[linux_elf.c](../../user/linux_elf.c) 验证初始栈/auxv 和 statx 的正常及错误分支；
`abi_test` 检查原生/Linux ABI 入口，`linux_static/linux_dyn` 检查静态/动态用户态。
官方 basic 进一步使用真实测试盘程序，当前两架构都仍有未支持项。
没有因此获得完整 mmap 文件映射、mount、长文件名或完整 Linux 兼容性。

设计位置见 [basic-compatibility.md](../spec/basic-compatibility.md)、
[boot-firmware-contract.md](../spec/boot-firmware-contract.md)。
