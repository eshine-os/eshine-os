/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"

#define RT_CRASH_MAX    2u
#define RT_CRASH_UWALK  4u

#define CR_U_LO 0x40200000ULL
#define CR_U_HI 0x40400000ULL
#define CR_M_LO 0x40C00000ULL
#define CR_M_HI 0x40E00000ULL

static int cr_in_user_window(u64 va)
{
    return (va >= CR_U_LO && va < CR_U_HI) ||
           (va >= CR_M_LO && va < CR_M_HI);
}

struct rt_crash {
    u32 used;
    u32 tick;
    int pid;
    char name[12];
    u64 esr, elr, far;
    u32 code;
    u64 x[7];
    u64 pc[RT_CRASH_UWALK];
    u32 nframes;
};

static struct rt_crash crash_ring[RT_CRASH_MAX];
static u32 crash_next;

static void crash_core_dump(struct rt_crash *c, u64 *frame);

static void crash_user_walk(struct rt_proc *p, u64 *frame,
                            struct rt_crash *c)
{
    u64 fp = frame[3 + 29];
    u32 n = 0;

    while (n < RT_CRASH_UWALK && cr_in_user_window(fp) &&
           rt_as_user_mapped(p, fp) && rt_as_user_mapped(p, fp + 8)) {
        u64 ret = *(u64 *)(void *)(fp + 8);
        u64 nxt = *(u64 *)(void *)fp;

        if (!cr_in_user_window(ret))
            break;
        c->pc[n++] = ret;
        if (nxt <= fp || nxt - fp > 0x10000)
            break;
        fp = nxt;
    }
    c->nframes = n;
}

void rt_crash_record(struct rt_proc *p, u64 *frame,
                     u64 esr, u64 elr, u64 far, u32 code)
{
    struct rt_crash *c = &crash_ring[crash_next % RT_CRASH_MAX];
    u32 i;

    crash_next++;
    c->used = 1;
    c->tick = (u32)rt_ticks;
    c->pid = p ? p->pid : -1;
    c->esr = esr;
    c->elr = elr;
    c->far = far;
    c->code = code;
    /* The padding after x0 shifts all subsequent registers. */
    c->x[0] = frame[2];
    for (i = 1; i < 6; i++)
        c->x[i] = frame[3 + i];
    c->x[6] = frame[3 + 29];
    for (i = 0; i < 12 && rt_cur->name[i]; i++)
        c->name[i] = rt_cur->name[i];
    c->name[i] = '\0';
    c->nframes = 0;
    crash_user_walk(p, frame, c);
    crash_core_dump(c, frame);
}

void rt_crash_show(void)
{
    u32 i, j;

    rt_puts_u64("crash: ", crash_next, " record(s), ring ");
    rt_puts_u64("", (u64)RT_CRASH_MAX, "\n");
    for (i = 0; i < RT_CRASH_MAX; i++) {
        struct rt_crash *c = &crash_ring[i];

        if (!c->used)
            continue;
        rt_puts_u64("crash[", i, "]: pid ");
        rt_puts_u64("", (u64)(u32)c->pid, " ");
        rt_puts(c->name);
        rt_puts_u64(" code ", c->code, " tick ");
        rt_puts_u64("", c->tick, "\n");
        if (c->far || c->esr) {
            rt_puts_hex("  esr 0x", c->esr, "");
            rt_puts_hex(" elr 0x", c->elr, "");
            rt_puts_hex(" far 0x", c->far, "\n");
        } else {
            rt_puts("  (signal path, no hw triple)\n");
        }
        for (j = 0; j < c->nframes; j++) {
            rt_puts_hex("  #", j, " pc=0x");
            rt_puts_hex("", c->pc[j], "\n");
        }
        rt_puts_u64("  x0 0x", c->x[0], "");
        rt_puts_u64(" x1 0x", c->x[1], "");
        rt_puts_u64(" x2 0x", c->x[2], "");
        rt_puts_u64(" x29 0x", c->x[6], "\n");
    }
}

u32 rt_crash_count(void)
{
    return crash_next;
}

#define CE_NT_PRSTATUS  1u
#define CE_NT_ESHINE    0x50000064u

/* Match the Linux AArch64 user_pt_regs layout. */
struct ce_gregset {
    u64 regs[31];
    u64 sp;
    u64 pc;
};

/* Match the AArch64 NT_PRSTATUS layout even for fields we leave zero. */
struct ce_prstatus {
    u32 si_signo, si_code, si_errno;
    u16 cursig;
    u16 pad0;
    u32 pid, ppid, pgrp, sid;
    u64 utime[2], stime[2], cutime[2], cstime[2];
    struct ce_gregset g;
    u32 fpvalid;
    u32 pad1;
};

struct ce_ext {
    u32 code;
    u32 tick;
    u64 esr, elr, far;
    u32 nframes;
    u32 pad2;
    u64 frame_pc[RT_CRASH_UWALK];
};

