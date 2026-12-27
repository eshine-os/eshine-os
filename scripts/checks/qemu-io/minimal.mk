# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
.PHONY: minimal
minimal:
	mkdir -p build/qemu_virt/io-wrap
	cc -Wall -Wextra -Werror -Ihypervisor scripts/checks/qemu-io/ring.c -o build/qemu_virt/io-wrap/ring
	build/qemu_virt/io-wrap/ring
	@echo 'PASS: 400 queue steps, full/empty, delayed completion and errors'
	$(MAKE) -j4 BOARD=qemu_virt ESHINE_PROFILE=8c4g ESHINE_IO_TEST=1 ESHINE_IO_WRAP=1 build/qemu_virt/io-wrap/eshine.elf
	$(MAKE) -j4 BOARD=qemu_virt ESHINE_PROFILE=8c4g ESHINE_IO_LINUX=1 build/qemu_virt/io-linux/eshine.elf
