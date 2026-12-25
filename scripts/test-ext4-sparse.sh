#!/usr/bin/env bash
# Make a disposable ext4 fixture containing the real, sparse dynamic loader.
set -euo pipefail
if [[ $# != 1 || ! -f $1 || ! -r $1 ]]; then
  echo "用法: $0 <可读的评测镜像>" >&2; exit 2
fi
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
image=$(realpath -- "$1")
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
loader=/glibc/lib/ld-linux-riscv64-lp64d.so.1
debugfs -R "dump $loader $tmp/loader" "$image" >/dev/null 2>&1
[[ -s $tmp/loader ]]
truncate -s 64M "$tmp/disk"
mkfs.ext4 -q -F -b 4096 -O ^metadata_csum_seed,^orphan_file "$tmp/disk"
debugfs -w -R 'mkdir /lib' "$tmp/disk" >/dev/null 2>&1
debugfs -w -R "write $tmp/loader /lib/ld-linux-riscv64-lp64d.so.1" "$tmp/disk" >/dev/null 2>&1
blocks=$(debugfs -R 'stat /lib/ld-linux-riscv64-lp64d.so.1' "$tmp/disk" 2>/dev/null | awk '/Blockcount:/ {for (i=1;i<=NF;i++) if ($i=="Blockcount:") print $(i+1)}')
size=$(stat -c %s "$tmp/loader")
if [[ ! $blocks =~ ^[0-9]+$ ]] || (( blocks * 512 >= size )); then
  echo 'fixture has no sparse blocks' >&2; exit 1
fi
cc -std=c11 -Wall -Wextra -Werror -I"$root" "$root/scripts/ext4-sparse-test.c" \
  "$root/kernel/ext4_ro.c" "$root/kernel/ext4_read.c" -o "$tmp/test"
"$tmp/test" "$tmp/disk" "$tmp/loader"
