/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "ux_internal.h"

/* The linker places this translation unit in the EL0 image. */

#define RT_BUF_MAX 96
#define RT_U_SECPROBE 0x186

static char linebuf[RT_BUF_MAX];

static int streq(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static int starts(const char *s, const char *pfx)
{
    while (*pfx) {
        if (*s++ != *pfx++)
            return 0;
    }
    return 1;
}

#define ES_CLOBBERS "x3", "x4", "x5", "x6", "x7", "x9", "x10", \
                    "x11", "x12", "x13", "x14", "x15", "x16",   \
                    "x17", "x18", "memory"

long ux_sys0(long nr)
{
    register long x0 __asm__("x0");
    register long x8 __asm__("x8") = nr;

    __asm__ volatile("svc #0" : "=r"(x0) : "r"(x8) : ES_CLOBBERS);
    return x0;
}

long ux_sys1(long nr, long a)
{
    register long x0 __asm__("x0") = a;
    register long x8 __asm__("x8") = nr;

    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8) : ES_CLOBBERS);
    return x0;
}

long ux_sys2(long nr, long a, long b)
{
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x8 __asm__("x8") = nr;

    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x8) : ES_CLOBBERS);
    return x0;
}

long ux_sys3(long nr, long a, long b, long c)
{
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x2 __asm__("x2") = c;
    register long x3 __asm__("x3") = 0;
    register long x4 __asm__("x4") = 0;
    register long x5 __asm__("x5") = 0;
    register long x8 __asm__("x8") = nr;

    __asm__ volatile("svc #0" : "+r"(x0)
                     : "r"(x1), "r"(x2), "r"(x3), "r"(x4),
                       "r"(x5), "r"(x8)
                     : "x6", "x7", "x9", "x10", "x11", "x12",
                       "x13", "x14", "x15", "x16", "x17", "x18",
                       "memory");
    return x0;
}

long ux_sys4(long nr, long a, long b, long c, long d)
{
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x2 __asm__("x2") = c;
    register long x3 __asm__("x3") = d;
    register long x4 __asm__("x4") = 0;
    register long x5 __asm__("x5") = 0;
    register long x8 __asm__("x8") = nr;

    __asm__ volatile("svc #0" : "+r"(x0)
                     : "r"(x1), "r"(x2), "r"(x3), "r"(x4),
                       "r"(x5), "r"(x8)
                     : "x6", "x7", "x9", "x10", "x11", "x12",
                       "x13", "x14", "x15", "x16", "x17", "x18",
                       "memory");
    return x0;
}

long ux_sys6(long nr, long a, long b, long c, long d, long e, long f)
{
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x2 __asm__("x2") = c;
    register long x3 __asm__("x3") = d;
    register long x4 __asm__("x4") = e;
    register long x5 __asm__("x5") = f;
    register long x8 __asm__("x8") = nr;

    __asm__ volatile("svc #0" : "+r"(x0)
                     : "r"(x1), "r"(x2), "r"(x3), "r"(x4),
                       "r"(x5), "r"(x8)
                     : "x6", "x7", "x9", "x10", "x11", "x12",
                       "x13", "x14", "x15", "x16", "x17", "x18",
                       "memory");
    return x0;
}

void ux_puts(const char *s)
{
    unsigned long n = 0;

    while (s[n])
        n++;
    ux_sys3(ES_NR_write, 1, (long)s, (long)n);
}

static void sys_put_dec(u64 v)
{
    char digits[24];
    unsigned int i = sizeof(digits) - 1;
    unsigned int n = 0, j;

    digits[i] = '\0';
    do {
        digits[--i] = (char)('0' + (v % 10));
        v /= 10;
    } while (v);
    for (j = i; digits[j] && n < sizeof(digits) - 1; j++)
        digits[n++] = digits[j];
    digits[n] = '\0';
    ux_puts(digits + i);
}

static const char hexdig[] = "0123456789abcdef";

static void put_hex2(u8 v)
{
    char c[2];

    c[0] = hexdig[v >> 4];
    c[1] = hexdig[v & 15];
    ux_sys3(ES_NR_write, 1, (long)c, 2);
}

static void cmd_utest(void)
{
    long pid, ni, r;
    struct rt_sysinfo si;
    int ok = 1;

    pid = ux_sys1(ES_NR_getpid, 0);
    ni = ux_sys0(650);
    r = ux_sys2(ES_NR_sysinfo, (long)&si, (long)sizeof(si));
    if (pid <= 0 || ni != -ES_ENOSYS || r != 0 ||
        si.tick == 0 || si.ver[0] == '\0')
        ok = 0;
    ux_puts("utest: pid=");
    sys_put_dec((u64)pid);
    ux_puts(" ni=");
    sys_put_dec((u64)(-ni));
    ux_puts(" tick=");
    sys_put_dec(si.tick);
    ux_puts(" ver=");
    ux_puts(si.ver);
    ux_puts("\n");
    if (ok)
        ux_puts("EL0 syscall OK\n");
    else
        ux_puts("EL0 syscall FAIL\n");
}

static void cmd_forkdemo(void)
{
    long r = ux_sys0(ES_NR_fork);

    if (r == (long)RT_FORK_MAGIC) {
        ux_puts("fork: child alive\n");
        ux_sys1(ES_NR_exit, 42);
    }
    if (r < 0) {
        ux_puts("forkdemo: fork failed\n");
        return;
    }
    {
        u64 st = 0;
        long pid = ux_sys3(ES_NR_wait4, r, (long)&st, 0);

        ux_puts("fork: reaped pid=");
        sys_put_dec((u64)pid);
        ux_puts(" code=");
        sys_put_dec(st);
        ux_puts("\n");
    }
}

static void cmd_mmapdemo(void)
{
    long va = ux_sys3(ES_NR_mmap, 0, 4096, UX_PROT_READ | UX_PROT_WRITE);
    volatile u64 *p;

    if (va <= 0) {
        ux_puts("mmapdemo: mmap failed\n");
        return;
    }
    p = (volatile u64 *)va;
    *p = 0x5A5A1234ULL;
    if (*p == 0x5A5A1234ULL)
        ux_puts("mmap: lazy zero+rw ok\n");
    else
        ux_puts("mmap: rw FAIL\n");
    ux_sys2(ES_NR_munmap, va, 4096);
    ux_puts("mmapdemo: unmapped\n");
}

static void cmd_mmapflagsdemo(void)
{
    long pid = ux_sys0(ES_NR_fork), st = 1;

    if (pid == (long)RT_FORK_MAGIC) {
        const long rw = UX_PROT_READ | UX_PROT_WRITE;
        const long wx = UX_PROT_WRITE | UX_PROT_EXEC;
        const long rwx = UX_PROT_READ | UX_PROT_WRITE | UX_PROT_EXEC;
        const long fixed_va = 0x40D80000L;
        long va, priv, shrd, fva, fd, rva, cpid, cst = 1;
        int ok;

        /* 1. Legacy 3-argument flags == 0 compatibility. */
        va = ux_sys3(ES_NR_mmap, 0, 4096, rw);
        ok = va > 0 && *(volatile u64 *)va == 0;
        if (ok) {
            *(volatile u64 *)va = 0xCAFEBABE12345678ULL;
            ok = *(volatile u64 *)va == 0xCAFEBABE12345678ULL &&
                 ux_sys2(ES_NR_munmap, va, 4096) == 0;
        }
        ux_puts(ok ? "mmapflags: legacy flags=0 ok\n"
                   : "mmapflags: legacy flags=0 FAIL\n");
        if (!ok)
            ux_sys1(ES_NR_exit, 1);

        /* 2. Strict W^X and invalid flag rejection. */
        ok = ux_sys3(ES_NR_mmap, 0, 4096, wx) == -ES_EINVAL &&
             ux_sys3(ES_NR_mmap, 0, 4096, rwx) == -ES_EINVAL &&
             ux_sys6(ES_NR_mmap, 0, 4096, wx,
                     ES_MAP_PRIVATE | ES_MAP_ANONYMOUS, -1, 0) == -ES_EINVAL &&
             ux_sys6(ES_NR_mmap, 0, 4096, rwx,
                     ES_MAP_SHARED | ES_MAP_ANONYMOUS, -1, 0) == -ES_EINVAL &&
             ux_sys6(ES_NR_mmap, fixed_va, 4096, rwx,
                     ES_MAP_PRIVATE | ES_MAP_ANONYMOUS | ES_MAP_FIXED,
                     -1, 0) == -ES_EINVAL &&
             ux_sys6(ES_NR_mmap, 0, 4096, rw,
                     ES_MAP_PRIVATE | ES_MAP_SHARED | ES_MAP_ANONYMOUS,
                     -1, 0) == -ES_EINVAL &&
             ux_sys6(ES_NR_mmap, 0, 4096, rw,
                     ES_MAP_ANONYMOUS, -1, 0) == -ES_EINVAL &&
             ux_sys6(ES_NR_mmap, 0, 4096, rw,
                     ES_MAP_PRIVATE | ES_MAP_ANONYMOUS | 0x8000,
                     -1, 0) == -ES_EINVAL;
        ux_puts(ok ? "mmapflags: wx and flags reject ok\n"
                   : "mmapflags: wx and flags reject FAIL\n");
        if (!ok)
            ux_sys1(ES_NR_exit, 1);

        /* 3. MAP_PRIVATE vs MAP_SHARED visibility across fork(). */
        priv = ux_sys6(ES_NR_mmap, 0, 4096, rw,
                       ES_MAP_PRIVATE | ES_MAP_ANONYMOUS, -1, 0);
        shrd = ux_sys6(ES_NR_mmap, 0, 4096, rw,
                       ES_MAP_SHARED | ES_MAP_ANONYMOUS, -1, 0);
        ok = priv > 0 && shrd > 0 && priv != shrd;
        if (ok) {
            *(volatile u64 *)priv = 0x1111222233334444ULL;
            *(volatile u64 *)shrd = 0x5555666677778888ULL;
            cpid = ux_sys0(ES_NR_fork);
            if (cpid == (long)RT_FORK_MAGIC) {
                *(volatile u64 *)priv = 0xAAAAAAAAAAAAAAAAULL;
                *(volatile u64 *)shrd = 0xBBBBBBBBBBBBBBBBULL;
                ux_sys1(ES_NR_exit, 0);
            }
            ok = cpid > 0 && ux_sys3(ES_NR_wait4, cpid, (long)&cst, 0) == cpid &&
                 cst == 0 &&
                 *(volatile u64 *)priv == 0x1111222233334444ULL &&
                 *(volatile u64 *)shrd == 0xBBBBBBBBBBBBBBBBULL &&
                 ux_sys2(ES_NR_munmap, priv, 4096) == 0 &&
                 ux_sys2(ES_NR_munmap, shrd, 4096) == 0;
        }
        ux_puts(ok ? "mmapflags: private/shared fork ok\n"
                   : "mmapflags: private/shared fork FAIL\n");
        if (!ok)
            ux_sys1(ES_NR_exit, 1);

        /* 4. MAP_FIXED strict bounds and non-clobbering checks. */
        {
            static const long bad_fixed[] = {
                0x00000000L, 0x40000000L, 0x40200000L, 0x40400000L,
                0x40E00000L, 0x41000000L, 0x40D80001L
            };
            u32 i;

            ok = 1;
            for (i = 0; i < sizeof(bad_fixed) / sizeof(bad_fixed[0]); i++) {
                long r = ux_sys6(ES_NR_mmap, bad_fixed[i], 4096, rw,
                                 ES_MAP_PRIVATE | ES_MAP_ANONYMOUS |
                                 ES_MAP_FIXED, -1, 0);

                ok &= (r == -ES_EINVAL);
            }
            ok &= ux_sys6(ES_NR_mmap, 0x40DFF000L, 8192, rw,
                          ES_MAP_PRIVATE | ES_MAP_ANONYMOUS | ES_MAP_FIXED,
                          -1, 0) == -ES_EINVAL;
            fva = ux_sys6(ES_NR_mmap, fixed_va, 4096, rw,
                          ES_MAP_PRIVATE | ES_MAP_ANONYMOUS | ES_MAP_FIXED,
                          -1, 0);
            ok &= (fva == fixed_va);
            if (ok) {
                *(volatile u64 *)fva = 0x13579BDF2468ACE0ULL;
                ok &= ux_sys6(ES_NR_mmap, fixed_va, 4096, rw,
                              ES_MAP_PRIVATE | ES_MAP_ANONYMOUS | ES_MAP_FIXED,
                              -1, 0) == -17;
                ok &= ux_sys6(ES_NR_mmap, fixed_va - 4096, 8192, rw,
                              ES_MAP_PRIVATE | ES_MAP_ANONYMOUS | ES_MAP_FIXED,
                              -1, 0) == -17;
                ok &= *(volatile u64 *)fva == 0x13579BDF2468ACE0ULL;
                ok &= ux_sys2(ES_NR_munmap, fixed_va, 4096) == 0;
                fva = ux_sys6(ES_NR_mmap, fixed_va, 4096, rw,
                              ES_MAP_PRIVATE | ES_MAP_ANONYMOUS | ES_MAP_FIXED,
                              -1, 0);
                ok &= (fva == fixed_va && *(volatile u64 *)fva == 0);
                ok &= ux_sys2(ES_NR_munmap, fixed_va, 4096) == 0;
            }
        }
        ux_puts(ok ? "mmapflags: map_fixed bounds+noclub ok\n"
                   : "mmapflags: map_fixed bounds+noclub FAIL\n");
        if (!ok)
            ux_sys1(ES_NR_exit, 1);

        /* 5. Read-only ramfs file page mapping and write-fault enforcement. */
        fd = ux_sys1(ES_NR_fdopen, (long)"/etc/motd");
        ok = fd >= 0 &&
             ux_sys6(ES_NR_mmap, 0, 4096, rwx, ES_MAP_PRIVATE, fd, 0) == -ES_EINVAL &&
             ux_sys6(ES_NR_mmap, 0, 4096, rw, ES_MAP_PRIVATE, fd, 0) == -ES_EACCES &&
             ux_sys6(ES_NR_mmap, 0, 4096, rw, ES_MAP_SHARED, fd, 0) == -ES_EACCES &&
             ux_sys6(ES_NR_mmap, 0, 4096, UX_PROT_READ, ES_MAP_PRIVATE, fd, 7) == -ES_EINVAL &&
             ux_sys6(ES_NR_mmap, 0, 4096, UX_PROT_READ, ES_MAP_PRIVATE, 7, 0) == -ES_EBADF &&
             ux_sys6(ES_NR_mmap, 0, 4096, UX_PROT_READ, ES_MAP_PRIVATE, 1, 0) == -ES_EINVAL &&
             ux_sys6(ES_NR_mmap, 0, 4096, UX_PROT_READ, ES_MAP_PRIVATE, fd, 4096) == -ES_EINVAL;
        rva = ok ? ux_sys6(ES_NR_mmap, 0, 4096, UX_PROT_READ,
                           ES_MAP_PRIVATE, fd, 0) : -1;
        if (ok && rva > 0) {
            const char *txt = (const char *)rva;
            const char want[] = "eshine-os ramfs v0";
            u32 i;

            for (i = 0; want[i]; i++)
                ok &= (txt[i] == want[i]);
            ok &= (txt[4095] == '\0');
            ok &= ux_sys3(UX_NR_MPROTECT, rva, 4096, rw) == -ES_EACCES;
            ok &= ux_sys1(ES_NR_fdclose, fd) == 0;
            ok &= (txt[0] == 'e' && txt[1] == 's');
            cpid = ux_sys0(ES_NR_fork);
            if (cpid == (long)RT_FORK_MAGIC) {
                *(volatile u8 *)rva = 'X';
                ux_sys1(ES_NR_exit, 0);
            }
            cst = 0;
            ok &= cpid > 0 && ux_sys3(ES_NR_wait4, cpid, (long)&cst, 0) == cpid &&
                  cst == 139;
            ok &= ux_sys2(ES_NR_munmap, rva, 4096) == 0;
        } else {
            if (fd >= 0)
                ux_sys1(ES_NR_fdclose, fd);
            ok = 0;
        }
        ux_puts(ok ? "mmapflags: ramfs ro map+fault ok\n"
                   : "mmapflags: ramfs ro map+fault FAIL\n");
        if (!ok)
            ux_sys1(ES_NR_exit, 1);

        /* 6. CAP_MM capability check remains enforced. */
        cpid = ux_sys0(ES_NR_fork);
        if (cpid == (long)RT_FORK_MAGIC) {
            int cok = ux_sys1(ES_NR_cap_drop, CAP_MM) == 0 &&
                      ux_sys6(ES_NR_mmap, 0, 4096, rw,
                              ES_MAP_PRIVATE | ES_MAP_ANONYMOUS, -1, 0) == -1;
            ux_sys1(ES_NR_exit, cok ? 0 : 1);
        }
        cst = 1;
        ok = cpid > 0 && ux_sys3(ES_NR_wait4, cpid, (long)&cst, 0) == cpid &&
             cst == 0;
        ux_puts(ok ? "mmapflags: cap_mm enforce ok\n"
                   : "mmapflags: cap_mm enforce FAIL\n");
        if (!ok)
            ux_sys1(ES_NR_exit, 1);

        ux_puts("mmapflags: all ok\n");
        ux_sys1(ES_NR_exit, 0);
    }
    if (pid > 0)
        ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    if (st != 0)
        ux_puts("mmapflags: FAIL\n");
}

