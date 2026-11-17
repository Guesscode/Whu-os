#!/usr/bin/env bash
# 在测试镜像的私有源码快照中运行指定画像；QEMU 磁盘采用 snapshot，--disk 只读挂载。
set -euo pipefail
if [[ $# -lt 1 ]]; then echo "用法: $0 <profile> [smoke.py 参数...]" >&2; exit 2; fi
profile=$1; shift
case "$profile" in riscv-qemu|loongarch-qemu) ;; *) echo '未知画像' >&2; exit 2;; esac
smoke_args=() docker_args=()
while (($#)); do
  if [[ $1 == --disk ]]; then
    if [[ $# -lt 2 ]]; then echo '--disk 缺少镜像路径' >&2; exit 2; fi
    disk=$(realpath -e -- "$2") || { echo "辅助盘不存在: $2" >&2; exit 2; }
    if [[ ! -f $disk ]]; then echo "辅助盘不是普通文件: $disk" >&2; exit 2; fi
    container_disk=/tmp/smoke-aux-disk.img
    smoke_args+=(--disk "$container_disk")
    docker_args+=(--mount "type=bind,src=$disk,dst=$container_disk,readonly")
    shift 2
  else
    smoke_args+=("$1")
    shift
  fi
done
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd -P)
docker=${DOCKER_BIN:-docker}
image=${F7LY_DEV_IMAGE:-zhouzhouyi/os-contest:20260510}
if [[ -n ${SUBMISSION_QEMU_VOLUME:-} ]]; then
  docker_args+=(--mount "type=volume,src=$SUBMISSION_QEMU_VOLUME,dst=/submission-qemu,readonly")
fi
mkdir -p "$root/logs/run"
out=$(mktemp -d "$root/logs/run/smoke-docker-${profile}-XXXXXXXX")
"$docker" image inspect "$image" --format '{{.Id}}' > "$out/docker-image-id.txt"
name="whu-smoke-$(basename "$out")-$$"
cleanup() { "$docker" rm -f "$name" >/dev/null 2>&1 || true; }
trap cleanup EXIT
status=0
tar -C "$root" --exclude='*.o' --exclude='*.d' --exclude='*.asm' \
  --exclude='*.pyc' --exclude='__pycache__' \
  --exclude='*.sym' --exclude='kernel/kernel' --exclude='mkfs/mkfs' \
  --exclude='user/_*' --exclude='user/usys.S' \
  -cf - Makefile README kernel user mkfs scripts mk | \
  "$docker" run "${docker_args[@]}" --name "$name" --network none -i \
    -e TEST_PROGRAMS="${SMOKE_TEST_PROGRAMS:-}" \
    -e QEMU_RISCV="${QEMU_RISCV:-qemu-system-riscv64}" \
    -e QEMU_LOONGARCH="${QEMU_LOONGARCH:-qemu-system-loongarch64}" "$image" sh -eu -c '
      profile=$1; shift
      mkdir /tmp/work
      tar -C /tmp/work -xf -
      cd /tmp/work
      mkdir -p logs/run/smoke
      printf "TEST_PROGRAMS=%s\n" "$TEST_PROGRAMS" > logs/run/smoke/test-programs.txt
      "$QEMU_RISCV" --version > logs/run/smoke/qemu-riscv.version
      "$QEMU_LOONGARCH" --version > logs/run/smoke/qemu-loongarch.version
      find kernel user mk scripts mkfs -type f -print0 | sort -z | xargs -0 sha256sum > logs/run/smoke/source.sha256
      sha256sum Makefile README >> logs/run/smoke/source.sha256
      make -j4 build PROFILE="$profile" > logs/run/smoke/build.log 2>&1
      python3 -m venv --without-pip /tmp/smoke-venv
      . /tmp/smoke-venv/bin/activate
      python scripts/boot/smoke.py --profile "$profile" --logs logs/run/smoke/guest "$@"
    ' sh "$profile" "${smoke_args[@]}" > "$out/runner.log" 2>&1 || status=$?
"$docker" cp "$name:/tmp/work/logs/run/smoke/." - | tar -xf - -C "$out" || status=1
cat "$out/runner.log"
printf '本轮客体验证结果: %s\n' "$out"
exit "$status"
