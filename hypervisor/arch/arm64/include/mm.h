/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_MM_H
#define ESHINE_MM_H

#include "kernel/include/types.h"

/* VTCR_EL2: TG0=4KB(0b00) | SH0=IS(0b11) | ORGN0=WB | IRGN0=WB | SL0=L1(0b01)
 *           | PS=40bit(0b010) | T0SZ=32 */
#define VTCR_VALUE  (0x2UL<<16 | 0x1UL<<6 | 0x3UL<<12 | 0x3UL<<10 | 0x3UL<<8 | 32UL)

/* stage-2 描述符 MemAttr 编码(ARM DDI 0487) */
#define S2_ATTR_NORMAL   0xFUL   /* S1 关时按 Normal WB 处理 */
#define S2_ATTR_DEVICE   0x1UL   /* nGnRE */
/* 第六站:仿真设备标志——不进 stage-2 映射,访问即 data abort 陷阱,
 * 由 kernel/mmio.c 按 IPA 窗口分发(值取非 attr 域,防误编码) */
#define S2_ATTR_EMULATED 0xDEUL

/* ---- 27.04 第二站:per-VM stage-2(类型在 mm.h,避免 vm.h↔mm.h 循环) ---- */

/* VM 内存区:2MB block 粒度,RAM 段(IPA 1-2GB)内 */
struct mem_region { u64 ipa, pa, size, attr; };
/* VM 设备页:4KB 粒度,设备段(IPA 0-1GB)内,构建时强制 XN。
 * dev = 仿真设备类型(第九站设备表化:窗口命中后按此分发) */
struct vm_device  { u64 ipa, pa, size, attr, dev; };

/* per-VM stage-2 全套表;topology 与第一站一致:
 *   pgd[0] -> l2_dev(设备段 L2)   pgd[1] -> l2_ram(RAM 段 L2)
 *   l3_dev 由首个设备页的 l2 表项指向(共享)
 * 每张表独立 4KB 对齐页 — DSC_TABLE 掩码砍低 12 位,任何表
 * 不落 4KB 边界都会被指错(gdb 实测:未对齐时 l2_dev 指针折回 pgd 页首)。 */
struct vm_space {
    u64 pgd[512]    __attribute__((aligned(4096)));  /* T0SZ=32 → 仅前 4 项有效 */
    u64 l2_dev[512] __attribute__((aligned(4096)));
    u64 l2_ram[512] __attribute__((aligned(4096)));
    u64 l3_dev[512] __attribute__((aligned(4096)));
    u64 vttbr;                                      /* pgd | vmid<<48 */
};

/* 运行时窗开关，IPA 必须在 RAM 段内且 2MB 对齐。 */
int stage2_window_toggle(struct vm_space *sp, const struct mem_region *window,
                         int on);
/* 从配置构建 per-VM 表;配置越界/不对齐返回 -1(调用方礼貌拒绝) */
int stage2_build(struct vm_space *sp, u64 vmid,
                 const struct mem_region *mem, u32 n_mem,
                 const struct vm_device *dev, u32 n_dev);

/* ---- EL2 Stage-1 MMU (39-bit VA, 4KB granule, W^X) ---- */
#define EL2_MAIR_NORMAL_WBWA   0xFFUL
#define EL2_MAIR_DEVICE_nGnRnE 0x00UL
#define EL2_MAIR_VALUE         ((EL2_MAIR_NORMAL_WBWA << 0) | \
                                (EL2_MAIR_DEVICE_nGnRnE << 8))

#define EL2_TCR_T0SZ           25UL           /* 39-bit VA, L1 start */
#define EL2_TCR_IRGN0_WBWA     (1UL << 8)     /* 0b01 */
#define EL2_TCR_ORGN0_WBWA     (1UL << 10)    /* 0b01 */
#define EL2_TCR_SH0_IS         (3UL << 12)    /* 0b11 Inner Shareable */
#define EL2_TCR_TG0_4K         (0UL << 14)    /* 0b00 4KB */
#define EL2_TCR_PS_40BIT       (2UL << 16)    /* 0b010 40-bit PA */
#define EL2_TCR_RES1           ((1UL << 23) | (1UL << 31))
#define EL2_TCR_VALUE          (EL2_TCR_RES1 | EL2_TCR_PS_40BIT | \
                                EL2_TCR_TG0_4K | EL2_TCR_SH0_IS | \
                                EL2_TCR_ORGN0_WBWA | EL2_TCR_IRGN0_WBWA | \
                                EL2_TCR_T0SZ)

#define EL2_S1_ATTR_NORMAL     (0UL << 2)
#define EL2_S1_ATTR_DEVICE     (1UL << 2)
#define EL2_S1_AP_RW           (0UL << 6)     /* AP[2]=0: EL2 RW */
#define EL2_S1_AP_RO           (2UL << 6)     /* AP[2]=1: EL2 RO */
#define EL2_S1_SH_INNER        (3UL << 8)
#define EL2_S1_AF              (1UL << 10)
#define EL2_S1_XN              (1UL << 54)    /* EL2 E2H=0 XN bit */

#define EL2_SCTLR_M            (1UL << 0)
#define EL2_SCTLR_A            (1UL << 1)
#define EL2_SCTLR_C            (1UL << 2)
#define EL2_SCTLR_I            (1UL << 12)
#define EL2_SCTLR_WXN          (1UL << 19)

void el2_mmu_init(void);
u64 el2_mmu_walk(u64 va);
void el2_mmu_dump(void);

#endif /* ESHINE_MM_H */
