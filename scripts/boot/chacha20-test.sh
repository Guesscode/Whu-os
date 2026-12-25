#!/usr/bin/env bash
# Run within the fixed Docker environment, as part of firmware-entry-test.sh.
set -euo pipefail
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd -P)
cd "$root"
out=logs/run/implementation/chacha20-tests
mkdir -p "$out"
"${HOST_CC:-gcc}" -std=gnu11 -O2 -Wall -Wextra -Werror \
  -fsanitize=address,undefined -fno-pie -no-pie -I. \
  scripts/chacha20-test.c kernel/chacha20.c -o "$out/probe"
"$out/probe"
