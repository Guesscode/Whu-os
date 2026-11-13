#!/bin/sh
# 在只读源码挂载的独立容器中验证注入构建与普通构建双向切换。
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
image=${F7LY_DEV_IMAGE:-zhouzhouyi/os-contest:20260510}
exec docker run --rm --mount "type=bind,src=$root,dst=/source,readonly" \
  -w /tmp "$image" sh -eu -c '
    mkdir work
    tar -C /source -cf /tmp/source.tar --exclude="*.o" --exclude="*.d" \
      --exclude="*.asm" --exclude="*.sym" --exclude="kernel/kernel" \
      --exclude="mkfs/mkfs" --exclude="user/_*" --exclude="user/usys.S" \
      Makefile README kernel user mkfs scripts mk
    tar -C work -xf /tmp/source.tar
    cd work
    printf original-xv6-disk > fs.img
    printf original-abi-disk > fs-abi-v1.img
    before=$(sha256sum fs.img fs-abi-v1.img)
    marker="virtio-ro-test: PASS fault="
    make -s kernel/kernel
    if strings build/riscv-qemu/kernel/ext4_probe.o | grep -Fq "$marker"; then
      echo "FAIL 普通构建包含注入入口" >&2; exit 1
    fi
    make -s XV6_RO_FAULT=short kernel/kernel
    if ! strings build/riscv-qemu/kernel/ext4_probe.o | grep -Fq "$marker"; then
      echo "FAIL 注入构建缺少入口" >&2; exit 1
    fi
    make -s kernel/kernel
    if strings build/riscv-qemu/kernel/ext4_probe.o | grep -Fq "$marker"; then
      echo "FAIL 普通构建残留注入入口" >&2; exit 1
    fi
    make -s XV6_RO_FAULT=status kernel/kernel
    if ! strings build/riscv-qemu/kernel/ext4_probe.o | grep -Fq "$marker"; then
      echo "FAIL 二次注入构建缺少入口" >&2; exit 1
    fi
    make -s kernel/kernel
    if strings build/riscv-qemu/kernel/ext4_probe.o | grep -Fq "$marker"; then
      echo "FAIL 二次普通构建残留注入入口" >&2; exit 1
    fi
    after=$(sha256sum fs.img fs-abi-v1.img)
    if [ "$before" != "$after" ]; then
      echo "FAIL 构建修改了已有磁盘" >&2; exit 1
    fi
    echo "PASS 普通→注入→普通双向切换，既有磁盘不变"
  '
