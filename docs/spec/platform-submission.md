# GitLab 平台提交契约

关联：[阶段总结](../plans/README.md)、[兼容性决策](../adr/0006-linux-compatibility.md)。
外部依据见[官方平台提交要求原文与来源核对](official-platform-submission-requirements.md)，
其中区分官方指南、平台截图补充和实际运行参数。
本次目标是让平台真正加载内核、运行已支持测试和收到结果；不等于完整 Linux 兼容。

## 构建与交付

平台在仓库根目录执行 `make all`，离线构建四个文件：

| 文件 | 内容 | 平台用途 |
| --- | --- | --- |
| `kernel-rv` | RISC-V ELF64，machine=243 | RV `-kernel` |
| `kernel-la` | LoongArch ELF64，machine=258 | LA `-kernel` |
| `disk.img` | RV 35MiB MBR辅助盘：原生v3 p1含用户程序，真实FAT16 p2 | RV 第二块盘 x1 |
| `disk-la.img` | LA同布局辅助盘，含对应架构用户程序 | LA 第二块盘 x1 |

产物从 `build/submission/<profile>/` 导出；每次复制当前构建结果，不能靠旧同名文件。
源码无需 `.git` 或其他隐藏目录，不提交预编译二进制。`make build` 继续输出
`build/<profile>/` 的交互模式，进入 shell，保留已有开发测试入口。

安装`linux_libctest`时（包含`make all`）同时从`user/runtime/gcc-unwind/`固定上游源码
离线构建真实C展开资源，作为独立mkfs输入放入原生p1的`/libgcc_s.so.1`。
默认未安装该launcher的交互盘不新增该依赖；四个导出产物和分区几何保持不变。
编译使用独立Linux GCC用户ABI参数（RV/LA均lp64d），不经过原生程序改ELF OSABI的规则。
源码/许可、构建脚本、实际工具及ABI摘要纳入缓存身份；失败或损坏缓存不得被mkfs消费。
该资源只提供GCC C展开/personality接口，不宣称完整算术libgcc或C++运行库；来源与许可见
[固定源码清单](../../user/runtime/gcc-unwind/SOURCE.json)。本轮新资源的最终实测仍查状态表。


LA 辅助盘名称按用户提供的平台示例使用 `disk-la.img`。重新提交时应在实际 QEMU
日志确认平台收集了第二块盘；不能只上传内核而遗漏构建生成的辅助盘。

## 磁盘和设备

提交模式：官方未分区 ext4 为 x0，自带原生盘为 x1。日常模式保持原生 x0、官方 x1。
通过编译期 `PLATFORM_SUBMISSION` 选择两个明确配置，不扫描猜测磁盘角色。
ext4仍只读；写入沿用原生upper，另提供受限真实FAT16 mount。辅助盘分区和逻辑设备身份见
[挂载契约](mount-resources.md)，不能把默认/dev/vda2当成字符串别名或虚构设备。

平台官方盘没有 `readonly=on`；驱动的“只读访问”不要求设备本身设置 RO feature，
只提交 IN 请求。可写原生驱动仍拒绝只读设备。RV 同时接受 MMIO 1/2：平台默认
legacy 通过 PFN 和连续队列定位，日常 modern 继续使用独立 desc/avail/used 地址。
LA 仍通过 PCI capability 配置队列。

## 自动执行

提交 init 打开控制台，启动 `contest`。runner 按 `pre-20250615` 官方磁盘中
`/{musl,glibc}/basic/run-all.sh` 的顺序执行各 32 项。每项通过既有 `basic_prep`
切换工作目录，再执行磁盘里的真实 ELF；不生成测试成功内容。

组标记与对应 `basic_testcode.sh` 一致，例如：

```text
#### OS COMP TEST GROUP START basic-musl ####
Testing brk :
contest: start /musl/basic/brk
（真实测试程序输出）
contest: end /musl/basic/brk exit=0
...
#### OS COMP TEST GROUP END basic-musl ####
```

