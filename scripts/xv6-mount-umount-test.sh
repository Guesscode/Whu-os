#!/usr/bin/env bash
# 只验证内核赛道 basic 的 mount/umount 评分面。
#
# 官方 mount/umount 程序的行为固定：把 "/dev/vda2" 以 vfat 挂到本目录的 ./mnt，
# 随后卸载；程序在 mount 返回值非 0 时 Assert Fatal。评分只看程序的输出与退出码，
# 不要求挂载成功后对挂点内文件做任何操作。因此设备可以由下面的任一方式提供：
#   * 辅助盘的真实 MBR p2 FAT16（本仓库当前实现）；
#   * 内核侧对 /dev/vda2 与 mount/umount 的模拟。
# 脚本不假定后端实现，只检查四个官方用例（musl/glibc × mount/umount）在同一台
# guest 里按 mount、umount、mount、umount 顺序跑完且证据齐全：
#   用例退出 0、mount return: 0；umount 用例另需 umount success. 与 return: 0。
# 第二次 mount 仍返回 0 同时证明上一次卸载没有泄漏挂载路由（否则会是 -EBUSY）。
#
# 用法: scripts/xv6-mount-umount-test.sh <可读的官方 ext4 镜像> [riscv-qemu|loongarch-qemu]
#
# 环境变量:
#   MOUNT_CASE_TIMEOUT  单个用例超时秒数，默认 20
#   MOUNT_ISOLATED=1    每个用例单独一台 VM（默认一台 guest 顺序跑完）
#   F7LY_DEV_IMAGE      开发镜像，默认 zhouzhouyi/os-contest:20260510
#   DOCKER_BIN          docker 客户端，默认 docker
set -eu

usage() {
  echo '用法: scripts/xv6-mount-umount-test.sh <可读的官方 ext4 镜像> [riscv-qemu|loongarch-qemu]' >&2
  exit 2
}

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
cd "$root"

if [ "$#" -lt 1 ] || [ "$#" -gt 2 ]; then usage; fi
if [ ! -f "$1" ] || [ ! -r "$1" ]; then
  echo '官方评测镜像必须是可读的普通文件' >&2
  exit 2
fi
disk=$(realpath -e -- "$1") || exit 2
profile=${2:-riscv-qemu}
case $profile in
  riscv-qemu|loongarch-qemu) ;;
  *) echo "不支持的画像: $profile" >&2; exit 2 ;;
esac
# 逗号会破坏 docker 的 --mount 解析。
case "$disk$root" in
  *,*) echo '路径不能包含逗号' >&2; exit 2 ;;
esac

timeout_s=${MOUNT_CASE_TIMEOUT:-20}
case $timeout_s in
  ''|*[!0-9]*|0*) echo 'MOUNT_CASE_TIMEOUT 必须是正整数秒' >&2; exit 2 ;;
esac
# 默认一台 guest 顺序跑完四个用例；MOUNT_ISOLATED=1 时每个用例单独一台 VM。
shared=1
jobs=1
if [ "${MOUNT_ISOLATED:-0}" = 1 ]; then shared=0; else jobs=2; fi

for tool in debugfs readelf sha256sum awk realpath mktemp; do
  command -v "$tool" >/dev/null || { echo "缺少工具: $tool" >&2; exit 2; }
done
docker=${DOCKER_BIN:-docker}
image=${F7LY_DEV_IMAGE:-zhouzhouyi/os-contest:20260510}

mkdir -p logs/run
out=$(mktemp -d "logs/run/mount-umount-${profile}-XXXXXXXX")
out=$(realpath -e -- "$out")
name="whu-mount-umount-${profile}-$$"
cleanup() {
  "$docker" rm -f "$name" >/dev/null 2>&1 || true
}
trap cleanup EXIT

echo "日志: $out"
sha_before=$(sha256sum -- "$disk" | cut -d' ' -f1)
printf '%s\n' "$sha_before" > "$out/image.before.sha256"

