ARCH := loongarch
MAX_CPUS := 12
DEFAULT_TOOLPREFIX := loongarch64-linux-gnu-
KERNEL_ARCH_FLAGS := -mabi=lp64s -mfpu=none -mcmodel=normal
ASM_ARCH_FLAGS := -mabi=lp64s -mfpu=64 -mcmodel=normal
USER_ARCH_FLAGS := -mabi=lp64d -mfpu=64 -mcmodel=normal
ARCH_C := kernel/arch/loongarch/start.c kernel/arch/loongarch/trap.c
ARCH_S := kernel/arch/loongarch/entry.S kernel/arch/loongarch/bootvec.S kernel/arch/loongarch/trapvec.S kernel/arch/loongarch/swtch.S
DEVICE_C := kernel/platform/loongarch/qemu/boot.c kernel/platform/loongarch/qemu/irq.c kernel/platform/loongarch/qemu/virtio.c
QEMU := qemu-system-loongarch64
MACHINE_ARGS := -machine virt -net none
QEMU_MEM ?= 256M
CPUS ?= 4
DISK_ARGS = -device virtio-blk-pci,drive=x0,romfile=
RO_DISK_ARGS = -device virtio-blk-pci,drive=x1,romfile=
