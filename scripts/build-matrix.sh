#!/bin/sh
# 只统计“编译通过率”的构建矩阵：逐目标编译，失败目标单独列出。
# 不启动 QEMU，不判断任何运行行为。用法：
#   ./scripts/build-matrix.sh [输出文件]
set -eu
root=$(CDPATH= cd -- "${XV6_SRC_ROOT:-$(dirname -- "$0")/..}" && pwd -P)
out=${1:-"$root/logs/run/build-matrix-$(date +%Y%m%d-%H%M%S).txt"}
image=${F7LY_DEV_IMAGE:-zhouzhouyi/os-contest:20260510}
mkdir -p "$(dirname -- "$out")"
# 用户程序清单从 Makefile 的 UPROGS 派生，避免脚本与构建规则漂移。
uprogs=$(awk '/^UPROGS=/,/^$/' "$root/Makefile" | sed -n 's/^[[:space:]]*\$U\/_\([A-Za-z0-9_.-]*\)\\\{0,1\}$/user\/_\1/p' | tr '\n' ' ')
[ -n "$uprogs" ] || { echo '无法从 Makefile 解析 UPROGS' >&2; exit 2; }
# 镜像目标按各分支的 FS_IMAGE 解析，避免假设某个分支的镜像命名。
fsimg=$(sed -n 's/^FS_IMAGE[[:space:]]*[?:]*=[[:space:]]*\([^[:space:]]*\).*/\1/p' "$root/Makefile" | head -1)
[ -n "$fsimg" ] || fsimg=fs.img

docker run --rm -i \
  --mount "type=bind,src=$root,dst=/source,readonly" \
  -w /tmp -e F7LY_DEV_IMAGE -e UPROG_TARGETS="$uprogs" -e FS_IMAGE_TARGET="$fsimg" "$image" sh -seu -c '
  mkdir work
  tar -C /source -cf /tmp/src.tar --exclude="*.o" --exclude="*.d" \
    --exclude="*.asm" --exclude="*.sym" --exclude="kernel/kernel" \
    --exclude="mkfs/mkfs" --exclude="user/_*" --exclude="user/usys.S" \
    Makefile README kernel user mkfs scripts
  tar -C work -xf /tmp/src.tar
  cd work
  # 目标集合：内核、镜像、mkfs、Makefile 中登记的全部用户程序、宿主机测试。
  targets="kernel/kernel mkfs/mkfs $FS_IMAGE_TARGET $UPROG_TARGETS"
  pass=0; fail=0; failed=""
  for t in $targets; do
    if make -s "$t" >/tmp/one.log 2>&1; then
      pass=$((pass + 1))
    else
      fail=$((fail + 1))
      failed="$failed $t"
      tail -3 /tmp/one.log | sed "s/^/    [$t] /" >&2
    fi
  done
  for c in scripts/ext4-geometry-test.c scripts/ext4-reader-test.c; do
    [ -f "$c" ] || continue
    if cc -std=c11 -Wall -Wextra -Werror -I. "$c" kernel/ext4_ro.c \
        $( [ "$c" = scripts/ext4-reader-test.c ] && echo kernel/ext4_read.c ) \
        -o /tmp/host-test >/tmp/one.log 2>&1; then
      pass=$((pass + 1))
    else
      fail=$((fail + 1)); failed="$failed $c"
    fi
  done
  total=$((pass + fail))
  echo "build_matrix targets=$total pass=$pass fail=$fail"
  [ "$fail" -eq 0 ] || echo "build_matrix failed:$failed"
  # 通过率向下取整的百分数，便于脚本比较。
  echo "build_matrix pass_percent=$((pass * 100 / total))"
' | tee "$out"
echo "build_matrix log=$out"
