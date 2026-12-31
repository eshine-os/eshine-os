# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
# Cleanup must work without dtc, valid generated dependencies or a toolchain.
ESHINE_WORK ?= $(CURDIR)/.work
ifneq ($(filter distclean,$(MAKECMDGOALS)),)
ifneq ($(MAKECMDGOALS),distclean)
$(error run distclean separately from other goals)
endif
export ESHINE_WORK
.PHONY: distclean
distclean:
	@test -n "$$ESHINE_WORK" || { echo "empty ESHINE_WORK" >&2; exit 1; }
	rm -rf build
	rm -f eshine.elf guest2.elf guest2.bin rtos.elf rtos.bin rtos/ramfs.cpio \
		tools/ramfs/bin/busybox tools/ramfs/bin/udpdemo tools/ramfs/bin/rtctl tools/ramfs/bin/rttest
	rm -rf -- "$$ESHINE_WORK/host-test" "$$ESHINE_WORK/host-cov"
	rm -f -- $(foreach bin,jsontest ztest cyclictest coreparse udpdemo,"$$ESHINE_WORK/logs/$(bin).map")
	rm -f eshine.elf.[0-9]* guest2.elf.[0-9]* guest2.bin.[0-9]* rtos.elf.[0-9]* rtos.bin.[0-9]*
	rm -f rtos/ramfs.cpio.[0-9]*
	find . -maxdepth 1 -type f \( -name '*~' -o -name '*.orig' -o -name '*.rej' \) -delete
	find common guest hypervisor rtos scripts tests tools userland \
		-type d -name __pycache__ -prune -exec rm -rf {} + -o \
		-type f \( -name '*.o' -o -name '*.d' -o -name '*.pyc' -o -name '*~' \
		-o -name '*.orig' -o -name '*.rej' \) -exec rm -f {} +
else
CROSS   ?= aarch64-linux-gnu-
CC      := $(CROSS)gcc

VERSION := $(shell cat VERSION 2>/dev/null || echo unknown)
RELEASE_VER := $(firstword $(subst -, ,$(VERSION)))
BOARD   ?= qemu_virt
DTC ?= $(shell command -v dtc 2>/dev/null)

ifeq ($(BOARD),qemu_virt)
BOARD_CFLAGS := -DPLAT_BOARD_SELECTED=1 -DPLAT_BOARD_QEMU_VIRT=1
UART_SRC := hypervisor/drivers/serial/pl011.c
else ifeq ($(BOARD),rk3588)
BOARD_CFLAGS := -DPLAT_BOARD_SELECTED=1 -DPLAT_BOARD_RK3588=1
UART_SRC := hypervisor/drivers/serial/uart8250.c
else
$(error unsupported BOARD=$(BOARD); supported: qemu_virt rk3588)
endif

QEMU_GOALS := prepare-8c4g verify-8c4g run run-lite verify verify-fast verify-heavy verify-all ci-smoke container-verify
ifneq ($(BOARD),qemu_virt)
ifneq ($(filter $(QEMU_GOALS),$(MAKECMDGOALS)),)
$(error QEMU run and verification targets require BOARD=qemu_virt)
endif
endif

CFLAGS  := -ffreestanding -fno-builtin -fno-pie -fno-pic \
           -fno-stack-protector -fno-unwind-tables -fno-asynchronous-unwind-tables \
           -mgeneral-regs-only -mstrict-align -march=armv8-a -std=gnu11 -O2 -g \
           -DESHINE_VERSION_STR=\"$(VERSION)\" \
           -DESHINE_RELEASE_STR=\"$(RELEASE_VER)\" \
           -MMD -MP \
           -Wall -Wextra -Ihypervisor -Icommon -Iguest/include
ASFLAGS := -mgeneral-regs-only -march=armv8-a
LDFLAGS := -nostdlib -Wl,--build-id=none -T linker.ld

