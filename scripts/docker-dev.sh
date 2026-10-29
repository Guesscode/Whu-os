#!/bin/sh
# 进入统一开发容器（交互式 shell）
# 用法：./scripts/docker-dev.sh
set -eu
IMG="${F7LY_DEV_IMAGE:-zhouzhouyi/os-contest:20260510}"
exec docker run --rm -it -v "$(pwd)":/work -w /work "$IMG" bash
