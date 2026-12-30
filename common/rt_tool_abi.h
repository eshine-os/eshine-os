/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#ifndef RT_TOOL_ABI_H
#define RT_TOOL_ABI_H

#define ES_NR_write       64
#define ES_NR_hvc         513
#define ES_NR_demo        514
#define ES_NR_fdopen      550
#define ES_NR_fdclose     551
#define ES_NR_fdread      552
#define ES_NR_fdwrite     553
#define ES_NR_fdcreate    554
#define ES_NR_rlimit_self 583
#define ES_EINVAL            22
#define ES_ENOMEM            12
#define ES_ENOENT            2
#define ES_NR_admin_request 585
#define ES_EINTR             4
#define ES_EPERM             1

/* ES_NR_demo operation numbers. Keep existing positions stable. */
enum {
    RT_U_SELFTEST = 1, RT_U_PS, RT_U_SPAWN, RT_U_FP, RT_U_SEMDEMO,
    RT_U_MUTEXDEMO, RT_U_PIDEMO, RT_U_FPDUAL, RT_U_EVENTDEMO,
    RT_U_QUEUEDEMO, RT_U_SMPDEMO, RT_U_IPIDEMO, RT_U_FPSMP,
    RT_U_TMODEMO, RT_U_SWTDEMO, RT_U_IRQDEMO, RT_U_LOWDEMO,
    RT_U_STKDEMO, RT_U_STACKCHECK, RT_U_OVERFLOW, RT_U_FPSTAT,
    RT_U_HB, RT_U_SLEEP, RT_U_IPCDEMO, RT_U_PULSEDEMO, RT_U_ABORTDEMO,
    RT_U_LONGDEMO, RT_U_CALLTRACE,
    RT_U_FUPOKE,
    RT_U_APS, RT_U_MPART_ALLOC, RT_U_MPART_ATTACH, RT_U_MPART_FREE,
    RT_U_PARTS, RT_U_CRASHINFO, RT_U_XVM, RT_U_HEALTH,
    RT_U_LOGDEMO, RT_U_LOGLEVEL, RT_U_LOGMODS, RT_U_LOGDUMP,
    RT_U_LOGCTRL,
    RT_U_HAM_ADD, RT_U_HAM_BEAT, RT_U_HAM_LS,
    RT_U_DBGDEMO,
    RT_U_PSCIDEMO, RT_U_PSCIOFF, RT_U_PSCIRESET,
    RT_U_SMPSTAT,
    RT_U_HAM_ARM, RT_U_HAM_POLL, RT_U_HAM_EXIT,
    RT_U_TASK_PRIO,
};

#endif
