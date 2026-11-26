#!/usr/bin/env bash
# Reproduce the submission contract from a source-only, hidden-file-free snapshot.
set -euo pipefail
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd -P)
if [[ $# == 0 ]]; then
  images=${WHU_TESTSUITS_DIR:-$root/testsuits}/current/images
  set -- "$images/sdcard-rv.img" "$images/sdcard-la.img"
  if [[ ! -r $1 || ! -r $2 ]]; then
    echo "请先运行 bash scripts/boot/setup-test-environment.sh 安装官方测试盘" >&2
    exit 2
  fi
elif [[ $# != 2 ]]; then
  echo "用法: $0 [<RV官方盘> <LA官方盘>]" >&2
  exit 2
fi
if [[ -n ${DOCKER_REUSE_CONTAINER:-} ]]; then
  exec python3 "$root/scripts/boot/docker-validation-reuse.py" submission "$@"
fi
rv_disk=$(realpath -e -- "$1")
la_disk=$(realpath -e -- "$2")
for disk in "$rv_disk" "$la_disk"; do
  [[ -f $disk && -r $disk && $disk != *,* ]] || exit 2
done
docker=${DOCKER_BIN:-docker}
image=${F7LY_DEV_IMAGE:-zhouzhouyi/os-contest:20260510}
mkdir -p "$root/logs/run"
out=$(mktemp -d "$root/logs/run/submission-docker-XXXXXXXX")
name="whu-submission-$(basename "$out")-$$"
cleanup() { "$docker" rm -f "$name" >/dev/null 2>&1 || true; }
trap cleanup EXIT
"$docker" image inspect "$image" --format '{{.Id}}' > "$out/docker-image-id.txt"
sha256sum -- "$rv_disk" "$la_disk" > "$out/images.host.before.sha256"
read -r rv_sha _ < "$out/images.host.before.sha256"
la_sha=$(tail -1 "$out/images.host.before.sha256" | cut -d' ' -f1)
if [[ -n ${DOCKER_TEST_VOLUMES_FROM:-} ]]; then
  : "${DOCKER_TEST_IMAGE_DIR:?需指定共享卷内官方盘所在目录}"
  mounts=(--volumes-from "${DOCKER_TEST_VOLUMES_FROM}:ro")
  rv_guest="$DOCKER_TEST_IMAGE_DIR/$(basename -- "$rv_disk")"
  la_guest="$DOCKER_TEST_IMAGE_DIR/$(basename -- "$la_disk")"
else
  mounts=(--mount "type=bind,src=$rv_disk,dst=/evaluation/rv.img,readonly"
          --mount "type=bind,src=$la_disk,dst=/evaluation/la.img,readonly")
  rv_guest=/evaluation/rv.img
  la_guest=/evaluation/la.img
fi
# Optional prebuilt QEMU directory in an existing read-only Docker volume.
if [[ -n ${SUBMISSION_QEMU_VOLUME:-} ]]; then
  mounts+=(--mount "type=volume,src=$SUBMISSION_QEMU_VOLUME,dst=/submission-qemu,readonly")
fi
status=0
tar -C "$root" --exclude='.*' --exclude='__pycache__' --exclude='*.pyc' \
  --exclude='*.o' --exclude='*.d' --exclude='*.asm' \
  --exclude='*.sym' --exclude='kernel/kernel' --exclude='mkfs/mkfs' \
  --exclude='user/_*' --exclude='user/usys.S' \
  -cf - Makefile README kernel user mkfs scripts mk | \
  "$docker" run --name "$name" --network none -i "${mounts[@]}" \
    -e RV_DISK="$rv_guest" -e LA_DISK="$la_guest" -e RV_SHA="$rv_sha" -e LA_SHA="$la_sha" \
    -e WHU_SUBMISSION_JOBS="${WHU_SUBMISSION_JOBS:-1}" \
    -e WHU_SUBMISSION_LMBENCH="${WHU_SUBMISSION_LMBENCH:-0}" \
    -e QEMU_RISCV="${QEMU_RISCV:-qemu-system-riscv64}" \
    -e QEMU_LOONGARCH="${QEMU_LOONGARCH:-qemu-system-loongarch64}" \
    "$image" sh -eu -c '
      mkdir /tmp/work
      tar -C /tmp/work -xf -
      cd /tmp/work
      mkdir -p logs/run/submission
      test ! -e .git
      find kernel user mk mkfs scripts -type f -print0 | sort -z | xargs -0 sha256sum > logs/run/submission/source.sha256
      sha256sum Makefile README >> logs/run/submission/source.sha256
      # Old filenames alone must not let a stale artifact pass this test.
      for artifact in kernel-rv kernel-la disk.img disk-la.img; do
        printf "stale artifact\n" > "$artifact"
      done
      make -j4 all > logs/run/submission/build.log 2>&1
      sha256sum kernel-rv kernel-la disk.img disk-la.img > logs/run/submission/artifacts.before.sha256
      make -j4 all > logs/run/submission/incremental-build.log 2>&1
      sha256sum kernel-rv kernel-la disk.img disk-la.img > logs/run/submission/artifacts.after.sha256
      cmp logs/run/submission/artifacts.before.sha256 logs/run/submission/artifacts.after.sha256
      python3 -m venv --without-pip /tmp/submission-venv
      . /tmp/submission-venv/bin/activate
      python scripts/boot/submission.py --rv-disk "$RV_DISK" --la-disk "$LA_DISK" --logs logs/run/submission
    ' > "$out/runner.log" 2>&1 || status=$?
"$docker" cp "$name:/tmp/work/logs/run/submission/." - | tar -xf - -C "$out" || status=1
sha256sum -- "$rv_disk" "$la_disk" > "$out/images.host.after.sha256"
cmp "$out/images.host.before.sha256" "$out/images.host.after.sha256" || status=1
tail -8 "$out/runner.log"
printf '平台提交复现记录: %s\n' "$out"
exit "$status"
