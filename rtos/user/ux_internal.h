/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef UX_INTERNAL_H
#define UX_INTERNAL_H

/*
 * Private contract of the EL0 shell units (rt_init.c, rt_shell.c, ux_elf.c,
 * ux_svc_gov.c). All translation units live in the .user/.user.data
 * sections placed by rtos/linker.ld. Not a public API.
 */
#include "rtos.h"

#define UX_PROT_READ  1
#define UX_PROT_WRITE 2
#define UX_PROT_EXEC  4
#define UX_NR_MPROTECT 226
#define UX_ARGC_MAX   8u

/* Raw SVC wrappers; x3-x5 are inputs and must not be listed as clobbers. */
long ux_sys0(long nr);
long ux_sys1(long nr, long a);
long ux_sys2(long nr, long a, long b);
long ux_sys3(long nr, long a, long b, long c);
long ux_sys4(long nr, long a, long b, long c, long d);
long ux_sys6(long nr, long a, long b, long c, long d, long e, long f);

void ux_puts(const char *s);
int ux_split(char *args, char **argv, u32 max);
void ux_sleep_ticks(u32 ticks);

/* PID 1 owns the child records and wait operations. */
void init_poll(void);
void init_drain(void);
long init_wait_program(long pid);
void cmd_initrespawn(void);

/* ELF loader and exec face (ux_elf.c). */
void ux_exec(const char *path, int argc, char *const *argv, long probe);
long ux_spawn_exec(const char *path, int argc, char *const *argv);

/* services.json governance face (ux_svc_gov.c). */
void ux_svc_govern(int probe);

#endif /* UX_INTERNAL_H */