随后运行`basic-glibc`，再由`linux_suite musl/glibc`依次执行两份盘内原样BusyBox脚本；
本组cwd/PATH和真实ls/sleep链接安装由用户启动器负责，脚本自己打印busybox-libc组标记。
每组240秒watchdog，原shell退出码与自有false/追加/后台/回收专项分别输出。
随后由`linux_lua musl/glibc`运行原样Lua九项脚本及独立补充语义，每组180秒watchdog；
/bin/busybox普通链接由启动器按libc创建/核对/回收，原盘及脚本不改。
最后由`linux_libctest <libc> suite`执行各组原`libctest_testcode.sh`，通过同libc的
`busybox ash`执行原run-static.sh→run-dynamic.sh（107+110次），实际dispatcher/applet写入
协议。LA盘内`sh`选hush且无无shebang回退，不能用它的零退出或其他架构成绩填补未运行。
glibc族调用统一预检持久根库的文件身份、ELF架构及ABI，并准备默认搜索路径的普通链接：
RV为`/lib/libgcc_s.so.1`，LA为`/usr/lib64/libgcc_s.so.1`，都指向`/libgcc_s.so.1`。
错误资源不启动原程序；正确已有对象只借用，自建对象在子代闭合后按身份核对逆序清理，
持久根库始终保留。身份被替换时拒删；未知活后代仍defer，不新增自动补清理队列。
该namespace合同限当前私有单工作负载VM，不承诺与任意外部重命名竞争时的原子删除。
完整组watchdog为1800秒，原runtest每项5秒不变。启动门闩保证watchdog先建立再运行launcher；
完整组使用有界多轮/proc快照确认新增后代已经退出/成为已关闭资源的Z，遇活任务、
读取失败、容量上限或未稳定即defer并中止剩余提交，不沿用固定五项的继承fd假设。
`exit=0` 仅是子进程退出码，本地还检查用例内容；不能当作
测试一定通过。非零退出继续下一项；basic每项约30秒超时后停止本轮，明确剩余项未运行。
当前没有进程组kill，任何组超时即终止本轮并关机，不在未知残余后代仍运行时继续测试。
已知 basic 的正常路径会等待自己的子进程；runner 没有为任意未知测试提供通用的
后代进程隔离机制，也不据此自动扩大到其他套件。

init 在 runner 结束后 `sync()` 并调用原生 poweroff：RV 使用 SBI SRST，LA 使用
QEMU GED；只允许PID1。当前只接入basic、BusyBox、Lua及libctest，其他套件未运行。
正常完成的汇总为`contest: complete basic=64 busybox-groups=2 lua-groups=2 libctest-groups=2 nonzero=0`。
其中nonzero统计launcher/原生子程序退出，不表示全部libctest断言通过：原runtest在Pass
时也exit1，原top脚本最后echo仍可返回0。host对全部217身份的START/END/Pass/FAIL、
正文与控制记录严格判断，分别报告harness_status和functional_status；任一真实FAIL
仍使严格平台driver非零，不为暂缓线程/socket等改成skip或PASS。
当前完整结果和源码绑定见[阶段总结](../plans/README.md)及
[状态表](official-test-status.md)，不是全套libctest已通过声明。

### 提交模式的 syscall 诊断

`PLATFORM_SUBMISSION` 构建不打印未实现 Linux syscall 的通用诊断，避免动态装载器
调用在真实测例正文中插入额外行；交互构建仍保留该诊断。分派和错误语义不变：
未实现调用一律返回 `-38`（ENOSYS），不按测例名称、路径或 syscall 号码选择静默。
测例自身输出、runner 退出状态以及内核故障诊断保持原有路径。

提交验收还须检查 `execve` 的有序正文，而不能只依赖本地 basic 验证器搜索成功文本。
该检查对应已核对版本的官方断言，不表示执行了服务器完整评分流程或获得新平台分数。

## Docker 复现

```sh
bash scripts/boot/docker-submission.sh \
  /path/to/oscomp-preliminary-riscv64.img \
  /path/to/oscomp-preliminary-loongarch64.img
```

