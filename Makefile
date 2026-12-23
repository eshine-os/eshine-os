# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
CROSS   ?= aarch64-linux-gnu-
CC      := $(CROSS)gcc

VERSION := $(shell cat VERSION 2>/dev/null || echo unknown)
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

QEMU_GOALS := run run-lite verify verify-fast verify-heavy verify-all ci-smoke container-verify
ifneq ($(BOARD),qemu_virt)
ifneq ($(filter $(QEMU_GOALS),$(MAKECMDGOALS)),)
$(error QEMU run and verification targets require BOARD=qemu_virt)
endif
endif

CFLAGS  := -ffreestanding -fno-builtin -fno-pie -fno-pic \
           -fno-stack-protector -fno-unwind-tables -fno-asynchronous-unwind-tables \
           -mgeneral-regs-only -mstrict-align -march=armv8-a -std=gnu11 -O2 -g \
           -DESHINE_VERSION_STR=\"$(VERSION)\" \
           -MMD -MP \
           -Wall -Wextra -Ihypervisor -Icommon -Iguest/include
ASFLAGS := -mgeneral-regs-only -march=armv8-a
LDFLAGS := -nostdlib -Wl,--build-id=none -T linker.ld

# Board-specific code and dependencies live together. Guests use a fixed IPA ABI.
EL2_DIR := build/$(BOARD)
EL2_CFLAGS := $(CFLAGS) -fno-omit-frame-pointer $(BOARD_CFLAGS)
# Sort by basename to keep link order independent of subsystem paths.
by_name = $(foreach f,$(sort $(notdir $(1))),$(filter %/$(f),$(1)))
DRIVERS := $(filter-out hypervisor/drivers/serial/pl011.c hypervisor/drivers/serial/uart8250.c,\
             $(call by_name,$(wildcard hypervisor/drivers/*.c hypervisor/drivers/*/*.c))) $(UART_SRC)