#define CE_EHDR_SZ   64u
#define CE_PHDR_SZ   56u
#define CE_HDR_SZ    (CE_EHDR_SZ + CE_PHDR_SZ)
#define CE_NOTE0_HDR (CE_HDR_SZ + 12u + 8u)
#define CE_NOTE1_OFF (CE_NOTE0_HDR + sizeof(struct ce_prstatus))
#define CE_TOTAL     (CE_NOTE1_OFF + 12u + 8u + sizeof(struct ce_ext))

static const u8 *crash_core_serialize(const struct rt_crash *c, u64 *frame,
                                      u64 sp, u32 *len)
{
    static u8 buf[CE_TOTAL];
    struct ce_prstatus *pr;
    struct ce_ext *ex;
    u32 i;

    fd_zero(buf, sizeof(buf));

    /* Emit a little-endian AArch64 ELF core header. */
    buf[0] = 0x7f; buf[1] = 'E'; buf[2] = 'L'; buf[3] = 'F';
    buf[4] = 2;
    buf[5] = 1;
    buf[6] = 1;
    buf[7] = 0;
    *(u16 *)(void *)(buf + 16) = 4;
    *(u16 *)(void *)(buf + 18) = 183;
    *(u32 *)(void *)(buf + 20) = 1;
    *(u64 *)(void *)(buf + 24) = CE_EHDR_SZ;
    *(u32 *)(void *)(buf + 52) = CE_EHDR_SZ;
    *(u16 *)(void *)(buf + 54) = CE_PHDR_SZ;
    *(u16 *)(void *)(buf + 56) = 1;

    *(u32 *)(void *)(buf + CE_EHDR_SZ) = 4;
    *(u64 *)(void *)(buf + CE_EHDR_SZ + 8) = CE_HDR_SZ;
    *(u64 *)(void *)(buf + CE_EHDR_SZ + 32) =
        (u64)(CE_TOTAL - CE_HDR_SZ);
    *(u64 *)(void *)(buf + CE_EHDR_SZ + 48) = 4;

    /* NT_PRSTATUS carries the saved register set. */
    *(u32 *)(void *)(buf + CE_HDR_SZ) = 5;
    *(u32 *)(void *)(buf + CE_HDR_SZ + 4) =
        (u32)sizeof(struct ce_prstatus);
    *(u32 *)(void *)(buf + CE_HDR_SZ + 8) = CE_NT_PRSTATUS;
    buf[CE_HDR_SZ + 12] = 'C'; buf[CE_HDR_SZ + 13] = 'O';
    buf[CE_HDR_SZ + 14] = 'R'; buf[CE_HDR_SZ + 15] = 'E';
    pr = (struct ce_prstatus *)(void *)(buf + CE_NOTE0_HDR);
    pr->si_signo = c->code & 127u;
    pr->cursig = (u16)(c->code & 127u);
    pr->pid = (u32)(u32)c->pid;
    for (i = 0; i < 31; i++)
        pr->g.regs[i] = i ? frame[3 + i] : frame[2];
    pr->g.sp = sp;
    pr->g.pc = c->elr;

    *(u32 *)(void *)(buf + CE_NOTE1_OFF) = 5;
    *(u32 *)(void *)(buf + CE_NOTE1_OFF + 4) =
        (u32)sizeof(struct ce_ext);
    *(u32 *)(void *)(buf + CE_NOTE1_OFF + 8) = CE_NT_ESHINE;
    buf[CE_NOTE1_OFF + 12] = 'C'; buf[CE_NOTE1_OFF + 13] = 'O';
    buf[CE_NOTE1_OFF + 14] = 'R'; buf[CE_NOTE1_OFF + 15] = 'E';
    ex = (struct ce_ext *)(void *)(buf + CE_NOTE1_OFF + 12 + 8);
    ex->code = c->code;
    ex->tick = c->tick;
    ex->esr = c->esr;
    ex->elr = c->elr;
    ex->far = c->far;
    ex->nframes = c->nframes;
    for (i = 0; i < RT_CRASH_UWALK; i++)
        ex->frame_pc[i] = c->pc[i];

    if (len)
        *len = CE_TOTAL;
    return buf;
}

static void crash_core_dump(struct rt_crash *c, u64 *frame)
{
    char path[22];
    u32 n = 0;
    u32 pid = (u32)c->pid;
    char digits[12];
    u32 d = 0;
    const u8 *core;
    u32 len = 0;

    do {
        digits[d++] = (char)('0' + (pid % 10u));
        pid /= 10u;
    } while (pid);
    path[n++] = '/'; path[n++] = 'v'; path[n++] = 'a'; path[n++] = 'r';
    path[n++] = '/';
    path[n++] = 'c'; path[n++] = 'o'; path[n++] = 'r'; path[n++] = 'e';
    path[n++] = '/';
    path[n++] = 'c'; path[n++] = 'o'; path[n++] = 'r'; path[n++] = 'e';
    path[n++] = '.';
    while (d)
        path[n++] = digits[--d];
    path[n] = '\0';

    core = crash_core_serialize(c, frame, rt_cur->usp, &len);
    if (rt_ramfs_core_store(path, core, len) == 0) {
        rt_puts("crash: core dumped ");
        rt_puts(path);
        rt_puts("\n");
    }
}
