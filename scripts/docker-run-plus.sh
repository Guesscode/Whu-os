#!/usr/bin/env bash
# Run the competition groups against a read-only official disk in a private build.
set -euo pipefail
usage() {
  echo "用法: $0 [both|riscv-qemu|loongarch-qemu] [all|platform|iperf|netperf|lmbench|cyclictest|ltp|ltp-batch|ltp-full]"
  echo "ltp 按 scripts/boot/ltp-cases.json 隔离冷启动；ltp-batch 在每个架构/libc 的单个客体中顺序运行同一清单。"
  echo "ltp-full 按官方 ltp_testcode.sh 规则遍历每个 libc 目录下的全部普通文件，单客体顺序执行。"
  echo "LTP_CASE_FILTER 可在 ltp-full 中用逗号分隔的文件名缩小诊断范围。"
  echo "PLUS_JUDGES 可指定本机可信的公开评分脚本目录。LTP 参考分仅用 all 或 platform 的正式提交串口计算。"
  echo "WHU_TESTSUITS_DIR 指定测试环境，PLUS_TIMEOUT 指定客体运行的总超时秒数（默认 600），LTP_CASE_TIMEOUT 指定 ltp-full 的单测上限（默认 120）。"
}
if [[ ${1:-} == --help ]]; then usage; exit; fi
arch=${1:-both}
suite=${2:-all}
case "$arch" in both) profiles=(riscv-qemu loongarch-qemu);; riscv-qemu|loongarch-qemu) profiles=("$arch");; *) usage; exit 2;; esac
case "$suite" in all|platform|iperf|netperf|lmbench|cyclictest|ltp|ltp-batch|ltp-full);; *) usage; exit 2;; esac
[[ $# -le 2 && ${PLUS_TIMEOUT:-600} =~ ^[1-9][0-9]*$ && ${LTP_CASE_TIMEOUT:-120} =~ ^[1-9][0-9]*$ ]] || { usage; exit 2; }
root=$(cd "$(dirname "$0")/.." && pwd -P)
base=${WHU_TESTSUITS_DIR:-$root/testsuits}
docker=${DOCKER_BIN:-docker}
image=${F7LY_DEV_IMAGE:-zhouzhouyi/os-contest:20260510}
mkdir -p "$root/logs/run"
out=$(mktemp -d "$root/logs/run/docker-plus-XXXXXXXX")
echo "运行记录 $out"
"$docker" image inspect "$image" --format '{{.Id}}' > "$out/docker-image-id.txt"
(cd "$root" && tar --exclude='*.o' --exclude='*.d' --exclude='*.pyc' --exclude='__pycache__' \
  --exclude='*.asm' --exclude='*.sym' --exclude='user/_*' --exclude='user/usys.S' \
  --exclude='kernel/kernel' --exclude='mkfs/mkfs' -cf "$out/source.tar" Makefile README mk kernel mkfs user scripts)
sha256sum "$out/source.tar" > "$out/source.sha256"
volumes=()
if [[ -n ${PLUS_JUDGES:-} ]]; then
  judges=$(realpath -e "$PLUS_JUDGES")
  [[ -d $judges ]] || { echo "评分器目录不存在" >&2; exit 2; }
  volumes+=(--mount "type=bind,src=$judges,dst=/judges,readonly")
fi
if [[ -n ${SUBMISSION_QEMU_VOLUME:-} ]]; then
  volumes+=(--mount "type=volume,src=$SUBMISSION_QEMU_VOLUME,dst=/submission-qemu,readonly")
fi
qemu_prefix=${SUBMISSION_QEMU_VOLUME:+/submission-qemu/bin/}
rc=0
for profile in "${profiles[@]}"; do
  suffix=rv
  [[ $profile == riscv-qemu ]] || suffix=la
  disk=$(realpath -e "$base/current/images/sdcard-$suffix.img")
  mkdir "$out/$profile"
  if ! "$docker" run --rm --network none --user "$(id -u):$(id -g)" -e HOME=/tmp \
      --mount "type=bind,src=$out/source.tar,dst=/source.tar,readonly" \
      --mount "type=bind,src=$disk,dst=/disk.img,readonly" \
      --mount "type=bind,src=$out/$profile,dst=/results" "${volumes[@]}" \
      -e QEMU_RISCV="${QEMU_RISCV:-${qemu_prefix}qemu-system-riscv64}" \
      -e QEMU_LOONGARCH="${QEMU_LOONGARCH:-${qemu_prefix}qemu-system-loongarch64}" \
      -e LTP_CASE_TIMEOUT="${LTP_CASE_TIMEOUT:-120}" \
      -e LTP_CASE_FILTER="${LTP_CASE_FILTER:-}" \
      "$image" sh -ec 'mkdir /tmp/work; cd /tmp/work; tar xf /source.tar; exec python3 scripts/boot/run-plus.py "$@"' \
      sh "$profile" "$suite" "${PLUS_TIMEOUT:-600}" 2>&1 | tee "$out/$profile/runner.log"; then
    rc=1
  fi
done
echo "运行记录 $out"
exit "$rc"
