K=kernel
U=user

OBJS = \
  $K/entry.o \
  $K/start.o \
  $K/console.o \
  $K/printk.o \
  $K/uart.o \
  $K/kalloc.o \
  $K/spinlock.o \
  $K/string.o \
  $K/main.o \
  $K/vm.o \
  $K/proc.o \
  $K/swtch.o \
  $K/trampoline.o \
  $K/trap.o \
  $K/syscall.o \
  $K/sysproc.o \
  $K/bio.o \
  $K/fs.o \
  $K/log.o \
  $K/sleeplock.o \
  $K/file.o \
  $K/pipe.o \
  $K/exec.o \
  $K/sysfile.o \
  $K/linux_fs.o \
  $K/kernelvec.o \
  $K/plic.o \
  $K/virtio_disk.o \
  $K/virtio_ro.o \
  $K/ext4_ro.o \
  $K/ext4_read.o \
  $K/ext4_probe.o

# riscv64-unknown-elf- or riscv64-linux-gnu-
# perhaps in /opt/riscv/bin
#TOOLPREFIX = 

# Try to infer the correct TOOLPREFIX if not set
ifndef TOOLPREFIX
TOOLPREFIX := $(shell if riscv64-unknown-elf-objdump -i 2>&1 | grep 'elf64-big' >/dev/null 2>&1; \
	then echo 'riscv64-unknown-elf-'; \
	elif riscv64-elf-objdump -i 2>&1 | grep 'elf64-big' >/dev/null 2>&1; \
	then echo 'riscv64-elf-'; \
	elif riscv64-none-elf-objdump -i 2>&1 | grep 'elf64-big' >/dev/null 2>&1; \
	then echo 'riscv64-none-elf-'; \
	elif riscv64-linux-gnu-objdump -i 2>&1 | grep 'elf64-big' >/dev/null 2>&1; \
	then echo 'riscv64-linux-gnu-'; \
	elif riscv64-unknown-linux-gnu-objdump -i 2>&1 | grep 'elf64-big' >/dev/null 2>&1; \
	then echo 'riscv64-unknown-linux-gnu-'; \
	else echo "***" 1>&2; \
	echo "*** Error: Couldn't find a riscv64 version of GCC/binutils." 1>&2; \
	echo "*** To turn off this error, run 'gmake TOOLPREFIX= ...'." 1>&2; \
	echo "***" 1>&2; exit 1; fi)
endif

QEMU = qemu-system-riscv64
MIN_QEMU_VERSION = 7.2

CC = $(TOOLPREFIX)gcc
LD = $(TOOLPREFIX)ld
OBJCOPY = $(TOOLPREFIX)objcopy
OBJDUMP = $(TOOLPREFIX)objdump

# Deterministic builds.
DETFLAGS = -ffile-prefix-map=$(CURDIR)=.

CFLAGS = -Wall -Werror -Wno-unknown-attributes -O -fno-omit-frame-pointer -ggdb -gdwarf-2
CFLAGS += $(DETFLAGS)
CFLAGS += -march=rv64gc
CFLAGS += -std=gnu99
CFLAGS += -MD
CFLAGS += -mcmodel=medany
CFLAGS += -ffreestanding
CFLAGS += -fno-common -nostdlib
CFLAGS += -fno-delete-null-pointer-checks
CFLAGS += -fno-builtin-strncpy -fno-builtin-strncmp -fno-builtin-strlen -fno-builtin-memset
CFLAGS += -fno-builtin-memmove -fno-builtin-memcmp -fno-builtin-log -fno-builtin-bzero
CFLAGS += -fno-builtin-strchr -fno-builtin-exit -fno-builtin-malloc -fno-builtin-putc
CFLAGS += -fno-builtin-free
CFLAGS += -fno-builtin-memcpy -Wno-main
CFLAGS += -fno-builtin-printf -fno-builtin-fprintf -fno-builtin-vprintf
CFLAGS += -I.
# 注入宏仅作用于两个设备测试文件，切换模式时必须重编。
ifeq ($(XV6_RO_FAULT),short)
RO_FAULT_CFLAGS = -DXV6_RO_FAULT=1
else ifeq ($(XV6_RO_FAULT),id)
RO_FAULT_CFLAGS = -DXV6_RO_FAULT=2
else ifeq ($(XV6_RO_FAULT),status)
RO_FAULT_CFLAGS = -DXV6_RO_FAULT=3
else ifneq ($(XV6_RO_FAULT),)
$(error 未知 XV6_RO_FAULT，允许 short、id 或 status)
endif
CFLAGS += $(shell $(CC) -fno-stack-protector -E -x c /dev/null >/dev/null 2>&1 && echo -fno-stack-protector)

