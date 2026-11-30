# 双架构 basic 执行与判定契约

本页说明 basic 的执行方式与成功证据，不维护另一份通过数量或阶段流水。
当前架构/libc、源码快照、线上回执和历史证据统一见[最新状态表](official-test-status.md)；
资源来源与散列见[测试资源清单](test-inventory.md)，开发阶段见[计划索引](../plans/README.md)。

## 执行方式

```sh
bash scripts/boot/docker-basic.sh riscv-qemu images/oscomp-preliminary-riscv64.img
bash scripts/boot/docker-basic.sh loongarch-qemu images/oscomp-preliminary-loongarch64.img
```

默认使用 `zhouzhouyi/os-contest:20260510`。WSL 可通过 `DOCKER_BIN` 指向实际 Docker
客户端；客户端不能直接绑定 WSL 路径时，按脚本设置 `DOCKER_TEST_VOLUMES_FROM` 和
`DOCKER_TEST_IMAGE_DIR`，只读共享已核对的镜像。运行器记录实际镜像 ID、源码清单与
宿主/容器运行前后的盘散列，不能只用 HEAD 标识含未提交修改的被测源码。

默认每项启动独立单核 QEMU。追加 `--shared` 时，在同一单核客体和原生盘 snapshot
内顺序运行全部测例，检查状态残留；这不代表多核并发执行。
每项均须匹配真实子进程状态、输出验证及 shell 返回；超时后停止发送后续命令，
剩余项记 `not-run`，避免串口输出串项。任何请求项未通过都使运行器返回非零。

`scripts/boot/basic-baseline.json` 的旧通过身份用于检查回退，不能取代当前请求清单的
完整判定。盘中存在 ELF、成功进入 shell、退出 0 和通过有效断言是不同证据。

## 判定与评分

官方盘每架构、每 libc 有 32 个具名 basic 程序；项目逐项语义验证与原参考评分器
的 102 条断言分别统计。评分器的版本、原输入正文与调用方式须随证据保存。
平台 `make all` 的无输入执行、磁盘顺序、组标记及关机另按[提交契约](platform-submission.md)验收，
交互式 basic 运行不能代替该端到端检查。

| 测例 | 除退出状态外必须检查的成功证据 |
| --- | --- |
| mmap | 真实文件长度和映射内容，不能只出现开始/结束标记 |
| munmap | 前置文件映射成功，真正执行解除映射并返回成功 |
| mount | 真实挂载成功分支，以及随后卸载成功；设备和文件系统必须匹配 |
| umount | 前置挂载成功、真正执行卸载、成功分支与返回值 |
| execve | 新程序的有效输出；参考评分还须核对原正文行位置 |

这些证据必须属于本项 START/END 区间；断言失败、异常、必要调用未实现或负返回，
不能被其他成功文本抵消。`umount` 在前置挂载失败后退出 0 不证明卸载可用。
提交模式静默通用 syscall 诊断只保护输出协议，未支持调用仍返回真实错误。

basic 主要覆盖成功路径。映射读出字符串不证明全部 SHARED 写回、TLB 或失败回滚；
挂载返回 0 不证明所有忙卸载、引用与错误路径。项目专项和后续 LTP 需要独立记录，
不能加入 basic 分母，也不能因 basic 通过而删掉有效断言。

## 实现范围与限制

- Linux ABI、结构布局、fd/信号/错误码以[ABI 契约](syscall-abi.md)为准。普通 fork 创建独立地址空间，
  合格的私有堆、初始栈和 ELF 页按[映射契约](linux-memory-mapping.md#普通-linux-私有页的-fork-继承)继承。
  P2接通共享mm/files/fs/sighand、独立TLS、CLONE_THREAD及组生命周期，
  同mm支持多CPU并行；futex已接通WAIT/WAKE、bitset与最小REQUEUE，P3已补非PI robust和内部定向32/33。
  源码构建的展开库已解除glibc动态取消缺库，但static/dynamic取消点仍有原运行库断言差异；
  不能由接口存在推定完整pthread通过，最终验收见测试表E76。
- ELF/auxv/AT_RANDOM、解释器与执行文件身份见[装载契约](linux-dynamic-elf.md)；
  原生PRIVATE/SHARED、ext4 PRIVATE及官方只读源的只读SHARED、FIXED、NONE和EOF故障见[映射契约](linux-memory-mapping.md)。
- 原生名称分量上限 62 字节、路径缓冲 128 字节及磁盘格式见[名称契约](native-filenames.md)。
  自有 MBR/FAT16 资源和真实挂载边界见[挂载契约](mount-resources.md)。
- 官方 ext4 软件只读，元数据校验尚不完整，仅支持可信测试镜像，见[只读契约](ext4-readonly.md)。
  固定 QEMU 的 LA NX 异常投递限制仍单列，不能用辅助 QEMU 成绩覆盖。

阶段 0 对旧日志的验证器回放、后续功能增量与本轮实跑分别保存在状态表和阶段总结中。
历史 54/56/60 项基线不表示当前功能上限；本地成绩也不代替服务器新回执。
