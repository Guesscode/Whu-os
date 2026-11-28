#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
tmp=$(mktemp -d)
cleanup() {
  if [ "${KEEP_LWEXT4_TEST_TMP:-0}" = 1 ]; then
    printf 'lwext4 test files retained at %s\n' "$tmp"
  else
    rm -rf "$tmp"
  fi
}
trap cleanup EXIT HUP INT TERM
upstream="$root/kernel/lwext4/upstream"
backend="$root/kernel/lwext4/backend"
mkdir -p "$tmp/host-include/generated"
cp "$root/kernel/lwext4/port/generated/ext4_config.h" \
  "$tmp/host-include/generated/ext4_config.h"

truncate -s 160M "$tmp/private.img"
mkfs.ext4 -q -F -b 4096 -I 256 \
  -O ^has_journal,^ext_attr,^resize_inode,^dir_index,^64bit,^flex_bg,^huge_file,^dir_nlink,^metadata_csum \
  "$tmp/private.img"
printf 'private image initial sha256 '
sha256sum "$tmp/private.img" | cut -d ' ' -f 1

cc=${CC:-cc}
for source in "$upstream"/src/*.c; do
  object="$tmp/$(basename "${source%.c}").o"
  "$cc" -std=gnu11 -O2 -fno-builtin -fno-stack-protector \
    -I"$root/kernel/lwext4/port" \
    -I"$root/kernel/lwext4/port/generated" \
    -I"$upstream/include" \
    -c "$source" -o "$object"
done
for source in "$backend"/*.c; do
  object="$tmp/backend-$(basename "${source%.c}").o"
  "$cc" -std=gnu11 -O2 -fno-builtin -fno-stack-protector \
    -DWHU_LWEXT4_TEST_HOOKS \
    -I"$root/kernel/lwext4/port" \
    -I"$root/kernel/lwext4/port/generated" \
    -I"$upstream/include" -I"$backend" -I"$root/kernel" \
    -c "$source" -o "$object"
done
"$cc" -std=gnu11 -O2 -pthread \
  -I"$tmp/host-include" -I"$upstream/include" -I"$backend" \
  -I"$root" -c "$root/scripts/lwext4-host-image-test.c" \
  -o "$tmp/host-test.o"
"$cc" -pthread "$tmp"/*.o -o "$tmp/host-test"
"$tmp/host-test" "$tmp/private.img"
inode_info=$(debugfs -R 'stat /file-4m' "$tmp/private.img" 2>&1)
inode=$(printf '%s\n' "$inode_info" |
  awk '{ for (i = 1; i < NF; i++) if ($i == "Inode:") { print $(i + 1); exit } }')
if [ -z "$inode" ]; then
  printf 'cannot find timestamp test inode; debugfs output follows:\n%s\n' \
    "$inode_info" >&2
  exit 1
fi
# Independently inspect the on-disk encodings produced by lwext4 before
# debugfs writes a second fixture with different epochs.
for word in 'atime: 0x6553f101:1d6f3455' 'mtime: 0x6553f102:eb79a2c6' \
            'ctime: 0x6553f103:000000ab'; do
  printf '%s\n' "$inode_info" | grep -F "$word"
done
debugfs -w -R "set_inode_field <$inode> extra_isize 32" "$tmp/private.img" >/dev/null 2>&1
debugfs -w -R "set_inode_field <$inode> atime_extra $(((123456789 << 2) | 2))" "$tmp/private.img" >/dev/null 2>&1
debugfs -w -R "set_inode_field <$inode> mtime_extra $(((987654321 << 2) | 1))" "$tmp/private.img" >/dev/null 2>&1
debugfs -w -R "set_inode_field <$inode> ctime_extra $(((42 << 2) | 3))" "$tmp/private.img" >/dev/null 2>&1
debugfs -R "stat <$inode>" "$tmp/private.img" 2>&1 | grep -E 'ctime:|atime:|mtime:'
"$tmp/host-test" --check-time-fixture "$tmp/private.img"
debugfs -w -R "set_inode_field <$inode> extra_isize 0" "$tmp/private.img" >/dev/null 2>&1
"$tmp/host-test" --check-time-reject "$tmp/private.img"
e2fsck -fn "$tmp/private.img"
printf 'private image final sha256 '
sha256sum "$tmp/private.img" | cut -d ' ' -f 1