# Board-specific code and dependencies live together. Guests use a fixed IPA ABI.
FIXTURE_GOALS := verify verify-fast verify-heavy verify-all ci-smoke container-verify host-test host-cov
ESHINE_PROFILE ?= $(if $(or $(filter rk3588,$(BOARD)),$(filter $(FIXTURE_GOALS),$(MAKECMDGOALS))),4c,8c4g)
export ESHINE_PROFILE
ifneq ($(words $(ESHINE_PROFILE)),1)
$(error expected one ESHINE_PROFILE)
endif
override BOARD_DIR := build/$(BOARD)/$(ESHINE_PROFILE)
ifneq ($(filter 8c 8c1g 8c4g 12c8g,$(ESHINE_PROFILE)),)
ifneq ($(BOARD),qemu_virt)
$(error $(ESHINE_PROFILE) requires BOARD=qemu_virt)
endif
else ifneq ($(ESHINE_PROFILE),4c)
$(error unsupported ESHINE_PROFILE=$(ESHINE_PROFILE))
endif
ifeq ($(ESHINE_IO_WRAP),1)
ifneq ($(ESHINE_IO_TEST),1)
$(error ESHINE_IO_WRAP requires ESHINE_IO_TEST=1)
endif
endif
ifeq ($(ESHINE_IO_TEST),1)
ifneq ($(BOARD)/$(ESHINE_PROFILE),qemu_virt/8c4g)
$(error ESHINE_IO_TEST requires qemu_virt/8c4g)
endif
ifeq ($(ESHINE_IO_WRAP),1)
override BOARD_DIR := build/qemu_virt/io-wrap
BOARD_CFLAGS += -DESHINE_IO_WRAP
else
override BOARD_DIR := build/qemu_virt/io-test
endif
BOARD_CFLAGS += -DESHINE_IO_TEST
endif
ifeq ($(ESHINE_IO_LINUX),1)
ifneq ($(BOARD)/$(ESHINE_PROFILE)/$(ESHINE_IO_TEST),qemu_virt/8c4g/)
$(error ESHINE_IO_LINUX requires standalone qemu_virt/8c4g)
endif
override BOARD_DIR := build/qemu_virt/io-linux
BOARD_CFLAGS += -DESHINE_IO_LINUX
endif
ifneq ($(filter clean,$(MAKECMDGOALS)),)
ifneq ($(MAKECMDGOALS),clean)
$(error run clean separately from other goals)
endif
.PHONY: clean
clean:
	@test ! -L build && test ! -L build/$(BOARD)
	rm -rf -- "$(BOARD_DIR)"
else
RESOURCE_DIR := $(BOARD_DIR)/resources
BOARD_CFLAGS += -I$(RESOURCE_DIR)
EL2_CFLAGS := $(CFLAGS) -fno-omit-frame-pointer $(BOARD_CFLAGS)
# Sort by basename to keep link order independent of subsystem paths.
by_name = $(foreach f,$(sort $(notdir $(1))),$(filter %/$(f),$(1)))
DRIVERS := $(filter-out hypervisor/drivers/serial/pl011.c hypervisor/drivers/serial/uart8250.c,\
             $(call by_name,$(wildcard hypervisor/drivers/*.c hypervisor/drivers/*/*.c))) $(UART_SRC)
