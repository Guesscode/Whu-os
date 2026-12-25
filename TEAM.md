# WHU-OS 团队开发协作指南

本文档说明如何统一开发环境、协作开发内核，以及如何用 Docker 复现当前评测工具链。

## 1. 项目简介

- **团队项目名：WHU-OS**，目标是参加操作系统设计赛「OS 内核实现赛道」。
- 当前仓库是基于 xv6 扩展的 GNU11 C/汇编内核，不是 F7LY 源码或待替换脚手架。
- 当前支持 `riscv-qemu` 与 `loongarch-qemu`：RV 使用 OpenSBI，LA 使用 QEMU virt direct-ELF；两者共享公共 C 内核。
- F7LY/os-companion 只作为双架构和固件交接参考，不能把其 C++、独立 HAL、实机后端或测试结论视为本项目现状。
- 当前实现、支持边界和验证入口见 `docs/spec/firmware-dual-entry.md` 与 `docs/spec/firmware-dual-entry-validation.md`。

## 2. 一次性环境准备

每台开发机只做一次。目标只有一个：让 `docker` 命令在本机可用，然后拉取统一镜像。安装 Docker 的方式因系统而异（Windows 见 2.1，Linux 见 2.2），其余步骤两种系统完全一样。

### 2.1 Windows：WSL2 + Docker Desktop

1. 安装 WSL2 + Ubuntu：

```powershell
# PowerShell（管理员）
wsl --install -d Ubuntu-24.04
```

2. 安装 Docker Desktop（Windows 版）。
3. 打开 Docker Desktop → Settings → Resources → **WSL Integration** → 勾选你的 Ubuntu → Apply & Restart。
4. 验证：在 Ubuntu 里执行 `docker --version` 能正常返回版本号。
5. 建议勾选 Settings → General → **Start Docker Desktop when you sign in**，开机自动启动。

### 2.2 Linux：原生 Docker Engine

```bash
# Ubuntu / Debian
sudo apt update
sudo apt install -y docker.io
sudo usermod -aG docker "$USER"   # 加入 docker 组，之后免 sudo
newgrp docker                      # 立即生效（或重新登录）
docker --version                   # 验证
```

#### Arch Linux / Omarchy

Omarchy 基于 Arch Linux，安装和配置 Docker 的步骤相同：

```bash
sudo pacman -Syu docker
sudo systemctl enable --now docker
sudo usermod -aG docker "$USER"   # 加入 docker 组
```

加入用户组后注销并重新登录，再验证 Docker 是否可用：

```bash
docker --version
docker run --rm hello-world
```

如果不想配置 `docker` 用户组，也可以在后续 Docker 命令前加 `sudo`。统一开发镜像内已包含编译工具链和 QEMU，Arch/Omarchy 宿主机无需另行安装这些依赖。

### 2.3 拉取统一镜像（约 6GB）

```bash
# 直连
docker pull zhouzhouyi/os-contest:20260510

# 或走国内加速站，拉取后打回标准 tag
docker pull docker.1ms.run/zhouzhouyi/os-contest:20260510
docker tag docker.1ms.run/zhouzhouyi/os-contest:20260510 zhouzhouyi/os-contest:20260510
```

### 2.4 克隆仓库 + 配置便捷别名（一次性）

```bash
git clone <你们的 GitHub 地址> whu-os
cd whu-os
```

把下面三行追加到 `~/.bashrc`，之后在任何目录都能一键进容器/编译/运行：

```bash
alias whu='cd ~/whu-os && ./scripts/docker-dev.sh'
alias whu-build='cd ~/whu-os && ./scripts/docker-build.sh'
alias whu-run='cd ~/whu-os && ./scripts/docker-run.sh'
```

追加后执行 `source ~/.bashrc`（或重开终端）生效。

## 3. 快速开始

```bash
whu                    # 一键进入统一开发容器
# 容器内执行：
make build             # 编译 riscv-qemu（默认画像，无需写 PROFILE）
make run               # 运行 riscv-qemu（自动先编译，需先有测试磁盘镜像）
make all               # 双架构（riscv + loongarch，比赛提交用）
```

三个命令务必分清：

| 命令 | 做什么 |
|---|---|
| `make build` | 编译**一个**架构的内核（默认 riscv-qemu） |
| `make run` | 先编译再启动 QEMU 运行内核 |
| `make all` | 编译 **riscv + loongarch 两套**（比赛要求） |
| `make build PROFILE=loongarch-qemu` | 显式编译 loongarch（默认值不影响显式指定） |

- **日常编译** = `make build` 生成 `build/<profile>/kernel.elf` 及对应用户程序和镜像。
- **平台提交** = `make all` 在 `build/submission/<profile>/` 独立构建，并导出根目录
  `kernel-rv`、`kernel-la`、`disk.img`、`disk-la.img`；开机串行执行basic、BusyBox、Lua、完整libctest清单、libcbench及iozone后关机；接入不等于全通过，实际验收查阶段计划。
  磁盘顺序及无人工输入的验收见 [平台提交契约](docs/spec/platform-submission.md)。
