/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "platform/platform.h"
.section .text.boot
.global _start

/* QEMU -M virt,virtualization=on -kernel: 入口在 EL2 */
_start:
    mrs     x0, CurrentEL
    and     x0, x0, #0xc
    cmp     x0, #0x8                    /* EL2 ? */
    bne     1f                          /* 非 EL2:原地 wfi 停车 */

    /* 站十八D:非 boot 核门——防"全体进进口"形态下次核重跑 CPU0
     * 的 boot(bss 再清/栈互踩)。实测 QEMU virt 次核上电即 PSCI
     * off,此门是防御性收敛。 */
    mrs     x0, mpidr_el1    /* EL2 可读同值;mpidr_el2 名字 armv8-a GAS 不认 */
    ldr     x1, =0xff00ffffff           /* Aff3:Aff2:Aff1:Aff0 only */
    and     x0, x0, x1
    cbnz    x0, 1f
    msr     tpidr_el2, xzr              /* Host logical CPU index */

    msr     daifset, #0xf               /* 关全部中断(本周轮询模型) */

    /* 清 BSS */
    ldr     x0, =__bss_start
    ldr     x1, =__bss_end
2:  cmp     x0, x1
    b.hs    3f
    str     xzr, [x0], #8
    b       2b
3:
    /* 装载异常向量表 */
    ldr     x0, =el2_vector_table
    msr     vbar_el2, x0
    isb

    /* SP bank 规范(站十四修正):宿主 C 世界驻 SP_EL2(SPSel=1,与复位
     * 同值);SP_EL0 全 EL 共享,归还 guest——arm64 内核在 EL1 以它存
     * current(enter_from_kernel_mode 直读),宿主若借作栈,每次 eret
     * 都把 .stack 指针灌给 guest,首个碰 current 的点即塌(Linux 实测
     * 6M/秒向量自陷风暴;裸机客不读 SP_EL0,十三站无感)。 */
    msr     spsel, #1
    ldr     x0, =__stack_top
    mov     sp, x0

    b       main
1:  wfi
    b       1b

/* 站十八D:次核入口(PSCI CPU_ON 的 entry_point;QEMU 上电即置
 * EL2,与 CPU0 复位同级;x0=context_id)。栈/向量/泵逐步就位。 */
.global secondary_entry
secondary_entry:
    /* 站十九D:x0 = PSCI CPU_ON 的 context_id = 本核号(1/2);站二十
     * 扩 3;先珍藏(EL 检查要借 CurrentEL),栈按核分页:cpu n 驻
     * secondary_stack_top-(n-1)*0x1000(.secstack 三页)。 */
    mov     x9, x0
    mrs     x0, CurrentEL
    and     x0, x0, #0xc
    cmp     x0, #0x8
    bne     1b                          /* 理论不到:停车 */
    msr     daifset, #0xf
    sub     x1, x9, #1
    cmp     x1, #2
    b.hi    1b                          /* Only contexts 1..3 have stacks */
    mrs     x1, mpidr_el1
    ldr     x2, =0xff00ffffff
    and     x1, x1, x2
    cmp     x1, x9, lsl #PLAT_CPU_AFF_SHIFT
    b.ne    1b
    msr     tpidr_el2, x9
    msr     spsel, #1                   /* 宿主 C 世界驻 SP_EL2(站十四) */
    ldr     x0, =secondary_stack_top
    cmp     x9, #2
    b.eq    2f
    cmp     x9, #3
    b.eq    3f
    b       4f
2:  sub     x0, x0, #0x1000             /* CPU2:第二页 */
    b       4f
3:  sub     x0, x0, #0x2000             /* 站二十 CPU3:第三页(vm0.vcpu1 专泵) */
4:  mov     sp, x0
    mov     x0, x9                      /* 本核号 = secondary_main(cpu) */
    b       secondary_main