WSL 可设置 `DOCKER_BIN` 指向 Docker Desktop 客户端。无法直接 bind WSL 路径时，
使用现有运行器相同的 `DOCKER_TEST_VOLUMES_FROM` 和 `DOCKER_TEST_IMAGE_DIR`。
可选 `SUBMISSION_QEMU_VOLUME` 挂到 `/submission-qemu`；通过 `QEMU_RISCV`、
`QEMU_LOONGARCH` 指定其中的二进制，用于核对平台 QEMU 9.2.1。

脚本执行源码私有快照、无隐藏目录的 `make all`、增量构建、ELF/导出散列检查，
以平台单核/1 GiB、磁盘顺序、网络/RTC/默认 VirtIO 参数启动，无 stdin 注入。
只增加 `-snapshot` 保护原盘；底层设备仍表现为可写，避免掩盖 RO feature 差异。
检查自动分组、64 项顺序/真实输出/退出状态、自然关机、既有通过项和前后镜像散列。

平台文档的 LA 示例把 PCI 设备指定到 MMIO bus，与实际评测日志矛盾；复现采用实际
日志里的 `virtio-blk-pci,drive=xN`，不添加该无效 bus 参数。

### QEMU 9.2.1 工具来源

现有 Docker 镜像内 QEMU 为 10.0.2；为验证用户提供的平台版本，在相同基础镜像的
独立工具容器内从 <https://download.qemu.org/qemu-9.2.1.tar.xz> 构建 9.2.1。
源包 SHA-256：`72874fe9c395ced0c7fd7c22c43744072697f7ee1926a72237bd81784b2faf62`。
仅工具构建容器安装 `ninja-build`、`libslirp-dev`，没有改动原测试镜像。

```sh
./configure --prefix=/qemu-9.2.1 \
  --target-list=riscv64-softmmu,loongarch64-softmmu \
  --disable-docs --disable-werror --disable-guest-agent \
  --disable-tools --disable-capstone --enable-slirp
make -j8
make install
```

安装目录位于持久 Docker 卷 `whu-qemu-9-2-1`。该卷只读挂入原测试镜像；已检查
两种二进制的动态库无缺失、固件可加载。复现环境变量为：

```sh
export SUBMISSION_QEMU_VOLUME=whu-qemu-9-2-1
export QEMU_RISCV=/submission-qemu/bin/qemu-system-riscv64
export QEMU_LOONGARCH=/submission-qemu/bin/qemu-system-loongarch64
```

`docker-submission.sh`、`docker-smoke.sh`及`firmware-entry-test.sh`均透传这三个变量；
后两者同时记录所选QEMU版本。当前新增验收按用户决定只运行9.2.1，保留历史10.x记录。

卷内 `BUILD-RECORD.txt`、`build-logs/`、`binaries.sha256` 保存构建依据。
RV/LA 二进制散列分别为：

```text
21636c04ee2c84ffaaff2b3be8ce083e1f26bd2ee68e762202c1aa280dcc4e25
8942b2e0de8b16c533955d21e20bf5d65ba8910040937514f293a0f6a6c4901e
```

这验证给定 QEMU 版本和启动命令；平台完整 QEMU 构建参数与实际测试盘散列尚未提供，
不能声称工具二进制和测试内容与服务器逐字节一致。内核提交本身不依赖该工具卷。

## 验收与成绩

当前版本的源码/产物绑定、命令、原judge重放和残余失败统一见
[最新测试表](official-test-status.md)，不再在本契约重复保存每轮旧平台日志。
交付前检查 source-only make all、增量重建、四导出ELF/盘、平台磁盘顺序、无输入执行、
原组标记及全部身份/正文、真实shell/launcher、自动关机和前后源盘散列。

完整libctest存在真实FAIL，host严格CLI会返回1，即使harness已闭环和QEMU自然关机。
不要为交付将它改成0；平台原参考计分、功能验收和用户线上回执分开记录。
纯文档整理/提交与主目录快进若240产品输入不变，可引用已绑定B证据，明确不是新客体实跑。
