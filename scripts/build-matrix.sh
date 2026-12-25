#!/usr/bin/env bash
# Build both profiles in a source-only temporary container; preserve host artifacts.
set -euo pipefail
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
out=${1:-"$root/logs/run/build-matrix-$(date +%Y%m%d-%H%M%S).txt"}
mkdir -p "$(dirname -- "$out")"
tar -C "$root" --exclude='*.o' --exclude='*.d' --exclude='*.asm' \
  --exclude='*.sym' --exclude='kernel/kernel' --exclude='mkfs/mkfs' \
  --exclude='user/_*' --exclude='user/usys.S' \
  -cf - Makefile README kernel user mkfs scripts mk | \
  "${DOCKER_BIN:-docker}" run --rm --network none -i \
    "${F7LY_DEV_IMAGE:-zhouzhouyi/os-contest:20260510}" sh -eu -c '
      mkdir /tmp/work
      tar -C /tmp/work -xf -
      cd /tmp/work
      python3 -m venv --without-pip /tmp/check-venv
      . /tmp/check-venv/bin/activate
      python scripts/boot/build-check.py
    ' | tee "$out"
