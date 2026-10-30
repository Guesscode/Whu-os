#!/usr/bin/env bash
# Inspect basic executables without mounting or modifying the evaluation image.
set -euo pipefail
if [[ $# != 1 || ! -f $1 || ! -r $1 ]]; then
  echo "用法: $0 <可读的 ext4 镜像>" >&2
  exit 2
fi
for tool in debugfs readelf sha256sum awk; do
  command -v "$tool" >/dev/null || { echo "缺少 $tool" >&2; exit 2; }
done
image=$(realpath -- "$1")
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
printf 'libc\tordinal\tcase\tpath\tsha256\tinterpreter\n'
for libc in musl glibc; do
  debugfs -R "dump /$libc/basic/run-all.sh $tmp/run-all" "$image" > /dev/null 2> "$tmp/error"
  if [[ ! -s $tmp/run-all ]]; then
    echo "无法读取 /$libc/basic/run-all.sh" >&2; exit 1
  fi
  awk '
    /^tests="/ { if (inside || done) exit 1; inside=1; next }
    inside && /^"[[:space:]]*$/ {inside=0; done=1; next}
    inside && NF==1 && $1 ~ /^[A-Za-z0-9_-]+$/ {print $1; n++; next}
    inside && NF {exit 1}
    END {if (!done || !n) exit 1}
  ' "$tmp/run-all" > "$tmp/cases" || { echo "无法解析 $libc basic 清单" >&2; exit 1; }
  ordinal=0
  while IFS= read -r name; do
    ((ordinal+=1))
    path="/$libc/basic/$name"
    rm -f -- "$tmp/case"
    debugfs -R "dump $path $tmp/case" "$image" > /dev/null 2> "$tmp/error"
    if [[ ! -s $tmp/case ]]; then echo "无法读取 $path" >&2; exit 1; fi
    if ! readelf -h "$tmp/case" > "$tmp/header" 2>/dev/null ||
       ! readelf -lW "$tmp/case" > "$tmp/programs" 2>/dev/null; then
      echo "不是有效 ELF: $path" >&2; exit 1
    fi
    interp=$(awk '/Requesting program interpreter:/ {sub(/^.*Requesting program interpreter: /, ""); sub(/].*$/, ""); print}' "$tmp/programs")
    if [[ $interp == *$'\n'* || $interp == *$'\t'* ]]; then
      echo "解释器字段无效: $path" >&2; exit 1
    fi
    hash=$(sha256sum "$tmp/case"); hash=${hash%% *}
    printf '%s\t%d\t%s\t%s\t%s\t%s\n' "$libc" "$ordinal" "$name" "$path" "$hash" "${interp:--}"
  done < "$tmp/cases"
  rm -f -- "$tmp/run-all"
done
