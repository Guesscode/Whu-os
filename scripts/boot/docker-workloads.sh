#!/usr/bin/env bash
# Run bounded real-program probes in a private source snapshot and read-only disk.
set -euo pipefail
if [[ $# != 2 ]]; then
  echo "用法: $0 <riscv-qemu|loongarch-qemu> <宿主官方镜像>" >&2
  exit 2
fi
profile=$1
case "$profile" in riscv-qemu|loongarch-qemu) ;; *) exit 2 ;; esac
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd -P)
disk=$(realpath -e -- "$2")
[[ -f $disk && -r $disk && $disk != *,* ]] || exit 2
docker=${DOCKER_BIN:-docker}
image=${F7LY_DEV_IMAGE:-zhouzhouyi/os-contest:20260510}
mkdir -p "$root/logs/run"
out=$(mktemp -d "$root/logs/run/workloads-docker-${profile}-XXXXXXXX")
name="whu-workloads-$(basename "$out")-$$"
cleanup() { "$docker" rm -f "$name" >/dev/null 2>&1 || true; }
trap cleanup EXIT
"$docker" image inspect "$image" --format '{{.Id}}' > "$out/docker-image-id.txt"
sha256sum -- "$disk" > "$out/image.host.before.sha256"
read -r expected_sha _ < "$out/image.host.before.sha256"
status=0
tar -C "$root" --exclude='*.o' --exclude='*.d' --exclude='*.asm' --exclude='*.sym' \
  --exclude='kernel/kernel' --exclude='mkfs/mkfs' --exclude='user/_*' --exclude='user/usys.S' \
  -cf - Makefile README kernel user mkfs scripts mk | \
  "$docker" run --name "$name" --network none -i \
    --mount "type=bind,src=$disk,dst=/evaluation/disk.img,readonly" \
    -e TEST_PROFILE="$profile" -e TEST_SHA="$expected_sha" "$image" sh -eu -c '
      mkdir /tmp/work
      tar -C /tmp/work -xf -
      cd /tmp/work
      mkdir -p logs/run/workloads
      find kernel user mk scripts -type f -print0 | sort -z | xargs -0 sha256sum > logs/run/workloads/source.sha256
      sha256sum Makefile README >> logs/run/workloads/source.sha256
      sha256sum /evaluation/disk.img > logs/run/workloads/image.container.before.sha256
      read actual_sha rest < logs/run/workloads/image.container.before.sha256
      test "$actual_sha" = "$TEST_SHA"
      make -j4 build PROFILE="$TEST_PROFILE" > logs/run/workloads/build.log 2>&1
      python3 -m venv --without-pip /tmp/workload-venv
      . /tmp/workload-venv/bin/activate
      result=0
      python scripts/boot/workloads.py --profile "$TEST_PROFILE" \
        --disk /evaluation/disk.img --logs logs/run/workloads/cases || result=$?
      sha256sum /evaluation/disk.img > logs/run/workloads/image.container.after.sha256
      cmp logs/run/workloads/image.container.before.sha256 logs/run/workloads/image.container.after.sha256
      exit "$result"
    ' > "$out/runner.log" 2>&1 || status=$?
"$docker" cp "$name:/tmp/work/logs/run/workloads/." - | tar -xf - -C "$out" || status=1
sha256sum -- "$disk" > "$out/image.host.after.sha256"
cmp "$out/image.host.before.sha256" "$out/image.host.after.sha256" || status=1
tail -10 "$out/runner.log"
printf '本轮负载探针结果: %s\n' "$out"
exit "$status"
