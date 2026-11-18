#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
cc -std=c11 -Wall -Wextra -Werror \
  -I"$root/kernel/lwext4/port" \
  -I"$root/kernel/lwext4/port/generated" \
  -I"$root/kernel/lwext4/upstream/include" \
  -I"$root" \
  "$root/scripts/lwext4-admission-test.c" \
  "$root/kernel/lwext4/backend/admission.c" -o "$tmp/admission-test"
"$tmp/admission-test"
cc -std=c11 -Wall -Wextra -Werror \
  -I"$root/kernel/lwext4/port" \
  -I"$root/kernel/lwext4/port/generated" \
  -I"$root/kernel/lwext4/upstream/include" \
  -I"$root/kernel" \
  -I"$root" \
  "$root/scripts/lwext4-blockdev-test.c" \
  "$root/kernel/lwext4/backend/blockdev.c" \
  "$root/kernel/lwext4/backend/slice.c" -o "$tmp/blockdev-test"
"$tmp/blockdev-test"
cc -std=c11 -Wall -Wextra -Werror \
  -I"$root/kernel/lwext4/port" \
  -I"$root/kernel/lwext4/port/generated" \
  -I"$root/kernel/lwext4/upstream/include" \
  -I"$root/kernel" \
  -I"$root" \
  "$root/scripts/lwext4-disk-bridge-test.c" \
  "$root/kernel/lwext4/backend/disk_bridge.c" -o "$tmp/disk-bridge-test"
"$tmp/disk-bridge-test"
cc -std=c11 -Wall -Wextra -Werror \
  -I"$root/kernel/lwext4/port" \
  -I"$root/kernel/lwext4/port/generated" \
  -I"$root/kernel/lwext4/upstream/include" \
  -I"$root/kernel" \
  -I"$root" \
  "$root/scripts/lwext4-allocator-test.c" \
  "$root/kernel/lwext4/backend/alloc.c" -o "$tmp/allocator-test"
"$tmp/allocator-test"
