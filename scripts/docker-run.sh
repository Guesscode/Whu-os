#!/bin/sh
# 在只读挂载的当前 worktree 上构建临时副本，运行 xv6 RISC-V。
set -eu

if [ "$#" -gt 1 ] || [ "${1:-riscv-qemu}" != riscv-qemu ]; then
  echo '用法: ./scripts/docker-run.sh [riscv-qemu]（当前仅支持 RISC-V）' >&2
  exit 2
fi

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
image=${F7LY_DEV_IMAGE:-zhouzhouyi/os-contest:20260510}
# 输入来自管道时不分配 TTY，便于自动化；交互终端保留 QEMU 控制台。
if [ -t 0 ] && [ -t 1 ]; then
  tty=-it
else
  tty=-i
fi

# 自动回归可指定唯一容器名，超时后由调用者清理容器。
if [ -n "${XV6_CONTAINER_NAME:-}" ]; then
  set -- --name "$XV6_CONTAINER_NAME"
else
  set --
fi
case ${XV6_CONTAINER_TIMEOUT:-} in
  '') ;;
  *[!0-9]*|0*) echo 'XV6_CONTAINER_TIMEOUT 必须是正整数秒' >&2; exit 2 ;;
esac
exec docker run --rm "$tty" "$@" -e XV6_CONTAINER_TIMEOUT \
  --mount "type=bind,src=$root,dst=/source,readonly" \
  -w /tmp "$image" sh -eu -c '
    if [ -n "${XV6_CONTAINER_TIMEOUT:-}" ]; then
      exec timeout -k 2s "${XV6_CONTAINER_TIMEOUT}s" sh -eu -c "$1"
    fi
    exec sh -eu -c "$1"
  ' sh '
    mkdir work
    # 只复制源码，不复制既有镜像、目标文件和其他 worktree 的产物。
    tar -C /source -cf /tmp/xv6-source.tar --exclude="*.o" --exclude="*.d" \
      --exclude="*.asm" --exclude="*.sym" --exclude="kernel/kernel" \
      --exclude="mkfs/mkfs" --exclude="user/_*" --exclude="user/usys.S" \
      Makefile README kernel user mkfs
    tar -C work -xf /tmp/xv6-source.tar
    cd work
    exec make qemu
  '
