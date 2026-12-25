#!/bin/sh
# 在独立临时目录验证 mkfs 的失败回滚和不覆盖发布。
set -eu
mkfs=$(realpath "${1:-mkfs/mkfs}")
tmp=$(mktemp -d "${TMPDIR:-/tmp}/xv6-mkfs-test.XXXXXX")
trap 'rm -rf -- "$tmp"' EXIT HUP INT TERM
cd "$tmp"
ulimit -c 0
printf 'preserve\n' > existing.img
printf 'input\n' > input
mkdir badinput

# 固定目录项v2名称上限62字节；63字节必须拒绝，不能截断为已有名称。
longname=$(printf '%062d' 0)
toolong="${longname}x"
# 文件不存在、读取目录失败、文件名断言失败，均不得发布目标。
for bad in missing badinput "$toolong"; do
  if [ "$bad" = "$toolong" ]; then
    printf 'x' > "$bad"
  fi
  if "$mkfs" failed.img "$bad" > /dev/null 2>&1; then
    echo "FAIL: $bad 未失败" >&2; exit 1
  fi
  if [ -e failed.img ] || find . -name 'failed.img.tmp.*' | grep -q .; then
    echo "FAIL: $bad 遗留镜像" >&2; exit 1
  fi
done
if "$mkfs" existing.img input > /dev/null 2>&1; then
  echo 'FAIL: 覆盖既有镜像' >&2; exit 1
fi
[ "$(cat existing.img)" = preserve ] || { echo 'FAIL: 既有镜像被改写' >&2; exit 1; }
if find . -name 'existing.img.tmp.*' | grep -q .; then
  echo 'FAIL: 覆盖失败后遗留临时文件' >&2; exit 1
fi
printf 'long name input\n' > "$longname"
"$mkfs" fresh.img input "$longname" > /dev/null
[ -s fresh.img ] || { echo 'FAIL: 未发布新镜像' >&2; exit 1; }
if find . -name 'fresh.img.tmp.*' | grep -q .; then
  echo 'FAIL: 成功后遗留临时文件' >&2; exit 1
fi
# 并发发布同一路径，恰好一个成功；失败者不得留下临时文件。
"$mkfs" race.img input > /dev/null 2>&1 & first=$!
"$mkfs" race.img input > /dev/null 2>&1 & second=$!
a=0; b=0
wait "$first" || a=$?
wait "$second" || b=$?
if { [ "$a" -eq 0 ] && [ "$b" -eq 0 ]; } ||
   { [ "$a" -ne 0 ] && [ "$b" -ne 0 ]; }; then
  echo 'FAIL: 并发发布结果错误' >&2; exit 1
fi
[ -s race.img ] || { echo 'FAIL: 并发发布无镜像' >&2; exit 1; }
if find . -name 'race.img.tmp.*' | grep -q .; then
  echo 'FAIL: 并发发布遗留临时文件' >&2; exit 1
fi
echo 'mkfs atomic: PASS'