CSRCS := $(call by_name,$(wildcard hypervisor/kernel/*.c hypervisor/kernel/*/*.c)) $(DRIVERS) \
         $(wildcard hypervisor/arch/arm64/mm/*.c)
ASRCS := $(wildcard hypervisor/arch/arm64/*.S)
OBJS := $(addprefix $(EL2_DIR)/,$(CSRCS:.c=.o) $(ASRCS:.S=.o) common/elog_core_el2.o)

TARGET := eshine.elf

GOBJS := guest/vm1/start.o guest/vm1/vec.o guest/vm1/main1.o

all: $(TARGET) rtos.bin guest2.bin

ifeq ($(BOARD),rk3588)
ifneq ($(DTC),)
all: $(EL2_DIR)/eshine-rk3588.dtb check-rk3588-vm
.PHONY: check-rk3588-vm
check-rk3588-vm: tools/dtb/eshine-rk3588-vm.dts tools/dtb/eshine-vm.dtb tools/dtb/eshine-linux.dtb
	@mkdir -p $(EL2_DIR)
	$(DTC) -I dts -O dtb -o $(EL2_DIR)/eshine-rk3588-vm.dtb $<
	cmp $(EL2_DIR)/eshine-rk3588-vm.dtb tools/dtb/eshine-vm.dtb
endif
$(EL2_DIR)/eshine-rk3588.dtb: tools/dtb/eshine-rk3588.dts
	@mkdir -p $(@D)
	$(DTC) -I dts -O dtb -o $@ $<
endif

# Build separate objects because EL2 and the RTOS use different flags.
$(EL2_DIR)/common/elog_core_el2.o: common/eshine_log_core.c common/eshine_log.h
	@mkdir -p $(@D)
	$(CC) $(EL2_CFLAGS) -c -o $@ $<
common/elog_core_rt.o: common/eshine_log_core.c common/eshine_log.h
	$(CC) $(RT_CFLAGS) -c -o $@ $<

# Keep the public entry point valid even when switching back to an older ELF.
.PHONY: FORCE
FORCE:
$(TARGET): $(EL2_DIR)/$(TARGET) FORCE
	@cmp -s $< $@ || { cp $< $@.$$$$ && mv -f $@.$$$$ $@; }

$(EL2_DIR)/$(TARGET): $(OBJS) linker.ld
	$(CC) $(EL2_CFLAGS) $(LDFLAGS) -o $@ $(OBJS)

$(EL2_DIR)/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(EL2_CFLAGS) -c -o $@ $<

$(EL2_DIR)/%.o: %.S
	@mkdir -p $(@D)
	$(CC) $(ASFLAGS) $(BOARD_CFLAGS) -Ihypervisor -Iguest/include -MMD -MP -c -o $@ $<

%.o: %.S
	$(CC) $(ASFLAGS) -c -o $@ $<

# Recompile when the version embedded in the image changes.
$(OBJS): VERSION Makefile

# Dependency generation misses blobs included by the assembler.
tools/dtb/eshine-%.dtb: tools/dtb/eshine-%.dts
	@if command -v $(DTC) >/dev/null 2>&1; then \
	    $(DTC) -q -I dts -O dtb -o $@ $<; \
	else \
	    test -f $@ || { echo "ERROR: dtc missing and $@ absent" >&2; exit 1; }; \
	    echo "WARNING: dtc missing; using committed $@ (may be stale)" >&2; \
	    touch $@; \
	fi
$(EL2_DIR)/hypervisor/kernel/dtb.o: tools/dtb/eshine-vm.dtb tools/dtb/eshine-linux.dtb

# Repack the RTOS image after fetching BusyBox.
run: $(TARGET) rtos.bin guest2.bin
	@if ! scripts/bootstrap.sh --check >/dev/null 2>&1; then \
	    echo "== work root incomplete; scripts/bootstrap.sh --fetch =="; \
	    scripts/bootstrap.sh --fetch || exit 1; \
	    $(MAKE) rtos.bin || exit 1; \
	fi
	./scripts/run_qemu.sh

# Fast boot without fetching/building Linux 6.6 (EL2 Hypervisor + VM0 RTOS + VM1).
run-lite: $(TARGET) rtos.bin guest2.bin
	./scripts/run_qemu.sh

verify: $(TARGET) rtos.bin guest2.bin
	python3 tools/verify/gate_suite.py --suite green

verify-fast: $(TARGET) rtos.bin guest2.bin
	python3 tools/verify/gate_suite.py --suite smoke

verify-heavy: $(TARGET) rtos.bin guest2.bin
	python3 tools/verify/gate_suite.py --suite heavy

verify-all: $(TARGET) rtos.bin guest2.bin
	python3 tools/verify/gate_suite.py --suite all

ci-smoke: $(TARGET) rtos.bin guest2.bin
	CI_NO_BUILD=1 bash scripts/ci-smoke.sh

bootstrap:
	scripts/bootstrap.sh --all

check-isolation:
	scripts/check-host-independence.sh

container-build:
	scripts/container.sh build

container-verify:
	scripts/container.sh verify --suite smoke

guest/vm1/main1.o: guest/vm1/main.c guest/include/hvc.h guest/include/mmio.h guest/include/miniuart.h guest/include/gic.h guest/include/timer.h guest/include/virtio.h guest/include/fdt.h guest/include/xvm.h
	$(CC) $(CFLAGS) -DGUEST_ID=1 -c -o $@ $<

guest2.elf: $(GOBJS) guest/vm1/linker.ld
	$(CC) $(CFLAGS) -nostdlib -Wl,--build-id=none -T guest/vm1/linker.ld -o $@ $(GOBJS)

guest2.bin: guest2.elf
	$(CROSS)objcopy -O binary $< $@

RT_CFLAGS := $(CFLAGS) $(BOARD_CFLAGS) -Irtos
RTOBJS := rtos/arch/arm64/start.o rtos/arch/arm64/vec.o rtos/kernel/rt_sched.o rtos/kernel/rt_task.o \
	rtos/mm/rt_mm0.o rtos/syscall/rt_syscall.o rtos/syscall/sys_proc.o rtos/syscall/sys_exec.o rtos/syscall/sys_demo.o rtos/syscall/sys_mm.o \
	rtos/syscall/sys_ipc.o rtos/syscall/sys_fs.o rtos/syscall/sys_time.o \
          rtos/drivers/rt_uart.o rtos/user/rt_shell.o rtos/user/ux_demos_core.o rtos/user/ux_demos_posix.o rtos/user/ux_elf.o rtos/user/ux_svc_gov.o \
          rtos/kernel/rt_main.o rtos/arch/arm64/rt_fp.o \
          rtos/kernel/rt_sync.o rtos/ipc/rt_ipc.o rtos/kernel/rt_demo.o rtos/kernel/rt_timer.o \
          rtos/mm/rt_as.o rtos/ipc/rt_msg.o rtos/fs/rt_fsrv.o rtos/drivers/rt_tty.o rtos/fs/rt_ramfs.o rtos/fs/ramfs.o \
          rtos/kernel/rt_sig.o rtos/ipc/rt_shm.o rtos/ipc/rt_mq.o rtos/ipc/rt_pipe.o rtos/drivers/rt_blk.o \
          rtos/kernel/rt_thr.o rtos/drivers/rt_rng.o rtos/fs/rt_procfs.o rtos/diag/rt_slog.o rtos/kernel/rt_part.o rtos/diag/rt_crash.o rtos/ipc/rt_xvm.o \
          rtos/diag/rt_log_be.o rtos/diag/rt_ham.o rtos/net/rt_sock.o rtos/net/rt_udp.o common/elog_core_rt.o

# Keep demo rebuilds explicit so a clean build can use the shipped binaries
# without fetching user libraries.
RAMFS_ALLOWLIST ?=
RAMFS_DEMO_BINS := tools/ramfs/bin/jsontest tools/ramfs/bin/ztest \
                   tools/ramfs/bin/cyclictest tools/ramfs/bin/coreparse
# Shipped demos stay in RAMFS_INPUTS so editing a source rebuilds the binary
# and repacks the archive; a pristine checkout keeps the tracked binaries.
RAMFS_SHIPPED_BINS := tools/ramfs/bin/hello tools/ramfs/bin/beat \
                      tools/ramfs/bin/initmark tools/ramfs/bin/pt \
                      tools/ramfs/bin/sockdemo
RAMFS_INPUTS := $(filter-out $(RAMFS_DEMO_BINS),\
                  $(shell find tools/ramfs -type f 2>/dev/null))
rtos/ramfs.cpio: tools/gen_ramfs.py $(RAMFS_INPUTS) $(RAMFS_ALLOWLIST)
	python3 tools/gen_ramfs.py $(if $(RAMFS_ALLOWLIST),--allowlist $(RAMFS_ALLOWLIST)) tools/ramfs rtos/ramfs.cpio

rtos/arch/arm64/start.o: rtos/arch/arm64/start.S
	$(CC) $(ASFLAGS) -c -o $@ $<
rtos/arch/arm64/vec.o: rtos/arch/arm64/vec.S
	$(CC) $(ASFLAGS) -c -o $@ $<
rtos/fs/ramfs.o: rtos/fs/ramfs.S rtos/ramfs.cpio
	$(CC) $(ASFLAGS) -c -o $@ $<
rtos/%.o: rtos/%.c rtos/rtos.h
	$(CC) $(RT_CFLAGS) -c -o $@ $<
rtos.elf: $(RTOBJS) rtos/linker.ld
	$(CC) $(RT_CFLAGS) -nostdlib -Wl,--build-id=none,--no-warn-rwx-segments -T rtos/linker.ld -o $@ $(RTOBJS)
rtos.bin: rtos.elf
	$(CROSS)objcopy -O binary $< $@

$(GOBJS) $(RTOBJS): Makefile

clean:
	rm -f $(EL2_DIR)/eshine-rk3588-vm.dtb $(EL2_DIR)/eshine-rk3588.dtb $(EL2_DIR)/$(TARGET) $(OBJS) $(TARGET) $(OBJS:.o=.d) $(GOBJS) $(GOBJS:.o=.d) guest2.elf guest2.bin \
	       $(RTOBJS) $(RTOBJS:.o=.d) rtos.elf rtos.bin rtos/ramfs.cpio tools/ramfs/bin/udpdemo

ESHINE_WORK ?= $(CURDIR)/.work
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
EL0FLAGS := -Iuserland/include -static -O2 -fno-asynchronous-unwind-tables \
	-isystem $(MUSLDIR)/inst/include \
	-specs $(MUSLDIR)/inst/lib/musl-gcc.specs \
	-T userland/linker.lds -Wl,-z,max-page-size=0x1000

vpath ramfs-%.c userland/demos userland/benchmarks

.PHONY: demos
demos: $(RAMFS_DEMO_BINS) $(RAMFS_SHIPPED_BINS)
	@rm -f rtos/ramfs.cpio    # force repack with the freshly built demos

tools/ramfs/bin/jsontest: private DEMO_INC := -I$(CJSONDIR)/cJSON-1.7.18
tools/ramfs/bin/jsontest: private DEMO_LIB := $(CJSONDIR)/libcjson.a
tools/ramfs/bin/jsontest: $(CJSONDIR)/libcjson.a userland/include/ramfs-common.h
tools/ramfs/bin/ztest: private DEMO_INC := -I$(ZLIBDIR)/zlib-1.3.1
tools/ramfs/bin/ztest: private DEMO_LIB := $(ZLIBDIR)/libz.a
tools/ramfs/bin/ztest: $(ZLIBDIR)/libz.a userland/include/ramfs-common.h

$(RAMFS_DEMO_BINS) $(RAMFS_SHIPPED_BINS): tools/ramfs/bin/%: ramfs-%.c
	@$(if $(filter 1,$(LINK_MAP)),mkdir -p $(ESHINE_WORK)/logs)
	$(CROSS)gcc $(EL0FLAGS) $(MAPFLAG) $(DEMO_INC) -o $@ $(filter %.c,$^) $(DEMO_LIB) -lc

.PHONY: udp-demo
udp-demo: tools/ramfs/bin/udpdemo

tools/ramfs/bin/udpdemo: userland/demos/ramfs-udpdemo.c userland/linker.lds
	@$(if $(filter 1,$(LINK_MAP)),mkdir -p $(ESHINE_WORK)/logs)
	$(CROSS)gcc $(EL0FLAGS) $(MAPFLAG) -Wall -Wextra -o $@ $< -lc

$(RAMFS_DEMO_BINS) $(RAMFS_SHIPPED_BINS): userland/linker.lds

.PHONY: all run verify verify-fast verify-heavy verify-all ci-smoke clean demos

-include $(OBJS:.o=.d) $(GOBJS:.o=.d) $(RTOBJS:.o=.d)

HOSTCC ?= cc
.PHONY: host-test host-cov
host-test host-cov: unit_dir = $(ESHINE_WORK)/$@
host-cov: unit_flags = --coverage
host-test host-cov:
	@mkdir -p "$(unit_dir)"
	@$(HOSTCC) -std=c11 -Wall -Wextra -Werror -I. $(unit_flags) -c tests/unit/main.c -o "$(unit_dir)/unit.o"
	@$(HOSTCC) -std=c11 -Wall -Wextra -Werror -I. $(unit_flags) -c common/eshine_log_core.c -o "$(unit_dir)/log.o"
	@$(HOSTCC) $(unit_flags) "$(unit_dir)/unit.o" "$(unit_dir)/log.o" -o "$(unit_dir)/unit"
	@$(if $(unit_flags),rm -f "$(unit_dir)/unit.gcda" "$(unit_dir)/log.gcda",:)
	@"$(unit_dir)/unit"
	@$(if $(unit_flags),gcov -n "$(unit_dir)/unit.gcno" "$(unit_dir)/log.gcno",:)