# 用例清单直接取自镜像自带的 run-all.sh，再只保留 mount/umount。
# 清单顺序固定为 mount 在前、umount 在后：共享 guest 里第二次 mount 失败即说明
# 前一次卸载不完整。
if ! ./scripts/basic-image-inventory.sh "$disk" > "$out/all.tsv"; then
  echo "FAIL 无法解析镜像的 basic 清单: $disk" >&2
  exit 1
fi
head -1 "$out/all.tsv" > "$out/manifest.tsv"
missing=0
for libc in musl glibc; do
  for case in mount umount; do
    # 挂点 ./mnt 由官方 lower 层提供，缺失则用例无法建立覆盖目录。
    if ! debugfs -R "stat /$libc/basic/mnt" "$disk" 2>/dev/null | grep -q 'Type: directory'; then
      echo "FAIL 镜像缺少目录 /$libc/basic/mnt" >&2
      missing=1
    fi
    row=$(awk -F'\t' -v l="$libc" -v c="$case" \
      'NR > 1 && $1 == l && $3 == c { print; exit }' "$out/all.tsv")
    if [ -z "$row" ]; then
      echo "FAIL 镜像缺少用例 /$libc/basic/$case" >&2
      missing=1
      continue
    fi
    printf '%s\n' "$row" >> "$out/manifest.tsv"
  done
done
if [ "$missing" != 0 ]; then
  echo "FAIL 评测镜像缺少 mount/umount 资源，日志 $out" >&2
  exit 1
fi
run_status=0
if ! "$docker" run --rm --name "$name" --network none -i -w /tmp \
  --user "$(id -u):$(id -g)" \
  --mount "type=bind,src=$root,dst=/source,readonly" \
  --mount "type=bind,src=$disk,dst=/evaluation/disk.img,readonly" \
  --mount "type=bind,src=$out,dst=/results" \
  -e WHU_PROFILE="$profile" -e MOUNT_CASE_TIMEOUT="$timeout_s" -e MOUNT_SHARED="$shared" \
  -e MOUNT_JOBS="$jobs" \
  "$image" sh -eu -c '
    mkdir work
    # 只复制源码，不复制宿主的构建产物或其它 worktree 的镜像。
    tar -C /source -cf /tmp/source.tar --exclude="*.o" --exclude="*.d" \
      --exclude="*.asm" --exclude="*.sym" --exclude="kernel/kernel" \
      --exclude="mkfs/mkfs" --exclude="user/_*" --exclude="user/usys.S" \
      Makefile README kernel user mkfs scripts mk
    tar -C work -xf /tmp/source.tar
    cd work
    make -j4 build PROFILE="$WHU_PROFILE" > /results/build.log 2>&1
    python3 -m venv --without-pip /tmp/mount-venv
    . /tmp/mount-venv/bin/activate
    # 共享模式把四个用例放在同一台 guest、同一个 disk 快照里顺序执行。
    shared=
    if [ "$MOUNT_SHARED" = 1 ]; then shared=--shared; fi
    python3 scripts/boot/basic.py --profile "$WHU_PROFILE" \
      --disk /evaluation/disk.img --manifest /results/manifest.tsv \
      --logs /results --timeout "$MOUNT_CASE_TIMEOUT" --jobs "$MOUNT_JOBS" $shared
  ' > "$out/runner.log" 2>&1
then
  run_status=1
fi

# runner 的退出码只是摘要；下面按用例逐条复核证据，避免把解析问题当成通过。
report=0
python3 - "$out" <<'PY' || report=$?
import json, re, sys
from pathlib import Path

out = Path(sys.argv[1])
logs = out
rows = [line.split('\t') for line in (out / 'manifest.tsv').read_text().splitlines()[1:] if line.strip()]
try:
    raw = json.loads((out / 'results.json').read_text())
except (OSError, ValueError):
    raw = []
results = {(r.get('libc'), r.get('case')): r for r in raw if isinstance(r, dict)}

