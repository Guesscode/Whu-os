#!/usr/bin/env bash
# Install the official preliminary suite and select it only after verification.
set -euo pipefail
root=$(cd -- "$(dirname -- "$0")/../.." && pwd -P)
base=${WHU_TESTSUITS_DIR:-$root/testsuits}
suite=$base/pre-2025
repo=https://github.com/oscomp/testsuits-for-oskernel.git
revision=8b58dd16d26d30f7c74d48d5832d870d3051b703
release=https://github.com/oscomp/testsuits-for-oskernel/releases/download/pre-20250615
mkdir -p -- "$suite/images"
exec 9>"$base/.setup.lock"
flock 9
tmp=$(mktemp -d "$suite/.setup-XXXXXXXX")
trap 'rm -rf -- "$tmp"' EXIT

if [[ ! -e $suite/source ]]; then
  git init -q "$tmp/source"
  git -C "$tmp/source" remote add origin "$repo"
  git -C "$tmp/source" fetch --depth=1 origin "$revision"
  git -C "$tmp/source" checkout -q --detach FETCH_HEAD
  mv -T -- "$tmp/source" "$suite/source"
fi
if [[ $(git -C "$suite/source" remote get-url origin) != "$repo" ||
      $(git -C "$suite/source" rev-parse HEAD) != "$revision" ]]; then
  echo "测试源码的远端或提交不匹配：$suite/source" >&2
  exit 1
fi
changes=$(git -C "$suite/source" status --porcelain)
if [[ -n $changes ]]; then
  echo "测试源码含本地改动，请先核对：$suite/source" >&2
  exit 1
fi

verify() {
  (cd -- "$1" && printf '%s  %s\n' "$2" "$3" | sha256sum --check --strict)
}
install_disk() {
  local name=$1 packed=$2 raw=$3
  if [[ -e $suite/images/$name ]]; then
    verify "$suite/images" "$raw" "$name"
  else
    curl --fail --location --retry 3 --output "$tmp/$name.xz" "$release/$name.xz"
    verify "$tmp" "$packed" "$name.xz"
    xz -dc -- "$tmp/$name.xz" > "$tmp/$name"
    verify "$tmp" "$raw" "$name"
    chmod a-w -- "$tmp/$name"
    mv -T -- "$tmp/$name" "$suite/images/$name"
    rm -- "$tmp/$name.xz"
  fi
}
install_disk sdcard-rv.img \
  2b59aee4d26681b2d78a8faa615ac216f723a8ea157544e7867bbc8c77aac087 \
  95973543db6b84a9a5e70f30da466ce292867aff5b689fb14c88dc9406e378b8
install_disk sdcard-la.img \
  3cbeae1095d788cd8255e4929bcc6dace96dbe4999b6eaec003ae6fe2cdba42b \
  1aa79d03cf41e2a80ae4ed43771101c1e67ec8db41c3c20b77792fe6b1b85b50
ln -s pre-2025 "$tmp/current"
mv -T -- "$tmp/current" "$base/current"
printf '当前测试环境 %s/current\n' "$base"
