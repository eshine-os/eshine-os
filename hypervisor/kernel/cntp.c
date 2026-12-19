/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include <stdint.h>

#include "kernel/include/cntp.h"
#include "kernel/include/console.h"
#include "kernel/include/util.h"
#include "kernel/include/vcpu.h"
#include "kernel/include/vm.h"

/*
 * Per-vCPU controlled virtualization of EL1 physical timer registers
 * (CNTP_TVAL_EL0, CNTP_CTL_EL0, CNTP_CVAL_EL0).
 *
 * Host CNTHCTL_EL2 keeps EL1PCTEN=1 (CNTPCT_EL0 readable without trapping)
 * and EL1PCEN=0 (CNTP_*_EL0 traps to EL2 with EC=0x18). Emulation never
 * writes hardware CNTP_*_EL0 or CNTV_*_EL0, preventing physical timer
 * leakage and isolating guest virtual timers (CNTV).
 */
#define CNTP_CTL_ENABLE  (1UL << 0)
#define CNTP_CTL_IMASK   (1UL << 1)
#define CNTP_CTL_ISTATUS (1UL << 2)
#define CNTP_CTL_RW_MASK (CNTP_CTL_ENABLE | CNTP_CTL_IMASK)

static inline u64 cntp_now(void)
{
    u64 now;

    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(now));
    return now;
}

bool cntp_sysreg_handle(struct vcpu *v, u32 iss)
{
    u32 op0 = (iss >> 20) & 0x3u;
    u32 op2 = (iss >> 17) & 0x7u;
    u32 op1 = (iss >> 14) & 0x7u;
    u32 crn = (iss >> 10) & 0xFu;
    u32 rt  = (iss >> 5) & 0x1Fu;
    u32 crm = (iss >> 1) & 0xFu;
    bool is_read = (iss & 1u) != 0u;
    u64 now;

    /* S3_3_C14_C2_{0,1,2}: CNTP_TVAL_EL0, CNTP_CTL_EL0, CNTP_CVAL_EL0 */
    if (op0 != 3u || op1 != 3u || crn != 14u || crm != 2u || op2 > 2u)
        return false;

    v->cntp_traps++;
    now = cntp_now();

    if (is_read) {
        u64 val = 0UL;

        if (op2 == 0u) {
            /* CNTP_TVAL_EL0: signed 32-bit countdown, upper 32 bits RES0. */
            val = (u64)(u32)(v->cntp_cval - now);
        } else if (op2 == 1u) {
            /* CNTP_CTL_EL0: RW bits [1:0], RO ISTATUS bit 2 when enabled. */
            val = v->cntp_ctl & CNTP_CTL_RW_MASK;
            if ((val & CNTP_CTL_ENABLE) != 0UL && now >= v->cntp_cval)
                val |= CNTP_CTL_ISTATUS;
        } else {
            /* CNTP_CVAL_EL0: 64-bit unsigned compare value. */
            val = v->cntp_cval;
        }
        if (rt != 31u)
            v->gprs[rt] = val;
    } else {
        u64 val = (rt == 31u) ? 0UL : v->gprs[rt];

        if (op2 == 0u) {
            int64_t tval = (int64_t)(int32_t)(u32)val;

            v->cntp_cval = now + (u64)tval;
        } else if (op2 == 1u) {
            v->cntp_ctl = val & CNTP_CTL_RW_MASK;
        } else {
            v->cntp_cval = val;
        }
    }
    return true;
}

void cntp_dump(void)
{
    u64 hw_cnthctl, hw_cntp_ctl;
    u32 id, vi;

    __asm__ volatile("mrs %0, cnthctl_el2" : "=r"(hw_cnthctl));
    __asm__ volatile("mrs %0, cntp_ctl_el0" : "=r"(hw_cntp_ctl));

    console_lock();
    console_puts("cntp: hw_cnthctl=0x");
    console_puthex(hw_cnthctl);
    console_puts(" hw_cntp_ctl=0x");
    console_puthex(hw_cntp_ctl);
    console_puts("\n");

    for (id = 0; id < ESHINE_MAX_VMS; id++) {
        u32 nvc = vm_vcpu_count(id);

        for (vi = 0; vi < nvc; vi++) {
            const struct vcpu *v = vm_vcpu_idx(id, vi);

            console_puts("  vm");
            util_putdec(id);
            console_puts(".v");
            util_putdec(vi);
            console_puts(": ctl=0x");
            console_puthex(v->cntp_ctl);
            console_puts(" cval=0x");
            console_puthex(v->cntp_cval);
            console_puts(" traps=");
            util_putdec(v->cntp_traps);
            console_puts("\n");
        }
    }
    console_unlock();
}
