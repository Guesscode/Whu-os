#!/usr/bin/env bash
# 使用独立容器和临时 xv6 磁盘验证构建、启动、shell 与单条原生测例。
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
client_reaped=0
cleanup() {
  if [[ -n $pid ]]; then
    local ids id round verified=0 created=0
    # 停止独立进程组中的脚本及 create/start 客户端；守护进程可能仍在处理请求。
    if (( ! client_reaped )); then
      kill -KILL -- "-$pid" 2>/dev/null || kill -KILL "$pid" 2>/dev/null || true
      wait "$pid" 2>/dev/null || true
    fi
    if grep -Eq '^XV6_CONTAINER_CREATED=[0-9a-f]{64}$' "$log"; then
      created=1
    fi
    # 包含未启动容器；所有 Docker 操作均有上限，复查不代表异步创建已结束。
    for round in 1 2 3; do
      if ids=$(timeout -k 1s 3s docker ps -aq --filter "label=whu.xv6.baseline=$name"); then
        if [[ -z $ids ]]; then
          verified=1
        else
          verified=0
          for id in $ids; do
            timeout -k 1s 3s docker rm -f "$id" >/dev/null 2>&1 || true
          done
        fi
      else
        verified=0
      fi
      if (( round < 3 )); then sleep 1; fi
    done
    if (( ! verified || ! created )); then
      echo "警告：无法确认容器清理完成；创建请求可能仍在处理中或 Docker 不可用。请稍后检查: docker ps -a --filter label=whu.xv6.baseline=$name" >&2
    fi
  fi
  exec 3>&-
  rm -f -- "$fifo"
  rmdir -- "$tmp"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
printf '日志: %s\n' "$root/$log"
printf '镜像: %s\n超时: %s 秒\n' "${F7LY_DEV_IMAGE:-zhouzhouyi/os-contest:20260510}" "$limit" > "$log"
XV6_CONTAINER_NAME="$name" XV6_CONTAINER_TIMEOUT="$limit" \
  setsid ./scripts/docker-run.sh riscv-qemu < "$fifo" >> "$log" 2>&1 &
pid=$!
deadline=$((SECONDS + limit))
wait_for() {
  local pattern=$1
  while :; do
    if (( SECONDS >= deadline )); then
      echo "失败：等待 $pattern 超时；日志：$root/$log" >&2
      return 1
    fi
    if grep -Fq -- "$pattern" "$log"; then
      # grep 也可能跨过截止时间，不能把迟到的标记判为通过。
      if (( SECONDS < deadline )); then return 0; fi
      echo "失败：等待 $pattern 超时；日志：$root/$log" >&2
      return 1
    fi
    if ! kill -0 "$pid" 2>/dev/null; then
      echo "失败：容器提前退出，等待 $pattern；日志：$root/$log" >&2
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
echo '原生单测 usertests opentest: 通过'
# QEMU nographic 的退出序列；等待容器正常结束而不是把超时视作通过。
printf '\001x' >&3
while kill -0 "$pid" 2>/dev/null; do
  if (( SECONDS >= deadline )); then
    echo "失败：QEMU 退出超时；日志：$root/$log" >&2
    exit 1
  fi
  sleep 0.2
done
if (( SECONDS >= deadline )); then
  echo "失败：QEMU 退出超时；日志：$root/$log" >&2
  exit 1
fi
if ! wait "$pid"; then
  client_reaped=1
  echo "失败：容器未正常退出；日志：$root/$log" >&2
  exit 1
fi
pid=
if (( SECONDS >= deadline )); then
  echo "失败：QEMU 退出超时；日志：$root/$log" >&2
  exit 1
fi
echo '构建与 QEMU 正常退出: 通过'
