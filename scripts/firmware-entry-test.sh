#!/usr/bin/env bash
# Stream a source-only snapshot; works with either docker or WSL's docker.exe.
set -euo pipefail
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
if [[ -n ${DOCKER_REUSE_CONTAINER:-} ]]; then
  exec python3 "$root/scripts/boot/docker-validation-reuse.py" entry
fi
docker=${DOCKER_BIN:-docker}
image=${F7LY_DEV_IMAGE:-zhouzhouyi/os-contest:20260510}
docker_args=()
if [[ -n ${SUBMISSION_QEMU_VOLUME:-} ]]; then
  docker_args+=(--mount "type=volume,src=$SUBMISSION_QEMU_VOLUME,dst=/submission-qemu,readonly")
fi
mkdir -p "$root/logs/run"
out=$(mktemp -d "$root/logs/run/firmware-validation-XXXXXXXX")
name="whu-entry-$(basename "$out")-$$"
"$docker" image inspect "$image" --format '{{.Id}}' > "$out/docker-image-id.txt"
cleanup() { "$docker" rm -f "$name" > /dev/null 2>&1 || true; }
trap cleanup EXIT
status=0
tar -C "$root" --exclude='*.o' --exclude='*.d' --exclude='*.asm' \
  --exclude='*.sym' --exclude='kernel/kernel' --exclude='mkfs/mkfs' \
  --exclude='user/_*' --exclude='user/usys.S' \
  -cf - Makefile README kernel user mkfs scripts mk | \
  "$docker" run "${docker_args[@]}" --name "$name" --network none -i \
    -e QEMU_RISCV="${QEMU_RISCV:-qemu-system-riscv64}" \
    -e QEMU_LOONGARCH="${QEMU_LOONGARCH:-qemu-system-loongarch64}" "$image" sh -eu -c '
    mkdir /tmp/work
    tar -C /tmp/work -xf -
    cd /tmp/work
    mkdir -p logs/run
    "$QEMU_RISCV" --version > logs/run/qemu-riscv.version
    "$QEMU_LOONGARCH" --version > logs/run/qemu-loongarch.version
    find kernel user mk scripts -type f -print0 | sort -z | xargs -0 sha256sum > logs/run/source.sha256
    sha256sum Makefile README >> logs/run/source.sha256
    python3 -m venv --without-pip /tmp/entry-venv
    . /tmp/entry-venv/bin/activate
    command -v python
    python scripts/firmware-entry-test.py
  ' > "$out/runner.log" 2>&1 || status=$?
"$docker" cp "$name:/tmp/work/logs/run/." - | \
  tar -xf - -C "$out" || status=1
cat "$out/runner.log"
printf '本机验证记录: %s\n' "$out"
exit "$status"
