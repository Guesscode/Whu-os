#!/usr/bin/env bash
# Build once in an isolated container, then run every basic entry in its own VM.
set -euo pipefail
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
if [[ $# != 1 || ! -f $1 || ! -r $1 ]]; then
  echo "用法: $0 <可读的 ext4 评测镜像>" >&2; exit 2
fi
disk=$(realpath -- "$1")
case "$disk$root" in *,*) echo '路径不能包含逗号' >&2; exit 2;; esac
mkdir -p "$root/logs/run"
out=$(mktemp -d "$root/logs/run/basic-baseline-XXXXXXXX")
"$root/scripts/basic-image-inventory.sh" "$disk" > "$out/manifest.tsv"
echo "日志: $out"
"${DOCKER_BIN:-docker}" run --rm \
  --mount "type=bind,src=$root,dst=/source,readonly" \
  --mount "type=bind,src=$disk,dst=/evaluation/disk.img,readonly" \
  --mount "type=bind,src=$out,dst=/results" \
  -e WHU_PROFILE="${WHU_PROFILE:-riscv-qemu}" \
  -e BASIC_CASE_TIMEOUT="${BASIC_CASE_TIMEOUT:-15}" \
  -e BASIC_CASE_FILTER="${BASIC_CASE_FILTER:-}" \
  "${F7LY_DEV_IMAGE:-zhouzhouyi/os-contest:20260510}" sh -eu -c '
    mkdir /tmp/work
    tar -C /source -cf /tmp/source.tar --exclude="*.o" --exclude="*.d" \
      --exclude="*.asm" --exclude="*.sym" --exclude="kernel/kernel" \
      --exclude="mkfs/mkfs" --exclude="user/_*" --exclude="user/usys.S" \
      Makefile README kernel user mkfs scripts mk
    tar -C /tmp/work -xf /tmp/source.tar
    cd /tmp/work
    make build PROFILE="$WHU_PROFILE" > /results/build.log 2>&1
    python3 -m venv --without-pip /tmp/basic-venv
    . /tmp/basic-venv/bin/activate
    exec python scripts/boot/basic.py --profile "$WHU_PROFILE" --disk /evaluation/disk.img \
      --manifest /results/manifest.tsv --logs /results --timeout "$BASIC_CASE_TIMEOUT" \
      --filter "$BASIC_CASE_FILTER"
  '