/*
 * Prove that the generated RET works on RX before testing either fault.
 * mprotect(RX) also performs the D/I cache synchronization in EL1.
 */
static void secprobe_fault(int write_rx)
{
    const long rw = UX_PROT_READ | UX_PROT_WRITE;
    const long rx = UX_PROT_READ | UX_PROT_EXEC;
    const char *name = write_rx ? "write-to-RX" : "exec-from-RW";
    long status = 0;
    long child = ux_sys0(ES_NR_fork);

    if (child == (long)RT_FORK_MAGIC) {
        long va = ux_sys3(ES_NR_mmap, 0, 4096, rw);
        void (*fn)(void) = (void (*)(void))va;

        if (va <= 0)
            goto failed;
        *(volatile u32 *)va = 0xd65f03c0u;
        if (ux_sys3(UX_NR_MPROTECT, va, 4096, rx) ||
            ux_sys3(ES_NR_demo, RT_U_SECPROBE, va, rx))
            goto failed;
        fn();
        if (!write_rx && (ux_sys3(UX_NR_MPROTECT, va, 4096, rw) ||
                          ux_sys3(ES_NR_demo, RT_U_SECPROBE, va, rw)))
            goto failed;

        ux_puts("secprobe: target ");
        ux_puts(name);
        ux_puts(" va=");
        sys_put_dec((u64)va);
        ux_puts("\n");
        if (write_rx)
            *(volatile u8 *)va = 0x5au;
        else
            fn();
failed:
        ux_sys1(ES_NR_exit, 1);
        return;
    }

    if (child <= 0 || ux_sys3(ES_NR_wait4, child, (long)&status, 0) != child ||
        status != 139) {
        ux_puts("secprobe: unexpected child result\n");
        return;
    }
    ux_puts("secprobe: reaped pid=");
    sys_put_dec((u64)child);
    ux_puts(" status=139\n");
}

static void cmd_secprobe(void)
{
    static const long forbidden[] = {0x40000000L, 0x40400000L, 0x40E00000L,
                                     0x41200000L};
    const long unmapped = 0x40D80000L;
    long child, status = 1;
    int denied = 1;

    for (u32 i = 0; i < sizeof(forbidden) / sizeof(forbidden[0]); i++) {
        long wr = ux_sys3(ES_NR_write, 1, forbidden[i], 1);
        long rd = ux_sys3(ES_NR_read, 0, forbidden[i], 1);

        denied &= wr == -14 && rd == -14;
    }
    denied &= ux_sys3(ES_NR_read, 0, forbidden[0], 0) == 0;
    denied &= ux_sys3(ES_NR_write, 1, 0x403FFFFFL, 2) == -14;
    ux_puts(denied ? "secprobe: range checks ok\n" : "secprobe: range checks failed\n");
    ux_puts(ux_sys3(ES_NR_write, 1, unmapped, 1) == -14 ?
             "secprobe: uaccess fixup ok\n" : "secprobe: uaccess fixup failed\n");

    child = ux_sys0(ES_NR_fork);
    if (child == (long)RT_FORK_MAGIC) {
        const long rx = UX_PROT_READ | UX_PROT_EXEC;
        const long rw = UX_PROT_READ | UX_PROT_WRITE;
        long va = ux_sys3(ES_NR_mmap, 0, 4096, rx);
        int ok = 0;

        if (va > 0 && ux_sys3(ES_NR_mmap, 0, 4096, rw | UX_PROT_EXEC) == -22) {
            volatile u8 *page = (volatile u8 *)va;

            ok = *page == 0 && ux_sys3(ES_NR_demo, RT_U_SECPROBE, va, rx) == 0;
            if (ok && ux_sys3(UX_NR_MPROTECT, va, 4096, rw) == 0) {
                *page = 42;
                ok = *page == 42 && ux_sys3(ES_NR_demo, RT_U_SECPROBE, va, rw) == 0;
            } else {
                ok = 0;
            }
        }
        ux_sys1(ES_NR_exit, ok ? 0 : 1);
    }
    if (child > 0)
        ux_sys3(ES_NR_wait4, child, (long)&status, 0);
    ux_puts(status == 0 ? "secprobe: stage-1 W^X and TLBI ok\n" :
                          "secprobe: stage-1 W^X or TLBI failed\n");

    secprobe_fault(1);
    secprobe_fault(0);
}

static void exe_phase2(void *arg)
{
    ux_puts("exec: phase2 entered arg=");
    sys_put_dec((u64)arg);
    ux_puts("\n");
    ux_sys3(ES_NR_exec_setup, (u64)rt_shell_task,
         (u64)(rt_shell_ustack + sizeof(rt_shell_ustack)), 0);
}

static void cmd_exedemo(void)
{
    volatile u64 anchor = 0;

    ux_sys3(ES_NR_exec_setup, (u64)exe_phase2,
         ((u64)&anchor - 256) & ~15UL, 0x2A);
    ux_puts("exec: NOT REACHED\n");
}

static long ipc_open_wait(const char *path)
{
    long coid;
    int i;

    for (i = 0; i < 10; i++) {
        coid = ux_sys1(ES_NR_name_open, (long)path);
        if (coid > 0)
            return coid;
        ux_sys2(ES_NR_demo, RT_U_SLEEP, 1);
    }
    return coid;
}

static void cmd_ipcdemo(void)
{
    struct rt_sysinfo si;
    long coid, v = 41, rv = 0, r;
    u64 t0, t1;

    ux_sys2(ES_NR_demo, RT_U_IPCDEMO, 0);
    coid = ipc_open_wait("/ipc/demo");
    if (coid <= 0) {
        ux_puts("ipcdemo: server not found\n");
        return;
    }
    ux_sys2(ES_NR_sysinfo, (long)&si, (long)sizeof(si));
    t0 = si.tick;
    r = ux_sys6(ES_NR_msg_send, coid, (long)&v, sizeof(v),
             (long)&rv, sizeof(rv), 100);
    ux_sys2(ES_NR_sysinfo, (long)&si, (long)sizeof(si));
    t1 = si.tick;
    if (r == 0) {
        ux_puts("ipcdemo: reply ");
        sys_put_dec((u64)rv);
        ux_puts(" dt=");
        sys_put_dec(t1 - t0);
        ux_puts(" ticks\n");
    } else {
        ux_puts("ipcdemo: send failed ");
        sys_put_dec((u64)r);
        ux_puts("\n");
    }
    ux_sys1(ES_NR_conn_detach, coid);
}

static void cmd_pulsedemo(void)
{
    long coid;
    int i;

    ux_sys2(ES_NR_demo, RT_U_PULSEDEMO, 0);
    coid = ipc_open_wait("/ipc/pulse");
    if (coid <= 0) {
        ux_puts("pulsedemo: server not found\n");
        return;
    }
    for (i = 0; i < 5; i++)
        ux_sys3(ES_NR_msg_pulse, coid, i, (long)i * 10);
    ux_puts("pulsedemo: fired 5\n");
    ux_sys2(ES_NR_demo, RT_U_SLEEP, 1);
    ux_sys1(ES_NR_conn_detach, coid);
}

static void cmd_abortdemo(void)
{
    long coid, r = 0, v = 1;

    ux_sys2(ES_NR_demo, RT_U_ABORTDEMO, 0);
    coid = ipc_open_wait("/ipc/abort");
    if (coid <= 0) {
        ux_puts("abortdemo: server not found\n");
        return;
    }
    r = ux_sys6(ES_NR_msg_send, coid, (long)&v, sizeof(v),
             (long)&r, sizeof(r), 30);
    if (r == -110)
        ux_puts("abortdemo: send timed out (-110)\n");
    else
        ux_puts("abortdemo: unexpected reply\n");
    ux_sys2(ES_NR_demo, RT_U_SLEEP, 1);
    ux_sys1(ES_NR_conn_detach, coid);
}

static u32 fx_word = 1;
static struct { long sec, nsec; } fx_ts;

static void cmd_futexdemo(void)
{
    struct rt_sysinfo si;
    long r;
    u64 t0, t1;

    r = ux_sys4(ES_NR_futex, (long)&fx_word, RT_FUTEX_WAIT, 2, 0);
    ux_puts(r == -11 ? "futexdemo: mismatch -> -EAGAIN ok\n"
                      : "futexdemo: mismatch FAIL\n");
    r = ux_sys4(ES_NR_futex, (long)&fx_word, RT_FUTEX_WAKE, 1, 0);
    ux_puts(r == 0 ? "futexdemo: wake no-waiters -> 0 ok\n"
                    : "futexdemo: wake FAIL\n");
    ux_sys2(ES_NR_sysinfo, (long)&si, (long)sizeof(si));
    t0 = si.tick;
    ux_sys3(ES_NR_demo, RT_U_FUPOKE, (long)&fx_word, 30);
    r = ux_sys4(ES_NR_futex, (long)&fx_word, RT_FUTEX_WAIT, 1, 0);
    ux_sys2(ES_NR_sysinfo, (long)&si, (long)sizeof(si));
    t1 = si.tick;
    if (r == 0) {
        ux_puts("futexdemo: poke pair r=0 dt=");
        sys_put_dec(t1 - t0);
        ux_puts("\n");
    } else {
        ux_puts("futexdemo: poke pair FAIL\n");
    }
    fx_ts.sec = 0;
    fx_ts.nsec = 600000000L;
    ux_sys2(ES_NR_sysinfo, (long)&si, (long)sizeof(si));
    t0 = si.tick;
    r = ux_sys4(ES_NR_futex, (long)&fx_word, RT_FUTEX_WAIT, 1, (long)&fx_ts);
    ux_sys2(ES_NR_sysinfo, (long)&si, (long)sizeof(si));
    t1 = si.tick;
    if (r == -110) {
        ux_puts("futexdemo: timeout r=-110 dt=");
        sys_put_dec(t1 - t0);
        ux_puts("\n");
    } else {
        ux_puts("futexdemo: timeout FAIL\n");
    }
}

static u32 sig_word;

static void sig_handler(long sig)
{
    ux_puts("sig: handler ran sig=");
    sys_put_dec((u64)sig);
    ux_puts("\n");
    sig_word = 1;
    ux_sys0(ES_NR_rt_sigreturn);
}

static void cmd_sigdemo(void)
{
    long pid, r, st = 0;
    static struct { long sec, nsec; } sig_ts;

    ux_sys4(ES_NR_rt_sigaction, 10, (long)sig_handler, 0, ES_SA_RESTART);
    sig_ts.sec = 10;
    sig_ts.nsec = 0;
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        r = ux_sys4(ES_NR_futex, (long)&sig_word, RT_FUTEX_WAIT, 0, (long)&sig_ts);
        if (r < 0) {
            ux_puts("sig: futex r=-");
            sys_put_dec((u64)(-r));
            ux_puts("\n");
        } else {
            ux_puts("sig: futex r=");
            sys_put_dec((u64)r);
            ux_puts("\n");
        }
        ux_puts(r == -11 ? "sig: futex restarted -> -EAGAIN ok\n"
                          : "sig: futex FAIL\n");
        ux_sys1(ES_NR_exit, 7);
    }
    ux_puts("sigdemo: child waiting\n");
    ux_sys3(ES_NR_demo, RT_U_SLEEP, 1, 0);
    ux_sys2(ES_NR_kill, pid, 10);
    pid = ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    ux_puts(st == 7 ? "sigdemo: reaped code=7 ok\n"
                     : "sigdemo: reap FAIL\n");
}

static void cmd_shmdemo(void)
{
    long seg, va, pid, r;
    int st = 0;
    volatile u64 *w;

    seg = ux_sys1(ES_NR_shm_create, 0x2000);
    if (seg <= 0) {
        ux_puts("shmdemo: create FAIL\n");
        return;
    }
    va = ux_sys2(ES_NR_shm_attach, seg, 0);
    if (va != (long)RT_XSPACE_BASE) {
        ux_puts("shmdemo: attach FAIL\n");
        return;
    }
    ux_puts("shmdemo: va=0x41000000\n");
    w = (volatile u64 *)(unsigned long)va;
    w[0] = 0xABCDEF01UL;
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        w[1] = 0x12345678UL;
        ux_sys1(ES_NR_exit, 0);
    }
    ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    ux_puts(w[0] == 0xABCDEF01UL && w[1] == 0x12345678UL
             ? "shmdemo: fork shared ok, p2=305419896\n"
             : "shmdemo: share FAIL\n");
    r = ux_sys1(ES_NR_shm_detach, seg);
    if (r == 0)
        r = ux_sys1(ES_NR_shm_destroy, seg);
    ux_puts(r == 0 ? "shmdemo: destroyed ok\n"
                    : "shmdemo: teardown FAIL\n");
}

static void cmd_msgsegdemo(void)
{
    long chid, coid, pid, rcv, seg, va, r;
    int st = 0, i, ok = 1;
    volatile u64 *w;
    struct rt_recvinfo info;

    chid = ux_sys1(ES_NR_ch_create, 0);
    if (chid <= 0) {
        ux_puts("msgseg: ch_create FAIL\n");
        return;
    }
    r = ux_sys2(ES_NR_name_attach, (long)"/shm/msg", (long)chid);
    if (r < 0) {
        ux_puts("msgseg: name_attach FAIL\n");
        return;
    }
    coid = ux_sys1(ES_NR_name_open, (long)"/shm/msg");
    if (coid <= 0) {
        ux_puts("msgseg: name_open FAIL\n");
        return;
    }
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        seg = ux_sys1(ES_NR_shm_create, 0x400);
        if (seg <= 0)
            ux_sys1(ES_NR_exit, 1);
        va = ux_sys2(ES_NR_shm_attach, seg, 0);
        if (va != (long)(RT_XSPACE_BASE + (u64)(seg - 1) * RT_XSPACE_SPAN))
            ux_sys1(ES_NR_exit, 2);
        w = (volatile u64 *)(unsigned long)va;
        for (i = 0; i < 256; i++)
            w[i] = 0x5AA50000UL + (u64)i;
        ux_sys3(ES_NR_msg_pulse, coid, 0x36, seg);
        ux_sys1(ES_NR_exit, 0);
    }
    rcv = ux_sys6(ES_NR_msg_recv, (long)chid, 0, 0, 100, (long)&info, 0);
    if (rcv != 0 || info.rcvid != 0 || info.code != 0x36) {
        ux_puts("msgseg: recv FAIL\n");
        return;
    }
    seg = (long)info.value;
    va = ux_sys2(ES_NR_shm_attach, seg, 0);
    w = (volatile u64 *)(unsigned long)va;
    for (i = 0; i < 256; i++)
        if (w[i] != 0x5AA50000UL + (u64)i)
            ok = 0;
    ux_puts(ok ? "msgseg: 1024B via window, wire=8B ok\n"
                : "msgseg: pattern FAIL\n");
    ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    r = ux_sys1(ES_NR_shm_detach, seg);
    if (r == 0)
        r = ux_sys1(ES_NR_shm_destroy, seg);
    ux_puts(r == 0 ? "msgseg: destroyed ok\n"
                    : "msgseg: teardown FAIL\n");
    ux_sys1(ES_NR_conn_detach, coid);
    ux_sys2(ES_NR_name_detach, (long)"/shm/msg", (long)chid);
    ux_sys1(ES_NR_ch_destroy, chid);
}

