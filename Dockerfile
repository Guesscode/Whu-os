# F7LY 团队统一开发/评测环境
# 直接基于官方评测镜像，保证"本地开发环境 == 评测机环境"完全一致。
# 镜像内含：Ubuntu 24.04 + RISC-V/LoongArch 交叉工具链 + QEMU 10 + 判分依赖。
FROM zhouzhouyi/os-contest:20260510

# 团队如需额外依赖，在这里补充。
# 注意：评测机无外网，make all 必须离线可完成；所有依赖都要打进镜像。
# RUN apt-get update && apt-get install -y --no-install-recommends 包名 && rm -rf /var/lib/apt/lists/*

WORKDIR /work
CMD ["bash"]
