#!/bin/sh
# 在统一容器内构建内核
# 用法：./scripts/docker-build.sh build PROFILE=riscv-qemu
#      ./scripts/docker-build.sh all            # 双架构
set -eu
IMG="${F7LY_DEV_IMAGE:-zhouzhouyi/os-contest:20260510}"
exec "${DOCKER_BIN:-docker}" run --rm -v "$(pwd)":/work -w /work "$IMG" make "$@"