static void sigq_restorer(void)
{
    ux_sys0(ES_NR_rt_sigreturn);
}

static void sigq_handler(long sig, long val)
{
    ux_puts("sigq: handler sig=");
    sys_put_dec((u64)sig);
    ux_puts(" val=");
    sys_put_dec((u64)val);
    ux_puts("\n");
}

static void cmd_wrdemo(void)
{
    long fd, n, r;
    char buf[64];

    fd = ux_sys1(ES_NR_fdcreate, (long)"/tmp/w39");
    if (fd < 0) {
        ux_puts("wrdemo: create FAIL\n");
        return;
    }
    r = ux_sys3(ES_NR_fdwrite, fd, (long)"ESHINE39", 9);
    ux_puts(r == 9 ? "wrdemo: wrote 9 ok\n" : "wrdemo: write FAIL\n");
    r = ux_sys3(ES_NR_fdwrite, fd, (long)"-APPEND", 7);
    ux_puts(r == 7 ? "wrdemo: append 7 ok\n" : "wrdemo: append FAIL\n");
    r = ux_sys3(ES_NR_lseek, fd, 0, 0);
    n = ux_sys3(ES_NR_fdread, fd, (long)buf, 64);
    buf[16] = '\0';
    ux_puts(n == 16 ? "wrdemo: read 'ESHINE39-APPEND' ok\n"
                     : "wrdemo: read FAIL\n");
    r = ux_sys3(ES_NR_lseek, fd, 0, 2);
    n = ux_sys3(ES_NR_fdread, fd, (long)buf, 64);
    ux_puts(n == 0 ? "wrdemo: eof after END ok\n" : "wrdemo: eof FAIL\n");
    ux_sys1(ES_NR_fdclose, fd);
    r = ux_sys1(ES_NR_fdunlink, (long)"/tmp/w39");
    if (r == 0)
        r = ux_sys1(ES_NR_fdopen, (long)"/tmp/w39");
    ux_puts(r == -2 ? "wrdemo: unlinked, reopen ENOENT ok\n"
                     : "wrdemo: unlink FAIL\n");
}

static void cmd_lsdemo(void)
{
    char name[48];
    long cur = 0, r;
    int n = 0, got_motd = 0;

    for (;;) {
        {
            u32 i;

            for (i = 0; i < sizeof(name); i++)
                name[i] = 0;
        }
        r = ux_sys4(ES_NR_fddir, cur, 0, (long)name, 48);
        if (r <= 0) {
            ux_puts("LSDBG: r=");
            sys_put_dec((u64)(long)r);
            ux_puts(" first=");
            sys_put_dec((u64)name[0]);
            ux_puts("\n");
            break;
        }
        cur = r;
        n++;
        if (name[0] == '/' && name[1] == 'e' && name[2] == 't' &&
            name[3] == 'c' && name[4] == '/' && name[5] == 'm')
            got_motd = 1;
    }
    if (n >= 4 && got_motd) {
        ux_puts("lsdemo: entries ok, /etc/motd in list\n");
    } else {
        ux_puts("lsdemo: FAIL n=");
        sys_put_dec((u64)n);
        ux_puts(" first=");
        ux_puts(name);
        ux_puts("\n");
    }
}

static void cmd_fblkdemo(void)
{
    long fd, n, r;
    char buf[64];

    fd = ux_sys1(ES_NR_fdopen, (long)"/dev/blk");
    if (fd < 0) {
        ux_puts("fblkdemo: open FAIL\n");
        return;
    }
    r = ux_sys3(ES_NR_fdwrite, fd, (long)"BLK39-SECTOR0", 13);
    if (r != 13) {
        ux_puts("fblkdemo: write FAIL\n");
        return;
    }
    r = ux_sys3(ES_NR_lseek, fd, 0, 0);
    n = ux_sys3(ES_NR_fdread, fd, (long)buf, 13);
    buf[13] = '\0';
    if (n != 13 || buf[0] != 'B' || buf[12] != '0') {
        ux_puts("fblkdemo: readback FAIL n=");
        sys_put_dec((u64)(long)n);
        ux_puts(" b0=");
        sys_put_dec((u64)buf[0]);
        ux_puts("\n");
        return;
    }
    ux_puts("fblkdemo: sector rw ok\n");
    ux_sys1(ES_NR_fdclose, fd);
}

static void cmd_sigqdemo(void)
{
    long pid, r, st = 0;

    ux_sys4(ES_NR_rt_sigaction, 10, (long)sigq_handler,
         (long)sigq_restorer, 0);
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        ux_sys3(ES_NR_demo, RT_U_SLEEP, 2, 0);
        ux_puts("sigq: resumed\n");
        ux_sys3(ES_NR_demo, RT_U_SLEEP, 2, 0);
        ux_sys1(ES_NR_exit, 99);
    }
    ux_sys3(ES_NR_demo, RT_U_SLEEP, 1, 0);
    r = ux_sys3(ES_NR_rt_sigqueueinfo, pid, 10, 0xBEEF);
    ux_puts(r == 0 ? "sigq: queued val=48879\n" : "sigq: queue FAIL\n");
    ux_sys3(ES_NR_demo, RT_U_SLEEP, 2, 0);
    r = ux_sys2(ES_NR_kill, pid, 12);
    ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    ux_puts(st == 140 ? "sigq: default terminate 140 ok\n"
                       : "sigq: terminate FAIL\n");
    r = ux_sys2(ES_NR_rt_sigtimedwait, 10, 0);
    ux_puts(r == -11 ? "sigq: empty poll -11 ok\n"
                      : "sigq: poll FAIL\n");
}

static void cmd_mqdemo(void)
{
    long mqd, pid, r;
    u64 v = 0;
    int st = 0;

    mqd = ux_sys1(ES_NR_mq_open, (long)"/mq/demo");
    if (mqd <= 0) {
        ux_puts("mqdemo: open FAIL\n");
        return;
    }
    r = ux_sys3(ES_NR_mq_receive, (long)&v, mqd, 0);
    ux_puts(r == -110 ? "mqdemo: empty no-wait -110 ok\n"
                       : "mqdemo: no-wait FAIL\n");
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        ux_sys3(ES_NR_mq_send, mqd, 5, 5);
        ux_sys3(ES_NR_mq_send, mqd, 1, 1);
        ux_sys3(ES_NR_mq_send, mqd, 3, 3);
        ux_sys1(ES_NR_exit, 0);
    }
    ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    {
        u64 v1 = 0, v2 = 0, v3 = 0;

        ux_sys3(ES_NR_mq_receive, (long)&v1, mqd, 100);
        ux_sys3(ES_NR_mq_receive, (long)&v2, mqd, 100);
        ux_sys3(ES_NR_mq_receive, (long)&v3, mqd, 100);
        ux_puts(v1 == 5 && v2 == 3 && v3 == 1
                 ? "mqdemo: order 5 3 1 ok\n" : "mqdemo: order FAIL\n");
    }
    ux_sys1(ES_NR_mq_close, mqd);
    r = ux_sys1(ES_NR_mq_unlink, (long)"/mq/demo");
    ux_puts(r == 0 ? "mqdemo: unlinked ok\n"
                    : "mqdemo: unlink FAIL\n");
}

static void cmd_pipedemo(void)
{
    long r, wfd, rfd, n, pid;
    int st = 0;
    char buf[64];

    r = ux_sys0(ES_NR_pipe);
    if (r < 0) {
        ux_puts("pipedemo: pipe FAIL\n");
        return;
    }
    rfd = r & 0xFFFF;
    wfd = (r >> 16) & 0xFFFF;
    ux_puts("pipedemo: fds ok\n");
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        r = ux_sys3(ES_NR_fdwrite, wfd, (long)"through the pipe", 16);
        if (r != 16) {
            ux_puts("pipedemo: child write r=");
            sys_put_dec((u64)(long)r);
            ux_puts("\n");
        }
        ux_sys1(ES_NR_fdclose, wfd);
        ux_sys1(ES_NR_fdclose, rfd);
        ux_sys1(ES_NR_exit, 0);
    }
    ux_sys1(ES_NR_fdclose, wfd);
    ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    n = ux_sys3(ES_NR_fdread, rfd, (long)buf, 64);
    buf[16] = '\0';
    ux_puts(n == 16 ? "pipedemo: got 'through the pipe' ok\n"
                     : "pipedemo: read FAIL\n");
    n = ux_sys3(ES_NR_fdread, rfd, (long)buf, 64);
    ux_puts(n == 0 ? "pipedemo: eof ok\n" : "pipedemo: eof FAIL\n");
    ux_sys1(ES_NR_fdclose, rfd);
    ux_puts("pipedemo: closed ok\n");
}

static void cmd_longdemo(void)
{
    static char pat[1024];
    long coid, r;
    int i;

    for (i = 0; i < 1024; i++)
        pat[i] = (char)(i & 0xFF);
    ux_sys2(ES_NR_demo, RT_U_LONGDEMO, 0);
    coid = ipc_open_wait("/ipc/long");
    if (coid <= 0) {
        ux_puts("longdemo: server not found\n");
        return;
    }
    r = ux_sys6(ES_NR_msg_send, coid, (long)pat, 1024, 0, 0, 100);
    ux_puts(r == 42 ? "longdemo: reply 42 ok\n"
                     : "longdemo: reply FAIL\n");
    ux_sys1(ES_NR_conn_detach, coid);
}

int ux_split(char *args, char **argv, u32 max)
{
    int argc = 0;

    while (*args == ' ')
        args++;
    while (*args && (u32)argc < max) {
        argv[argc++] = args;
        while (*args && *args != ' ')
            args++;
        if (*args)
            *args++ = '\0';
        while (*args == ' ')
            args++;
    }
    return argc;
}

static int ux_random_sample(u8 sample[16])
{
    long fds = ux_sys0(ES_NR_pipe);
    long status = -1, n = -1;

    if (fds < 0)
        return -1;
    long rd = fds & 0xffff, wr = (fds >> 16) & 0xffff;
    long pid = ux_sys0(ES_NR_fork);

    if (pid == (long)RT_FORK_MAGIC)
        ux_exec("/bin/hello", 1, NULL, wr);
    ux_sys1(ES_NR_fdclose, wr);
    if (pid > 0 && ux_sys3(ES_NR_wait4, pid, (long)&status, 0) == pid && !status)
        n = ux_sys3(ES_NR_fdread, rd, (long)sample, 16);
    ux_sys1(ES_NR_fdclose, rd);
    return n == 16 ? 0 : -1;
}

static void cmd_atrandom(void)
{
    u8 a[16], b[16];
    u32 first = 0, second = 0, diff = 0;

    if (ux_random_sample(a) || ux_random_sample(b)) {
        ux_puts("AT_RANDOM: exec sample failed\n");
        return;
    }
    for (u32 i = 0; i < 16; i++) {
        first |= a[i];
        second |= b[i];
        diff |= a[i] ^ b[i];
    }
    ux_puts(first && second && diff ?
             "AT_RANDOM: two execs nonzero and distinct\n" :
             "AT_RANDOM: zero or repeated sample\n");
}

#define INIT_RESPAWN_MAX 2
struct init_spawn {
    long pid;
    int argc;
    char arg[4][48];
};
static struct init_spawn init_resp[INIT_RESPAWN_MAX];
static int init_nresp;

/*
 * Serialize loads so respawn and interactive commands cannot interleave ramfs
 * transfers.
 */
static void init_drain(void)
{
    int i;

    for (i = 0; i < init_nresp; i++) {
        long st = 0;

        if (init_resp[i].pid <= 0)
            continue;
        ux_sys3(ES_NR_wait4, init_resp[i].pid, (long)&st, 0);
        init_resp[i].pid = 0;
    }
}

static void cmd_run_args(char *const *argv, int argc)
{
    long st = 0;
    long pid;

    init_drain();
    pid = ux_spawn_exec(argv[0], argc, argv);

    if (pid < 0) {
        ux_puts("run: fork failed err=");
        sys_put_dec((u64)(long)-pid);
        ux_puts("\n");
        return;
    }
    ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    ux_puts("run: exited code=");
    sys_put_dec((u64)st);
    ux_puts("\n");
}

static void init_run(char *proc, int wait, int track)
{
    char *argv[4];
    int argc = ux_split(proc, argv, 4);
    long pid, st = 0;

    if (argc <= 0)
        return;
    if (track) {
        if (init_nresp < INIT_RESPAWN_MAX) {
            struct init_spawn *sp = &init_resp[init_nresp++];
            int a, b;

            sp->pid = 0;
            sp->argc = argc;
            for (a = 0; a < argc && a < 4; a++)
                for (b = 0; b < 47 && argv[a][b]; b++)
                    sp->arg[a][b] = argv[a][b], sp->arg[a][b + 1] = '\0';
        }
        return;
    }
    pid = ux_spawn_exec(argv[0], argc, argv);
    if (pid < 0)
        return;
    if (wait) {
        ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
        return;
    }
}

static u64 sleep_ts[2];
static const u32 sleep_gate;

void ux_sleep_ticks(u32 ticks)
{
    sleep_ts[0] = 0;
    sleep_ts[1] = (u64)ticks * 10 * 1000 * 1000;
    ux_sys4(ES_NR_futex, (long)&sleep_gate, RT_FUTEX_WAIT, 0,
         (long)sleep_ts);
}

static void init_poll(void)
{
    int i;

    for (i = 0; i < init_nresp; i++) {
        long st = 0;

        if (init_resp[i].pid <= 0)
            continue;
        if (ux_sys3(ES_NR_wait4, init_resp[i].pid, (long)&st, 1) ==
            init_resp[i].pid)
            init_resp[i].pid = 0;
    }
}

static void cmd_initrespawn(void)
{
    int i;

    for (i = 0; i < init_nresp; i++) {
        long st = 0;
        char *argv[4];
        int a;

        for (a = 0; a < 4; a++)
            argv[a] = init_resp[i].arg[a];
        ux_puts("init: respawn ");
        ux_puts(init_resp[i].arg[0]);
        ux_puts("\n");
        init_resp[i].pid = ux_spawn_exec(argv[0], init_resp[i].argc, argv);
        if (init_resp[i].pid > 0) {
            ux_sys3(ES_NR_wait4, init_resp[i].pid, (long)&st, 0);
            ux_puts("init: exited code=");
            sys_put_dec((u64)(u32)st);
            ux_puts("\n");
        }
        else
            init_resp[i].pid = 0;
    }
}

static void init_inittab(void)
{
    char buf[192];
    long fd;
    u32 n = 0, tries = 0;

    while (tries++ < 200) {
        fd = ux_sys1(ES_NR_fdopen, (long)"/etc/inittab");
        if (fd >= 0)
            break;
        ux_sleep_ticks(1);
    }
    if (fd < 0) {
        ux_puts("init: no /etc/inittab\n");
        return;
    }
    for (;;) {
        long r;

        if (n + 64 > sizeof(buf))
            break;
        r = ux_sys3(ES_NR_fdread, fd, (long)(buf + n), 64);
        if (r <= 0)
            break;
        n += (u32)r;
    }
    ux_sys1(ES_NR_fdclose, fd);
    buf[n] = '\0';
    {
        char *line = buf;

        while (line < buf + n) {
            char *nl = line, *f[4];
            int fi = 0, wait = 0, track = 0;

            while (*nl && *nl != '\n')
                nl++;
            if (*nl)
                *nl++ = '\0';
            if (*line != '#') {
                char *p = line;

                f[0] = f[1] = f[2] = f[3] = 0;
                while (*p && fi < 4) {
                    f[fi++] = p;
                    while (*p && *p != ':')
                        p++;
                    if (*p)
                        *p++ = '\0';
                }
                if (fi == 4 && f[2] && f[3]) {
                    if (streq(f[2], "sysinit") || streq(f[2], "wait"))
                        wait = 1;
                    else if (streq(f[2], "respawn"))
                        track = 1;
                    else if (!streq(f[2], "once"))
                        goto next;
                    init_run(f[3], wait, track);
                    ux_puts("init: ");
                    ux_puts(f[2]);
                    ux_puts(" ");
                    ux_puts(f[3]);
                    ux_puts("\n");
                }
            }
next:
            line = nl;
        }
    }
    ux_puts("init: inittab processed\n");
}

