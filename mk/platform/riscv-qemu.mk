ARCH := riscv
MAX_CPUS := 8
DEFAULT_TOOLPREFIX := riscv64-unknown-elf-
DYN_LD ?= riscv64-linux-gnu-ld
# Entry helpers may run while the floating-point registers still belong to userspace.
# Older toolchains include CSR and fence.i in I and reject the separate extension names.
# CC is set by the top-level Makefile after this profile is included.
RV_KERNEL_MARCH = $(shell $(CC) -march=rv64imac_zicsr_zifencei -mabi=lp64 -x c -c /dev/null -o /dev/null 2>/dev/null \
                    && echo rv64imac_zicsr_zifencei || echo rv64imac)
KERNEL_ARCH_FLAGS = -march=$(RV_KERNEL_MARCH) -mabi=lp64 -mcmodel=medany -msmall-data-limit=0
ASM_ARCH_FLAGS := -march=rv64gc -mabi=lp64 -mcmodel=medany
USER_ARCH_FLAGS := -march=rv64gc -mabi=lp64d -mcmodel=medany -msmall-data-limit=0
ARCH_C := kernel/arch/riscv/start.c kernel/arch/riscv/sbi.c kernel/arch/riscv/timer.c
ARCH_S := kernel/arch/riscv/entry.S kernel/arch/riscv/bootvec.S kernel/arch/riscv/timer.S kernel/swtch.S kernel/trampoline.S kernel/kernelvec.S
DEVICE_C := kernel/plic.c kernel/platform/riscv/qemu/virtio.c
QEMU := qemu-system-riscv64
QEMU_CPU ?= rv64
QEMU_BIOS ?= default
MACHINE_ARGS := -machine virt -cpu $(QEMU_CPU) -bios $(QEMU_BIOS)
QEMU_MEM ?= 128M
CPUS ?= 3
DISK_ARGS = -global virtio-mmio.force-legacy=false -device virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0
RO_DISK_ARGS = -device virtio-blk-device,drive=x1,bus=virtio-mmio-bus.1
