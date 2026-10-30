#!/usr/bin/env bash
# 只读提取初赛镜像的部分测例清单；不能据此计算总体覆盖率。
set -euo pipefail
if [[ $# != 1 || ! -f $1 || ! -r $1 ]]; then
  echo "用法: $0 <可读的 ext4 镜像>" >&2
  exit 2
fi
command -v debugfs >/dev/null || { echo '缺少 debugfs' >&2; exit 2; }
image=$(realpath -- "$1")
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
printf '# 部分清单：basic、LTP、libctest、busybox；不是总体覆盖分母\n'
printf 'libc\tgroup\tordinal\tcase\n'
for libc in musl glibc; do
  # 盘内 LTP 脚本以 [ -f ] 遍历测试目录；本镜像目录的条目均为普通文件或目录。
  debugfs -R "ls -p /$libc/ltp/testcases/bin" "$image" > "$tmp/ltp" 2> "$tmp/error"
  if ! grep -q '^/[^/]*/040' "$tmp/ltp"; then
    echo "无法读取 /$libc/ltp/testcases/bin" >&2; exit 1
  fi
  if grep -q '^/[^/]*/120' "$tmp/ltp"; then
    echo 'LTP 清单含符号链接，需实现与 [ -f ] 一致的解析' >&2; exit 1
  fi
  awk -F/ -v l="$libc" '$3 ~ /^100/ {if ($6 ~ /[\t\r\n]/) exit 1; print l "\tltp\t" ++n "\t" $6}' "$tmp/ltp"
  for path in basic/run-all.sh run-static.sh run-dynamic.sh busybox_cmd.txt; do
    dest="$tmp/${path//\//_}"
    debugfs -R "dump /$libc/$path $dest" "$image" >/dev/null 2> "$tmp/error"
    if [[ ! -s $dest ]]; then echo "无法读取 /$libc/$path" >&2; exit 1; fi
  done
  awk -v l="$libc" '
    /^tests="/ {inside=1; next} inside && /^"/ {inside=0; done=1; next}
    inside && NF==1 {print l "\tbasic\t" ++n "\t" $1; next}
    inside && NF {exit 1}
    END {if (!done || !n) exit 1}
  ' "$tmp/basic_run-all.sh"
  for mode in static dynamic; do
    awk -v l="$libc" -v m="$mode" '
      /^\.\/runtest\.exe -w entry-(static|dynamic)\.exe / && NF==4 {
        print l "\tlibctest-" m "\t" ++n "\t" $4; next
      }
      NF && $0 !~ /^[[:space:]]*#/ {exit 1}
      END {if (!n) exit 1}
    ' "$tmp/run-$mode.sh"
  done
  awk -v l="$libc" 'NF && $0 !~ /^[[:space:]]*#/ {if ($0 ~ /\t/) exit 1; print l "\tbusybox\t" ++n "\t" $0} END {if (!n) exit 1}' "$tmp/busybox_cmd.txt"
done