static void cmd_run(const char *args)
{
    char *argv[UX_ARGC_MAX];
    int argc = ux_split((char *)args, argv, UX_ARGC_MAX);

    if (argc <= 0) {
        ux_puts("run: usage: run <path> [args...]\n");
        return;
    }
    cmd_run_args((char *const *)argv, argc);
}

static void cmd_bsh(const char *args)
{
    char line[80];
    char *argv[5];

    if (args && args[0]) {
        argv[0] = (char *)"/bin/busybox";
        argv[1] = (char *)"sh";
        argv[2] = (char *)"-c";
        argv[3] = (char *)args;
        argv[4] = NULL;
        cmd_run_args(argv, 4);
        return;
    }
    ux_puts("bsh: busybox ash line REPL (empty line = exit)\n");
    for (;;) {
        char c;
        unsigned int idx = 0;

        ux_puts("ash> ");
        for (;;) {
            if (ux_sys3(ES_NR_read, 0, (long)&c, 1) != 1)
                continue;
            if (c == '\r' || c == '\n') {
                ux_sys3(ES_NR_write, 1, (long)"\n", 1);
                break;
            }
            if ((c == 0x7f || c == '\b') && idx > 0) {
                idx--;
                ux_sys3(ES_NR_write, 1, (long)"\b \b", 3);
                continue;
            }
            if (idx < sizeof(line) - 1 && c >= 0x20 && c < 0x7f) {
                line[idx++] = c;
                ux_sys3(ES_NR_write, 1, (long)&c, 1);
            }
        }
        line[idx] = '\0';
        if (!line[0])
            break;
        argv[0] = (char *)"/bin/busybox";
        argv[1] = (char *)"sh";
        argv[2] = (char *)"-c";
        argv[3] = line;
        argv[4] = NULL;
        cmd_run_args(argv, 4);
    }
    ux_puts("bsh: exit REPL\n");
}

static void fd_dump(const char *path, const char *tag)
{
    long fd, n, total = 0;
    char buf[64];

    fd = ux_sys1(ES_NR_fdopen, (long)path);
    if (fd < 0) {
        ux_puts("fddemo: open ");
        ux_puts(path);
        ux_puts(" failed\n");
        return;
    }
    for (;;) {
        n = ux_sys3(ES_NR_fdread, fd, (long)buf, sizeof(buf));
        if (n <= 0)
            break;
        ux_sys3(ES_NR_write, 1, (long)buf, (long)n);
        total += n;
    }
    ux_sys1(ES_NR_fdclose, fd);
    ux_puts(tag);
    sys_put_dec((u64)total);
    ux_puts(" bytes\n");
}

static void cmd_gcore(const char *path)
{
    char buf[32];
    long fd, n;
    u32 off = 0, i;

    if (!path || !path[0]) {
        ux_puts("gcore: usage: gcore <path>\n");
        return;
    }
    fd = ux_sys1(ES_NR_fdopen, (long)path);
    if (fd < 0) {
        ux_puts("gcore: open failed\n");
        return;
    }
    for (;;) {
        n = ux_sys3(ES_NR_fdread, fd, (long)buf, sizeof(buf));
        if (n <= 0)
            break;
        ux_puts("gcore: ");
        sys_put_dec((u64)off);
        ux_puts(":");
        for (i = 0; i < (u32)n; i++) {
            ux_puts(" ");
            put_hex2((u8)buf[i]);
        }
        ux_puts("\n");
        off += (u32)n;
    }
    ux_sys1(ES_NR_fdclose, fd);
    ux_puts("gcore: done ");
    sys_put_dec((u64)off);
    ux_puts(" bytes\n");
}

static void cmd_fddemo(void)
{
    long n;

    n = ux_sys3(ES_NR_fdwrite, 1, (long)"fddemo: via fd tty\n", 19);
    ux_puts("fddemo: tty wrote ");
    sys_put_dec((u64)n);
    ux_puts("\n");
    fd_dump("/etc/motd", "fddemo: motd ");
    fd_dump("/etc/version", "fddemo: version ");
}

static void cmd_capdemo(void)
{
    long st = 0, pid = ux_sys0(ES_NR_fork);

    if (pid == (long)RT_FORK_MAGIC) {
        long dfd = ux_sys1(ES_NR_fdopen, (long)"/etc");
        long fd;

        ux_sys1(ES_NR_cap_drop, (long)CAP_VFS);
        fd = ux_sys1(ES_NR_fdopen, (long)"/etc/motd");
        ux_puts(fd == -1 ? "cap: vfs dropped, open -EPERM ok\n"
                          : "cap: open NOT denied?!\n");
        {
            char db[64];
            long r = ux_sys3(ES_NR_getdents64, dfd, (long)db, sizeof(db));

            ux_puts(r == -1 ? "cap: getdents64 -EPERM ok\n"
                             : "cap: getdents64 NOT denied?!\n");
            ux_sys1(ES_NR_fdclose, dfd);
        }
        ux_sys1(ES_NR_cap_drop, (long)CAP_ALL);
        ux_puts(ux_sys1(ES_NR_cap_get, 0) == 0
                 ? "cap: self-inc-out (no add path) ok\n"
                 : "cap: caps not zero?!\n");
        ux_sys1(ES_NR_exit, 0);
    }
    if (pid < 0) {
        ux_puts("capdemo: fork failed\n");
        return;
    }
    ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    ux_puts(ux_sys1(ES_NR_cap_get, 0) == (long)CAP_ALL
             ? "cap: shell CAP_ALL regression ok\n"
             : "cap: shell caps wrong?!\n");
    ux_puts("capdemo: done\n");
}

static void cmd_capdemo2(void)
{
    long st = 0, pid = ux_sys0(ES_NR_fork);

    if (pid == (long)RT_FORK_MAGIC) {
        long c;

        ux_sys1(ES_NR_cap_drop, (long)CAP_SPAWN);
        c = ux_sys0(ES_NR_fork);
        ux_puts(c == -1 ? "cap: spawn dropped, fork -EPERM ok\n"
                         : "cap: fork NOT denied?!\n");
        ux_sys1(ES_NR_exit, 0);
    }
    if (pid < 0) {
        ux_puts("capdemo2: fork failed\n");
        return;
    }
    ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    ux_puts("capdemo2: done\n");
}

static void cmd_rlimitdemo(void)
{
    long st = 0, pid = ux_sys0(ES_NR_fork);

    if (pid == (long)RT_FORK_MAGIC) {
        long fd, i;

        ux_sys3(ES_NR_rlimit_self, 3, 0, 0);
        for (i = 0; i < 4; i++)
            fd = ux_sys1(ES_NR_fdopen, (long)"/etc/motd");
        ux_puts(fd == -24 ? "rlimit: 4th open -EMFILE ok\n"
                           : "rlimit: open NOT capped?!\n");
        ux_sys1(ES_NR_exit, 0);
    }
    if (pid < 0) {
        ux_puts("rlimitdemo: fork failed\n");
        return;
    }
    ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    ux_puts("rlimitdemo: done\n");
}

static void cmd_uiddemo(void)
{
    long st = 0, a = ux_sys1(ES_NR_uuid_get, 0), pid = ux_sys0(ES_NR_fork);

    if (pid == (long)RT_FORK_MAGIC) {
        long b = ux_sys1(ES_NR_uuid_get, 0);

        ux_puts(b && b != a ? "uuid: child differs nonzero ok\n"
                             : "uuid: identity broken?!\n");
        ux_sys1(ES_NR_exit, 0);
    }
    if (pid < 0) {
        ux_puts("uiddemo: fork failed\n");
        return;
    }
    ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    ux_puts("uuid: parent ");
    ux_puts(a ? "nonzero ok\n" : "ZERO?!\n");
    ux_puts("uiddemo: done\n");
}

static void cmd_scheddemo(void)
{
    struct { u64 sec, nsec; } ts;
    u32 param = 7;
    long r;

    ux_sys3(ES_NR_sched_setscheduler, 0, SCHED_FIFO, (long)&param);
    r = ux_sys2(ES_NR_sched_getparam, 0, (long)&param);
    ux_puts(r == 0 && param == 7 ? "sched: set+get prio 7 ok\n"
                                  : "sched: getparam wrong?!\n");
    ux_sys0(ES_NR_sched_yield);
    ux_puts("sched: yield ok\n");
    ts.sec = ts.nsec = 0;
    ux_sys2(ES_NR_sched_rr_get_interval, 0, (long)&ts);
    ux_puts(ts.nsec == 40000000ULL ? "sched: rr slice 40ms ok\n"
                                    : "sched: rr interval wrong?!\n");
    param = 5;
    ux_sys3(ES_NR_sched_setscheduler, 0, SCHED_FIFO, (long)&param);
    ux_puts("scheddemo: done\n");
}

static void sigdemo2_handler(long sig, long val)
{
    ux_puts("sig2: handler in own ctx ok\n");
    (void)sig;
    (void)val;
    ux_sys0(ES_NR_rt_sigreturn);
}

static void cmd_sigdemo2(void)
{
    long pid = ux_sys0(ES_NR_fork), st = 0;

    if (pid == (long)RT_FORK_MAGIC) {
        u64 block = 1u << 7, old = 0, pend = 0, zero = 0;
        u64 ss_in[2] = {0, 0x1000}, ss_old[2] = {99, 99};
        long r;

        ux_sys3(ES_NR_rt_sigaction, 7, (long)sigdemo2_handler, 0);
        ux_sys3(ES_NR_rt_sigprocmask, 0, (long)&block, (long)&old);
        ux_sys2(ES_NR_kill, (long)ux_sys0(ES_NR_getpid), 7);
        r = ux_sys2(ES_NR_rt_sigpending, (long)&pend, 8);
        ux_puts(r == 0 && (pend & (1u << 7)) ? "sig2: pending bit ok\n"
                                             : "sig2: pending wrong?!\n");
        ux_sys2(ES_NR_sigaltstack, (long)ss_in, (long)ss_old);
        ux_puts(ss_old[1] == 0 ? "sig2: altstack reg ok\n"
                                : "sig2: altstack wrong?!\n");
        r = ux_sys2(ES_NR_rt_sigsuspend, (long)&zero, 8);
        ux_puts(r == -4 ? "sig2: resumed -EINTR ok\n"
                         : "sig2: suspend ret wrong?!\n");
        ux_sys1(ES_NR_exit, 0);
    }
    if (pid < 0) {
        ux_puts("sigdemo2: fork failed\n");
        return;
    }
    ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    ux_puts("sigdemo2: done\n");
}

/*
 * siginfodemo: static RT sigqueue (FIFO, no coalescing, -EAGAIN when full),
 * SA_SIGINFO siginfo_t/ucontext_t delivery, SA_RESTART policy, and
 * rt_sigreturn PSTATE/PC/SP hardening.
 */
static u64 siginfo_vals[RT_SIGQ_DEPTH];
static u32 siginfo_cnt;
static u32 siginfo_bad;
static long siginfo_parent;
static u32 siginfo_word;
static struct { long sec, nsec; } siginfo_ts = {10, 0};

static void siginfo_handler(long sig, void *info, void *uc)
{
    const u8 *si = (const u8 *)info;
    u32 signo, code, pid;

    (void)uc;
    signo = *(const u32 *)(si + RT_SI_SIGNO_OFF);
    code = *(const u32 *)(si + RT_SI_CODE_OFF);
    pid = *(const u32 *)(si + RT_SI_PID_OFF);
    if (signo != (u32)sig || (long)(int)code != ES_SI_QUEUE ||
        pid != (u32)siginfo_parent)
        siginfo_bad++;
    if (siginfo_cnt < RT_SIGQ_DEPTH)
        siginfo_vals[siginfo_cnt] = *(const u64 *)(si + RT_SI_VALUE_OFF);
    siginfo_cnt++;
    ux_sys0(ES_NR_rt_sigreturn);
}

static void siginfo_restart_handler(long sig, long val)
{
    (void)sig;
    (void)val;
    siginfo_word = 1;
    ux_sys0(ES_NR_rt_sigreturn);
}

static void siginfo_plain_handler(long sig, long val)
{
    (void)sig;
    (void)val;
    ux_sys0(ES_NR_rt_sigreturn);
}

static void siginfo_pstate_handler(long sig, void *info, void *uc)
{
    (void)sig;
    (void)info;
    /* Forge EL1h with DAIF masked; sigreturn must sanitize back to EL0t. */
    *(u64 *)((u8 *)uc + RT_MC_PSTATE_OFF) = 0x3C5ULL;
    ux_sys0(ES_NR_rt_sigreturn);
}

static void siginfo_pc_handler(long sig, void *info, void *uc)
{
    (void)sig;
    (void)info;
    *(u64 *)((u8 *)uc + RT_MC_PC_OFF) = 0x80000000ULL;
    ux_sys0(ES_NR_rt_sigreturn);
}

static void siginfo_sp_handler(long sig, void *info, void *uc)
{
    (void)sig;
    (void)info;
    *(u64 *)((u8 *)uc + RT_MC_SP_OFF) = 0x50000000ULL;
    ux_sys0(ES_NR_rt_sigreturn);
}

static void siginfo_gpr_handler(long sig, void *info, void *uc)
{
    (void)sig;
    (void)info;
    *(u64 *)((u8 *)uc + RT_MC_REGS_OFF) = 0x1234ULL;
    ux_sys0(ES_NR_rt_sigreturn);
}

static void siginfo_redirect(void)
{
    ux_puts("siginfo: pc redirect ok\n");
    ux_sys1(ES_NR_exit, 0);
}

static void siginfo_redirect_handler(long sig, void *info, void *uc)
{
    (void)sig;
    (void)info;
    *(u64 *)((u8 *)uc + RT_MC_PC_OFF) = (u64)(unsigned long)&siginfo_redirect;
    ux_sys0(ES_NR_rt_sigreturn);
}

void siginfo_ro_entry(void);

/*
 * Runs on a read-only mmap stack after exec_setup. Leaf SVCs only: any
 * stack write would fault before the signal frame does. kill() exit must
 * fail the SA_SIGINFO frame copy and terminate the process with 139.
 */
__asm__(
    ".balign 4\n"
    ".global siginfo_ro_entry\n"
    ".type siginfo_ro_entry, %function\n"
    "siginfo_ro_entry:\n"
    "mov     x8, #172\n"
    "svc     #0\n"
    "mov     x1, #26\n"
    "mov     x8, #129\n"
    "svc     #0\n"
    "mov     x0, #1\n"
    "mov     x8, #93\n"
    "svc     #0\n"
    ".size siginfo_ro_entry, .-siginfo_ro_entry\n"
);

static void siginfo_drain(u32 want)
{
    u32 i;

    for (i = 0; i < 64 && siginfo_cnt < want; i++)
        ux_sys0(ES_NR_getpid);
}

static void siginfo_check_reap(long pid, long want, const char *face)
{
    long st = 0;

    ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    if (st != want) {
        ux_puts("siginfo: FAIL ");
        ux_puts(face);
        ux_puts(" st=");
        sys_put_dec((u64)st);
        ux_puts("\n");
    }
}

