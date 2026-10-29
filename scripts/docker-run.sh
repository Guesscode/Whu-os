#!/bin/sh
# 在统一容器内运行 QEMU（需要 images/ 下有测试磁盘镜像）
# 用法：./scripts/docker-run.sh riscv-qemu
#      ./scripts/docker-run.sh loongarch-qemu
set -eu
IMG="${F7LY_DEV_IMAGE:-zhouzhouyi/os-contest:20260510}"
PROFILE="${1:-riscv-qemu}"
exec docker run --rm -it -v "$(pwd)":/work -w /work "$IMG" make run PROFILE="$PROFILE"
