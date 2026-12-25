# 第 11 讲：为什么还要保存浮点寄存器

[课程目录](README.md) · [上一讲](10-elf-syscalls-and-statx.md) · [下一讲](12-build-and-docker.md)

## 1. 进程切换像多人轮流使用一张计算桌

CPU 的寄存器数量固定，不是每个进程真的拥有一套独立硬件寄存器。
多个进程轮流运行，内核必须把离开者的状态存好，再恢复接下来运行者的状态。

普通寄存器保存整数、地址、栈指针等；浮点寄存器用于浮点计算，也可能被编译器或库使用。
FCSR 保存浮点控制/状态，例如舍入规则和异常标志；LA 还有浮点条件码 FCC。
保存整数寄存器不等于保存了这些状态。

## 2. 一个只有两步就能出错的例子

教学假设：

```text
进程 A：浮点寄存器 f0 保存 1.5，随后被定时器打断。
进程 B：使用同一个硬件 f0，写入 9.0。
进程 A：恢复运行，若没有恢复 f0，就会把 9.0 当成自己的中间结果。
```

程序可能在很久以后才算错，看起来与定时器或系统调用毫无关系。
即使两个进程都不崩溃，这也是状态隔离失败。

![进程各自保存浮点现场](assets/fp-state.svg)

## 3. 原来与现在保存了哪些东西

| 内容 | 原来 | 现在 |
| --- | --- | --- |
| 用户普通寄存器 GPR | RV trap 路径保存/恢复 | 仍保存，各架构有自己的布局 |
| 32 个标量浮点寄存器 | 原实现没有完整保存方案 | 进入用户 trap 时保存，返回用户态时恢复 |
| 浮点控制状态 | 原实现没有完整隔离 | FCSR，LA 还含 FCC |
| 新进程/exec 初始状态 | 原实现没有配套 FP 规则 | trapframe 清零，exec 提交时清 FP 状态 |

当前采用明确的完整标量保存恢复，没有实现懒 FP，也没有保存 RV 向量或 LA LSX/LASX 扩展状态。
“标量完整”只针对当前声明支持的标量 FP 范围。

## 4. trapframe 和 swtch 不是同一份现场

trapframe 是进程从用户态进入内核时，保存用户寄存器等信息的地方。
`swtch` 则用于切换内核执行上下文，保存让内核调用链能继续执行的必要寄存器。

```mermaid
sequenceDiagram
    participant A as A 用户态
    participant K as trap 与调度器
    participant B as B 用户态
    A->>K: trap：保存 A 用户 GPR/FP 到 A trapframe
    K->>K: swtch 切换内核上下文
    K->>B: 恢复 B trapframe，返回 B 用户态
    B->>K: 再次 trap：保存 B 用户现场
    K->>K: 之后切回 A 内核上下文
    K->>A: 恢复 A trapframe，A 继续自己的计算
```

所以不能只往 `swtch.S` 多塞几个寄存器，就宣称已经处理所有用户 trap 边界。
当前内核 C 代码使用避免生成浮点运算的编译配置，用户程序可使用标量 FP，边界由汇编处理。

内核 `tp` 的 CPU ID 和用户 `tp` 的线程/TLS 状态也不能互相覆盖。
当前 trapframe 保存用户状态，进入内核时才使用内核约定的 CPU 取号方式。

## 5. 用偏移看懂保存指令

[RV context.h](../../kernel/arch/riscv/context.h) 真实定义：

```c
#define TF_FREGS 288
#define TF_FCSR 544
```

当前 [trampoline.S](../../kernel/trampoline.S) 的源码摘录：

```asm
fsd f0, 288(a0)
fsd f1, 296(a0)
fsd f2, 304(a0)
```

`a0` 此时是 trapframe 的访问地址，`fsd` 保存一个 64 位浮点寄存器。
64 位为 8 字节，所以 f0 在 288，f1 在 296，每次加 8。
32 个寄存器一共 `32×8=256` 字节，接着的 FCSR 正好从 `288+256=544` 开始。
返回路径使用加载指令恢复这些值。

C 结构体的 `fregs[32]` 和汇编偏移必须一致，因此 `context.h` 用 `_Static_assert` 核对。
如果只改 C 结构体却忘了汇编，编译可能仍然通过，但运行时会往错误字段写数据。

LA 的 [trapvec.S](../../kernel/arch/loongarch/trapvec.S) 做同等职责，使用 LA 自己的 FP/控制指令，
不能复制 RV 的 `fsd/fld` 指令拼写来使用。

## 6. fork 与 exec 为什么处理不同

fork 创建子进程，子进程应继承父进程调用 fork 时的用户状态。
当前 fork 复制已经保存的 trapframe，也就把当时的 FP 状态复制给子进程。
之后父子各自修改，不应互相污染。

exec 把当前进程替换为另一个程序，新程序不应继承旧程序遗留的 FP 中间值。
[exec.c](../../kernel/exec.c) 提交新镜像时真实执行：

```c
memset(p->trapframe->fregs, 0, sizeof(p->trapframe->fregs));
p->trapframe->fcsr = 0;
#if defined(__loongarch__)
p->trapframe->fcc = 0;
#endif
```

注意放在成功提交新镜像的路径，失败的 exec 不应无缘无故把原程序状态换成新程序状态。

## 7. 测试为什么不能只算一次 1.0+2.0

编译器可能把简单浮点表达式折叠成常量，也可能只用少量寄存器，
因此一次结果正确不能证明全部 FP 现场都保存了。

[fpstate.S](../../user/fpstate.S) 直接给各寄存器和控制状态写入可核对的模式。
[fp_test.c](../../user/fp_test.c) 的源码摘录：

```c
for(int i=0;i<20;i++) {
  getpid();pause(1);
  if(fp_check(seed))exit(3);
}
```

父进程先设一种模式，fork 后子进程检查继承；各子进程换不同模式，
跨系统调用、等待与抢占反复核对，最后 exec 再验证新初始状态。
这比只看“程序退出 0”更能定位保存、恢复和生命周期错误。

## 8. 修改的代价与边界

保存/恢复更多寄存器会增加 trap 路径成本，这是正确支持用户 ABI 的必要工作。
不应为了让入口或基准看起来短就把这些状态省掉。
将来可以研究有依据的懒 FP 等优化，但当前没有把它作为已启用功能。

两架构 FP 测试已有实际运行通过记录。
实现/测试映射见 [固件与启动契约](../spec/boot-firmware-contract.md) 和
[双架构验收记录](../spec/firmware-dual-entry-validation.md)。