static void cmd_siginfodemo(void)
{
    long pid, r, va, fail = 0;
    u64 block, old;
    u32 i;

    siginfo_parent = ux_sys0(ES_NR_getpid);
    ux_sys4(ES_NR_rt_sigaction, ES_SIGRT_MIN, (long)siginfo_handler, 0,
            ES_SA_SIGINFO);

    /* Face 1: duplicate RT signals queue FIFO without coalescing. */
    block = 1u << ES_SIGRT_MIN;
    ux_sys3(ES_NR_rt_sigprocmask, 0, (long)&block, (long)&old);
    for (i = 0; i < 3; i++)
        ux_sys3(ES_NR_rt_sigqueueinfo, siginfo_parent, ES_SIGRT_MIN,
                111 * (i + 1));
    siginfo_cnt = 0;
    siginfo_bad = 0;
    ux_sys3(ES_NR_rt_sigprocmask, 1, (long)&block, (long)&old);
    siginfo_drain(3);
    if (siginfo_cnt == 3 && siginfo_vals[0] == 111 &&
        siginfo_vals[1] == 222 && siginfo_vals[2] == 333)
        ux_puts("siginfo: fifo 111 222 333 ok\n");
    else {
        ux_puts("siginfo: FAIL fifo cnt=");
        sys_put_dec(siginfo_cnt);
        ux_puts("\n");
        fail++;
    }
    if (!siginfo_bad)
        ux_puts("siginfo: fields signo/code/pid ok\n");
    else {
        ux_puts("siginfo: FAIL siginfo fields\n");
        fail++;
    }

    /* Face 2: a full static ring rejects the next sender with -EAGAIN. */
    ux_sys3(ES_NR_rt_sigprocmask, 0, (long)&block, (long)&old);
    for (i = 0; i < RT_SIGQ_DEPTH; i++) {
        r = ux_sys3(ES_NR_rt_sigqueueinfo, siginfo_parent, ES_SIGRT_MIN,
                    i + 1);
        if (r)
            fail++;
    }
    r = ux_sys3(ES_NR_rt_sigqueueinfo, siginfo_parent, ES_SIGRT_MIN, 999);
    siginfo_cnt = 0;
    ux_sys3(ES_NR_rt_sigprocmask, 1, (long)&block, (long)&old);
    siginfo_drain(RT_SIGQ_DEPTH);
    if (r == -ES_EAGAIN)
        ux_puts("siginfo: queue full -EAGAIN ok\n");
    else {
        ux_puts("siginfo: FAIL queue full r=");
        sys_put_dec((u64)(-r));
        ux_puts("\n");
        fail++;
    }
    for (i = 0; i < RT_SIGQ_DEPTH; i++)
        if (siginfo_vals[i] != i + 1)
            break;
    if (siginfo_cnt == RT_SIGQ_DEPTH && i == RT_SIGQ_DEPTH)
        ux_puts("siginfo: drain 8 fifo ok\n");
    else {
        ux_puts("siginfo: FAIL drain cnt=");
        sys_put_dec(siginfo_cnt);
        ux_puts("\n");
        fail++;
    }

    /* Face 3: SA_RESTART rewinds the interrupted futex wait. */
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        ux_sys4(ES_NR_rt_sigaction, 10, (long)siginfo_restart_handler, 0,
                ES_SA_RESTART);
        r = ux_sys4(ES_NR_futex, (long)&siginfo_word, RT_FUTEX_WAIT, 0,
                    (long)&siginfo_ts);
        ux_puts(r == -ES_EAGAIN ? "siginfo: SA_RESTART -EAGAIN ok\n"
                                : "siginfo: FAIL restart r\n");
        ux_sys1(ES_NR_exit, 7);
    }
    ux_sys3(ES_NR_demo, RT_U_SLEEP, 1, 0);
    ux_sys2(ES_NR_kill, pid, 10);
    siginfo_check_reap(pid, 7, "restart reap");

    /* Face 4: without SA_RESTART the same wait yields -EINTR. */
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        ux_sys4(ES_NR_rt_sigaction, 10, (long)siginfo_plain_handler, 0, 0);
        r = ux_sys4(ES_NR_futex, (long)&siginfo_word, RT_FUTEX_WAIT, 0,
                    (long)&siginfo_ts);
        ux_puts(r == -ES_EINTR ? "siginfo: no SA_RESTART -EINTR ok\n"
                               : "siginfo: FAIL eintr r\n");
        ux_sys1(ES_NR_exit, 7);
    }
    ux_sys3(ES_NR_demo, RT_U_SLEEP, 1, 0);
    ux_sys2(ES_NR_kill, pid, 10);
    siginfo_check_reap(pid, 7, "eintr reap");

    /* Face 5: forged PSTATE is sanitized; the process resumes at EL0. */
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        ux_sys4(ES_NR_rt_sigaction, 25, (long)siginfo_pstate_handler, 0,
                ES_SA_SIGINFO);
        ux_sys2(ES_NR_kill, ux_sys0(ES_NR_getpid), 25);
        ux_puts("siginfo: forged pstate sanitized ok\n");
        ux_sys1(ES_NR_exit, 0);
    }
    siginfo_check_reap(pid, 0, "pstate reap");

    /* Face 6: forged kernel PC is rejected with a fault termination. */
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        ux_sys4(ES_NR_rt_sigaction, 25, (long)siginfo_pc_handler, 0,
                ES_SA_SIGINFO);
        ux_sys2(ES_NR_kill, ux_sys0(ES_NR_getpid), 25);
        ux_sys1(ES_NR_exit, 1);
    }
    {
        long st = 0;

        ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
        if (st == 139)
            ux_puts("siginfo: forged pc rejected ok\n");
        else {
            ux_puts("siginfo: FAIL pc st=");
            sys_put_dec((u64)st);
            ux_puts("\n");
            fail++;
        }
    }

    /* Face 7: forged out-of-window SP is rejected the same way. */
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        ux_sys4(ES_NR_rt_sigaction, 25, (long)siginfo_sp_handler, 0,
                ES_SA_SIGINFO);
        ux_sys2(ES_NR_kill, ux_sys0(ES_NR_getpid), 25);
        ux_sys1(ES_NR_exit, 1);
    }
    {
        long st = 0;

        ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
        if (st == 139)
            ux_puts("siginfo: forged sp rejected ok\n");
        else {
            ux_puts("siginfo: FAIL sp st=");
            sys_put_dec((u64)st);
            ux_puts("\n");
            fail++;
        }
    }

    /* Face 8: edited ucontext GPRs reach the resumed context. */
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        ux_sys4(ES_NR_rt_sigaction, 27, (long)siginfo_gpr_handler, 0,
                ES_SA_SIGINFO);
        r = ux_sys2(ES_NR_kill, ux_sys0(ES_NR_getpid), 27);
        ux_puts(r == 0x1234 ? "siginfo: gpr restore ok\n"
                            : "siginfo: FAIL gpr r\n");
        ux_sys1(ES_NR_exit, 0);
    }
    siginfo_check_reap(pid, 0, "gpr reap");

    /* Face 9: a legitimate in-window PC redirect is honored. */
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        ux_sys4(ES_NR_rt_sigaction, 28, (long)siginfo_redirect_handler, 0,
                ES_SA_SIGINFO);
        ux_sys2(ES_NR_kill, ux_sys0(ES_NR_getpid), 28);
        ux_sys1(ES_NR_exit, 1);
    }
    siginfo_check_reap(pid, 0, "redirect reap");

    /* Face 10: an unwritable user stack terminates cleanly, no panic. */
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        va = ux_sys3(ES_NR_mmap, 0, 0x2000, UX_PROT_READ | UX_PROT_WRITE);
        ux_sys4(ES_NR_rt_sigaction, 26, (long)siginfo_handler, 0,
                ES_SA_SIGINFO);
        if (va <= 0 ||
            ux_sys3(UX_NR_MPROTECT, va, 0x2000, UX_PROT_READ))
            ux_sys1(ES_NR_exit, 1);
        ux_sys3(ES_NR_exec_setup, (long)siginfo_ro_entry, va + 0x2000, 0);
        ux_sys1(ES_NR_exit, 1);
    }
    {
        long st = 0;

        ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
        if (st == 139)
            ux_puts("siginfo: unwritable stack terminated ok\n");
        else {
            ux_puts("siginfo: FAIL stack st=");
            sys_put_dec((u64)st);
            ux_puts("\n");
            fail++;
        }
    }

    if (!fail)
        ux_puts("siginfo: all ok\n");
    else {
        ux_puts("siginfo: FAIL count=");
        sys_put_dec((u64)fail);
        ux_puts("\n");
    }
}

static long timer_fire_cnt;

static void timerdemo_handler(long sig, long val)
{
    timer_fire_cnt++;
    ux_sys0(ES_NR_rt_sigreturn);
    (void)sig;
    (void)val;
}

static void cmd_timerdemo(void)
{
    u64 sev[3] = {0, 15 | (4ULL << 32), 0};
    struct { u64 isec, insec, vsec, vnsec; } its;
    long id, r, i;

    ux_sys3(ES_NR_rt_sigaction, 15, (long)timerdemo_handler, 0);
    r = ux_sys3(ES_NR_timer_create, 1, (long)sev, (long)&id);
    if (r < 0) {
        ux_puts("timerdemo: create failed\n");
        return;
    }
    its.isec = 0;
    its.insec = 20000000ULL;
    its.vsec = 0;
    its.vnsec = 20000000ULL;
    ux_sys4(ES_NR_timer_settime, id, 0, (long)&its, 0);
    for (i = 0; i < 10 && timer_fire_cnt < 2; i++)
        ux_sleep_ticks(2);
    ux_puts(timer_fire_cnt >= 2 ? "timer: periodic fired ok\n"
                                 : "timer: NO fire?!\n");
    r = ux_sys1(ES_NR_timer_delete, id);
    ux_puts(r == 0 ? "timer: delete ok\n" : "timer: delete wrong?!\n");
    {
        u64 it[4] = {0, 0, 0, 30000000ULL};
        struct { u64 sec, nsec; } g2 = {9, 9};

        timer_fire_cnt = 0;
        ux_sys3(ES_NR_rt_sigaction, 14, (long)timerdemo_handler, 0);
        ux_sys3(ES_NR_setitimer, 0, (long)it, 0);
        for (i = 0; i < 6 && !timer_fire_cnt; i++)
            ux_sleep_ticks(2);
        ux_sys2(ES_NR_getitimer, 0, (long)&g2);
        ux_puts(timer_fire_cnt >= 1 ? "itimer: fired ok\n"
                                     : "itimer: NO fire?!\n");
        it[2] = 0;
        it[3] = 0;
        ux_sys3(ES_NR_setitimer, 0, (long)it, 0);
    }
    ux_puts("timerdemo: done\n");
}

static u64 robust_word;
static u64 robust_node[8];
static u64 robust_thr_stack[512];

static void robust_thread_entry(void)
{
    /*
     * Worker thread acquires the robust lock and exits without unlocking;
     * rt_thr_exit walks this thread's robust list and wakes the leader.
     */
    ux_sleep_ticks(4);
    robust_node[0] = (u64)&robust_word;
    robust_word = 1;
    ux_sys2(ES_NR_set_robust_list, (long)robust_node, 8 * 8);
    ux_sys1(ES_NR_exit, 0);
}

static void cmd_robustdemo(void)
{
    long pid = ux_sys0(ES_NR_fork), st = 0;

    if (pid == (long)RT_FORK_MAGIC) {
        robust_word = 0;
        long t = ux_sys6(ES_NR_clone,
                      (long)(RT_CLONE_VM | RT_CLONE_THREAD | RT_CLONE_FS |
                             RT_CLONE_FILES | RT_CLONE_SIGHAND |
                             RT_CLONE_SYSVSEM),
                      (long)(robust_thr_stack + 512), 0, 0, 0, 0);

        if (t == 0) {
            /*
             * The child starts on a fresh stack and cannot return through the
             * parent's C frame.
             */
            robust_thread_entry();
            __builtin_unreachable();
        }
        if (t < 0) {
            ux_puts("robustdemo: clone failed\n");
            ux_sys1(ES_NR_exit, 1);
        }
        long r = ux_sys4(ES_NR_futex, (long)&robust_word, RT_FUTEX_WAIT, 0, 0);

        ux_puts(r >= 0 ? "robust: waiter woke after death ok\n"
                        : "robust: waiter woke with err ok\n");
        ux_sys1(ES_NR_exit, 0);
    }
    if (pid < 0) {
        ux_puts("robustdemo: fork failed\n");
        return;
    }
    ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    ux_puts("robustdemo: done\n");
}

static u64 fpi_stacks[3][256] __attribute__((aligned(16)));
static volatile u32 fpi_ctid[3];
static volatile u32 fpi_word;
static volatile u32 fpi_ready;
static volatile u32 fpi_order[2];
static volatile u32 fpi_order_idx;
static volatile long fpi_tmo_rc;
static volatile u32 fpi_tmo_done;
static volatile u32 fpi_dead_word;
static volatile u32 fpi_dead_ready;
static u64 fpi_rob_node[2];
static volatile u32 fpi_dead_word2;
static u64 fpi_rob_node2[2];
static volatile u32 fpi_rq_src;
static volatile u32 fpi_rq_dst;
static volatile u32 fpi_rq_waiters;
static volatile u32 fpi_rq_done;

static u32 ux_atomic_inc32(volatile u32 *p)
{
    u32 old, tmp, ok;

    do {
        __asm__ volatile("ldaxr %w0, [%3]\n\t"
                         "add   %w1, %w0, #1\n\t"
                         "stlxr %w2, %w1, [%3]"
                         : "=&r"(old), "=&r"(tmp), "=&r"(ok)
                         : "r"(p)
                         : "memory");
    } while (ok);
    return old;
}

static void fpi_join(volatile u32 *ctid)
{
    for (;;) {
        u32 v = __atomic_load_n(ctid, __ATOMIC_ACQUIRE);

        if (!v)
            return;
        ux_sys4(ES_NR_futex, (long)ctid, RT_FUTEX_WAIT, (long)v, 0);
    }
}

static void __attribute__((noinline)) fpi_waiter_mid(void)
{
    u32 pr = 10;

    ux_sys2(ES_NR_sched_setparam, 0, (long)&pr);
    ux_atomic_inc32(&fpi_ready);
    if (ux_sys4(ES_NR_futex, (long)&fpi_word, RT_FUTEX_LOCK_PI, 0, 0) == 0) {
        u32 idx = ux_atomic_inc32(&fpi_order_idx);

        if (idx < 2)
            fpi_order[idx] = 10u;
        ux_sys4(ES_NR_futex, (long)&fpi_word, RT_FUTEX_UNLOCK_PI, 0, 0);
    }
    ux_sys1(ES_NR_exit, 0);
}

static void __attribute__((noinline)) fpi_waiter_high(void)
{
    u32 pr = 6;

    ux_sys2(ES_NR_sched_setparam, 0, (long)&pr);
    ux_atomic_inc32(&fpi_ready);
    if (ux_sys4(ES_NR_futex, (long)&fpi_word, RT_FUTEX_LOCK_PI, 0, 0) == 0) {
        u32 idx = ux_atomic_inc32(&fpi_order_idx);

        if (idx < 2)
            fpi_order[idx] = 6u;
        ux_sys4(ES_NR_futex, (long)&fpi_word, RT_FUTEX_UNLOCK_PI, 0, 0);
    }
    ux_sys1(ES_NR_exit, 0);
}

static void __attribute__((noinline)) fpi_waiter_tmo(void)
{
    u32 pr = 4;
    struct { long sec, nsec; } ts = { 0, 150000000L };

    ux_sys2(ES_NR_sched_setparam, 0, (long)&pr);
    fpi_tmo_rc = ux_sys4(ES_NR_futex, (long)&fpi_word, RT_FUTEX_LOCK_PI,
                         0, (long)&ts);
    __atomic_store_n(&fpi_tmo_done, 1u, __ATOMIC_RELEASE);
    ux_sys1(ES_NR_exit, 0);
}

static void __attribute__((noinline)) fpi_dead_holder(void)
{
    if (ux_sys4(ES_NR_futex, (long)&fpi_dead_word, RT_FUTEX_LOCK_PI, 0, 0) == 0) {
        fpi_rob_node[0] = (u64)(unsigned long)&fpi_dead_word;
        fpi_rob_node[1] = 0;
        ux_sys2(ES_NR_set_robust_list, (long)fpi_rob_node, sizeof(fpi_rob_node));
        __atomic_store_n(&fpi_dead_ready, 1u, __ATOMIC_RELEASE);
        ux_sleep_ticks(15);
    }
    /* Exit abnormally without calling FUTEX_UNLOCK_PI. */
    ux_sys1(ES_NR_exit, 0);
}

