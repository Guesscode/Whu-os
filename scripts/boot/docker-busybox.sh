#!/usr/bin/env bash
# Full unchanged image scripts, in private source/VM snapshots; source disk read-only.
set -euo pipefail
if [[ $# -lt 2 ]]; then
  echo "用法: $0 <riscv-qemu|loongarch-qemu> <宿主官方镜像> [busybox.py 参数...]" >&2
  exit 2
fi
profile=$1
disk=$(realpath -e -- "$2")
shift 2
case "$profile" in riscv-qemu|loongarch-qemu) ;; *) exit 2 ;; esac
[[ -f $disk && -r $disk && $disk != *,* ]] || exit 2
for option in "$@"; do
  case "$option" in
    --profile|--profile=*|--disk|--disk=*|--logs|--logs=*)
      echo 'profile、官方盘和日志路径由 Docker 运行器固定' >&2; exit 2 ;;
  esac
done
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd -P)
docker=${DOCKER_BIN:-docker}
image=${F7LY_DEV_IMAGE:-zhouzhouyi/os-contest:20260510}
mkdir -p "$root/logs/run"
out=$(mktemp -d "$root/logs/run/busybox-docker-${profile}-XXXXXXXX")
name="whu-busybox-$(basename "$out")-$$"
cleanup() { "$docker" rm -f "$name" >/dev/null 2>&1 || true; }
trap cleanup EXIT
"$docker" image inspect "$image" --format '{{.Id}}' > "$out/docker-image-id.txt"
printf '%q ' "$0" "$profile" "$disk" "$@" > "$out/invocation.txt"
printf '\n' >> "$out/invocation.txt"
sha256sum -- "$disk" > "$out/image.host.before.sha256"
read -r expected_sha _ < "$out/image.host.before.sha256"
status=0
tar -C "$root" --exclude='*.o' --exclude='*.d' --exclude='*.asm' --exclude='*.sym' \
  --exclude='*.pyc' --exclude='__pycache__' --exclude='kernel/kernel' \
  --exclude='mkfs/mkfs' --exclude='user/_*' --exclude='user/usys.S' \
  -cf - Makefile README kernel user mkfs scripts mk | \
  "$docker" run --name "$name" --network none -i \
    --mount "type=bind,src=$disk,dst=/evaluation/disk.img,readonly" \
    -e TEST_PROFILE="$profile" -e TEST_SHA="$expected_sha" "$image" sh -eu -c '
      mkdir /tmp/work
      tar -C /tmp/work -xf -
      cd /tmp/work
      mkdir -p logs/run/busybox
      find kernel user mk scripts mkfs -type f -print0 | sort -z | xargs -0 sha256sum > logs/run/busybox/source.sha256
      sha256sum Makefile README >> logs/run/busybox/source.sha256
      sha256sum /evaluation/disk.img > logs/run/busybox/image.container.before.sha256
      finish() {
        result=$?
        sha256sum /evaluation/disk.img > logs/run/busybox/image.container.after.sha256 || result=1
        cmp logs/run/busybox/image.container.before.sha256 logs/run/busybox/image.container.after.sha256 || result=1
        trap - EXIT
        exit "$result"
      }
      trap finish EXIT
      read actual_sha rest < logs/run/busybox/image.container.before.sha256
      test "$actual_sha" = "$TEST_SHA"
      python3 -c '\''import json,os; from pathlib import Path; b=json.loads(Path("scripts/boot/basic-baseline.json").read_text()); assert b[os.environ["TEST_PROFILE"]]["disk_sha256"] == os.environ["TEST_SHA"], "official disk differs from fixed baseline"'\''
      case "$TEST_PROFILE" in
        riscv-qemu) qemu-system-riscv64 --version ;;
        loongarch-qemu) qemu-system-loongarch64 --version ;;
      esac > logs/run/busybox/qemu-version.txt
      make -j4 build PROFILE="$TEST_PROFILE" > logs/run/busybox/build.log 2>&1
      python3 -m venv --without-pip /tmp/busybox-venv
      . /tmp/busybox-venv/bin/activate
      python scripts/boot/busybox.py --profile "$TEST_PROFILE" \
        --disk /evaluation/disk.img --logs logs/run/busybox/cases "$@"
    ' sh "$@" > "$out/runner.log" 2>&1 || status=$?
"$docker" cp "$name:/tmp/work/logs/run/busybox/." - | tar -xf - -C "$out" || status=1
sha256sum -- "$disk" > "$out/image.host.after.sha256"
cmp "$out/image.host.before.sha256" "$out/image.host.after.sha256" || status=1
tail -12 "$out/runner.log"
printf '本轮完整 BusyBox 脚本结果: %s\n' "$out"
exit "$status"