- **运行** = 把内核二进制在 QEMU 里启动执行、跑测试、打印输出。

## 4. Docker 使用

### 4.1 三种方式

**方式 A：VSCode Dev Container（推荐）**

1. VSCode 装 **Dev Containers** 和 **WSL** 两个插件。
2. 在 WSL 终端执行 `code ~/whu-os`，用 VSCode 打开项目。
3. 左下角确认显示 `WSL: Ubuntu`，然后按 `Ctrl+Shift+P` → 输入 `reopen in container` → 选 **"Dev Containers: Reopen in Container"**。
4. 进入后左下角变 `Dev Container: whu-os-dev`，打开终端直接 `make build`。

**方式 B：便捷别名（推荐命令行党）**

```bash
whu                    # 进入容器 shell
whu-build build        # 编译 riscv-qemu
whu-run                # 运行 riscv-qemu
```

**方式 C：便捷脚本 / 原生命令**

```bash
./scripts/docker-dev.sh                              # 进入容器 shell
./scripts/docker-build.sh build PROFILE=riscv-qemu   # 在容器内构建
./scripts/docker-run.sh riscv-qemu                   # 在容器内跑 QEMU

# 或原生命令：
docker run --rm -it -v "$(pwd)":/work -w /work zhouzhouyi/os-contest:20260510 bash
```

### 4.2 镜像内容

| 组件 | 版本 |
|---|---|
| 系统 | Ubuntu 24.04 |
| RISC-V 工具链 | riscv64-linux-gnu-gcc 13.3 |
| LoongArch 工具链 | loongarch64-linux-gnu-gcc 13.2 |
| QEMU | 10.0.2（riscv64 / loongarch64） |
| 其他 | make、gdb-multiarch、python3 |

## 5. Git 协作

### 5.1 分支模型

```
main                     始终可构建（保护分支，禁止直接 push）
feat/<模块>-<描述>       功能分支
fix/<模块>-<描述>        修复分支
```

### 5.2 日常开发循环

```bash
git checkout main
git pull --rebase
git checkout -b feat/net-tcp-retransmit
# 修改代码……
git add -A
git commit -m "feat(net): 支持 TCP 重传"
git push -u origin feat/net-tcp-retransmit
# 到 GitHub 开 Pull Request
```

### 5.3 Commit 规范

```
feat(模块): 简述
fix(模块): 简述
docs: 简述
refactor(模块): 简述
test: 简述
```

不要写 `update`、`fix bug` 这类无信息量的提交。比赛「代码注释符合软件工程规范」占 20%，commit 历史是评分能看到的部分。

### 5.4 PR 与 Review 流程

1. 分支推到 GitHub 后开 PR（会自动套用 `.github/pull_request_template.md`）。
2. 至少 1 名队友 review 并 approve。
3. 合并前必须勾选 PR 模板里的构建验证项。
4. 用 Squash merge 合并，保持 main 历史干净；合并后删除分支。

### 5.5 换行符约定（重要）

仓库根的 `.gitattributes` 强制 LF。每个队友 clone 后执行一次：

```bash
git config core.autocrlf input
```

## 6. 测试与评测

### 6.1 本地测试

```bash
make run                     # 默认 riscv-qemu + 初赛磁盘
make run QEMU_DISK=final     # 决赛磁盘
make run PROFILE=loongarch-qemu   # loongarch
```

测试磁盘镜像放在 `images/`（被 git 忽略，需单独获取；决赛镜像需人工放置）。

### 6.2 testsuits 参考源码

官方测试用例源码克隆到 `~/testsuits-for-oskernel`（pre-2025 分支）：

```bash
git clone --depth 1 --branch pre-2025 https://github.com/oscomp/testsuits-for-oskernel.git
```

### 6.3 官方评测复现

双架构入口、FDT、多核、ABI/ELF/FP、原生压力、故障和性能回归使用
`scripts/firmware-entry-test.sh`。官方 basic 使用
`scripts/boot/docker-basic.sh <profile> <image>`；测试盘必须单独准备并只读运行，
资源散列和已知结果见 `docs/spec/test-inventory.md`。

## 7. 目录结构

```
kernel/      WHU-OS 公共内核、双架构入口与平台后端
user/        用户态 initcode、回归测试
mk/          构建规则与平台画像
scripts/     镜像/实机/开发辅助脚本（含 docker-*.sh）
docs/        设计文档
agent.md     AI 协作开发约定与按任务阅读导航
TEAM.md      本文档
```

## 8. 环境一致性铁律

1. 工具链版本锁定，别用「最新版」。
2. 依赖写进 Dockerfile，不靠口头约定。
3. `make all` 必须离线可完成（评测机无外网）。
4. 不提交大文件/产物：`*.img`、`kernel-rv`、`build/`、`logs/` 都在 `.gitignore` 里。