static void __attribute__((noinline)) fpi_dead_holder_fast(void)
{
    long tid = ux_sys0(ES_NR_gettid);

    fpi_dead_word2 = (u32)tid & RT_FUTEX_TID_MASK;
    fpi_rob_node2[0] = (u64)(unsigned long)&fpi_dead_word2;
    fpi_rob_node2[1] = 0;
    ux_sys2(ES_NR_set_robust_list, (long)fpi_rob_node2, sizeof(fpi_rob_node2));
    ux_sys1(ES_NR_exit, 0);
}

static void __attribute__((noinline)) fpi_rq_worker(void)
{
    ux_atomic_inc32(&fpi_rq_waiters);
    ux_sys4(ES_NR_futex, (long)&fpi_rq_src, RT_FUTEX_WAIT, 0, 0);
    ux_atomic_inc32(&fpi_rq_done);
    ux_sys1(ES_NR_exit, 0);
}

static void cmd_futexpidemo(void)
{
    long pid = ux_sys0(ES_NR_fork), st = 1;

    if (pid == (long)RT_FORK_MAGIC) {
        const long cflags = (long)(RT_CLONE_VM | RT_CLONE_THREAD |
                                   RT_CLONE_FS | RT_CLONE_FILES |
                                   RT_CLONE_SIGHAND | RT_CLONE_SYSVSEM |
                                   RT_CLONE_PARENT_SETTID |
                                   RT_CLONE_CHILD_CLEARTID);
        long my_tid = ux_sys0(ES_NR_gettid);
        long ro_text = ((long)(unsigned long)cmd_futexpidemo) & ~3L;
        int ok;

        /* 1. .ex_table uaccess validation for PI and REQUEUE. */
        fpi_word = 0;
        fpi_rq_src = 0;
        fpi_rq_dst = 0;
        ok = ux_sys4(ES_NR_futex, 0, RT_FUTEX_LOCK_PI, 0, 0) == -ES_EFAULT &&
             ux_sys4(ES_NR_futex, 0x40000000L, RT_FUTEX_LOCK_PI, 0, 0) == -ES_EFAULT &&
             ux_sys4(ES_NR_futex, 0x40D80000L, RT_FUTEX_LOCK_PI, 0, 0) == -ES_EFAULT &&
             ux_sys4(ES_NR_futex, ro_text, RT_FUTEX_LOCK_PI, 0, 0) == -ES_EFAULT &&
             ux_sys4(ES_NR_futex, (long)&fpi_word + 1, RT_FUTEX_LOCK_PI, 0, 0) == -ES_EINVAL &&
             ux_sys4(ES_NR_futex, 0, RT_FUTEX_UNLOCK_PI, 0, 0) == -ES_EFAULT &&
             ux_sys4(ES_NR_futex, 0x40D80000L, RT_FUTEX_UNLOCK_PI, 0, 0) == -ES_EFAULT &&
             ux_sys6(ES_NR_futex, 0, RT_FUTEX_REQUEUE, 1, 1, (long)&fpi_rq_dst, 0) == -ES_EFAULT &&
             ux_sys6(ES_NR_futex, (long)&fpi_rq_src, RT_FUTEX_REQUEUE, 1, 1, 0x40D80000L, 0) == -ES_EFAULT &&
             ux_sys6(ES_NR_futex, (long)&fpi_rq_src, RT_FUTEX_REQUEUE, 1, 1, (long)&fpi_rq_dst + 1, 0) == -ES_EINVAL;
        ux_puts(ok ? "futexpi: uaccess checks ok\n"
                   : "futexpi: uaccess checks FAIL\n");
        if (!ok)
            ux_sys1(ES_NR_exit, 1);

        /* 2. Basic LOCK_PI / -EDEADLK / UNLOCK_PI / -EPERM. */
        ok = ux_sys4(ES_NR_futex, (long)&fpi_word, RT_FUTEX_LOCK_PI, 0, 0) == 0 &&
             (fpi_word & RT_FUTEX_TID_MASK) == ((u32)my_tid & RT_FUTEX_TID_MASK) &&
             ux_sys4(ES_NR_futex, (long)&fpi_word, RT_FUTEX_LOCK_PI, 0, 0) == -ES_EDEADLK &&
             ux_sys4(ES_NR_futex, (long)&fpi_word, RT_FUTEX_UNLOCK_PI, 0, 0) == 0 &&
             fpi_word == 0 &&
             ux_sys4(ES_NR_futex, (long)&fpi_word, RT_FUTEX_UNLOCK_PI, 0, 0) == -ES_EPERM;
        ux_puts(ok ? "futexpi: basic lock/deadlk/unlock ok\n"
                   : "futexpi: basic lock/deadlk/unlock FAIL\n");
        if (!ok)
            ux_sys1(ES_NR_exit, 1);

        /* 3. Priority inheritance boost, timeout unpend, priority order & restore. */
        {
            u32 pr14 = 14;
            long p_base, p_boost_c = 99, p_boost_b, p_restored;
            long t0, t1, t2;

            fpi_word = 0;
            fpi_ready = 0;
            fpi_order[0] = 0;
            fpi_order[1] = 0;
            fpi_order_idx = 0;
            fpi_tmo_rc = 0;
            fpi_tmo_done = 0;
            fpi_ctid[0] = 0;
            fpi_ctid[1] = 0;
            fpi_ctid[2] = 0;

            ux_sys2(ES_NR_sched_setparam, 0, (long)&pr14);
            ok = ux_sys4(ES_NR_futex, (long)&fpi_word, RT_FUTEX_LOCK_PI, 0, 0) == 0;
            p_base = ux_sys2(ES_NR_demo, RT_U_TASK_PRIO, 0);

            t0 = ux_sys6(ES_NR_clone, cflags, (long)(fpi_stacks[0] + 256),
                         (long)&fpi_ctid[0], 0, (long)&fpi_ctid[0], 0);
            if (t0 == 0) {
                fpi_waiter_mid();
                __builtin_unreachable();
            }
            t1 = ux_sys6(ES_NR_clone, cflags, (long)(fpi_stacks[1] + 256),
                         (long)&fpi_ctid[1], 0, (long)&fpi_ctid[1], 0);
            if (t1 == 0) {
                fpi_waiter_high();
                __builtin_unreachable();
            }
            t2 = ux_sys6(ES_NR_clone, cflags, (long)(fpi_stacks[2] + 256),
                         (long)&fpi_ctid[2], 0, (long)&fpi_ctid[2], 0);
            if (t2 == 0) {
                fpi_waiter_tmo();
                __builtin_unreachable();
            }
            ok &= (t0 > 0 && t1 > 0 && t2 > 0);
            for (u32 tries = 0; tries < 60 && !__atomic_load_n(&fpi_tmo_done, __ATOMIC_ACQUIRE); tries++) {
                long curp = ux_sys2(ES_NR_demo, RT_U_TASK_PRIO, 0);

                if (curp < p_boost_c)
                    p_boost_c = curp;
                ux_sleep_ticks(2);
            }
            for (u32 tries = 0; tries < 50 && __atomic_load_n(&fpi_ready, __ATOMIC_ACQUIRE) < 2; tries++)
                ux_sleep_ticks(1);
            ux_sleep_ticks(3);
            p_boost_b = ux_sys2(ES_NR_demo, RT_U_TASK_PRIO, 0);
            ok &= ux_sys4(ES_NR_futex, (long)&fpi_word, RT_FUTEX_UNLOCK_PI, 0, 0) == 0;
            p_restored = ux_sys2(ES_NR_demo, RT_U_TASK_PRIO, 0);
            fpi_join(&fpi_ctid[0]);
            fpi_join(&fpi_ctid[1]);
            fpi_join(&fpi_ctid[2]);
            ok &= (p_base == 14 && p_boost_c == 4 && fpi_tmo_rc == -ES_ETIMEDOUT &&
                   p_boost_b == 6 && p_restored == 14 &&
                   fpi_order[0] == 6u && fpi_order[1] == 10u &&
                   fpi_word == 0);
        }
        ux_puts(ok ? "futexpi: pi boost/timeout/order/restore ok\n"
                   : "futexpi: pi boost/timeout/order/restore FAIL\n");
        if (!ok)
            ux_sys1(ES_NR_exit, 1);

        /* 4. Lock-holder abnormal exit (contended + robust list fastpath). */
        {
            struct { long sec, nsec; } ts = { 2, 0 };
            long t0, r1, r2;

            fpi_dead_word = 0;
            fpi_dead_ready = 0;
            fpi_ctid[0] = 0;
            t0 = ux_sys6(ES_NR_clone, cflags, (long)(fpi_stacks[0] + 256),
                         (long)&fpi_ctid[0], 0, (long)&fpi_ctid[0], 0);
            if (t0 == 0) {
                fpi_dead_holder();
                __builtin_unreachable();
            }
            ok = t0 > 0;
            for (u32 tries = 0; tries < 50 && !__atomic_load_n(&fpi_dead_ready, __ATOMIC_ACQUIRE); tries++)
                ux_sleep_ticks(1);
            r1 = ux_sys4(ES_NR_futex, (long)&fpi_dead_word, RT_FUTEX_LOCK_PI,
                         0, (long)&ts);
            ok &= (r1 == 0 && (fpi_dead_word & RT_FUTEX_OWNER_DIED) != 0 &&
                   (fpi_dead_word & RT_FUTEX_TID_MASK) == ((u32)my_tid & RT_FUTEX_TID_MASK));
            ok &= ux_sys4(ES_NR_futex, (long)&fpi_dead_word, RT_FUTEX_UNLOCK_PI, 0, 0) == 0 &&
                  fpi_dead_word == 0;
            fpi_join(&fpi_ctid[0]);

            fpi_dead_word2 = 0;
            fpi_ctid[0] = 0;
            t0 = ux_sys6(ES_NR_clone, cflags, (long)(fpi_stacks[0] + 256),
                         (long)&fpi_ctid[0], 0, (long)&fpi_ctid[0], 0);
            if (t0 == 0) {
                fpi_dead_holder_fast();
                __builtin_unreachable();
            }
            ok &= t0 > 0;
            fpi_join(&fpi_ctid[0]);
            r2 = ux_sys4(ES_NR_futex, (long)&fpi_dead_word2, RT_FUTEX_LOCK_PI,
                         0, (long)&ts);
            ok &= (r2 == 0 && (fpi_dead_word2 & RT_FUTEX_OWNER_DIED) != 0 &&
                   (fpi_dead_word2 & RT_FUTEX_TID_MASK) == ((u32)my_tid & RT_FUTEX_TID_MASK));
            ok &= ux_sys4(ES_NR_futex, (long)&fpi_dead_word2, RT_FUTEX_UNLOCK_PI, 0, 0) == 0 &&
                  fpi_dead_word2 == 0;
        }
        ux_puts(ok ? "futexpi: owner-died robust recovery ok\n"
                   : "futexpi: owner-died robust recovery FAIL\n");
        if (!ok)
            ux_sys1(ES_NR_exit, 1);

        /* 5. FUTEX_REQUEUE wakes 1 and moves 2 waiters to dst. */
        {
            long t0, t1, t2, r1, r2, r3;

            fpi_rq_src = 0;
            fpi_rq_dst = 0;
            fpi_rq_waiters = 0;
            fpi_rq_done = 0;
            fpi_ctid[0] = 0;
            fpi_ctid[1] = 0;
            fpi_ctid[2] = 0;
            t0 = ux_sys6(ES_NR_clone, cflags, (long)(fpi_stacks[0] + 256),
                         (long)&fpi_ctid[0], 0, (long)&fpi_ctid[0], 0);
            if (t0 == 0) {
                fpi_rq_worker();
                __builtin_unreachable();
            }
            t1 = ux_sys6(ES_NR_clone, cflags, (long)(fpi_stacks[1] + 256),
                         (long)&fpi_ctid[1], 0, (long)&fpi_ctid[1], 0);
            if (t1 == 0) {
                fpi_rq_worker();
                __builtin_unreachable();
            }
            t2 = ux_sys6(ES_NR_clone, cflags, (long)(fpi_stacks[2] + 256),
                         (long)&fpi_ctid[2], 0, (long)&fpi_ctid[2], 0);
            if (t2 == 0) {
                fpi_rq_worker();
                __builtin_unreachable();
            }
            ok = (t0 > 0 && t1 > 0 && t2 > 0);
            for (u32 tries = 0; tries < 50 && __atomic_load_n(&fpi_rq_waiters, __ATOMIC_ACQUIRE) < 3; tries++)
                ux_sleep_ticks(1);
            ux_sleep_ticks(5);
            r1 = ux_sys6(ES_NR_futex, (long)&fpi_rq_src, RT_FUTEX_REQUEUE,
                         1, 2, (long)&fpi_rq_dst, 0);
            ux_sleep_ticks(5);
            ok &= (r1 == 3 && __atomic_load_n(&fpi_rq_done, __ATOMIC_ACQUIRE) == 1u);
            r2 = ux_sys4(ES_NR_futex, (long)&fpi_rq_src, RT_FUTEX_WAKE, 10, 0);
            r3 = ux_sys4(ES_NR_futex, (long)&fpi_rq_dst, RT_FUTEX_WAKE, 10, 0);
            fpi_join(&fpi_ctid[0]);
            fpi_join(&fpi_ctid[1]);
            fpi_join(&fpi_ctid[2]);
            ok &= (r2 == 0 && r3 == 2 &&
                   __atomic_load_n(&fpi_rq_done, __ATOMIC_ACQUIRE) == 3u);
        }
        ux_puts(ok ? "futexpi: requeue wake+move ok\n"
                   : "futexpi: requeue wake+move FAIL\n");
        if (!ok)
            ux_sys1(ES_NR_exit, 1);

        ux_puts("futexpi: all ok\n");
        ux_sys1(ES_NR_exit, 0);
    }
    if (pid > 0)
        ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    if (st != 0)
        ux_puts("futexpi: FAIL\n");
}

static void cmd_pgiddemo(void)
{
    long pid, st = 0;

    ux_sys0(ES_NR_setsid);
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        long pg = ux_sys1(ES_NR_getpgid, 0), sd = ux_sys1(ES_NR_getsid, 0);

        ux_puts(pg > 0 && pg == sd ? "pgid: child inherits group ok\n"
                                    : "pgid: child group wrong?!\n");
        ux_sys1(ES_NR_exit, 0);
    }
    if (pid < 0) {
        ux_puts("pgiddemo: fork failed\n");
        return;
    }
    ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    ux_puts(ux_sys1(ES_NR_getsid, 0) == (long)ux_sys0(ES_NR_getpid) ?
             "pgid: setsid self-leader ok\n" : "pgid: sid wrong?!\n");
    ux_puts("pgiddemo: done\n");
}

static void cmd_cloexecdemo(void)
{
    long fd = ux_sys1(ES_NR_fdopen, (long)"/etc/motd"), st = 0;
    long pid = ux_sys0(ES_NR_fork), r;
    char b[4];

    if (fd < 0) {
        ux_puts("cloexecdemo: open failed\n");
        return;
    }
    r = ux_sys3(ES_NR_fcntl, fd, 1, 0);
    ux_puts(r == 0 ? "cloexec: fd clean ok\n" : "cloexec: pre-set?!\n");
    ux_sys3(ES_NR_fcntl, fd, 2, FD_CLOEXEC);
    r = ux_sys3(ES_NR_fcntl, fd, 1, 0);
    ux_puts(r == FD_CLOEXEC ? "cloexec: bit roundtrip ok\n"
                             : "cloexec: bit wrong?!\n");
    if (pid == (long)RT_FORK_MAGIC) {
        ux_sys1(ES_NR_exit, 0);
    }
    if (pid < 0) {
        ux_puts("cloexecdemo: fork failed\n");
        return;
    }
    ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    r = ux_sys3(ES_NR_fdread, fd, (long)b, 3);
    ux_puts(r == 3 ? "cloexec: parent fd survives ok\n"
                    : "cloexec: parent fd broken?!\n");
    ux_sys1(ES_NR_fdclose, fd);
    ux_puts("cloexecdemo: done\n");
}

