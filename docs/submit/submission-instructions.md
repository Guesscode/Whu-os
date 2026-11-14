# 1. 2026年OS中西部与华南区域赛-内核实现赛

## 提交说明

本次大赛允许使用C/C++或Rust语言开发操作系统内核，使用希冀平台内置Gitlab提交代码。**可以直接使用队伍账号的账号和密码登录gitlab，其他成员则需要在 https://course.educg.net/sv2/indexexp/contest/index.jsp 注册账号。** 登录GitLab之后，需要使用**队伍账号**创建项目，并把队员加入项目成员，项目名称建议：**OSKernel2026-X**，项目描述：**队伍ID 队伍名称，学校名称。**

提交评测时，仓库链接粘贴到提交框内即可，详见提交页面的帮助。

## GitLab以及非比赛账号使用GitLab说明

1. **队伍账号创建Gitlab账号流程：**

   a. 从官网跳转至比赛平台后，点击右上角修改密码。

   b. 密码修改完成后，点击Gitlab图标，使用队伍账号和上一步中修改的密码登录。

2. **非比赛账号队员GitLab账号注册流程：**

   a. https://course.educg.net/sv2/indexexp/contest/index.jsp 注册账号。

   b. 点击顶部导航栏的GitLab，比赛平台会自动创建一个GitLab账号。

   c. 后比赛账号在GitLab项目内的成员内，将新注册的账号加入即可。

3. GitLab项目仓库默认是private，**按照大赛要求，参赛队在每阶段截止前公开项目。**

4. **推拉代码使用https协议，不支持ssh协议。**

5. **提交时只需提交仓库地址链接，请勿在链接后添加多余字符。**

## 提交注意事项

本次大赛的初赛阶段评测使用QEMU虚拟环境，提交的项目根目录中必须包含一个Makefile文件，评测时会自动在您的项目中执行make all命令，您应该在Makefile中的all目标对操作系统进行编译，并生成ELF格式的kernel-rv和kernel-la两个文件，作为您操作系统的内核。除此之外，如果您的系统需要一些辅助文件（如rootfs等），在编译时还可以生成disk.img镜像文件，会在运行qemu时一同挂载，disk.img是可选的。

同时QEMU启动时还会使用-drive file参数挂载磁盘镜像，磁盘镜像为EXT4文件系统，没有分区表。在磁盘镜像的根目录里包含若干个预先编译好的ELF可执行文件和测试脚本（以下简称测试点），测试脚本命名格式为xxxxx_testcode.sh。您的操作系统在启动后需要主动扫描磁盘，并依次运行其中每一个测试点，将其运行结果输出到屏幕上，评测系统会根据操作系统的屏幕输出内容进行评分。

您可以根据操作系统的完成度自由选择跳过其中若干个测试点，未被运行的测试点将不计分。若您没有选择通过脚本运行测试点，那么也需要按照脚本的格式输出测试点前后的提示信息，如“#### OS COMP TEST GROUP START basic ####”等，否则会影响评分。

测试点的执行顺序与评分无关，多个测试点只能串行运行，不可同时运行多个测试点。具体测试点的数量、内容以及编译方式将在赛题公布时同步发布。

当您的操作系统执行完所有测试点后，应主动调用关机命令，评测机会在检测到QEMU进程退出或达到最长限制时间后进行打分。

运行Riscv QEMU的完整命令如下所示，其中os_file为您生产的kernel-rv文件；fs为包含测试点的磁盘镜像；disk.img为您仓库编译时生成的磁盘镜像文件，若没有生成此文件则运行时命令不包含disk.img。

```sh
qemu-system-riscv64 -machine virt -kernel {os_file} -m {mem} -nographic -smp {smp} -bios default -drive file={fs},if=none,format=raw,id=x0 \
                   -device virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0 -no-reboot -device virtio-net-device,netdev=net -netdev user,id=net \
                   -rtc base=utc \
                   -drive file=disk.img,if=none,format=raw,id=x1 -device virtio-blk-device,drive=x1,bus=virtio-mmio-bus.1
```

运行Loong Arch QEMU的完整命令如下所示，各部分含义与Riscv相同。

```sh
qemu-system-loongarch64 -kernel {os_file} -m {mem} -nographic -smp {smp} -drive file={fs},if=none,format=raw,id=x0 \
                       -device virtio-blk-pci,drive=x0,bus=virtio-mmio-bus.0 -no-reboot -device virtio-net-pci,netdev=net0 \
                       -netdev user,id=net0,hostfwd=tcp::5555-:5555,hostfwd=udp::5555-:5555 \
                       -rtc base=utc \
                       -drive file=disk-la.img,if=none,format=raw,id=x1 -device virtio-blk-pci,drive=x1,bus=virtio-mmio-bus.1
```

```console
root@f8ecced6f32:/# qemu-system-riscv64 --version
QEMU emulator version 9.2.1
Copyright (c) 2003-2024 Fabrice Bellard and the QEMU Project developers
root@f8ecced6f32:/# qemu-system-loongarch64 --version
QEMU emulator version 9.2.1
Copyright (c) 2003-2024 Fabrice Bellard and the QEMU Project developers
```

您的项目中如果需要引用第三方工具/库，请以源代码的方式提交并与内核一同编译，**不应该**直接提交二进制文件。

评测系统在Clone你的项目时，会过滤掉目录中所有的隐藏文件和目录，如果你的程序在构建时一定依赖隐藏目录，如.cargo，则提交的项目中可以将该目录修改为其他名字，在Makefile中再将其修改为.cargo。

出现提示“评测时间过长”可能的原因有：1. 未将所需的第三方包放在项目中，导致编译时在线下载依赖时间过长。2. 运行结束后没有及时关闭QEMU。3. 提交的代码中存在BUG导致运行速度过慢。

**对评测机进行任何形式的逆向工程的行为均视为作弊！**

## 评测所使用的环境说明

Dockerfile和相关工具链：https://github.com/zhouzhouyi-hub/os-contest-image/

镜像下载：`docker pull zhouzhouyi/os-contest:20260510`

## 测试用例和说明
