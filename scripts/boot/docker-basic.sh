#!/usr/bin/env bash
# 源码流式复制到私有容器；官方盘只读共享，兼容 WSL 的 Windows Docker 客户端。
set -euo pipefail
if [[ $# -lt 2 || $# -gt 3 || ( $# == 3 && $3 != --shared ) ]]; then
  echo "用法: $0 <riscv-qemu|loongarch-qemu> <宿主官方镜像> [--shared]" >&2; exit 2
fi
profile=$1
shared=${3:-}
case "$profile" in riscv-qemu|loongarch-qemu) ;; *) echo '未知画像' >&2; exit 2;; esac
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd -P)
disk=$(realpath -e -- "$2")
[[ -f $disk && -r $disk ]] || exit 2
case "$disk" in *,*) echo '镜像路径不能包含逗号' >&2; exit 2;; esac
docker=${DOCKER_BIN:-docker}
image=${F7LY_DEV_IMAGE:-zhouzhouyi/os-contest:20260510}
mkdir -p "$root/logs/run"
out=$(mktemp -d "$root/logs/run/basic-docker-${profile}-XXXXXXXX")
"$docker" image inspect "$image" --format '{{.Id}}' > "$out/docker-image-id.txt"
name="whu-basic-$(basename "$out")-$$"
cleanup() { "$docker" rm -f "$name" >/dev/null 2>&1 || true; }
trap cleanup EXIT
set --
if [[ -n ${DOCKER_TEST_VOLUMES_FROM:-} ]]; then
  : "${DOCKER_TEST_IMAGE_DIR:?共享已有容器卷时必须指定其内部镜像目录}"
  set -- --volumes-from "${DOCKER_TEST_VOLUMES_FROM}:ro"
  guest_disk="$DOCKER_TEST_IMAGE_DIR/$(basename -- "$disk")"
else
  set -- --mount "type=bind,src=$disk,dst=/evaluation/disk.img,readonly"
  guest_disk=/evaluation/disk.img
fi
sha256sum -- "$disk" > "$out/image.host.before.sha256"
read -r expected_sha _ < "$out/image.host.before.sha256"
status=0
tar -C "$root" --exclude='*.o' --exclude='*.d' --exclude='*.asm' \
  --exclude='*.sym' --exclude='kernel/kernel' --exclude='mkfs/mkfs' \
  --exclude='user/_*' --exclude='user/usys.S' \
  -cf - Makefile README kernel user mkfs scripts mk | \
  "$docker" run --name "$name" --network none -i "$@" \
    -e TEST_PROFILE="$profile" -e TEST_DISK="$guest_disk" -e TEST_SHA="$expected_sha" -e BASIC_SHARED="$shared" \
    "$image" sh -eu -c '
      mkdir /tmp/work
      tar -C /tmp/work -xf -
      cd /tmp/work
      mkdir -p logs/run/basic
      find kernel user mk scripts -type f -print0 | sort -z | xargs -0 sha256sum > logs/run/basic/source.sha256
      sha256sum Makefile README >> logs/run/basic/source.sha256
      sha256sum "$TEST_DISK" > logs/run/basic/image.container.before.sha256
      read actual_sha rest < logs/run/basic/image.container.before.sha256
      test "$actual_sha" = "$TEST_SHA"
      make -j4 build PROFILE="$TEST_PROFILE" > logs/run/basic/build.log 2>&1
      python3 -m venv --without-pip /tmp/basic-venv
      . /tmp/basic-venv/bin/activate
      scripts/basic-image-inventory.sh "$TEST_DISK" > logs/run/basic/manifest.tsv
      set --
      if [ -n "$BASIC_SHARED" ]; then set -- "$BASIC_SHARED"; fi
      python scripts/boot/basic.py --profile "$TEST_PROFILE" --disk "$TEST_DISK" \
        --manifest logs/run/basic/manifest.tsv --logs logs/run/basic/cases "$@"
      sha256sum "$TEST_DISK" > logs/run/basic/image.container.after.sha256
      cmp logs/run/basic/image.container.before.sha256 logs/run/basic/image.container.after.sha256
      python scripts/boot/basic-compare.py --profile "$TEST_PROFILE" \
        --results logs/run/basic/cases/results.json --sha256 "$TEST_SHA"
    ' > "$out/runner.log" 2>&1 || status=$?
"$docker" cp "$name:/tmp/work/logs/run/basic/." - | tar -xf - -C "$out" || status=1
sha256sum -- "$disk" > "$out/image.host.after.sha256"
cmp "$out/image.host.before.sha256" "$out/image.host.after.sha256" || status=1
tail -5 "$out/runner.log"
printf '本轮官方盘结果: %s\n' "$out"
exit "$status"
