.DEFAULT_GOAL := build
PROFILE ?= riscv-qemu
ifeq ($(wildcard mk/platform/$(PROFILE).mk),)
$(error 不支持的 PROFILE=$(PROFILE))
endif
include mk/platform/$(PROFILE).mk
TOOLPREFIX ?= $(DEFAULT_TOOLPREFIX)
CC := $(TOOLPREFIX)gcc
LD := $(TOOLPREFIX)ld
DYN_LD ?= $(LD)
OBJDUMP := $(TOOLPREFIX)objdump
SUBMISSION ?= 0
ifneq ($(SUBMISSION),0)
ifneq ($(SUBMISSION),1)
$(error SUBMISSION 必须为 0 或 1)
endif
endif
LTP_AUX_P4 ?= $(SUBMISSION)
ifeq ($(LTP_AUX_P4),1)
MK_AUX_FLAGS := --ltp-partition
AUX_COPY_FLAGS := --sparse=always
else ifneq ($(LTP_AUX_P4),0)
$(error LTP_AUX_P4 必须为 0 或 1)
endif
WHU_SUBMISSION_LMBENCH ?= 1
ifneq ($(WHU_SUBMISSION_LMBENCH),0)
ifneq ($(WHU_SUBMISSION_LMBENCH),1)
$(error WHU_SUBMISSION_LMBENCH 必须为 0 或 1)
endif
endif
SUBMISSION_LMBENCH := $(if $(filter 1,$(SUBMISSION)),$(WHU_SUBMISSION_LMBENCH),0)
B := build/$(if $(filter 1,$(SUBMISSION)),submission/)$(PROFILE)
KERNEL := $(B)/kernel.elf
LINKER := kernel/arch/$(ARCH)/kernel.ld
COMMON_C := $(filter-out kernel/trap.c kernel/plic.c,$(wildcard kernel/*.c))
ifeq ($(ARCH),riscv)
ARCH_C += kernel/trap.c
endif
LWEXT4_BASE := kernel/lwext4
LWEXT4_C := $(wildcard $(LWEXT4_BASE)/upstream/src/*.c) $(wildcard $(LWEXT4_BASE)/backend/*.c)
SOURCES := $(COMMON_C) $(wildcard kernel/boot/*.c) $(ARCH_C) $(DEVICE_C) $(LWEXT4_C)
OBJECTS := $(addprefix $(B)/,$(SOURCES:.c=.o) $(ARCH_S:.S=.s.o))
BASE_FLAGS := -O2 -g -std=gnu11 -Wall -Werror -Wno-unknown-attributes -Wno-main \
  -ffreestanding -fno-builtin -fno-common -fno-stack-protector -fno-pie \
  -fno-omit-frame-pointer -ffile-prefix-map=$(CURDIR)=. -I. -Ikernel -MMD -MP
# Optimize across kernel translation units. Keep user and vDSO flags separate.
KERNEL_OPT := -O3 -fomit-frame-pointer -flto=auto -flto-partition=one
CFLAGS := $(filter-out -O2 -fno-omit-frame-pointer,$(BASE_FLAGS)) $(KERNEL_OPT) $(KERNEL_ARCH_FLAGS) -DNCPU=$(MAX_CPUS)
ASFLAGS := -MMD -MP -g -I. -Ikernel -DNCPU=$(MAX_CPUS) $(ASM_ARCH_FLAGS)
UFLAGS := $(BASE_FLAGS) $(USER_ARCH_FLAGS)
ifeq ($(LTP_AUX_P4),1)
UFLAGS += -DLTP_AUX_P4
endif
ifeq ($(SUBMISSION),1)
CFLAGS += -DPLATFORM_SUBMISSION
UFLAGS += -DPLATFORM_SUBMISSION
endif
ifeq ($(SUBMISSION_LMBENCH),1)
UFLAGS += -DSUBMISSION_LMBENCH
endif
LDFLAGS := -z max-page-size=4096
# Submission p1 also supplies writable workspace for the official scripts.
# DWARF sections in its native executables are never loaded by the guest.
NATIVE_USER_LDFLAGS := $(LDFLAGS) $(if $(filter 1,$(SUBMISSION)),--strip-debug)
ifeq ($(PERF_DIAG),1)
CFLAGS += -DPERF_DIAG
endif
ifeq ($(PAGE_POISON),1)
CFLAGS += -DPAGE_POISON
endif
ifneq ($(XV6_RO_FAULT),)
ifeq ($(XV6_RO_FAULT),short)
CFLAGS += -DXV6_RO_FAULT=1
else ifeq ($(XV6_RO_FAULT),id)
CFLAGS += -DXV6_RO_FAULT=2
else ifeq ($(XV6_RO_FAULT),status)
CFLAGS += -DXV6_RO_FAULT=3
else
$(error 无效 XV6_RO_FAULT=$(XV6_RO_FAULT))
endif
endif

.PHONY: build all submission submission-riscv submission-loongarch run qemu config-force print-config check-qemu-version
build: $(KERNEL) $(FS_IMAGE)
all: submission-riscv submission-loongarch
submission-riscv:
	$(MAKE) submission PROFILE=riscv-qemu SUBMISSION=1
submission-loongarch:
	$(MAKE) submission PROFILE=loongarch-qemu SUBMISSION=1

# 平台只收集根目录中的 ELF 和辅助盘；每次由本轮构建产物原子替换。
SUBMIT_KERNEL := kernel-$(if $(filter riscv,$(ARCH)),rv,la)
SUBMIT_DISK := $(if $(filter riscv,$(ARCH)),disk.img,disk-la.img)
submission: build
	@test '$(SUBMISSION)' = 1 || { echo '请使用 make all，或 make submission SUBMISSION=1 PROFILE=...'; exit 1; }
	cp $(KERNEL) $(SUBMIT_KERNEL).tmp
	mv $(SUBMIT_KERNEL).tmp $(SUBMIT_KERNEL)
	cp $(AUX_COPY_FLAGS) $(FS_IMAGE) $(SUBMIT_DISK).tmp
	mv $(SUBMIT_DISK).tmp $(SUBMIT_DISK)
ifeq ($(ARCH),riscv)
	# Keep disk.img for collection and also export the filename in the platform QEMU command.
	cp $(AUX_COPY_FLAGS) --reflink=auto $(SUBMIT_DISK) disk-rv.img.tmp
	mv disk-rv.img.tmp disk-rv.img
endif
	sha256sum $(SUBMIT_KERNEL) $(SUBMIT_DISK)

# 分离内核/用户配置，诊断开关不改写已有用户镜像。
$(B)/kernel-config.stamp $(B)/user-config.stamp: config-force
	@mkdir -p $(@D)
	@printf '%s\n' '$(CC)' '$(LD)' '$(DYN_LD)' '$(LDFLAGS)' '$(if $(findstring kernel-config,$@),$(CFLAGS) $(ASFLAGS),$(UFLAGS) $(NATIVE_USER_LDFLAGS))' > $@.tmp
	@$(CC) -dumpfullversion >> $@.tmp
	@sha256sum Makefile mk/platform/$(PROFILE).mk >> $@.tmp
	@cmp -s $@ $@.tmp || mv $@.tmp $@
	@rm -f $@.tmp
$(B)/%.o: %.c $(B)/kernel-config.stamp
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c -o $@ $<
$(B)/%.s.o: %.S $(B)/kernel-config.stamp
	@mkdir -p $(@D)
	$(CC) $(ASFLAGS) -c -o $@ $<
# Keep size_t libc symbols private to the freestanding library: xv6's string
# helpers have uint lengths. Use the supplied port headers, never target libc.
LWEXT4_INCLUDES := -nostdinc -I$(LWEXT4_BASE)/port -I$(LWEXT4_BASE)/port/generated -I$(LWEXT4_BASE)/backend -I$(LWEXT4_BASE)/upstream/include -isystem $(shell $(CC) -print-file-name=include)
LWEXT4_RENAME := $(foreach name,memcpy memmove memset memcmp strlen strcmp strncmp strcpy strncpy qsort,-D$(name)=whu_lwext4_$(name))
$(B)/kernel/lwext4/%.o: kernel/lwext4/%.c $(B)/kernel-config.stamp $(B)/lwext4-verified.stamp
	@mkdir -p $(@D)
	$(CC) $(filter-out -Wall -Werror,$(CFLAGS)) $(LWEXT4_INCLUDES) $(LWEXT4_RENAME) -Werror=implicit-function-declaration -Werror=incompatible-pointer-types -c -o $@ $<
$(B)/kernel/ext4_rw.o: kernel/ext4_rw.c $(B)/kernel-config.stamp
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(LWEXT4_INCLUDES) -c -o $@ $<
$(B)/lwext4-verified.stamp: $(LWEXT4_C) $(shell find $(LWEXT4_BASE) -type f -name '*.h') $(LWEXT4_BASE)/upstream.json scripts/lwext4-build.py
	@mkdir -p $(@D)
	python3 scripts/lwext4-build.py
	@touch $@
VDSO := $(B)/kernel/vdso
$(VDSO)/clock.o: kernel/vdso/clock.c $(B)/user-config.stamp
	@mkdir -p $(@D)
	$(CC) $(UFLAGS) -fPIC -g0 -fno-asynchronous-unwind-tables -c -o $@ $<
$(VDSO)/version.map: kernel/vdso/version.map.S $(B)/user-config.stamp
	@mkdir -p $(@D)
	$(CC) $(USER_ARCH_FLAGS) -E -P -x assembler-with-cpp $< -o $@
$(VDSO)/linux-vdso.so: $(VDSO)/clock.o $(VDSO)/version.map kernel/vdso/page.ld
	$(DYN_LD) $(LDFLAGS) -shared --hash-style=both -soname linux-vdso.so.1 --version-script=$(VDSO)/version.map -T kernel/vdso/page.ld -o $@ $<
	@test -z "$$($(TOOLPREFIX)readelf -rW $@ | awk '/R_(RISCV|LARCH)/ {print}')"
$(VDSO)/clock-image.h: $(VDSO)/linux-vdso.so
	@$(TOOLPREFIX)nm $< | awk '$$3 == "vdso_frequency" {print "#define VDSO_FREQUENCY_OFFSET 0x" $$1; found=1} END {exit !found}' > $@
$(VDSO)/embed.o: kernel/vdso/embed.S $(VDSO)/linux-vdso.so
	$(CC) $(ASFLAGS) -DVDSO_IMAGE='"$(VDSO)/linux-vdso.so"' -c -o $@ $<
$(B)/kernel/linux_signal.o: $(VDSO)/clock-image.h
$(B)/kernel/linux_signal.o: private CFLAGS += -I$(VDSO)
OBJECTS += $(VDSO)/embed.o
# Keep compiler-generated memcpy and memset calls resolvable after LTO.
$(B)/kernel/string.o: private CFLAGS += -fno-lto
$(KERNEL): $(OBJECTS) $(LINKER)
	$(CC) $(filter-out -MMD -MP,$(CFLAGS)) -nostdlib -static -no-pie -Wl,--build-id=none $(LDFLAGS) -T $(LINKER) -o $@ $(OBJECTS)
	$(OBJDUMP) -d $@ > $(B)/kernel.asm
	$(OBJDUMP) -t $@ > $(B)/kernel.sym

NAMES := cat echo forktest grep init kill ln ls mkdir rm sh stressfs usertests grind wc zombie logstress basic_run basic_prep linux_p0 linux_elf linux_static linux_dyn dynmain dyninterp linux_probe abi_test forphan dorphan sync fp_test bench
ifeq ($(SUBMISSION),1)
NAMES += contest linux_lua linux_libctest linux_libcbench linux_iozone linux_netbench linux_ltp linux_cyclictest
endif
ifeq ($(SUBMISSION_LMBENCH),1)
NAMES += linux_lmbench
endif
NAMES += linux_names
NAMES += linux_vmtest linux_vm
NAMES += linux_run
NAMES += linux_sparse linux_sparsetest
NAMES += linux_protect linux_protecttest
NAMES += linux_suite
NAMES += linux_entry linux_entrytest entryinterp
NAMES += linux_fd
NAMES += linux_task
NAMES += linux_signaltest linux_filetest linux_clocktest
# New device/mount/system diagnostics use separate private test disks. The
# default native image retains all existing regressions and writebig capacity.
TEST_PROGRAMS ?=
AVAILABLE_TEST_PROGRAMS := linux_devtest linux_mounttest linux_systemtest linux_sigwaittest linux_itimertest linux_timedwaittest linux_rlimittest linux_cowtest linux_randomtest linux_libctest linux_libcbench linux_lua linux_execerrtest linux_exe linux_exetest linux_pread linux_preadtest linux_threadtest linux_synctest linux_execmat linux_futextest linux_futexex linux_ext4test linux_shmtest linux_iozone linux_iozonecheck linux_socktest linux_netbench linux_lmbench linux_ltp linux_cyclictest
ifneq ($(filter-out $(AVAILABLE_TEST_PROGRAMS),$(TEST_PROGRAMS)),)
$(error TEST_PROGRAMS 仅接受 $(AVAILABLE_TEST_PROGRAMS))
endif
NAMES += $(filter-out $(NAMES),$(TEST_PROGRAMS))
ifneq ($(filter linux_lmbench,$(NAMES)),)
NAMES += lmbench_hello
endif
UPROGS := $(addprefix $(B)/user/_,$(NAMES))
ULIB := $(addprefix $(B)/user/,ulib.o usys.o printf.o umalloc.o)
KERNEL_HEADERS := $(shell find kernel -type f -name '*.h' | sort)
USER_INPUTS := $(filter-out user/usys.S,$(wildcard user/*.c user/*.h user/*.S user/*.pl user/*.ld))
ifeq ($(LTP_AUX_P4),1)
ifneq ($(filter linux_ltp,$(NAMES)),)
MKFS_EXT2_CC := $(if $(filter riscv,$(ARCH)),riscv64,loongarch64)-linux-musl-gcc
MKFS_EXT2_LIBC := $(shell $(MKFS_EXT2_CC) -print-file-name=libc.a)
MKFS_EXT2_TOOL := $(shell command -v $(MKFS_EXT2_CC))
ifeq ($(and $(wildcard $(MKFS_EXT2_LIBC)),$(MKFS_EXT2_TOOL)),)
$(error 缺少 $(MKFS_EXT2_CC) 或其静态 libc，请使用规定 Docker 镜像)
endif
MKFS_EXT2_C := $(wildcard $(LWEXT4_BASE)/upstream/src/*.c) $(LWEXT4_BASE)/backend/blockdev.c
MKFS_EXT2_INPUTS := $(MKFS_EXT2_C) $(LWEXT4_BASE)/upstream.json $(MKFS_EXT2_TOOL) $(MKFS_EXT2_LIBC)
MKFS_EXT2_DIR := $(B)/runtime/mkfs-ext2
MKFS_EXT2_OBJECTS := $(addprefix $(MKFS_EXT2_DIR)/,$(MKFS_EXT2_C:.c=.o))
MKFS_EXT2_FLAGS := -Os -std=gnu11 -fno-pie -ffunction-sections -fdata-sections \
  -MMD -MP -I. -iquote $(LWEXT4_BASE)/port -I$(LWEXT4_BASE)/port/generated \
  -I$(LWEXT4_BASE)/upstream/include \
  $(USER_ARCH_FLAGS)
MKFS_EXT2 := $(MKFS_EXT2_DIR)/mkfs.ext2
MKFS_EXT4 := $(MKFS_EXT2_DIR)/mkfs.ext4
$(MKFS_EXT4): $(MKFS_EXT2)
	@cp $< $@
$(MKFS_EXT2_DIR)/%.o: %.c $(B)/user-config.stamp $(MKFS_EXT2_TOOL) $(B)/lwext4-verified.stamp
	@mkdir -p $(@D)
	$(MKFS_EXT2_CC) $(MKFS_EXT2_FLAGS) -fno-builtin -I$(LWEXT4_BASE)/port \
	  -Werror=implicit-function-declaration -Werror=incompatible-pointer-types -c -o $@ $<
$(MKFS_EXT2_DIR)/main.o: user/mkfs_ext2.c $(B)/user-config.stamp $(MKFS_EXT2_TOOL)
	@mkdir -p $(@D)
	$(MKFS_EXT2_CC) $(MKFS_EXT2_FLAGS) -Wall -Wextra -Werror -c -o $@ $<
$(MKFS_EXT2): $(MKFS_EXT2_OBJECTS) $(MKFS_EXT2_DIR)/main.o $(MKFS_EXT2_LIBC)
	$(MKFS_EXT2_CC) $(USER_ARCH_FLAGS) -static -no-pie \
	  -Wl,--gc-sections,--strip-all,--build-id=none,-z,max-page-size=4096 -o $@ $(filter %.o,$^)
-include $(MKFS_EXT2_OBJECTS:.o=.d) $(MKFS_EXT2_DIR)/main.d
endif
endif
ifeq ($(ARCH),loongarch)
ifneq ($(filter linux_cyclictest linux_ltp,$(NAMES)),)
SCHED_RUNTIME := $(B)/runtime/linux-sched.so
$(SCHED_RUNTIME): user/linux_sched.c kernel/syscall.h $(B)/user-config.stamp
	@mkdir -p $(@D)
	$(CC) $(UFLAGS) -fPIC -shared -nostdlib -Wl,-soname,linux-sched.so,-z,max-page-size=4096,--build-id=none -o $@ $<
endif
endif
# The complete libctest launcher consumes a real source-built unwind library.
# Keep it outside NAMES/UPROGS: native-program rules rewrite the ELF OSABI.
UNWIND_FILES :=
UNWIND_KEY :=
LOCALE_KEY :=
LOCALE_FILE :=
ifneq ($(filter linux_libctest,$(NAMES)),)
UNWIND_BUILDER := user/runtime/build-unwind.py
UNWIND_SOURCE_ROOT := user/runtime/gcc-unwind
UNWIND_INPUTS := $(UNWIND_BUILDER) $(shell find $(UNWIND_SOURCE_ROOT) -type f ! -path '*/__pycache__/*' ! -name '*.pyc' | LC_ALL=C sort)
UNWIND_TOOL_ID := $(shell python3 $(UNWIND_BUILDER) --tool-id --profile $(PROFILE) | python3 -c 'import re,sys; value=sys.stdin.read().strip(); print(value if re.fullmatch("[0-9a-f]{64}",value) else "")')
ifeq ($(UNWIND_TOOL_ID),)
$(error 无法识别展开库构建工具，请在规定 Docker 环境核对 Linux GCC 和 user/runtime 源码)
endif
UNWIND_KEY := $(shell { printf '%s\n' '$(PROFILE)' '$(UNWIND_TOOL_ID)'; sha256sum Makefile $(UNWIND_INPUTS); } | sha256sum | cut -d' ' -f1)
UNWIND_OUTPUT := $(B)/runtime/gcc-unwind-$(UNWIND_KEY)
UNWIND_FILES := $(UNWIND_OUTPUT)/libgcc_s.so.1
# The builder checks its content/ABI/tool manifest and success marker under a
# per-output lock. A valid cached build is a true no-op; a failed or damaged
# output is rebuilt before mkfs can consume it.
.PHONY: unwind-runtime-check
unwind-runtime-check:
	python3 $(UNWIND_BUILDER) --source-root $(UNWIND_SOURCE_ROOT) --profile $(PROFILE) --output $(UNWIND_OUTPUT)
$(UNWIND_FILES): | unwind-runtime-check
	@test -f $@ && test -f $(UNWIND_OUTPUT)/success.json
# Both target glibcs consume the same little-endian archive. Include its source
# and the prescribed generation tool in the image key, just like the unwind DSO.
LOCALE_DIR := user/runtime/glibc-locale
LOCALE_INPUTS := $(shell find $(LOCALE_DIR)/localedata -type f | LC_ALL=C sort) $(LOCALE_DIR)/sources.json $(LOCALE_DIR)/build.py
LOCALE_TOOL := $(shell command -v localedef)
ifeq ($(LOCALE_TOOL),)
$(error 缺少离线 locale 构建工具 localedef，请使用规定 Docker 镜像)
endif
LOCALE_KEY := $(shell sha256sum $(LOCALE_TOOL) $(LOCALE_INPUTS) | sha256sum | cut -d' ' -f1)
LOCALE_FILE := $(B)/runtime/locale-$(LOCALE_KEY)/locale.gz
.PHONY: locale-runtime-check
locale-runtime-check:
	python3 $(LOCALE_DIR)/build.py $(LOCALE_FILE)
$(LOCALE_FILE): | locale-runtime-check
	@test -f $@
endif
LTP_INPUTS := scripts/boot/ltp_runtest.py scripts/boot/ltp-cases.json
FS_KEY := $(shell { printf '%s\n' '$(CC)' '$(DYN_LD)' '$(UFLAGS)' '$(LDFLAGS)' '$(NAMES)' '$(UNWIND_KEY)' '$(LOCALE_KEY)'; $(CC) -dumpfullversion; python3 scripts/mkaux.py --tool-id; sha256sum $(USER_INPUTS) $(if $(filter linux_ltp,$(NAMES)),$(LTP_INPUTS)) $(KERNEL_HEADERS) $(MKFS_EXT2_INPUTS) Makefile README mkfs/mkfs.c scripts/mkaux.py mk/platform/$(PROFILE).mk; } | sha256sum | cut -c1-12)
NATIVE_FS_IMAGE := $(B)/native-fs-$(FS_KEY).img
FS_IMAGE ?= $(B)/fs-$(FS_KEY).img
# FS_IMAGE 在目标声明前展开；build 依赖在此补入。
build: $(FS_IMAGE)
	@printf 'PROFILE=%s\nARCH=%s\nKERNEL=%s\nFS_IMAGE=%s\nNATIVE_FS_IMAGE=%s\nNATIVE_START_LBA=2048\nFAT_START_LBA=6144\nSUBMISSION_EXTRA=%s\nSUBMISSION_LMBENCH=%s\n' '$(PROFILE)' '$(ARCH)' '$(KERNEL)' '$(FS_IMAGE)' '$(NATIVE_FS_IMAGE)' '$(SUBMISSION)' '$(SUBMISSION_LMBENCH)' > $(B)/run.conf.tmp
	@cmp -s $(B)/run.conf $(B)/run.conf.tmp || mv $(B)/run.conf.tmp $(B)/run.conf
	@rm -f $(B)/run.conf.tmp
$(B)/user/%.o: user/%.c $(B)/user-config.stamp
	@mkdir -p $(@D)
	$(CC) $(UFLAGS) -c -o $@ $<
$(B)/user/%.o: user/%.S $(B)/user-config.stamp
	@mkdir -p $(@D)
	$(CC) $(UFLAGS) -c -o $@ $<
$(B)/user/usys.S: user/usys.pl
	@mkdir -p $(@D)
	perl $< $(ARCH) > $@
$(B)/user/usys.o: $(B)/user/usys.S $(B)/user-config.stamp
	$(CC) $(UFLAGS) -c -o $@ $<
$(B)/user/_%: $(B)/user/%.o $(ULIB) user/user.ld
	$(LD) $(NATIVE_USER_LDFLAGS) -T user/user.ld -o $@ $< $(ULIB)
	perl -0777 -pi -e 'substr($$_,7,2)="\xff\x01"' $@
$(B)/user/_bench: $(B)/user/bench.o user/user.ld
	$(LD) $(NATIVE_USER_LDFLAGS) -T user/user.ld -o $@ $<
	perl -0777 -pi -e 'substr($$_,7,2)="\xff\x02"' $@
$(B)/user/_fp_test: $(B)/user/fp_test.o $(B)/user/fpstate.o $(ULIB) user/user.ld
	$(LD) $(NATIVE_USER_LDFLAGS) -T user/user.ld -o $@ $(filter %.o,$^)
	perl -0777 -pi -e 'substr($$_,7,2)="\xff\x01"' $@
$(B)/user/_linux_probe: $(B)/user/linux_probe.o $(ULIB) user/user.ld
	$(LD) $(NATIVE_USER_LDFLAGS) -T user/user.ld -o $@ $< $(ULIB)
	perl -0777 -pi -e 'substr($$_,7,2)="\xff\x02"' $@
$(B)/user/_linux_elf: user/linux_elf.c $(B)/user-config.stamp
	@mkdir -p $(@D)
	$(CC) $(UFLAGS) -nostdlib -static -no-pie -Wl,-Ttext-segment=0x10000,-z,max-page-size=4096 -o $@ $<
$(B)/user/_linux_names: user/linux_names.c $(B)/user-config.stamp
	@mkdir -p $(@D)
	$(CC) $(UFLAGS) -nostdlib -static -no-pie -Wl,-Ttext-segment=0x10000,-z,max-page-size=4096 -o $@ $<
$(B)/user/_linux_vmtest: user/linux_vmtest.c $(B)/user-config.stamp
	@mkdir -p $(@D)
	$(CC) $(UFLAGS) -g0 -nostdlib -static -no-pie -Wl,-Ttext-segment=0x10000,-z,max-page-size=4096 -o $@ $<
# vm/sparse/protect 三个专项 ELF 不携带 DWARF，为原生盘 writebig 保留完整文件空间。
$(B)/user/_linux_sparsetest: user/linux_sparsetest.c user/linux_sparse.ld $(B)/user-config.stamp
	@mkdir -p $(@D)
	$(CC) $(UFLAGS) -g0 -nostdlib -static -no-pie -Wl,-T,user/linux_sparse.ld,-z,max-page-size=4096,--build-id=none -o $@ $<
$(B)/user/_linux_protecttest: user/linux_protecttest.c $(B)/user-config.stamp
	@mkdir -p $(@D)
	$(CC) $(UFLAGS) -g0 -nostdlib -static -no-pie -Wl,-Ttext-segment=0x10000,-z,max-page-size=4096 -o $@ $<
$(B)/user/_linux_suite: user/linux_suite.c $(B)/user-config.stamp
	@mkdir -p $(@D)
	$(CC) $(UFLAGS) -g0 -nostdlib -static -no-pie -Wl,--strip-all,-Ttext-segment=0x10000,-z,max-page-size=4096 -o $@ $<
$(B)/user/_linux_fd: user/linux_fd.c $(B)/user-config.stamp
	@mkdir -p $(@D)
	$(CC) $(UFLAGS) -g0 -nostdlib -static -no-pie -Wl,--strip-all,-Ttext-segment=0x10000,-z,max-page-size=4096 -o $@ $<
$(B)/user/_linux_task: user/linux_task.c $(B)/user-config.stamp
	@mkdir -p $(@D)
	$(CC) $(UFLAGS) -g0 -nostdlib -static -no-pie -Wl,--strip-all,-Ttext-segment=0x10000,-z,max-page-size=4096 -o $@ $<
$(B)/user/_linux_signaltest: user/linux_signaltest.c $(B)/user-config.stamp
	@mkdir -p $(@D)
	$(CC) $(UFLAGS) -g0 -nostdlib -static -no-pie -Wl,--strip-all,-Ttext-segment=0x10000,-z,max-page-size=4096 -o $@ $<
$(B)/user/_linux_filetest: user/linux_filetest.c $(B)/user-config.stamp
	@mkdir -p $(@D)
	$(CC) $(UFLAGS) -g0 -nostdlib -static -no-pie -Wl,--strip-all,-Ttext-segment=0x10000,-z,max-page-size=4096 -o $@ $<
$(B)/user/_linux_clocktest: user/linux_clocktest.c $(B)/user-config.stamp
	@mkdir -p $(@D)
	$(CC) $(UFLAGS) -g0 -nostdlib -static -no-pie -Wl,--strip-all,-Ttext-segment=0x10000,-z,max-page-size=4096 -o $@ $<
$(B)/user/_linux_devtest $(B)/user/_linux_mounttest $(B)/user/_linux_systemtest $(B)/user/_linux_sigwaittest $(B)/user/_linux_itimertest $(B)/user/_linux_timedwaittest $(B)/user/_linux_rlimittest $(B)/user/_linux_cowtest $(B)/user/_linux_randomtest $(B)/user/_linux_libctest $(B)/user/_linux_libcbench $(B)/user/_linux_lua $(B)/user/_linux_execerrtest $(B)/user/_linux_exetest $(B)/user/_linux_preadtest $(B)/user/_linux_threadtest $(B)/user/_linux_synctest $(B)/user/_linux_execmat $(B)/user/_linux_futextest $(B)/user/_linux_futexex $(B)/user/_linux_ext4test $(B)/user/_linux_shmtest $(B)/user/_linux_iozone $(B)/user/_linux_iozonecheck $(B)/user/_linux_socktest $(B)/user/_linux_netbench $(B)/user/_linux_lmbench $(B)/user/_lmbench_hello $(B)/user/_linux_cyclictest: $(B)/user/_%: user/%.c $(B)/user-config.stamp
	@mkdir -p $(@D)
	$(CC) $(UFLAGS) -g0 -nostdlib -static -no-pie -Wl,--strip-all,-Ttext-segment=0x10000,-z,max-page-size=4096 -o $@ $<
$(B)/user/_linux_libctest: user/linux_libctest_locale.h
$(B)/user/ltp_runtest.h: $(LTP_INPUTS) config-force
	@mkdir -p $(@D)
	@python3 $< > $@.tmp
	@cmp -s $@ $@.tmp || mv $@.tmp $@
	@rm -f $@.tmp
ifeq ($(SUBMISSION),1)
$(B)/kernel/main.o: private CFLAGS += -I$(B)/user
$(B)/kernel/main.o: $(B)/user/ltp_runtest.h
endif
$(B)/user/contest.o: private UFLAGS += -I$(B)/user
$(B)/user/contest.o: $(B)/user/ltp_runtest.h
$(B)/user/_linux_ltp: user/linux_ltp.c $(B)/user/ltp_runtest.h $(B)/user-config.stamp
	$(CC) $(UFLAGS) -I$(B)/user -g0 -nostdlib -static -no-pie -Wl,--strip-all,-Ttext-segment=0x10000,-z,max-page-size=4096 -o $@ $<
# Preserve native ABI and LOAD bytes; omit unneeded symbol/debug sections in this
# new wrapper to retain space for the existing writebig regression.
$(B)/user/_linux_entry: $(B)/user/linux_entry.o $(ULIB) user/user.ld
	$(LD) $(LDFLAGS) --strip-all -T user/user.ld -o $@ $(B)/user/linux_entry.o $(ULIB)
	perl -0777 -pi -e 'substr($$_,7,2)="\xff\x01"' $@
$(B)/user/linux_entry.o: user/linux_entry.c $(B)/user-config.stamp
	@mkdir -p $(@D)
	$(CC) $(UFLAGS) -g0 -c -o $@ $<
$(B)/user/_linux_entrytest: user/linux_entrytest.c user/linux_entrytest.ld $(B)/user-config.stamp
	@mkdir -p $(@D)
	$(CC) $(UFLAGS) -g0 -nostdlib -static -no-pie -Wl,--strip-all,-T,user/linux_entrytest.ld,-z,max-page-size=4096,--build-id=none -o $@ $<
$(B)/user/entryinterp.o: user/entryinterp.S $(B)/user-config.stamp
	@mkdir -p $(@D)
	$(CC) $(UFLAGS) -g0 -c -o $@ $<
$(B)/user/_entryinterp: $(B)/user/entryinterp.o user/dyninterp.ld
	$(DYN_LD) $(LDFLAGS) --strip-all -pie --no-dynamic-linker -T user/dyninterp.ld -o $@ $<
$(B)/user/_basic_prep: $(B)/user/basic_prep.o
	# The Linux initial stack needs AT_PHDR inside a LOAD segment, including with older GNU ld.
	$(LD) $(LDFLAGS) -static -e _start -Ttext-segment=0x10000 -o $@ $<
$(B)/user/_dynmain: $(B)/user/dynmain.o user/dynmain.ld
	$(DYN_LD) $(LDFLAGS) -pie --dynamic-linker /dyninterp -T user/dynmain.ld -o $@ $<
$(B)/user/_dyninterp: $(B)/user/dyninterp.o user/dyninterp.ld
	$(DYN_LD) $(LDFLAGS) -pie --no-dynamic-linker -T user/dyninterp.ld -o $@ $<
$(B)/host/mkfs: mkfs/mkfs.c kernel/fs.h kernel/param.h
	@mkdir -p $(@D)
	gcc -Wno-unknown-attributes -I. -o $@ $<
$(NATIVE_FS_IMAGE): $(B)/host/mkfs README $(UPROGS) $(UNWIND_FILES) $(LOCALE_FILE) $(SCHED_RUNTIME) $(MKFS_EXT2) $(MKFS_EXT4)
	@mkdir -p $(@D)
ifeq ($(SUBMISSION),1)
	@set -e; dir=$$(mktemp -d '$(@D)/native-build-XXXXXXXX'); \
	  trap 'rm -rf "$$dir"' EXIT; \
	  $(B)/host/mkfs --accounts "$$dir/native.img" README $(UPROGS) $(UNWIND_FILES) $(LOCALE_FILE) $(SCHED_RUNTIME) $(MKFS_EXT2) $(MKFS_EXT4); \
	  mv "$$dir/native.img" "$@"
else
	@test -e $@ || $(B)/host/mkfs --accounts $@ README $(UPROGS) $(UNWIND_FILES) $(LOCALE_FILE) $(SCHED_RUNTIME) $(MKFS_EXT2) $(MKFS_EXT4)
endif
$(FS_IMAGE): $(NATIVE_FS_IMAGE) scripts/mkaux.py
	@mkdir -p $(@D)
ifeq ($(SUBMISSION):$(origin FS_IMAGE),1:file)
	@set -e; dir=$$(mktemp -d '$(@D)/submission-build-XXXXXXXX'); \
	  trap 'rm -rf "$$dir"' EXIT; \
	  python3 scripts/mkaux.py --native $(NATIVE_FS_IMAGE) --output "$$dir/aux.img" $(MK_AUX_FLAGS); \
	  mv "$$dir/aux.img" "$@"
else ifeq ($(origin FS_IMAGE),file)
	@test -e $@ || python3 scripts/mkaux.py --native $(NATIVE_FS_IMAGE) --output $@ $(MK_AUX_FLAGS)
else
	python3 scripts/mkaux.py --native $(NATIVE_FS_IMAGE) --output $@ $(MK_AUX_FLAGS)
endif

ifeq ($(ARCH),riscv)
kernel/kernel: $(KERNEL)
	ln -sfn ../$(KERNEL) $@
user/_%: $(B)/user/_%
	cp $< $@
endif
QEMU_SNAPSHOT ?= -snapshot
QEMUOPTS = $(MACHINE_ARGS) -kernel $(KERNEL) -m $(QEMU_MEM) -smp $(CPUS) -nographic $(QEMU_SNAPSHOT)
QEMUOPTS += -drive file=$(FS_IMAGE),if=none,format=raw,id=x0 $(DISK_ARGS)
ifneq ($(XV6_TEST_EXT4),)
QEMUOPTS += -drive file=$(XV6_TEST_EXT4),if=none,format=raw,readonly=on,id=x1 $(RO_DISK_ARGS)
endif
ifneq ($(BOOT_ARGS),)
QEMUOPTS += -append "$(BOOT_ARGS)"
endif
run qemu: build
	@test '$(SUBMISSION)' = 0 || { echo '提交模式请按 docs/spec/platform-submission.md 的磁盘顺序运行'; exit 1; }
	$(QEMU) $(QEMUOPTS)
qemu-gdb: build
	@test '$(SUBMISSION)' = 0 || { echo '提交模式请按 docs/spec/platform-submission.md 的磁盘顺序运行'; exit 1; }
	$(QEMU) $(QEMUOPTS) -S -gdb tcp::1234
check-qemu-version:
	@$(QEMU) --version
print-config:
	@printf 'PROFILE=%s\nARCH=%s\nKERNEL=%s\nFS_IMAGE=%s\n' '$(PROFILE)' '$(ARCH)' '$(KERNEL)' '$(FS_IMAGE)'
clean:
	rm -f $(OBJECTS) $(OBJECTS:.o=.d) $(KERNEL) $(B)/kernel.asm $(B)/kernel.sym
	rm -f $(B)/*-config.stamp $(B)/user/*.o $(B)/user/*.d $(B)/user/usys.S
	@echo '保留 $(B)/fs-*.img、用户可执行文件和日志；镜像使用排他创建。'
.PRECIOUS: $(B)/user/%.o
-include $(OBJECTS:.o=.d) $(wildcard $(B)/user/*.d)

.PHONY: print-targets
print-targets:
	@printf '%s\n' $(KERNEL) $(UPROGS) $(B)/host/mkfs $(NATIVE_FS_IMAGE) $(FS_IMAGE)
