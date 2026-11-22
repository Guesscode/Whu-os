#!/bin/sh
# 在只读挂载的当前 worktree 上构建临时副本，按画像运行完整内核。
set -eu

if [ "$#" -gt 1 ]; then
  echo '用法: ./scripts/docker-run.sh [riscv-qemu|loongarch-qemu]' >&2
  exit 2
fi
profile=${1:-riscv-qemu}
case $profile in
  riscv-qemu) qemu=${QEMU_RISCV:-qemu-system-riscv64} ;;
  loongarch-qemu) qemu=${QEMU_LOONGARCH:-qemu-system-loongarch64} ;;
  *) echo "不支持的画像: $profile" >&2; exit 2 ;;
esac

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
image=${F7LY_DEV_IMAGE:-zhouzhouyi/os-contest:20260510}
# 输入来自管道时不分配 TTY，便于自动化；交互终端保留 QEMU 控制台。
if [ -t 0 ] && [ -t 1 ]; then
  tty=-it
else
  tty=-i
fi

# 自动回归使用唯一名称和标签，便于定位创建中或未启动的容器。
if [ -n "${XV6_CONTAINER_NAME:-}" ]; then
  set -- --name "$XV6_CONTAINER_NAME" --label "whu.xv6.baseline=$XV6_CONTAINER_NAME"
else
  set --
fi
case ${XV6_CONTAINER_TIMEOUT:-} in
  '') ;;
  *[!0-9]*|0*) echo 'XV6_CONTAINER_TIMEOUT 必须是正整数秒' >&2; exit 2 ;;
esac
if [ -n "${SUBMISSION_QEMU_VOLUME:-}" ]; then
  set -- "$@" --mount "type=volume,src=$SUBMISSION_QEMU_VOLUME,dst=/submission-qemu,readonly"
fi
if [ -n "${XV6_EXT4_IMAGE:-}" ]; then
  disk=$(realpath -e -- "$XV6_EXT4_IMAGE") || exit 2
  if [ ! -f "$disk" ] || [ ! -r "$disk" ]; then
    echo 'XV6_EXT4_IMAGE 必须是可读的普通文件' >&2
    exit 2
  fi
  case $disk in
    *,*) echo '镜像路径不能包含逗号' >&2; exit 2 ;;
  esac
  set -- "$@" --mount "type=bind,src=$disk,dst=/oscomp/disk.img,readonly" \
    -e XV6_TEST_EXT4=/oscomp/disk.img
fi
set -- --rm "$tty" "$@" -e XV6_CONTAINER_TIMEOUT -e XV6_RO_FAULT -e TEST_PROGRAMS \
  -e CPUS -e QEMU_MEM \
  -e WHU_PROFILE="$profile" -e WHU_QEMU="$qemu" \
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
      Makefile README kernel user mkfs scripts mk
    tar -C work -xf /tmp/xv6-source.tar
    cd work
    exec make qemu PROFILE="$WHU_PROFILE" QEMU="$WHU_QEMU"
  '

if [ -n "${XV6_CONTAINER_NAME:-}" ]; then
  # create 成功后记录 ID；启动之前也可按标签找到尚未启动的容器。
  cid=$("${DOCKER_BIN:-docker}" create "$@")
  printf 'XV6_CONTAINER_CREATED=%s\n' "$cid"
  exec "${DOCKER_BIN:-docker}" start -ai "$cid"
fi
exec "${DOCKER_BIN:-docker}" run "$@"
