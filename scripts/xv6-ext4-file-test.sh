#!/usr/bin/env bash
# 真机镜像只读挂载到容器/QEMU；比较内核读取结果与宿主 debugfs。
set -euo pipefail
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
cd "$root"
: "${XV6_EXT4_IMAGE:?请显式指定只读镜像 XV6_EXT4_IMAGE}"
for tool in debugfs od sha256sum; do
  if ! command -v "$tool" >/dev/null; then echo "缺少工具: $tool" >&2; exit 1; fi
done
mkdir -p logs/run
runlog=$(mktemp "logs/run/output_xv6_ext4_compare_XXXXXX.txt")
before=$(sha256sum "$XV6_EXT4_IMAGE" | cut -d' ' -f1)
if ! ./scripts/xv6-baseline.sh > "$runlog" 2>&1; then
  echo "FAIL 启动或原生单测，日志 $root/$runlog" >&2
  exit 1
fi
read -r label qemulog < "$runlog"
if [[ $label != '日志:' || ! -f $qemulog ]] ||
   ! grep -Fq 'ext4-ro: root entries musl glibc' "$qemulog" ||
   ! grep -Fq 'ext4-ro: path semantics PASS' "$qemulog"; then
  echo "FAIL 根目录或路径语义，日志 $root/$runlog $qemulog" >&2
  exit 1
fi
got=$(grep -F 'ext4-ro: file /musl/date.lua size=' "$qemulog" | tr -d '\r' | cut -d= -f3)
expected=$(debugfs -R 'cat /musl/date.lua' "$XV6_EXT4_IMAGE" 2>/dev/null | od -An -v -tx1 | tr -d ' \n')
after=$(sha256sum "$XV6_EXT4_IMAGE" | cut -d' ' -f1)
if [[ -z $got || -z $expected || $got != "$expected" || $before != "$after" ]]; then
  echo "FAIL 内核字节不一致或镜像哈希发生变化，日志 $qemulog" >&2
  exit 1
fi
echo "PASS 根目录及 /musl/date.lua 与 debugfs 逐字节一致"
echo "镜像 SHA-256: $after"
echo "QEMU 日志: $qemulog"
