/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_IO_H
#define ESHINE_IO_H
#include <stdbool.h>
#include "kernel/include/types.h"
#include "kernel/include/console.h"
#define REG32(a) (*(volatile u32 *)(u64)(a))
#define REG64(a) (*(volatile u64 *)(u64)(a))
#define VALID (1UL << 63)
#define SID(i) (16UL + 8UL * (i))
#define LPI(i) (8192UL + (i))
#define MSI 0x08090040UL
#define DATA(i) (0x200000UL + (i) * 0x10000UL)
#define QUEUE 0x100000UL
#define REQUIRE(x)                                                                                 \
    do {                                                                                           \
        if (!(x))                                                                                  \
            io_fail(__FILE__ " " #x, __LINE__);                                                    \
    } while (0)
static inline void barrier_io(void)
{
    __asm__ volatile("dsb sy" ::: "memory");
}
void io_fail(const char *why, u32 line) __attribute__((noreturn));
void io_test(void) __attribute__((noreturn));
void io_lpi(u64 id);
#ifdef ESHINE_IO_WRAP
void smmu_wrap_check(void);
void its_wrap_check(void);
#endif
void its_init(void);
void its_bind(u32 i, bool bind);
void smmu_init(void);
void smmu_bind(u32 i, u64 ram, bool data);
void smmu_detach(u32 i);
void smmu_check(u32 i, u64 fault);
#ifdef ESHINE_IO_LINUX
struct eshine_vm;
#define SPI(i) (80U + (i))
bool io_linux_frozen(u32 slot);
bool io_linux_swap(void);
u32 io_linux_device(u32 slot);
void io_linux_init(void);
void io_linux_add(struct eshine_vm *vm);
void io_linux_start(u32 i);
enum io_stop_result { IO_STOPPED, IO_DMA_FAULT, IO_DRAIN_FAILED, IO_FLR_FAILED };
enum io_stop_result io_linux_stop(u32 slot);
void smmu_collect(void);
void io_linux_fault(u32 function, u64 iova);
bool io_config(u32 i, u64 ipa, u64 iss, u64 *regs);
#endif
#endif