# Disable PIE when possible (for Ubuntu 16.10 toolchain)
ifneq ($(shell $(CC) -dumpspecs 2>/dev/null | grep -e '[^f]no-pie'),)
CFLAGS += -fno-pie -no-pie
endif
ifneq ($(shell $(CC) -dumpspecs 2>/dev/null | grep -e '[^f]nopie'),)
CFLAGS += -fno-pie -nopie
endif

LDFLAGS = -z max-page-size=4096

$K/kernel: $(OBJS) $K/kernel.ld
	$(LD) $(LDFLAGS) -T $K/kernel.ld -o $K/kernel $(OBJS) 
	$(OBJDUMP) -S $K/kernel > $K/kernel.asm
	$(OBJDUMP) -t $K/kernel | sed '1,/SYMBOL TABLE/d; s/ .* / /; /^$$/d' > $K/kernel.sym

# make 不跟踪编译选项；始终重编这两个文件以保证双向切换安全。
.PHONY: xv6-ro-config-force
xv6-ro-config-force:
$K/virtio_ro.o $K/ext4_probe.o: CFLAGS += $(RO_FAULT_CFLAGS)
$K/virtio_ro.o $K/ext4_probe.o: xv6-ro-config-force

$K/%.o: $K/%.S
	$(CC) -march=rv64gc -g $(DETFLAGS) -c -o $@ $<

