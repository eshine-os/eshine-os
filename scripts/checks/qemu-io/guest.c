/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include <stdint.h>

/* EL1h, MMU off. Interrupts masked so we can sample the virtual CPU
 * interface directly, including when the other guest owns a completion. */
void start(uint64_t bar, uint64_t n, uint64_t addr, uint64_t poll)
{
    volatile uint32_t *r = (void *)bar;
    volatile uint32_t *sq = (void *)(0x40010000 + n * 64);
    volatile uint32_t *cq = (void *)(0x40011000 + n * 16);
    uint64_t irq, status = 0;
    if (!poll) {
        if (!n) {
            /* Eight admin entries. Both guests use identical queue IOVAs. */
            r[9] = 0x70007;
            r[10] = 0x100000;
            r[11] = 0;
            r[12] = 0x101000;
            r[13] = 0;
            r[5] = 0x460001;
            while (!(r[7] & 1)) {
            }
        }
        /* Identify Controller with CID equal to the queue position. */
        sq[0] = 6 | (n << 16);
        sq[6] = addr;
        sq[8] = 0x102000;
        sq[10] = 1;
        __asm__ volatile("dsb sy" ::: "memory");
        r[1024] = n + 1; /* SQ tail doorbell */
        while (!(cq[3] & 0x10000)) {
        }
        status = cq[3];
        r[1025] = n + 1; /* CQ head doorbell */
    }
    irq = 1023;
    if (poll)
        __asm__ volatile("dsb sy; isb; mrs %0,icc_iar1_el1" : "=r"(irq));
    if (irq < 1020)
        __asm__ volatile("msr icc_eoir1_el1,%0; isb" ::"r"(irq));
    __asm__ volatile("mov x0,%0; mov x1,%1; hvc #2" ::"r"(status), "r"(irq) : "x0", "x1", "memory");
}
