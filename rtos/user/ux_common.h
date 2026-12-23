/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef UX_COMMON_H
#define UX_COMMON_H

#include "ux_internal.h"

#define RT_U_SECPROBE 0x186

int ux_streq(const char *a, const char *b);
int ux_starts(const char *s, const char *pfx);
void ux_put_dec(u64 v);
void ux_put_hex2(u8 v);
void ux_fd_dump(const char *path, const char *tag);

/* Core userland demos (ux_demos_core.c). */
void cmd_utest(void);
void cmd_forkdemo(void);
void cmd_mmapdemo(void);
void cmd_mmapflagsdemo(void);
void cmd_secprobe(void);
void cmd_exedemo(void);
void cmd_ipcdemo(void);
void cmd_pulsedemo(void);
void cmd_abortdemo(void);
void cmd_futexdemo(void);
void cmd_sigdemo(void);
void cmd_shmdemo(void);
void cmd_msgsegdemo(void);
void cmd_wrdemo(void);
void cmd_lsdemo(void);
void cmd_fblkdemo(void);
void cmd_sigqdemo(void);
void cmd_mqdemo(void);
void cmd_pipedemo(void);
void cmd_longdemo(void);
void cmd_atrandom(void);
void cmd_fddemo(void);
void cmd_capdemo(void);
void cmd_capdemo2(void);
void cmd_rlimitdemo(void);
void cmd_uiddemo(void);

/* POSIX/signal/timer/proc/slog demos (ux_demos_posix.c). */
void cmd_scheddemo(void);
void cmd_sigdemo2(void);
void cmd_siginfodemo(void);
void cmd_timerdemo(void);
void cmd_robustdemo(void);
void cmd_futexpidemo(void);
void cmd_pgiddemo(void);
void cmd_cloexecdemo(void);
void cmd_polldemo(void);
void cmd_mprtdemo(void);
void cmd_crashdemo(void);
void cmd_unamedemo(void);
void cmd_rngdemo(void);
void cmd_clockdemo(void);
void cmd_hrtimerdemo(void);
void cmd_procdemo(void);
void cmd_slogdemo(void);

#endif /* UX_COMMON_H */
