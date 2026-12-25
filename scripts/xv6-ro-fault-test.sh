#!/usr/bin/env bash
# 只在容器临时源码副本中构建注入版本，不复用普通编译产物。
set -euo pipefail
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
cd "$root"
: "${XV6_EXT4_IMAGE:?请显式指定只读测试镜像 XV6_EXT4_IMAGE}"
mkdir -p logs/run
for pair in short:1 id:2 status:3; do
  mode=${pair%:*}
  number=${pair#*:}
  runlog=$(mktemp "logs/run/output_xv6_ro_fault_${mode}_XXXXXX.txt")
  if ! XV6_RO_FAULT="$mode" ./scripts/xv6-baseline.sh > "$runlog" 2>&1; then
    echo "FAIL $mode: 构建或 QEMU 基线失败，日志 $root/$runlog" >&2
    exit 1
  fi
  read -r label qemulog < "$runlog"
  if [[ $label != '日志:' || ! -f $qemulog ]] ||
     ! grep -Fq "virtio-ro-test: PASS fault=$number" "$qemulog" ||
     grep -Fq 'virtio-ro-test: FAIL' "$qemulog" ||
     grep -Fq 'ext4-ro: geometry' "$qemulog"; then
    echo "FAIL $mode: 注入结果不符合预期，日志 $root/$runlog $qemulog" >&2
    exit 1
  fi
  echo "PASS $mode: $qemulog"
done