CSRCS := $(call by_name,$(wildcard hypervisor/kernel/*.c hypervisor/kernel/*/*.c)) $(DRIVERS) \
         $(wildcard hypervisor/arch/arm64/mm/*.c)
ifeq ($(ESHINE_IO_TEST),1)
CSRCS += hypervisor/io/smmu.c hypervisor/io/its.c hypervisor/io/passthrough.c
endif
ifeq ($(ESHINE_IO_LINUX),1)
CSRCS += hypervisor/io/smmu.c hypervisor/io/its.c hypervisor/io/linux.c
endif
ASRCS := $(wildcard hypervisor/arch/arm64/*.S)
OBJS := $(addprefix $(BOARD_DIR)/,$(CSRCS:.c=.o) $(ASRCS:.S=.o) common/elog_core_el2.o common/shell_core_el2.o)

TARGET := eshine.elf

GOBJS := $(addprefix $(BOARD_DIR)/guest/vm1/,start.o vec.o main.o vgic_test.o) $(BOARD_DIR)/guest/drivers/virtio_blk.o

GUEST_DTBS := $(addprefix $(BOARD_DIR)/,eshine-vm.dtb eshine-vm1.dtb eshine-linux.dtb)

all: $(TARGET) rtos.bin
ifneq ($(filter 8c1g 8c4g,$(ESHINE_PROFILE)),)
ifeq ($(strip $(DTC)),)
$(error $(ESHINE_PROFILE) requires dtc)
endif
$(BOARD_DIR)/eshine-vm1.dtb: private DTS := $(RESOURCE_DIR)/linux1.dts
$(BOARD_DIR)/eshine-linux.dtb: private DTS := $(RESOURCE_DIR)/linux2.dts
ifeq ($(ESHINE_IO_LINUX),1)
$(BOARD_DIR)/eshine-vm1.dtb: private DTS := tools/dtb/io-linux1.dts
$(BOARD_DIR)/eshine-linux.dtb: private DTS := tools/dtb/io-linux2.dts
endif
else
all: guest2.bin
endif

# Validate once per invocation. The generator preserves unchanged timestamps.
.PHONY: resources
resources: scripts/build/resources.py
	@python3 $< $(BOARD) $(RESOURCE_DIR) --profile $(ESHINE_PROFILE)

$(RESOURCE_DIR)/resources.h $(RESOURCE_DIR)/domains.h $(RESOURCE_DIR)/layout.ld: resources
	@test -f $@

$(OBJS): $(RESOURCE_DIR)/resources.h
$(BOARD_DIR)/hypervisor/kernel/vm/vm_cfg.o: $(RESOURCE_DIR)/domains.h

ifeq ($(BOARD),rk3588)
ifneq ($(DTC),)
all: $(BOARD_DIR)/eshine-rk3588.dtb check-rk3588-vm
.PHONY: check-rk3588-vm
check-rk3588-vm: tools/dtb/eshine-rk3588-vm.dts $(GUEST_DTBS)
	@mkdir -p $(BOARD_DIR)
	$(DTC) -I dts -O dtb -o $(BOARD_DIR)/eshine-rk3588-vm.dtb $<
	cmp $(BOARD_DIR)/eshine-rk3588-vm.dtb $(BOARD_DIR)/eshine-vm.dtb
endif
$(BOARD_DIR)/eshine-rk3588.dtb: tools/dtb/eshine-rk3588.dts
	@mkdir -p $(@D)
	$(DTC) -I dts -O dtb -o $@ $<
endif

# Build separate objects because EL2 and the RTOS use different flags.
$(BOARD_DIR)/common/elog_core_el2.o: common/eshine_log_core.c common/eshine_log.h
	@mkdir -p $(@D)
	$(CC) $(EL2_CFLAGS) -c -o $@ $<
$(BOARD_DIR)/common/elog_core_rt.o: common/eshine_log_core.c common/eshine_log.h
	@mkdir -p $(@D)
	$(CC) $(RT_CFLAGS) -c -o $@ $<

$(BOARD_DIR)/common/shell_core_el2.o: common/shell_core.c common/shell_core.h
	@mkdir -p $(@D)
	$(CC) $(EL2_CFLAGS) -c -o $@ $<
$(BOARD_DIR)/common/shell_core_rt.o: common/shell_core.c common/shell_core.h
	@mkdir -p $(@D)
	$(CC) $(RT_CFLAGS) -c -o $@ $<

# Keep the public entry point valid even when switching back to an older ELF.
.PHONY: FORCE
FORCE:
$(TARGET) guest2.elf rtos.elf guest2.bin rtos.bin: %: $(BOARD_DIR)/% FORCE
ifeq ($(ESHINE_PROFILE),4c)
	@cmp -s $< $@ || { cp $< $@.$$$$ && mv -f $@.$$$$ $@; }
else
	@:
endif

$(BOARD_DIR)/$(TARGET): $(OBJS) linker.ld $(RESOURCE_DIR)/layout.ld
	$(CC) $(EL2_CFLAGS) -T $(RESOURCE_DIR)/layout.ld $(LDFLAGS) -o $@ $(OBJS)

$(BOARD_DIR)/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(EL2_CFLAGS) -c -o $@ $<

$(BOARD_DIR)/%.o: %.S
	@mkdir -p $(@D)
	$(CC) $(ASFLAGS) $(BOARD_CFLAGS) -Ihypervisor -Iguest/include -MMD -MP -c -o $@ $<

$(BOARD_DIR)/guest/%.o: guest/%.S
	@mkdir -p $(@D)
	$(CC) $(ASFLAGS) -MMD -MP -c -o $@ $<

# Recompile when the version embedded in the image changes.
$(OBJS): VERSION Makefile

# Dependency generation misses blobs included by the assembler.
# Recheck the blobs even when checkout timestamps are identical. Preserve
# the output timestamp if the embedded bytes have not changed.
ifeq ($(strip $(DTC)),)
.PHONY: check-prebuilt-dtb
check-prebuilt-dtb:
	sha256sum --check tools/dtb/dtb.sha256
$(GUEST_DTBS): check-prebuilt-dtb
endif
$(GUEST_DTBS): $(BOARD_DIR)/%.dtb: tools/dtb/%.dts FORCE | resources
	@mkdir -p $(@D)
	@set -e; tmp=$@.$$$$; trap 'rm -f "$$tmp"' EXIT; \
	$(if $(strip $(DTC)),$(DTC) $(if $(filter 1,$(ESHINE_IO_LINUX)),-i $(RESOURCE_DIR)) -i tools/dtb -q -I dts -O dtb -o "$$tmp" $(or $(DTS),$<),cp tools/dtb/$(@F) "$$tmp"); \
	python3 scripts/build/check_dtb.py $(RESOURCE_DIR)/report.json $(@F) "$$tmp"; \
	cmp -s "$$tmp" $@ || mv -f "$$tmp" $@
$(BOARD_DIR)/hypervisor/kernel/dtb.o: private EL2_CFLAGS += -Wa,-I$(BOARD_DIR)
$(BOARD_DIR)/hypervisor/kernel/dtb.o: $(GUEST_DTBS)

# Repack the RTOS image after fetching BusyBox.
run: all
	@if ! scripts/bootstrap.sh --check >/dev/null 2>&1; then \
	    echo "== work root incomplete; scripts/bootstrap.sh --fetch =="; \
	    scripts/bootstrap.sh --fetch || exit 1; \
	    $(MAKE) rtos.bin || exit 1; \
	fi
ifeq ($(ESHINE_PROFILE),8c4g)
	@if [ -z "$$ESHINE_VM1_LINUX_IMAGE" ]; then \
	    bash scripts/build/build-linux-rt.sh --if-needed; \
	fi
	@if [ -z "$$ESHINE_INITRAMFS" ]; then \
	    bash scripts/build/build-full-initramfs.sh --if-needed; \
	fi
endif
	./scripts/run_qemu.sh

# Boot with existing artifacts only.
run-lite: all
	./scripts/run_qemu.sh

.PHONY: prepare-8c4g verify-8c4g
prepare-8c4g:
	$(MAKE) ESHINE_PROFILE=8c4g all
	bash scripts/build/build-linux-rt.sh --if-needed
	bash scripts/build/build-full-initramfs.sh --if-needed

verify-8c4g: prepare-8c4g
	ESHINE_PROFILE=8c4g python3 tools/verify/gate_suite.py --strict-artifacts --suite 8c4g

ifeq ($(ESHINE_PROFILE),8c4g)
# Mixed suites also need the bare-metal VM1 and the small VM2 initramfs.
verify verify-all:
	$(MAKE) ESHINE_PROFILE=4c $@
else
verify: $(TARGET) rtos.bin guest2.bin
	$(MAKE) prepare-8c4g
	python3 tools/verify/gate_suite.py --strict-artifacts --suite green

verify-all: $(TARGET) rtos.bin guest2.bin
	$(MAKE) prepare-8c4g
	python3 tools/verify/gate_suite.py --strict-artifacts --suite all
endif

.PHONY: prepare-smoke
prepare-smoke:
	@test -s "$(or $(ESHINE_BUSYBOX),tools/ramfs/bin/busybox)" || tools/deps/build-busybox.sh

verify-fast: $(TARGET) rtos.bin guest2.bin
	python3 tools/verify/gate_suite.py --strict-artifacts --suite smoke

verify-heavy: $(TARGET) rtos.bin guest2.bin
	python3 tools/verify/gate_suite.py --strict-artifacts --suite heavy

ci-smoke: $(TARGET) rtos.bin guest2.bin
	CI_NO_BUILD=1 bash scripts/ci/ci-smoke.sh

bootstrap:
	scripts/bootstrap.sh --all

check-isolation:
	scripts/checks/check-host-independence.sh

container-build:
	scripts/container.sh build

container-verify:
	scripts/container.sh verify --suite smoke

$(BOARD_DIR)/guest/drivers/virtio_blk_rt.o: guest/drivers/virtio_blk.c
	@mkdir -p $(@D)
	$(CC) $(RT_CFLAGS) -c -o $@ $<

$(BOARD_DIR)/guest/%.o: guest/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BOARD_DIR)/guest2.elf: $(GOBJS) guest/vm1/linker.ld $(RESOURCE_DIR)/layout.ld
	$(CC) $(CFLAGS) -nostdlib -Wl,--build-id=none -T $(RESOURCE_DIR)/layout.ld -T guest/vm1/linker.ld -o $@ $(GOBJS)

$(BOARD_DIR)/guest2.bin: $(BOARD_DIR)/guest2.elf | guest2.elf
	$(CROSS)objcopy -O binary $< $@

RT_CFLAGS := $(CFLAGS) $(BOARD_CFLAGS) -Irtos
RT_EL0 := rtos/user/rt_shell.o rtos/user/rt_init.o rtos/user/rt_admin.o \
          rtos/user/rt_rescue.o common/shell_core_rt.o rtos/user/ux_demos_core.o \
          rtos/user/ux_demos_posix.o rtos/user/ux_elf.o rtos/user/ux_svc_gov.o
RT_INPUTS := guest/drivers/virtio_blk_rt.o rtos/arch/arm64/start.o rtos/arch/arm64/vec.o rtos/kernel/rt_sched.o rtos/kernel/rt_task.o \
	rtos/mm/rt_mm0.o rtos/syscall/rt_syscall.o rtos/syscall/sys_proc.o rtos/syscall/sys_exec.o rtos/syscall/sys_demo.o rtos/syscall/sys_admin.o rtos/syscall/sys_mm.o \
	rtos/syscall/sys_ipc.o rtos/syscall/sys_fs.o rtos/syscall/sys_time.o \
          rtos/drivers/rt_uart.o $(RT_EL0) \
          rtos/kernel/rt_main.o rtos/arch/arm64/rt_fp.o \
          rtos/kernel/rt_sync.o rtos/ipc/rt_ipc.o rtos/kernel/rt_demo.o rtos/kernel/rt_timer.o \
          rtos/mm/rt_as.o rtos/ipc/rt_msg.o rtos/fs/rt_fsrv.o rtos/drivers/rt_tty.o rtos/fs/rt_ramfs.o rtos/fs/ramfs.o \
          rtos/kernel/rt_sig.o rtos/ipc/rt_shm.o rtos/ipc/rt_mq.o rtos/ipc/rt_pipe.o rtos/drivers/rt_blk.o \
          rtos/kernel/rt_thr.o rtos/drivers/rt_rng.o rtos/fs/rt_procfs.o rtos/diag/rt_slog.o rtos/kernel/rt_part.o rtos/diag/rt_crash.o rtos/ipc/rt_xvm.o \
          rtos/diag/rt_log_be.o rtos/diag/rt_ham.o rtos/net/rt_sock.o rtos/net/rt_udp.o common/elog_core_rt.o
RTOBJS := $(addprefix $(BOARD_DIR)/,$(RT_INPUTS))
$(RTOBJS): VERSION Makefile

# Keep demo rebuilds explicit so a clean build can use the shipped binaries
# without fetching user libraries.
RAMFS_ALLOWLIST ?=
RAMFS_DEMO_BINS := tools/ramfs/bin/jsontest tools/ramfs/bin/ztest \
                   tools/ramfs/bin/cyclictest tools/ramfs/bin/coreparse
RAMFS_SHIPPED_BINS := tools/ramfs/bin/hello tools/ramfs/bin/beat \
                      tools/ramfs/bin/initmark tools/ramfs/bin/pt \
                      tools/ramfs/bin/sockdemo
# Management tools use the base compiler only. Release images have an explicit allowlist.
RAMFS_TOOLS := tools/ramfs/bin/rtctl tools/ramfs/bin/rttest
$(RAMFS_TOOLS): tools/ramfs/bin/%: userland/%/main.c userland/start.S \
                              userland/include/rt-args.h userland/include/rt-tool.h userland/include/rt-admin.h \
                              common/rt_admin.h common/rt_tool_abi.h userland/linker.lds Makefile
	$(CC) $(filter-out -MMD -MP -g -Ihypervisor -Iguest/include,$(CFLAGS)) -Iuserland/include -nostdlib -static \
		-Wl,--build-id=none,-z,max-page-size=0x1000 -T userland/linker.lds \
		-o $@ $(filter %.c %.S,$^)

tools/ramfs/bin/rttest: common/shell_demos.def common/managed_tests.def

# Compare deterministic output to cover removals and allowlist switches.
# Only explicitly requested demo builds may update the shipped binaries.
$(BOARD_DIR)/ramfs.cpio: tools/image/gen_ramfs.py tools/image/cpio_newc.py $(RAMFS_ALLOWLIST) FORCE \
                 $(if $(strip $(RAMFS_ALLOWLIST)),,$(RAMFS_TOOLS))
	@mkdir -p $(@D)
	@set -e; tmp=$@.$$$$; trap 'rm -f "$$tmp"' EXIT; \
	python3 $< $(if $(RAMFS_ALLOWLIST),--allowlist $(RAMFS_ALLOWLIST)) tools/ramfs "$$tmp"; \
	cmp -s "$$tmp" $@ || mv -f "$$tmp" $@

$(BOARD_DIR)/rtos/fs/ramfs.o: $(BOARD_DIR)/ramfs.cpio
# Keep the boot profile in sync even when reusing an existing build tree.
$(BOARD_DIR)/rtos/user/rt_init.o: $(BOARD_DIR)/vm0-profile.h
$(BOARD_DIR)/rtos/user/rt_init.o: private RT_CFLAGS += -include $(BOARD_DIR)/vm0-profile.h
$(BOARD_DIR)/vm0-profile.h: FORCE
	@mkdir -p $(@D)
	@echo '#define VM0_RECOVERY_IMAGE $(if $(filter tools/ramfs-release.allowlist,$(RAMFS_ALLOWLIST)),1,0)' > $@.tmp
	@cmp -s $@.tmp $@ && rm -f $@.tmp || mv -f $@.tmp $@
$(BOARD_DIR)/rtos/%.o: rtos/%.S
	@mkdir -p $(@D)
	$(CC) $(ASFLAGS) -DRAMFS_PATH=\"$(BOARD_DIR)/ramfs.cpio\" -MMD -MP -c -o $@ $<
$(BOARD_DIR)/rtos/%.o: rtos/%.c rtos/rtos.h
	@mkdir -p $(@D)
	$(CC) $(RT_CFLAGS) -c -o $@ $<

# Resolve the exact EL0 object selectors relative to this board's tree.
$(BOARD_DIR)/rtos.ld: rtos/linker.ld Makefile
	@mkdir -p $(@D)
	$(CC) -E -P -x c -undef '-DEL0(sections)=$(foreach obj,$(RT_EL0),$(obj)(sections))' $< -o $@

$(BOARD_DIR)/rtos.elf: $(RTOBJS) $(BOARD_DIR)/rtos.ld $(RESOURCE_DIR)/layout.ld
	cd $(BOARD_DIR) && $(CC) -nostdlib -Wl,--build-id=none,--no-warn-rwx-segments \
		-T $(abspath $(RESOURCE_DIR)/layout.ld) -T rtos.ld -o rtos.elf $(RT_INPUTS)
$(BOARD_DIR)/rtos.bin: $(BOARD_DIR)/rtos.elf | rtos.elf
	$(CROSS)objcopy -O binary $< $@

# Invalidate only the affected compilation or link steps. Keep timestamps
# stable across identical invocations, even when switching toolchains.
$(BOARD_DIR)/compile.flags: private export SETTINGS := $(CC) $(CROSS) $(CFLAGS) $(EL2_CFLAGS) $(RT_CFLAGS) $(ASFLAGS) $(BOARD_CFLAGS)
$(BOARD_DIR)/link.flags: private export SETTINGS := $(LDFLAGS)
$(BOARD_DIR)/compile.flags $(BOARD_DIR)/link.flags: FORCE
	@mkdir -p $(@D)
	@set -e; tmp=$@.$$$$; trap 'rm -f "$$tmp"' EXIT; \
	{ printf '%s\n' "$$SETTINGS"; $(CC) --version; } > "$$tmp"; \
	cmp -s "$$tmp" $@ || mv -f "$$tmp" $@

$(OBJS) $(GOBJS) $(RTOBJS): $(BOARD_DIR)/compile.flags
$(BOARD_DIR)/$(TARGET): $(BOARD_DIR)/link.flags
$(GOBJS) $(RTOBJS): Makefile
$(RTOBJS): $(RESOURCE_DIR)/resources.h


MUSLDIR ?= $(if $(ESHINE_MUSL_DIR),$(ESHINE_MUSL_DIR),\
            $(if $(MUSL_BUILD_DIR),$(MUSL_BUILD_DIR),$(ESHINE_WORK)/musl-build))
CJSONDIR ?= $(if $(ESHINE_CJSON_DIR),$(ESHINE_CJSON_DIR),\
             $(if $(CJSON_BUILD_DIR),$(CJSON_BUILD_DIR),$(ESHINE_WORK)/cjson-build))
ZLIBDIR ?= $(if $(ESHINE_ZLIB_DIR),$(ESHINE_ZLIB_DIR),\
            $(if $(ZLIB_BUILD_DIR),$(ZLIB_BUILD_DIR),$(ESHINE_WORK)/zlib-build))
LINK_MAP ?= 0
ifeq ($(LINK_MAP),1)
MAPFLAG = -Wl,-Map=$(ESHINE_WORK)/logs/$(notdir $@).map
else
MAPFLAG =
endif
EL0FLAGS := -Iuserland/include -Icommon -static -O2 -fno-asynchronous-unwind-tables \
	-isystem $(MUSLDIR)/inst/include \
	-specs $(MUSLDIR)/inst/lib/musl-gcc.specs \
	-T userland/linker.lds -Wl,-z,max-page-size=0x1000

vpath ramfs-%.c userland/demos userland/benchmarks

.PHONY: demos
demos: $(RAMFS_DEMO_BINS) $(RAMFS_SHIPPED_BINS)
	@mkdir -p "$(ESHINE_WORK)/logs"
	@sha256sum $(foreach bin,$^,$(wildcard userland/demos/ramfs-$(notdir $(bin)).c userland/benchmarks/ramfs-$(notdir $(bin)).c) $(bin)) \
		userland/linker.lds common/rt_tool_abi.h common/rt_core_abi.h userland/include/ramfs-common.h \
		> "$(ESHINE_WORK)/logs/ramfs-demos.sha256"
$(RAMFS_DEMO_BINS) $(RAMFS_SHIPPED_BINS): FORCE
$(BOARD_DIR)/ramfs.cpio: $(filter demos udp-demo,$(MAKECMDGOALS))

tools/ramfs/bin/initmark tools/ramfs/bin/pt: common/rt_tool_abi.h
tools/ramfs/bin/coreparse: common/rt_core_abi.h
tools/ramfs/bin/jsontest: private DEMO_INC := -I$(CJSONDIR)/include
tools/ramfs/bin/jsontest: private DEMO_LIB := $(CJSONDIR)/libcjson.a
tools/ramfs/bin/jsontest: $(CJSONDIR)/libcjson.a userland/include/ramfs-common.h
tools/ramfs/bin/ztest: private DEMO_INC := -I$(ZLIBDIR)/include
tools/ramfs/bin/ztest: private DEMO_LIB := $(ZLIBDIR)/libz.a
tools/ramfs/bin/ztest: $(ZLIBDIR)/libz.a userland/include/ramfs-common.h

$(RAMFS_DEMO_BINS) $(RAMFS_SHIPPED_BINS): tools/ramfs/bin/%: ramfs-%.c
	@$(if $(filter 1,$(LINK_MAP)),mkdir -p $(ESHINE_WORK)/logs)
	$(CROSS)gcc $(EL0FLAGS) $(MAPFLAG) $(DEMO_INC) -o $@ $(filter %.c,$^) $(DEMO_LIB) -lc

.PHONY: udp-demo
udp-demo: tools/ramfs/bin/udpdemo

tools/ramfs/bin/udpdemo: userland/demos/ramfs-udpdemo.c userland/linker.lds $(MUSLDIR)/inst/lib/musl-gcc.specs $(MUSLDIR)/inst/lib/libc.a Makefile
	@$(if $(filter 1,$(LINK_MAP)),mkdir -p $(ESHINE_WORK)/logs)
	$(CROSS)gcc $(EL0FLAGS) $(MAPFLAG) -Wall -Wextra -o $@ $< -lc

$(RAMFS_DEMO_BINS) $(RAMFS_SHIPPED_BINS): userland/linker.lds

.PHONY: all run verify verify-fast verify-heavy verify-all ci-smoke demos

-include $(OBJS:.o=.d) $(GOBJS:.o=.d) $(RTOBJS:.o=.d)

HOSTCC ?= cc
.PHONY: host-test host-cov
host-test host-cov: unit_dir = $(ESHINE_WORK)/$@
host-cov: unit_flags = --coverage
host-test host-cov: resources
	@mkdir -p "$(unit_dir)"
	@rm -f "$(unit_dir)"/*.gcda "$(unit_dir)"/*.gcno "$(unit_dir)"/test_*.o
	@set -e; for src in $(filter-out tests/unit/guest.c,$(wildcard tests/unit/*.c)); do \
		$(HOSTCC) -std=c11 -Wall -Wextra -Werror -I. -Ihypervisor -Icommon -Iguest/include -Irtos -I$(RESOURCE_DIR) -DESHINE_HOST_TEST $(unit_flags) -c "$$src" -o "$(unit_dir)/test_$$(basename "$$src" .c).o"; \
	done
	@$(HOSTCC) -std=c11 -Wall -Wextra -Werror -I. $(unit_flags) -c common/eshine_log_core.c -o "$(unit_dir)/log.o"
	@$(HOSTCC) -std=c11 -Wall -Wextra -Werror -Ihypervisor -Icommon -Iguest/include -I$(RESOURCE_DIR) -DESHINE_HOST_TEST $(unit_flags) -c hypervisor/arch/arm64/mm/stage2.c -o "$(unit_dir)/stage2.o"
	@$(HOSTCC) $(unit_flags) "$(unit_dir)"/test_*.o "$(unit_dir)/log.o" "$(unit_dir)/stage2.o" -o "$(unit_dir)/unit"
	@$(HOSTCC) -std=c11 -Wall -Wextra -Werror -Iguest/include $(unit_flags) tests/unit/guest.c -o "$(unit_dir)/guest"
	@"$(unit_dir)/unit"
	@"$(unit_dir)/guest"
	@$(if $(unit_flags),gcov -n "$(unit_dir)"/*.gcno,:)
endif # clean
endif # distclean