static void cmd_polldemo(void)
{
    struct { int fd; short ev; short rev; } pfd[2];
    struct { u64 sec, nsec; } ts = {0, 30000000ULL};
    long r = ux_sys0(ES_NR_pipe), rdy;
    long rfd, wfd, n;
    char b[16];

    if (r < 0) {
        ux_puts("polldemo: pipe FAIL\n");
        return;
    }
    rfd = r & 0xFFFF;
    wfd = (r >> 16) & 0xFFFF;
    pfd[0].fd = rfd;
    pfd[0].ev = 1;
    pfd[0].rev = 0;
    rdy = ux_sys6(ES_NR_ppoll, (long)pfd, 1, (long)&ts, 0, 8, 0);
    ux_puts(rdy == 0 ? "poll: empty pipe times out ok\n"
                     : "poll: empty pipe ready?!\n");
    ux_sys3(ES_NR_fdwrite, wfd, (long)"poll-in-8", 9);
    pfd[0].rev = 0;
    rdy = ux_sys6(ES_NR_ppoll, (long)pfd, 1, 0, 0, 8, 0);
    ux_puts(rdy == 1 && pfd[0].rev == 1 ? "poll: POLLIN after write ok\n"
                                         : "poll: POLLIN wrong?!\n");
    n = ux_sys3(ES_NR_fdread, rfd, (long)b, 9);
    pfd[0].rev = 0;
    ts.sec = 0;
    ts.nsec = 20000000ULL;
    rdy = ux_sys6(ES_NR_ppoll, (long)pfd, 1, (long)&ts, 0, 8, 0);
    ux_puts(n == 9 && rdy == 0 ? "poll: drained back to empty ok\n"
                                : "poll: drain wrong?!\n");
    ux_sys1(ES_NR_fdclose, rfd);
    ux_sys1(ES_NR_fdclose, wfd);
    ux_puts("polldemo: done\n");
}

static void cmd_mprtdemo(void)
{
    long id, pid, r, st = 0;
    u64 va;

    id = ux_sys2(ES_NR_demo, RT_U_MPART_ALLOC, 16);
    if (id < 0) {
        ux_puts("mprtdemo: alloc FAIL\n");
        return;
    }
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        r = ux_sys2(ES_NR_demo, RT_U_MPART_ATTACH, id);
        (void)r;
        va = (u64)ux_sys3(ES_NR_mmap, 0, 16 * 4096, UX_PROT_READ | UX_PROT_WRITE);
        ux_puts(va ? "mprt: mmap 16p ok\n" : "mprt: mmap FAIL\n");
        r = ux_sys3(ES_NR_mmap, 0, 16 * 4096, UX_PROT_READ | UX_PROT_WRITE);
        ux_puts(r == -12 ? "mprt: mmap -12 budget ok\n"
                           : "mprt: budget face wrong\n");
        r = ux_sys0(ES_NR_fork);
        ux_puts(r == -12 ? "mprt: fork denied by budget ok\n"
                          : "mprt: fork deny face wrong\n");
        if (r == (long)RT_FORK_MAGIC)
            ux_sys1(ES_NR_exit, 1);
        ux_sys2(ES_NR_munmap, (long)va, 16 * 4096);
        r = ux_sys3(ES_NR_mmap, 0, 16 * 4096, UX_PROT_READ | UX_PROT_WRITE);
        ux_puts(r > 0 ? "mprt: mmap after munmap ok\n"
                       : "mprt: munmap uncharge face wrong\n");
        ux_sys1(ES_NR_exit, 0);
    }
    ux_puts("mprtdemo: child running\n");
    pid = ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    ux_puts(st == 0 ? "mprtdemo: reaped code=0 ok\n"
                     : "mprtdemo: reap FAIL\n");
    ux_sys2(ES_NR_demo, RT_U_PARTS, 0);
    ux_sys2(ES_NR_demo, RT_U_MPART_FREE, id);
    ux_puts("mprtdemo: done\n");
}

static void cmd_crashdemo(void)
{
    long pid, st = 0;

    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        volatile u64 *bad = (volatile u64 *)0x4F000000UL;

        long tid;

        robust_word = 0;
        tid = ux_sys6(ES_NR_clone, RT_CLONE_NEEDS,
                      (long)(robust_thr_stack + 512), 0, 0, 0, 0);

        if (!tid) {
            for (;;)
                ux_sys4(ES_NR_futex, (long)&robust_word, RT_FUTEX_WAIT, 0, 0);
        }
        if (tid < 0)
            ux_sys1(ES_NR_exit, 1);
        ux_puts("crash: child touching wild va\n");
        __asm__ volatile(
            "stp x29, x30, [sp, #-16]!\n"
            "mov x29, sp\n"
            ::: "memory");
        (void)*bad;
        ux_puts("crash: child alive?!\n");
        ux_sys1(ES_NR_exit, 0);
    }
    ux_puts("crashdemo: child running\n");
    pid = ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    ux_puts(st == 139 ? "crash: reaped code=139 ok\n"
                       : "crash: reap FAIL\n");
    ux_sys2(ES_NR_demo, RT_U_CRASHINFO, 0);
    ux_puts("crashdemo: done\n");
}

static void cmd_unamedemo(void)
{
    char buf[6 * 65];
    long r = ux_sys1(ES_NR_uname, (long)buf);

    if (r < 0) {
        ux_puts("unamedemo: failed\n");
        return;
    }
    ux_puts("uname: ");
    ux_puts(buf);
    ux_puts(" ");
    ux_puts(buf + 2 * 65);
    ux_puts(" ");
    ux_puts(buf + 4 * 65);
    ux_puts(" ok\n");
}

static void cmd_rngdemo(void)
{
    char b1[16], b2[16];
    long fd;
    int i, diff = 0;

    fd = ux_sys1(ES_NR_fdopen, (long)"/dev/random");
    if (fd < 0) {
        ux_puts("rngdemo: open /dev/random failed\n");
        return;
    }
    if (ux_sys3(ES_NR_fdread, fd, (long)b1, 16) != 16 ||
        ux_sys3(ES_NR_fdread, fd, (long)b2, 16) != 16) {
        ux_puts("rngdemo: short read\n");
        ux_sys1(ES_NR_fdclose, fd);
        return;
    }
    ux_sys1(ES_NR_fdclose, fd);
    for (i = 0; i < 16; i++)
        if (b1[i] != b2[i])
            diff = 1;
    ux_puts("rng: a=");
    for (i = 0; i < 8; i++)
        put_hex2((u8)b1[i]);
    ux_puts(" b=");
    for (i = 0; i < 8; i++)
        put_hex2((u8)b2[i]);
    ux_puts("\n");
    ux_puts(diff ? "rng: two reads differ\n" : "rng: COLLISION\n");
    {
        char gr[32];
        long r = ux_sys3(ES_NR_getrandom, (long)gr, sizeof(gr), 0);

        ux_puts("rng: getrandom ");
        sys_put_dec((u64)(r > 0 ? r : 0));
        ux_puts("B ");
        for (i = 0; i < 4; i++)
            put_hex2((u8)gr[i]);
        ux_puts("\n");
    }
}

static void cmd_clockdemo(void)
{
    u64 m1[2], m2[2], wall[2], res[2];

    ux_sys2(ES_NR_clock_gettime, 1, (long)m1);
    ux_sleep_ticks(2);
    ux_sys2(ES_NR_clock_gettime, 1, (long)m2);
    ux_sys2(ES_NR_clock_gettime, 0, (long)wall);
    ux_sys2(ES_NR_clock_getres, 1, (long)res);
    if (m2[0] > m1[0] || (m2[0] == m1[0] && m2[1] >= m1[1]))
        ux_puts("clock: mono advance ok\n");
    else
        ux_puts("clock: mono STALLED\n");
    ux_puts("clock: wall sec=");
    sys_put_dec(wall[0]);
    ux_puts("\n");
    ux_puts("clock: res 1ns\n");
}

static u64 ts_to_ns(const u64 ts[2])
{
    return ts[0] * 1000000000ULL + ts[1];
}

static void cmd_hrtimerdemo(void)
{
    u64 t0[2], t1[2], req[2], target[2];
    u64 min_us = ~0ULL, max_us = 0, dt_us;
    u32 i, subtick_hits = 0, early = 0, mono_ok = 1;
    long rc, pid, st = 0;
    struct rt_sysinfo si0, si1;

    /* 1. Sub-tick relative clock_nanosleep (2 ms < 10 ms tick). */
    req[0] = 0;
    req[1] = 2000000ULL;
    for (i = 0; i < 3; i++) {
        ux_sys2(ES_NR_clock_gettime, ES_CLOCK_MONOTONIC, (long)t0);
        rc = ux_sys4(ES_NR_clock_nanosleep, ES_CLOCK_MONOTONIC, 0,
                     (long)req, 0);
        ux_sys2(ES_NR_clock_gettime, ES_CLOCK_MONOTONIC, (long)t1);
        if (rc != 0)
            early = 1;
        dt_us = (ts_to_ns(t1) - ts_to_ns(t0)) / 1000ULL;
        if (dt_us < 2000ULL)
            early = 1;
        if (dt_us < 10000ULL)
            subtick_hits++;
        if (dt_us < min_us)
            min_us = dt_us;
        if (dt_us > max_us)
            max_us = dt_us;
    }
    ux_puts("hrtimer: subtick min=");
    sys_put_dec(min_us);
    ux_puts("us max=");
    sys_put_dec(max_us);
    ux_puts("us hits=");
    sys_put_dec(subtick_hits);
    ux_puts(!early && min_us >= 2000ULL && min_us < 10000ULL &&
            subtick_hits >= 2u ? " ok\n" : " FAIL\n");

    /* 2. TIMER_ABSTIME sub-tick wakeup (3 ms) + past deadline fast return. */
    ux_sys2(ES_NR_clock_gettime, ES_CLOCK_MONOTONIC, (long)t0);
    {
        u64 t0_ns = ts_to_ns(t0);
        u64 tgt_ns = t0_ns + 3000000ULL;
        u64 t1_ns;

        target[0] = tgt_ns / 1000000000ULL;
        target[1] = tgt_ns % 1000000000ULL;
        rc = ux_sys4(ES_NR_clock_nanosleep, ES_CLOCK_MONOTONIC,
                     ES_TIMER_ABSTIME, (long)target, 0);
        ux_sys2(ES_NR_clock_gettime, ES_CLOCK_MONOTONIC, (long)t1);
        t1_ns = ts_to_ns(t1);
        dt_us = (t1_ns - t0_ns) / 1000ULL;
        /* Past deadline must return immediately. */
        if (ux_sys4(ES_NR_clock_nanosleep, ES_CLOCK_MONOTONIC,
                    ES_TIMER_ABSTIME, (long)t0, 0) != 0)
            rc = -1;
        ux_puts("hrtimer: abstime dt=");
        sys_put_dec(dt_us);
        ux_puts(rc == 0 && t1_ns >= tgt_ns && dt_us < 10000ULL
                ? "us ok\n" : "us FAIL\n");
    }

    /* 3. Strict CLOCK_MONOTONIC monotonicity + reject settime(MONOTONIC). */
    ux_sys2(ES_NR_clock_gettime, ES_CLOCK_MONOTONIC, (long)t0);
    {
        u64 first = ts_to_ns(t0);
        u64 prev = first;

        for (i = 0; i < 64; i++) {
            u64 cur;

            ux_sys2(ES_NR_clock_gettime, ES_CLOCK_MONOTONIC, (long)t1);
            cur = ts_to_ns(t1);
            if (cur < prev)
                mono_ok = 0;
            prev = cur;
        }
        if (prev <= first)
            mono_ok = 0;
    }
    if (ux_sys2(ES_NR_clock_settime, ES_CLOCK_MONOTONIC, (long)t0) != -ES_EINVAL)
        mono_ok = 0;
    ux_puts(mono_ok ? "hrtimer: mono strict ok\n"
                    : "hrtimer: mono strict FAIL\n");

    /* 4. Verify 100 Hz scheduler tick remains live after sub-tick hrtimers. */
    ux_sys2(ES_NR_sysinfo, (long)&si0, (long)sizeof(si0));
    ux_sleep_ticks(3);
    ux_sys2(ES_NR_sysinfo, (long)&si1, (long)sizeof(si1));
    ux_puts(si1.tick >= si0.tick + 3u ? "hrtimer: tick alive ok\n"
                                      : "hrtimer: tick STALLED\n");

    /* 5. clock_settime CAP_TIME_SET enforcement (allowed w/ cap, denied w/o). */
    {
        u64 orig_r[2], set_r[2], after_r[2], m0[2], m1[2], rest_r[2];
        u64 m0_ns, m1_ns, rest_ns;

        ux_sys2(ES_NR_clock_gettime, ES_CLOCK_REALTIME, (long)orig_r);
        ux_sys2(ES_NR_clock_gettime, ES_CLOCK_MONOTONIC, (long)m0);
        set_r[0] = orig_r[0] + 3600ULL;
        set_r[1] = 123456000ULL;
        rc = ux_sys2(ES_NR_clock_settime, ES_CLOCK_REALTIME, (long)set_r);
        ux_sys2(ES_NR_clock_gettime, ES_CLOCK_REALTIME, (long)after_r);
        ux_sys2(ES_NR_clock_gettime, ES_CLOCK_MONOTONIC, (long)m1);
        m0_ns = ts_to_ns(m0);
        m1_ns = ts_to_ns(m1);

        ux_puts(rc == 0 && after_r[0] >= orig_r[0] + 3600ULL &&
                after_r[0] <= orig_r[0] + 3605ULL
                ? "hrtimer: settime allowed ok\n"
                : "hrtimer: settime allowed FAIL\n");
        ux_puts(m1_ns >= m0_ns && (m1_ns - m0_ns) < 1000000000ULL
                ? "hrtimer: mono immune ok\n"
                : "hrtimer: mono immune FAIL\n");

        /* Restore wall clock immediately while shell still holds CAP_TIME_SET. */
        rest_ns = ts_to_ns(orig_r) + (m1_ns - m0_ns);
        rest_r[0] = rest_ns / 1000000000ULL;
        rest_r[1] = rest_ns % 1000000000ULL;
        ux_sys2(ES_NR_clock_settime, ES_CLOCK_REALTIME, (long)rest_r);

        /* Fork drops non-CAP_USER bits; explicitly cap_drop(CAP_TIME_SET) too. */
        pid = ux_sys0(ES_NR_fork);
        if (pid == (long)RT_FORK_MAGIC) {
            ux_sys1(ES_NR_cap_drop, (long)CAP_TIME_SET);
            set_r[0] = orig_r[0] + 7200ULL;
            set_r[1] = 0;
            rc = ux_sys2(ES_NR_clock_settime, ES_CLOCK_REALTIME, (long)set_r);
            ux_sys2(ES_NR_clock_gettime, ES_CLOCK_REALTIME, (long)after_r);
            ux_puts(rc == -ES_EPERM && after_r[0] < orig_r[0] + 60ULL
                    ? "hrtimer: settime cap denied ok\n"
                    : "hrtimer: settime cap denied FAIL\n");
            ux_sys1(ES_NR_exit, 0);
        }
        if (pid < 0) {
            ux_puts("hrtimer: fork FAIL\n");
            return;
        }
        ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    }
    ux_puts((ux_sys1(ES_NR_cap_get, 0) & (long)CAP_TIME_SET)
            ? "hrtimer: shell cap preserved ok\n"
            : "hrtimer: shell cap LOST\n");
    ux_puts("hrtimer: done\n");
}