tags: $(OBJS)
	etags kernel/*.S kernel/*.c

ULIB = $U/ulib.o $U/usys.o $U/printf.o $U/umalloc.o

_%: %.o $(ULIB) $U/user.ld Makefile
	$(LD) $(LDFLAGS) -T $U/user.ld -o $@ $< $(ULIB)
	perl -0777 -pi -e 'substr($$_, 7, 2) = "\xff\x01"' $@
	$(OBJDUMP) -S $@ > $*.asm
	$(OBJDUMP) -t $@ | sed '1,/SYMBOL TABLE/d; s/ .* / /; /^$$/d' > $*.sym

$U/usys.S : $U/usys.pl
	perl $U/usys.pl > $U/usys.S

$U/usys.o : $U/usys.S
	$(CC) $(CFLAGS) -c -o $U/usys.o $U/usys.S

$U/_forktest: $U/forktest.o $(ULIB) Makefile
	# forktest has less library code linked in - needs to be small
	# in order to be able to max out the proc table.
	$(LD) $(LDFLAGS) -N -e main -Ttext 0 -o $U/_forktest $U/forktest.o $U/ulib.o $U/usys.o
	perl -0777 -pi -e 'substr($$_, 7, 2) = "\xff\x01"' $@
	$(OBJDUMP) -S $U/_forktest > $U/forktest.asm

LINUX_TOOLPREFIX ?= riscv64-linux-gnu-
$U/dynmain.o $U/dyninterp.o: $U/%.o: $U/%.S
	$(LINUX_TOOLPREFIX)gcc -march=rv64gc -mabi=lp64d -c -o $@ $<

$U/_dynmain: $U/dynmain.o $U/dynmain.ld
	$(LINUX_TOOLPREFIX)ld -pie --dynamic-linker /dyninterp -z max-page-size=4096 -T $U/dynmain.ld -o $@ $<

$U/_dyninterp: $U/dyninterp.o $U/dyninterp.ld
	$(LINUX_TOOLPREFIX)ld -pie --no-dynamic-linker -z max-page-size=4096 -T $U/dyninterp.ld -o $@ $<

$U/_basic_prep: $U/basic_prep.S Makefile
	$(LINUX_TOOLPREFIX)gcc -march=rv64gc -mabi=lp64d -nostdlib -static -no-pie -Wl,-z,max-page-size=4096 -o $@ $<

$U/_linux_elf: $U/linux_elf.c Makefile
	$(CC) -march=rv64gc -mabi=lp64d -msmall-data-limit=0 -O -ffreestanding -fno-stack-protector -nostdlib -static -no-pie -Wl,-z,max-page-size=4096 -o $@ $<

$U/_linux_probe: $U/linux_probe.o $(ULIB) $U/user.ld Makefile
	$(LD) $(LDFLAGS) -T $U/user.ld -o $@ $< $(ULIB)
	perl -0777 -pi -e 'substr($$_, 7, 2) = "\xff\x02"' $@

mkfs/mkfs: mkfs/mkfs.c $K/fs.h $K/param.h
	gcc -Wno-unknown-attributes -I. -o mkfs/mkfs mkfs/mkfs.c

# Prevent deletion of intermediate files, e.g. cat.o, after first build, so
# that disk image changes after first build are persistent until clean.  More
# details:
# http://www.gnu.org/software/make/manual/html_node/Chained-Rules.html
.PRECIOUS: %.o

UPROGS=\
	$U/_cat\
	$U/_echo\
	$U/_forktest\
	$U/_grep\
	$U/_init\
	$U/_kill\
	$U/_ln\
	$U/_ls\
	$U/_mkdir\
	$U/_rm\
	$U/_sh\
	$U/_stressfs\
	$U/_usertests\
	$U/_grind\
	$U/_wc\
	$U/_zombie\
	$U/_logstress\
	$U/_basic_run\
	$U/_basic_prep\
	$U/_linux_p0\
	$U/_linux_elf\
	$U/_linux_static\
	$U/_linux_dyn\
	$U/_dynmain\
	$U/_dyninterp\
	$U/_linux_probe\
	$U/_abi_test\
	$U/_forphan\
	$U/_dorphan\
	$U/_sync\

# 私有 ELF 标记与旧镜像不兼容；镜像始终由 mkfs 独占创建。
FS_IMAGE ?= fs-abi-v1.img
$(FS_IMAGE): mkfs/mkfs README $(UPROGS)
	@echo '生成新镜像 $@；若已存在，请指定新的 FS_IMAGE。'
	mkfs/mkfs "$@" README $(UPROGS)

-include kernel/*.d user/*.d

clean: 
	rm -f *.tex *.dvi *.idx *.aux *.log *.ind *.ilg \
	*/*.o */*.d */*.asm */*.sym \
	$K/kernel \
	mkfs/mkfs .gdbinit \
        $U/usys.S \
	$(UPROGS)

# try to generate a unique GDB port
GDBPORT = $(shell expr `id -u` % 5000 + 25000)
# QEMU's gdb stub command line changed in 0.11
QEMUGDB = $(shell if $(QEMU) -help | grep -q '^-gdb'; \
	then echo "-gdb tcp::$(GDBPORT)"; \
	else echo "-s -p $(GDBPORT)"; fi)
ifndef CPUS
CPUS := 3
endif

# 默认所有磁盘使用临时写时复制层；仅对用户明确准备的临时副本可关闭。
QEMU_SNAPSHOT ?= -snapshot
QEMUOPTS = -machine virt -bios none -kernel $K/kernel -m 128M -smp $(CPUS) -nographic $(QEMU_SNAPSHOT)
QEMUOPTS += -global virtio-mmio.force-legacy=false
QEMUOPTS += -drive file=$(FS_IMAGE),if=none,format=raw,id=x0
QEMUOPTS += -device virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0

# 可选的独立只读测试盘；不替代 xv6 自身的文件系统镜像。
ifneq ($(XV6_TEST_EXT4),)
QEMUOPTS += -drive file=$(XV6_TEST_EXT4),if=none,format=raw,readonly=on,id=x1
QEMUOPTS += -device virtio-blk-device,drive=x1,bus=virtio-mmio-bus.1
endif

qemu: check-qemu-version $K/kernel $(FS_IMAGE)
	$(QEMU) $(QEMUOPTS)

.gdbinit: .gdbinit.tmpl-riscv
	sed "s/:1234/:$(GDBPORT)/" < $^ > $@

qemu-gdb: $K/kernel .gdbinit $(FS_IMAGE)
	@echo "*** Now run 'gdb' in another window." 1>&2
	$(QEMU) $(QEMUOPTS) -S $(QEMUGDB)

print-gdbport:
	@echo $(GDBPORT)

QEMU_VERSION := $(shell $(QEMU) --version | head -n 1 | sed -E 's/^QEMU emulator version ([0-9]+\.[0-9]+)\..*/\1/')
check-qemu-version:
	@if [ "$(shell echo "$(QEMU_VERSION) >= $(MIN_QEMU_VERSION)" | bc)" -eq 0 ]; then \
		echo "ERROR: Need qemu version >= $(MIN_QEMU_VERSION)"; \
		exit 1; \
	fi

.PHONY: fmt
fmt:
	clang-format -i $(wildcard kernel/*.[ch] user/*.[ch] mkfs/*.c)