# 官方 mount(40)/umount2(39) 的负返回值到排查方向。
hints = {
    -38: '内核未实现 mount/umount syscall（LINUX_SYS_mount=40、umount2=39）',
    -2: '缺 /dev/vda2 节点或 ./mnt 挂点',
    -19: 'mount type 不是 vfat',
    -22: 'mount 参数/设备不被接受（设备必须是 FAT 的块设备 slice）',
    -16: 'EBUSY：挂载路由或引用未释放，或挂点被占用',
    -30: 'EROFS：设备只读但未带 MS_RDONLY',
    -5: '设备不可用（I/O 或超块校验失败）',
    -28: '没有空间建立挂点覆盖目录',
}
problems = []
print(f'{"libc":6} {"case":7} {"exit":>5}  status')
for libc, ordinal, case, path, *_ in rows:
    log = logs / f'{libc}-{ordinal}-{case}.log'
    text = log.read_text(errors='replace').replace('\r', '') if log.exists() else ''
    result = results.get((libc, case), {})
    status = result.get('status', 'missing')
    code = result.get('exit')
    shown = 'None' if code is None else str(code)
    print(f'{libc:6} {case:7} {shown:>5}  {status}')
    returns = [int(v) for v in re.findall(r'^mount return: (-?\d+)$', text, re.M)]
    bad = next((v for v in returns if v != 0), None)
    if status != 'passed':
        reason = result.get('reason') or '无结果记录'
        detail = f'{libc}/{case}: status={status}'
        if bad is not None:
            detail += f', mount return {bad} — {hints.get(bad, "未登记的失败原因")}'
        elif re.search(r'linux syscall (?:39|40) not implemented', text):
            detail += ', 日志显示 mount/umount 仍未接线'
        else:
            detail += f' ({reason})'
        problems.append(detail)
        continue
    if not log.exists():
        problems.append(f'{libc}/{case}: 缺少日志 {log.name}')
        continue
    if not re.search(r'^========== START test_' + case + r' ==========$', text, re.M):
        problems.append(f'{libc}/{case}: 缺开始标记')
        continue
    if not re.search(r'^========== END test_' + case + r' ==========$', text, re.M):
        problems.append(f'{libc}/{case}: 缺结束标记')
        continue
    if not returns:
        problems.append(f'{libc}/{case}: 没有 mount 返回值输出')
    elif bad is not None:
        problems.append(f'{libc}/{case}: mount return {bad} — {hints.get(bad, "未登记的失败原因")}')
    if case == 'mount' and not re.findall(r'^umount return: 0$', text, re.M):
        problems.append(f'{libc}/mount: 没有 umount return: 0')
    if case == 'umount' and 'umount success.' not in text:
        problems.append(f'{libc}/umount: 没有 umount success.')
    if re.search(r'linux syscall (?:39|40) not implemented', text):
        problems.append(f'{libc}/{case}: 日志显示 mount/umount 仍未接线')

if len(rows) != 4:
    problems.append(f'用例数不是 4，而是 {len(rows)}')

if problems:
    print()
    for item in problems:
        print('FAIL ' + item)
    print()
    print('评分面未满足：需要用例 exit 0 且 mount return: 0。')
    print(f'日志目录: {out}')
    print(f'runner 输出: {out / "runner.log"}')
    sys.exit(1)
print()
print('PASS mount/umount 四个用例的证据齐全：exit 0、mount return: 0、umount 成功。')
try:
    mode = json.loads((out / 'mode.json').read_text())
except (OSError, ValueError):
    mode = {}
if mode.get('shared'):
    print('     两个 libc 在同一 guest 里各挂载两次都返回 0，未泄漏挂载路由。')
else:
    print('     每个用例在独立 VM 中通过；若要检查挂载路由是否泄漏，请去掉 MOUNT_ISOLATED。')
print('     本检查不要求挂载后访问 ./mnt 内的任何文件。')
sys.exit(0)
PY

sha_after=$(sha256sum -- "$disk" | cut -d' ' -f1)
printf '%s\n' "$sha_after" > "$out/image.after.sha256"
if [ "$sha_before" != "$sha_after" ]; then
  echo 'FAIL 官方镜像在测试期间被改写' >&2
  exit 1
fi

if [ "$run_status" != 0 ] || [ "$report" != 0 ]; then
  echo "FAIL 日志目录: $out" >&2
  exit 1
fi
echo "镜像 SHA-256 未变化: $sha_after"
echo "日志目录: $out"