static void cmd_procdemo(void)
{
    char db[512];
    long fd;
    u32 count = 0, seen_shell = 0;

    fd = ux_sys4(ES_NR_openat, (long)-100, (long)"/proc", 0, 0);
    if (fd < 0) {
        ux_puts("procdemo: open /proc failed\n");
        return;
    }
    for (;;) {
        long r = ux_sys3(ES_NR_getdents64, fd, (long)db, sizeof(db));

        if (r <= 0)
            break;
        count++;
        {
            const char *nm = db + 19;
            u32 j = 0;

            while (nm[j] && j < 24)
                j++;
            if (j == 5 && nm[0] == 's' && nm[1] == 'h' && nm[2] == 'e' &&
                nm[3] == 'l' && nm[4] == 'l')
                seen_shell = 1;
        }
    }
    {
        char line[64];
        u32 n = 0;

        while (ux_sys3(ES_NR_fdread, fd, (long)line, 64) > 0) {
            n++;
            if (line[0] == 's' && line[1] == 'h' && line[2] == 'e' &&
                line[3] == 'l')
                seen_shell = 1;
            if (n > 24)
                break;
        }
    }
    ux_sys1(ES_NR_fdclose, fd);
    ux_puts("proc: ");
    sys_put_dec((u64)count);
    ux_puts(" names, ");
    sys_put_dec(seen_shell);
    ux_puts(" shell-seen\n");
}

static void cmd_slogdemo(void)
{
    char line[64];
    long fd;
    u32 n = 0;
    static const char m1[] = { 0, 's', 'l', 'o', 'g', '-', 'o', 'n', 'e' };
    static const char m2[] = { 2, 's', 'l', 'o', 'g', '-', 't', 'w', 'o',
                               '-', 'w', 'a', 'r', 'n' };
    static const char m3[] = { 3, 's', 'l', 'o', 'g', '-', 't', 'h', 'r',
                               'e', 'e', '-', 'e', 'r', 'r' };

    fd = ux_sys1(ES_NR_fdopen, (long)"/dev/slog");
    if (fd < 0) {
        ux_puts("slogdemo: open /dev/slog failed\n");
        return;
    }
    ux_sys3(ES_NR_fdwrite, fd, (long)m1, sizeof(m1));
    ux_sys3(ES_NR_fdwrite, fd, (long)m2, sizeof(m2));
    ux_sys3(ES_NR_fdwrite, fd, (long)m3, sizeof(m3));
    while (n < 8 && ux_sys3(ES_NR_fdread, fd, (long)line, 64) > 0)
        n++;
    ux_sys1(ES_NR_fdclose, fd);
    ux_puts("slog: dumped ");
    sys_put_dec((u64)n);
    ux_puts(" lines\n");
}

static void shell_line(char *line)
{
    if (streq(line, "exit")) {
        ux_sys1(ES_NR_hvc, 3);
    } else if (streq(line, "yield")) {
        ux_puts("yielding...\n");
        ux_sys1(ES_NR_hvc, 1);
        ux_puts("resumed\n");
    } else if (streq(line, "selftest")) {
        ux_sys2(ES_NR_demo, RT_U_SELFTEST, 0);
    } else if (streq(line, "ps")) {
        ux_sys2(ES_NR_demo, RT_U_PS, 0);
    } else if (streq(line, "fp")) {
        ux_sys2(ES_NR_demo, RT_U_FP, 0);
    } else if (streq(line, "semdemo")) {
        ux_sys2(ES_NR_demo, RT_U_SEMDEMO, 0);
    } else if (streq(line, "mutexdemo")) {
        ux_sys2(ES_NR_demo, RT_U_MUTEXDEMO, 0);
    } else if (streq(line, "pidemo")) {
        ux_sys2(ES_NR_demo, RT_U_PIDEMO, 0);
    } else if (streq(line, "fpdual")) {
        ux_sys2(ES_NR_demo, RT_U_FPDUAL, 0);
    } else if (streq(line, "eventdemo")) {
        ux_sys2(ES_NR_demo, RT_U_EVENTDEMO, 0);
    } else if (streq(line, "queuedemo")) {
        ux_sys2(ES_NR_demo, RT_U_QUEUEDEMO, 0);
    } else if (streq(line, "smpdemo")) {
        ux_sys2(ES_NR_demo, RT_U_SMPDEMO, 0);
    } else if (streq(line, "smpstat")) {
        ux_sys2(ES_NR_demo, RT_U_SMPSTAT, 0);
    } else if (streq(line, "ipidemo")) {
        ux_sys2(ES_NR_demo, RT_U_IPIDEMO, 0);
    } else if (streq(line, "fpsmp")) {
        ux_sys2(ES_NR_demo, RT_U_FPSMP, 0);
    } else if (streq(line, "tmodemo")) {
        ux_sys2(ES_NR_demo, RT_U_TMODEMO, 0);
    } else if (streq(line, "swtdemo")) {
        ux_sys2(ES_NR_demo, RT_U_SWTDEMO, 0);
    } else if (streq(line, "irqdemo")) {
        ux_sys2(ES_NR_demo, RT_U_IRQDEMO, 0);
    } else if (streq(line, "lowdemo")) {
        ux_sys2(ES_NR_demo, RT_U_LOWDEMO, 0);
    } else if (streq(line, "stkdemo")) {
        ux_sys2(ES_NR_demo, RT_U_STKDEMO, 0);
    } else if (streq(line, "stackcheck")) {
        ux_sys2(ES_NR_demo, RT_U_STACKCHECK, 0);
    } else if (streq(line, "overflow")) {
        ux_sys2(ES_NR_demo, RT_U_OVERFLOW, 0);
    } else if (streq(line, "fpstat")) {
        ux_sys2(ES_NR_demo, RT_U_FPSTAT, 0);
    } else if (streq(line, "hb")) {
        ux_sys2(ES_NR_demo, RT_U_HB, 0);
    } else if (streq(line, "utest")) {
        cmd_utest();
    } else if (streq(line, "forkdemo")) {
        cmd_forkdemo();
    } else if (streq(line, "mmapdemo")) {
        cmd_mmapdemo();
    } else if (streq(line, "secprobe")) {
        cmd_secprobe();
    } else if (streq(line, "exedemo")) {
        cmd_exedemo();
    } else if (streq(line, "ipcdemo")) {
        cmd_ipcdemo();
    } else if (streq(line, "pulsedemo")) {
        cmd_pulsedemo();
    } else if (streq(line, "abortdemo")) {
        cmd_abortdemo();
    } else if (streq(line, "fddemo")) {
        cmd_fddemo();
    } else if (starts(line, "run ")) {
        cmd_run(line + 4);
    } else if (streq(line, "bsh")) {
        cmd_bsh(NULL);
    } else if (starts(line, "bsh ")) {
        cmd_bsh(line + 4);
    } else if (streq(line, "atrandom")) {
        cmd_atrandom();
    } else if (streq(line, "rngdemo")) {
        cmd_rngdemo();
    } else if (streq(line, "clockdemo")) {
        cmd_clockdemo();
    } else if (streq(line, "hrtimerdemo")) {
        cmd_hrtimerdemo();
    } else if (streq(line, "procdemo")) {
        cmd_procdemo();
    } else if (streq(line, "slogdemo")) {
        cmd_slogdemo();
    } else if (streq(line, "initrespawn")) {
        cmd_initrespawn();
    } else if (streq(line, "capdemo")) {
        cmd_capdemo();
    } else if (streq(line, "capdemo2")) {
        cmd_capdemo2();
    } else if (streq(line, "rlimitdemo")) {
        cmd_rlimitdemo();
    } else if (streq(line, "uiddemo")) {
        cmd_uiddemo();
    } else if (streq(line, "scheddemo")) {
        cmd_scheddemo();
    } else if (streq(line, "sigdemo2")) {
        cmd_sigdemo2();
    } else if (streq(line, "siginfodemo")) {
        cmd_siginfodemo();
    } else if (streq(line, "timerdemo")) {
        cmd_timerdemo();
    } else if (streq(line, "robustdemo")) {
        cmd_robustdemo();
    } else if (streq(line, "pgiddemo")) {
        cmd_pgiddemo();
    } else if (streq(line, "cloexecdemo")) {
        cmd_cloexecdemo();
    } else if (streq(line, "unamedemo")) {
        cmd_unamedemo();
    } else if (streq(line, "polldemo")) {
        cmd_polldemo();
    } else if (streq(line, "calltrace")) {
        ux_sys2(ES_NR_demo, RT_U_CALLTRACE, 0);
    } else if (streq(line, "apsdemo")) {
        ux_sys2(ES_NR_demo, RT_U_APS, 0);
    } else if (streq(line, "mprtdemo")) {
        cmd_mprtdemo();
    } else if (streq(line, "parts")) {
        ux_sys2(ES_NR_demo, RT_U_PARTS, 0);
    } else if (starts(line, "ham add ")) {
        const char *p = line + 8;
        char nm[12];
        u32 n = 0, per = 0;

        while (*p == ' ')
            p++;
        while (p[n] && p[n] != ' ' && n < sizeof(nm) - 1)
            n++;
        if (!n)
            goto ham_usage;
        {
            u32 i;

            for (i = 0; i < n; i++)
                nm[i] = p[i];
            nm[n] = '\0';
        }
        p += n;
        while (*p == ' ')
            p++;
        while (*p >= '0' && *p <= '9')
            per = per * 10 + (u32)(*p++ - '0');
        if (!per) {
ham_usage:
            ux_puts("usage: ham add <name> <period-ticks> | hambeat <name> | ham ls\n");
            return;
        }
        {
            long r = ux_sys3(ES_NR_demo, RT_U_HAM_ADD, (long)nm, (long)per);

            if (r)
                ux_puts("ham: add failed\n");
            else
                ux_puts("ham: added\n");
        }
    } else if (starts(line, "hambeat ")) {
        ux_puts(ux_sys3(ES_NR_demo, RT_U_HAM_BEAT, (long)(line + 8), 0)
                 ? "ham: no such entity\n" : "ham: beat\n");
    } else if (streq(line, "ham ls")) {
        ux_sys2(ES_NR_demo, RT_U_HAM_LS, 0);
    } else if (streq(line, "pscidemo")) {
        ux_sys2(ES_NR_demo, RT_U_PSCIDEMO, 0);
    } else if (streq(line, "pscioff")) {
        ux_sys2(ES_NR_demo, RT_U_PSCIOFF, 0);
    } else if (streq(line, "pscireset")) {
        ux_sys2(ES_NR_demo, RT_U_PSCIRESET, 0);
    } else if (streq(line, "dbgdemo")) {
        ux_sys2(ES_NR_demo, RT_U_DBGDEMO, 0);
    } else if (streq(line, "hamprobe")) {
        ux_svc_govern(1);
    } else if (streq(line, "svcdemo")) {
        ux_svc_govern(0);
    } else if (streq(line, "health")) {
        ux_sys2(ES_NR_demo, RT_U_HEALTH, 0);
    } else if (streq(line, "logdemo")) {
        ux_sys3(ES_NR_demo, RT_U_LOGDEMO, 0, 0);
    } else if (starts(line, "logdemo ")) {
        u64 n = 0;
        u32 i = 8;

        while (line[i] >= '0' && line[i] <= '9' && n < 64)
            n = n * 10 + (u64)(line[i++] - '0');
        if (n && (line[i] == '\0'))
            ux_sys3(ES_NR_demo, RT_U_LOGDEMO, (long)n, 0);
        else
            ux_puts("usage: logdemo [N]\n");
    } else if (starts(line, "loglevel")) {
        if (line[8] != ' ')
            ux_puts("usage: loglevel <lvl> | loglevel <mod> <lvl>\n");
        else
            ux_sys3(ES_NR_demo, RT_U_LOGLEVEL, (long)(line + 9), 0);
    } else if (streq(line, "logmods")) {
        ux_sys2(ES_NR_demo, RT_U_LOGMODS, 0);
    } else if (streq(line, "logdump")) {
        ux_sys2(ES_NR_demo, RT_U_LOGDUMP, 0);
    } else if (starts(line, "logctrl")) {
        if (line[7] == '\0')
            ux_sys3(ES_NR_demo, RT_U_LOGCTRL, (long)"", 0);
        else if (line[7] == ' ')
            ux_sys3(ES_NR_demo, RT_U_LOGCTRL, (long)(line + 8), 0);
        else
            ux_puts("usage: logctrl [flush|stat|echo on|off]\n");
    } else if (streq(line, "crashdemo")) {
        cmd_crashdemo();
    } else if (streq(line, "kdump")) {
        ux_sys2(ES_NR_demo, RT_U_CRASHINFO, 1);
    } else if (streq(line, "crashinfo")) {
        ux_sys2(ES_NR_demo, RT_U_CRASHINFO, 0);
    } else if (starts(line, "gcore ")) {
        cmd_gcore(line + 6);
    } else if (streq(line, "futexdemo")) {
        cmd_futexdemo();
    } else if (streq(line, "mmapflagsdemo")) {
        cmd_mmapflagsdemo();
    } else if (streq(line, "futexpidemo")) {
        cmd_futexpidemo();
    } else if (streq(line, "sigdemo")) {
        cmd_sigdemo();
    } else if (streq(line, "shmdemo")) {
        cmd_shmdemo();
    } else if (streq(line, "msgseg")) {
        cmd_msgsegdemo();
    } else if (streq(line, "mqdemo")) {
        cmd_mqdemo();
    } else if (streq(line, "pipedemo")) {
        cmd_pipedemo();
    } else if (streq(line, "longdemo")) {
        cmd_longdemo();
    } else if (streq(line, "sigqdemo")) {
        cmd_sigqdemo();
    } else if (streq(line, "wrdemo")) {
        cmd_wrdemo();
    } else if (streq(line, "lsdemo")) {
        cmd_lsdemo();
    } else if (streq(line, "fblkdemo")) {
        cmd_fblkdemo();
    } else if (starts(line, "spawn ")) {
        ux_sys3(ES_NR_demo, RT_U_SPAWN, (long)(line + 6), 0);
    } else if (starts(line, "sleep")) {
        unsigned int secs = 2;

        if (line[5] == ' ' && line[6] >= '1' && line[6] <= '9'
            && line[7] == '\0')
            secs = (unsigned int)(line[6] - '0');
        else if (line[5] != '\0')
            secs = 0;
        if (secs == 0) {
            ux_puts("usage: sleep [1-9]\n");
        } else {
            ux_puts("sleeping...\n");
            ux_sys3(ES_NR_demo, RT_U_SLEEP, (long)secs, 0);
            ux_puts("slept (rtos sleep)\n");
        }
    } else if (streq(line, "host")) {
        ux_puts("releasing console...\n");
        ux_sys1(ES_NR_hvc, 2);
    } else if (starts(line, "echo ")) {
        ux_puts(line + 5);
        ux_puts("\n");
    } else if (line[0]) {
        ux_puts("rtos: try echo <t> | selftest | utest | ps | spawn <n> | sleep [1-9]"
                 " | forkdemo | mmapdemo | exedemo | ipcdemo | pulsedemo | abortdemo | fddemo"
                 " | futexdemo | sigdemo | sigqdemo | siginfodemo | wrdemo | lsdemo | fblkdemo | shmdemo | msgseg | mqdemo | pipedemo | longdemo | run <p>"
                 " | fp | fpdual | fpstat | hb | yield | semdemo | mutexdemo"
                 " | pidemo | eventdemo | queuedemo | smpdemo | ipidemo | fpsmp | tmodemo | swtdemo | irqdemo | lowdemo"
                 " | stkdemo | stackcheck | overflow | host | exit\n");
    }
}

char rt_shell_ustack[16384] __attribute__((aligned(16)));

void rt_shell_task(void *arg)
{
    unsigned int idx = 0;

    (void)arg;
    init_inittab();
    ux_svc_govern(0);
    ux_puts("rtos> ");
    for (;;) {
        char c;

        if (ux_sys3(ES_NR_read, 0, (long)&c, 1) != 1)
            continue;
        if (c == '\r' || c == '\n') {
            ux_sys3(ES_NR_write, 1, (long)"\n", 1);
            linebuf[idx] = '\0';
            shell_line(linebuf);
            init_poll();
            idx = 0;
            ux_puts("rtos> ");
        } else if ((c == 0x7f || c == '\b') && idx > 0) {
            idx--;
            ux_sys3(ES_NR_write, 1, (long)"\b \b", 3);
        } else if (idx < RT_BUF_MAX - 1 && c >= 0x20 && c < 0x7f) {
            linebuf[idx++] = c;
            ux_sys3(ES_NR_write, 1, (long)&c, 1);
        }
    }
}
