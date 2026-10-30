#!/usr/bin/env bash
# 使用独立容器和临时 xv6 磁盘验证构建、启动、shell 与原生回归。
set -euo pipefail
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
cd "$root"
limit=${XV6_BASELINE_TIMEOUT:-180}
if [[ ! $limit =~ ^[1-9][0-9]*$ ]]; then
  echo 'XV6_BASELINE_TIMEOUT 必须是正整数秒' >&2
  exit 2
fi
mkdir -p logs/run logs/tmp
log=$(mktemp "logs/run/output_xv6_baseline_$(date +%Y%m%d-%H%M%S)_XXXXXX.txt")
tmp=$(mktemp -d "logs/tmp/xv6-baseline-XXXXXX")
name="xv6-baseline-$(basename "$tmp")-$$"
fifo="$tmp/input"
mkfifo "$fifo"
# 读写打开 FIFO，避免 QEMU 尚未启动时写端阻塞或提前 EOF。
exec 3<>"$fifo"
pid=
cleanup() {
  if [[ -n $pid ]] && kill -0 "$pid" 2>/dev/null; then
    docker kill "$name" >/dev/null 2>&1 || true
    kill "$pid" 2>/dev/null || true
    wait "$pid" 2>/dev/null || true
  fi
  exec 3>&-
  rm -f -- "$fifo"
  rmdir -- "$tmp"
}
trap cleanup EXIT INT TERM
printf '日志: %s\n' "$root/$log"
printf '镜像: %s\n超时: %s 秒\n' "${F7LY_DEV_IMAGE:-zhouzhouyi/os-contest:20260510}" "$limit" > "$log"
XV6_CONTAINER_NAME="$name" ./scripts/docker-run.sh riscv-qemu < "$fifo" >> "$log" 2>&1 &
pid=$!
deadline=$((SECONDS + limit))
wait_for() {
  local pattern=$1
  until grep -Fq -- "$pattern" "$log"; do
    if ! kill -0 "$pid" 2>/dev/null; then
      echo "失败：容器提前退出，等待 $pattern；日志：$root/$log" >&2
      return 1
    fi
    if (( SECONDS >= deadline )); then
      echo "失败：等待 $pattern 超时；日志：$root/$log" >&2
      return 1
    fi
    sleep 0.2
  done
}
wait_for 'xv6 kernel is booting'
echo 'QEMU 启动: 通过'
wait_for 'init: starting sh'
wait_for '$ '
echo 'xv6 shell: 通过'
printf 'usertests opentest\n' >&3
wait_for 'test opentest: OK'
wait_for 'ALL TESTS PASSED'
echo '原生回归 usertests opentest: 通过'
# QEMU nographic 的退出序列；等待容器正常结束而不是把超时视作通过。
printf '\001x' >&3
while kill -0 "$pid" 2>/dev/null; do
  if (( SECONDS >= deadline )); then
    echo "失败：QEMU 退出超时；日志：$root/$log" >&2
    exit 1
  fi
  sleep 0.2
done
if ! wait "$pid"; then
  pid=
  echo "失败：容器未正常退出；日志：$root/$log" >&2
  exit 1
fi
pid=
echo '构建与 QEMU 正常退出: 通过'
