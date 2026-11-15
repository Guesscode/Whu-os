#!/usr/bin/env bash
# Original libctest commands (--full for the complete script), private snapshots.
set -euo pipefail
if [[ $# -lt 2 ]]; then
  echo "用法: $0 <riscv-qemu|loongarch-qemu> <宿主官方镜像> [libctest.py 参数...]" >&2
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
out=$(mktemp -d "$root/logs/run/libctest-docker-${profile}-XXXXXXXX")
name="whu-libctest-$(basename "$out")-$$"
cleanup() { "$docker" rm -f "$name" >/dev/null 2>&1 || true; }
trap cleanup EXIT
"$docker" image inspect "$image" --format '{{.Id}}' > "$out/docker-image-id.txt"
printf '%q ' "$0" "$profile" "$disk" "$@" > "$out/invocation.txt"
printf '\n' >> "$out/invocation.txt"
sha256sum -- "$disk" > "$out/image.host.before.sha256"
read -r expected_sha _ < "$out/image.host.before.sha256"
# A coordinator can supply an already frozen archive, including these runners.
# When supplied, never read product source from the live worktree.
if [[ -n ${LIBCTEST_SOURCE_ARCHIVE:-} ]]; then
  archive=$(realpath -e -- "$LIBCTEST_SOURCE_ARCHIVE")
  cp -- "$archive" "$out/source.tar"
  printf '%s\n' "$archive" > "$out/source-origin.txt"
else
  tar -C "$root" --exclude='*.o' --exclude='*.d' --exclude='*.asm' --exclude='*.sym' \
    --exclude='*.pyc' --exclude='__pycache__' --exclude='kernel/kernel' \
    --exclude='mkfs/mkfs' --exclude='user/_*' --exclude='user/usys.S' \
    -cf "$out/source.tar" Makefile README kernel user mkfs scripts mk
  printf '%s\n' "$root" > "$out/source-origin.txt"
fi
sha256sum -- "$out/source.tar" > "$out/source.tar.sha256"
status=0
"$docker" run --name "$name" --network none -i \
  --mount "type=bind,src=$disk,dst=/evaluation/disk.img,readonly" \
  -e TEST_PROFILE="$profile" -e TEST_SHA="$expected_sha" "$image" sh -eu -c '
    mkdir /tmp/work
    tar -C /tmp/work -xf -
    cd /tmp/work
    mkdir -p logs/run/libctest
    find kernel user mk scripts mkfs -type f -print0 | sort -z | xargs -0 sha256sum > logs/run/libctest/source.sha256
    sha256sum Makefile README >> logs/run/libctest/source.sha256
    sha256sum /evaluation/disk.img > logs/run/libctest/image.container.before.sha256
    finish() {
      result=$?
      sha256sum /evaluation/disk.img > logs/run/libctest/image.container.after.sha256 || result=1
      cmp logs/run/libctest/image.container.before.sha256 logs/run/libctest/image.container.after.sha256 || result=1
      trap - EXIT
      exit "$result"
    }
    trap finish EXIT
    read actual_sha rest < logs/run/libctest/image.container.before.sha256
    test "$actual_sha" = "$TEST_SHA"
    python3 -c '\''import json,os; from pathlib import Path; b=json.loads(Path("scripts/boot/basic-baseline.json").read_text()); assert b[os.environ["TEST_PROFILE"]]["disk_sha256"] == os.environ["TEST_SHA"], "official disk differs from fixed baseline"'\''
    case "$TEST_PROFILE" in
      riscv-qemu) qemu-system-riscv64 --version ;;
      loongarch-qemu) qemu-system-loongarch64 --version ;;
    esac > logs/run/libctest/qemu-version.txt
    make -j4 build PROFILE="$TEST_PROFILE" TEST_PROGRAMS=linux_libctest > logs/run/libctest/build.log 2>&1
    python3 -m venv --without-pip /tmp/libctest-venv
    . /tmp/libctest-venv/bin/activate
    python scripts/boot/libctest.py --profile "$TEST_PROFILE" \
      --disk /evaluation/disk.img --logs logs/run/libctest/cases "$@"
  ' sh "$@" < "$out/source.tar" > "$out/runner.log" 2>&1 || status=$?
"$docker" cp "$name:/tmp/work/logs/run/libctest/." - | tar -xf - -C "$out" || status=1
sha256sum -- "$disk" > "$out/image.host.after.sha256"
cmp "$out/image.host.before.sha256" "$out/image.host.after.sha256" || status=1
printf '%s\n' "$status" > "$out/driver-exit.txt"
tail -12 "$out/runner.log"
printf '本轮 libctest 原 runner 结果: %s\n' "$out"
exit "$status"
