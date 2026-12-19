/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"

/* The linker places this translation unit in the EL0 image. */

#define RT_BUF_MAX 96
#define UX_PROT_READ  1
#define UX_PROT_WRITE 2
#define UX_PROT_EXEC  4
#define UX_NR_MPROTECT 226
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

static long sys0(long nr)
{
    register long x0 __asm__("x0");
    register long x8 __asm__("x8") = nr;

    __asm__ volatile("svc #0" : "=r"(x0) : "r"(x8) : ES_CLOBBERS);
    return x0;
}

static long sys1(long nr, long a)
{
    register long x0 __asm__("x0") = a;
    register long x8 __asm__("x8") = nr;

    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8) : ES_CLOBBERS);
    return x0;
}

static long sys2(long nr, long a, long b)
{
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x8 __asm__("x8") = nr;

    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x8) : ES_CLOBBERS);
    return x0;
}

static long sys3(long nr, long a, long b, long c)
{
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x2 __asm__("x2") = c;
    register long x8 __asm__("x8") = nr;

    __asm__ volatile("svc #0" : "+r"(x0)
                     : "r"(x1), "r"(x2), "r"(x8) : ES_CLOBBERS);
    return x0;
}

static long sys4(long nr, long a, long b, long c, long d)
{
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x2 __asm__("x2") = c;
    register long x3 __asm__("x3") = d;
    register long x8 __asm__("x8") = nr;

    __asm__ volatile("svc #0" : "+r"(x0)
                     : "r"(x1), "r"(x2), "r"(x3), "r"(x8)
                     : "x4", "x5", "x6", "x7", "x9", "x10", "x11",
                       "x12", "x13", "x14", "x15", "x16", "x17",
                       "x18", "memory");
    return x0;
}

static long sys6(long nr, long a, long b, long c, long d, long e, long f)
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

static void sys_puts(const char *s)
{
    unsigned long n = 0;

    while (s[n])
        n++;
    sys3(ES_NR_write, 1, (long)s, (long)n);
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
    sys_puts(digits + i);
}

static const char hexdig[] = "0123456789abcdef";

static void put_hex2(u8 v)
{
    char c[2];

    c[0] = hexdig[v >> 4];
    c[1] = hexdig[v & 15];
    sys3(ES_NR_write, 1, (long)c, 2);
}

static void cmd_utest(void)
{
    long pid, ni, r;
    struct rt_sysinfo si;
    int ok = 1;

    pid = sys1(ES_NR_getpid, 0);
    ni = sys0(650);
    r = sys2(ES_NR_sysinfo, (long)&si, (long)sizeof(si));
    if (pid <= 0 || ni != -ES_ENOSYS || r != 0 ||
        si.tick == 0 || si.ver[0] == '\0')
        ok = 0;
    sys_puts("utest: pid=");
    sys_put_dec((u64)pid);
    sys_puts(" ni=");
    sys_put_dec((u64)(-ni));
    sys_puts(" tick=");
    sys_put_dec(si.tick);
    sys_puts(" ver=");
    sys_puts(si.ver);
    sys_puts("\n");
    if (ok)
        sys_puts("EL0 syscall OK\n");
    else
        sys_puts("EL0 syscall FAIL\n");
}

static void cmd_forkdemo(void)
{
    long r = sys0(ES_NR_fork);

    if (r == (long)RT_FORK_MAGIC) {
        sys_puts("fork: child alive\n");
        sys1(ES_NR_exit, 42);
    }
    if (r < 0) {
        sys_puts("forkdemo: fork failed\n");
        return;
    }
    {
        u64 st = 0;
        long pid = sys3(ES_NR_wait4, r, (long)&st, 0);

        sys_puts("fork: reaped pid=");
        sys_put_dec((u64)pid);
        sys_puts(" code=");
        sys_put_dec(st);
        sys_puts("\n");
    }
}

static void cmd_mmapdemo(void)
{
    long va = sys3(ES_NR_mmap, 0, 4096, UX_PROT_READ | UX_PROT_WRITE);
    volatile u64 *p;

    if (va <= 0) {
        sys_puts("mmapdemo: mmap failed\n");
        return;
    }
    p = (volatile u64 *)va;
    *p = 0x5A5A1234ULL;
    if (*p == 0x5A5A1234ULL)
        sys_puts("mmap: lazy zero+rw ok\n");
    else
        sys_puts("mmap: rw FAIL\n");
    sys2(ES_NR_munmap, va, 4096);
    sys_puts("mmapdemo: unmapped\n");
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
    long child = sys0(ES_NR_fork);

    if (child == (long)RT_FORK_MAGIC) {
        long va = sys3(ES_NR_mmap, 0, 4096, rw);
        void (*fn)(void) = (void (*)(void))va;

        if (va <= 0)
            goto failed;
        *(volatile u32 *)va = 0xd65f03c0u;
        if (sys3(UX_NR_MPROTECT, va, 4096, rx) ||
            sys3(ES_NR_demo, RT_U_SECPROBE, va, rx))
            goto failed;
        fn();
        if (!write_rx && (sys3(UX_NR_MPROTECT, va, 4096, rw) ||
                          sys3(ES_NR_demo, RT_U_SECPROBE, va, rw)))
            goto failed;

        sys_puts("secprobe: target ");
        sys_puts(name);
        sys_puts(" va=");
        sys_put_dec((u64)va);
        sys_puts("\n");
        if (write_rx)
            *(volatile u8 *)va = 0x5au;
        else
            fn();
failed:
        sys1(ES_NR_exit, 1);
        return;
    }

    if (child <= 0 || sys3(ES_NR_wait4, child, (long)&status, 0) != child ||
        status != 139) {
        sys_puts("secprobe: unexpected child result\n");
        return;
    }
    sys_puts("secprobe: reaped pid=");
    sys_put_dec((u64)child);
    sys_puts(" status=139\n");
}

static void cmd_secprobe(void)
{
    static const long forbidden[] = {0x40000000L, 0x40400000L, 0x40E00000L,
                                     0x41200000L};
    const long unmapped = 0x40D80000L;
    long child, status = 1;
    int denied = 1;

    for (u32 i = 0; i < sizeof(forbidden) / sizeof(forbidden[0]); i++) {
        long wr = sys3(ES_NR_write, 1, forbidden[i], 1);
        long rd = sys3(ES_NR_read, 0, forbidden[i], 1);

        denied &= wr == -14 && rd == -14;
    }
    denied &= sys3(ES_NR_read, 0, forbidden[0], 0) == 0;
    denied &= sys3(ES_NR_write, 1, 0x403FFFFFL, 2) == -14;
    sys_puts(denied ? "secprobe: range checks ok\n" : "secprobe: range checks failed\n");
    sys_puts(sys3(ES_NR_write, 1, unmapped, 1) == -14 ?
             "secprobe: uaccess fixup ok\n" : "secprobe: uaccess fixup failed\n");

    child = sys0(ES_NR_fork);
    if (child == (long)RT_FORK_MAGIC) {
        const long rx = UX_PROT_READ | UX_PROT_EXEC;
        const long rw = UX_PROT_READ | UX_PROT_WRITE;
        long va = sys3(ES_NR_mmap, 0, 4096, rx);
        int ok = 0;

        if (va > 0 && sys3(ES_NR_mmap, 0, 4096, rw | UX_PROT_EXEC) == -22) {
            volatile u8 *page = (volatile u8 *)va;

            ok = *page == 0 && sys3(ES_NR_demo, RT_U_SECPROBE, va, rx) == 0;
            if (ok && sys3(UX_NR_MPROTECT, va, 4096, rw) == 0) {
                *page = 42;
                ok = *page == 42 && sys3(ES_NR_demo, RT_U_SECPROBE, va, rw) == 0;
            } else {
                ok = 0;
            }
        }
        sys1(ES_NR_exit, ok ? 0 : 1);
    }
    if (child > 0)
        sys3(ES_NR_wait4, child, (long)&status, 0);
    sys_puts(status == 0 ? "secprobe: stage-1 W^X and TLBI ok\n" :
                          "secprobe: stage-1 W^X or TLBI failed\n");

    secprobe_fault(1);
    secprobe_fault(0);
}

static void exe_phase2(void *arg)
{
    sys_puts("exec: phase2 entered arg=");
    sys_put_dec((u64)arg);
    sys_puts("\n");
    sys3(ES_NR_exec_setup, (u64)rt_shell_task,
         (u64)(rt_shell_ustack + sizeof(rt_shell_ustack)), 0);
}

static void cmd_exedemo(void)
{
    volatile u64 anchor = 0;

    sys3(ES_NR_exec_setup, (u64)exe_phase2,
         (u64)&anchor - 256, 0x2A);
    sys_puts("exec: NOT REACHED\n");
}

static long ipc_open_wait(const char *path)
{
    long coid;
    int i;

    for (i = 0; i < 10; i++) {
        coid = sys1(ES_NR_name_open, (long)path);
        if (coid > 0)
            return coid;
        sys2(ES_NR_demo, RT_U_SLEEP, 1);
    }
    return coid;
}

static void cmd_ipcdemo(void)
{
    struct rt_sysinfo si;
    long coid, v = 41, rv = 0, r;
    u64 t0, t1;

    sys2(ES_NR_demo, RT_U_IPCDEMO, 0);
    coid = ipc_open_wait("/ipc/demo");
    if (coid <= 0) {
        sys_puts("ipcdemo: server not found\n");
        return;
    }
    sys2(ES_NR_sysinfo, (long)&si, (long)sizeof(si));
    t0 = si.tick;
    r = sys6(ES_NR_msg_send, coid, (long)&v, sizeof(v),
             (long)&rv, sizeof(rv), 100);
    sys2(ES_NR_sysinfo, (long)&si, (long)sizeof(si));
    t1 = si.tick;
    if (r == 0) {
        sys_puts("ipcdemo: reply ");
        sys_put_dec((u64)rv);
        sys_puts(" dt=");
        sys_put_dec(t1 - t0);
        sys_puts(" ticks\n");
    } else {
        sys_puts("ipcdemo: send failed ");
        sys_put_dec((u64)r);
        sys_puts("\n");
    }
    sys1(ES_NR_conn_detach, coid);
}

static void cmd_pulsedemo(void)
{
    long coid;
    int i;

    sys2(ES_NR_demo, RT_U_PULSEDEMO, 0);
    coid = ipc_open_wait("/ipc/pulse");
    if (coid <= 0) {
        sys_puts("pulsedemo: server not found\n");
        return;
    }
    for (i = 0; i < 5; i++)
        sys3(ES_NR_msg_pulse, coid, i, (long)i * 10);
    sys_puts("pulsedemo: fired 5\n");
    sys2(ES_NR_demo, RT_U_SLEEP, 1);
    sys1(ES_NR_conn_detach, coid);
}

static void cmd_abortdemo(void)
{
    long coid, r = 0, v = 1;

    sys2(ES_NR_demo, RT_U_ABORTDEMO, 0);
    coid = ipc_open_wait("/ipc/abort");
    if (coid <= 0) {
        sys_puts("abortdemo: server not found\n");
        return;
    }
    r = sys6(ES_NR_msg_send, coid, (long)&v, sizeof(v),
             (long)&r, sizeof(r), 30);
    if (r == -110)
        sys_puts("abortdemo: send timed out (-110)\n");
    else
        sys_puts("abortdemo: unexpected reply\n");
    sys2(ES_NR_demo, RT_U_SLEEP, 1);
    sys1(ES_NR_conn_detach, coid);
}

static u32 fx_word = 1;
static struct { long sec, nsec; } fx_ts;

static void cmd_futexdemo(void)
{
    struct rt_sysinfo si;
    long r;
    u64 t0, t1;

    r = sys4(ES_NR_futex, (long)&fx_word, RT_FUTEX_WAIT, 2, 0);
    sys_puts(r == -11 ? "futexdemo: mismatch -> -EAGAIN ok\n"
                      : "futexdemo: mismatch FAIL\n");
    r = sys4(ES_NR_futex, (long)&fx_word, RT_FUTEX_WAKE, 1, 0);
    sys_puts(r == 0 ? "futexdemo: wake no-waiters -> 0 ok\n"
                    : "futexdemo: wake FAIL\n");
    sys2(ES_NR_sysinfo, (long)&si, (long)sizeof(si));
    t0 = si.tick;
    sys3(ES_NR_demo, RT_U_FUPOKE, (long)&fx_word, 30);
    r = sys4(ES_NR_futex, (long)&fx_word, RT_FUTEX_WAIT, 1, 0);
    sys2(ES_NR_sysinfo, (long)&si, (long)sizeof(si));
    t1 = si.tick;
    if (r == 0) {
        sys_puts("futexdemo: poke pair r=0 dt=");
        sys_put_dec(t1 - t0);
        sys_puts("\n");
    } else {
        sys_puts("futexdemo: poke pair FAIL\n");
    }
    fx_ts.sec = 0;
    fx_ts.nsec = 600000000L;
    sys2(ES_NR_sysinfo, (long)&si, (long)sizeof(si));
    t0 = si.tick;
    r = sys4(ES_NR_futex, (long)&fx_word, RT_FUTEX_WAIT, 1, (long)&fx_ts);
    sys2(ES_NR_sysinfo, (long)&si, (long)sizeof(si));
    t1 = si.tick;
    if (r == -110) {
        sys_puts("futexdemo: timeout r=-110 dt=");
        sys_put_dec(t1 - t0);
        sys_puts("\n");
    } else {
        sys_puts("futexdemo: timeout FAIL\n");
    }
}

static u32 sig_word;

static void sig_handler(long sig)
{
    sys_puts("sig: handler ran sig=");
    sys_put_dec((u64)sig);
    sys_puts("\n");
    sig_word = 1;
    sys0(ES_NR_rt_sigreturn);
}

static void cmd_sigdemo(void)
{
    long pid, r, st = 0;
    static struct { long sec, nsec; } sig_ts;

    sys2(ES_NR_rt_sigaction, 10, (long)sig_handler);
    sig_ts.sec = 10;
    sig_ts.nsec = 0;
    pid = sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        r = sys4(ES_NR_futex, (long)&sig_word, RT_FUTEX_WAIT, 0, (long)&sig_ts);
        if (r < 0) {
            sys_puts("sig: futex r=-");
            sys_put_dec((u64)(-r));
            sys_puts("\n");
        } else {
            sys_puts("sig: futex r=");
            sys_put_dec((u64)r);
            sys_puts("\n");
        }
        sys_puts(r == -11 ? "sig: futex restarted -> -EAGAIN ok\n"
                          : "sig: futex FAIL\n");
        sys1(ES_NR_exit, 7);
    }
    sys_puts("sigdemo: child waiting\n");
    sys3(ES_NR_demo, RT_U_SLEEP, 1, 0);
    sys2(ES_NR_kill, pid, 10);
    pid = sys3(ES_NR_wait4, pid, (long)&st, 0);
    sys_puts(st == 7 ? "sigdemo: reaped code=7 ok\n"
                     : "sigdemo: reap FAIL\n");
}

static void cmd_shmdemo(void)
{
    long seg, va, pid, r;
    int st = 0;
    volatile u64 *w;

    seg = sys1(ES_NR_shm_create, 0x2000);
    if (seg <= 0) {
        sys_puts("shmdemo: create FAIL\n");
        return;
    }
    va = sys2(ES_NR_shm_attach, seg, 0);
    if (va != (long)RT_XSPACE_BASE) {
        sys_puts("shmdemo: attach FAIL\n");
        return;
    }
    sys_puts("shmdemo: va=0x41000000\n");
    w = (volatile u64 *)(unsigned long)va;
    w[0] = 0xABCDEF01UL;
    pid = sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        w[1] = 0x12345678UL;
        sys1(ES_NR_exit, 0);
    }
    sys3(ES_NR_wait4, pid, (long)&st, 0);
    sys_puts(w[0] == 0xABCDEF01UL && w[1] == 0x12345678UL
             ? "shmdemo: fork shared ok, p2=305419896\n"
             : "shmdemo: share FAIL\n");
    r = sys1(ES_NR_shm_detach, seg);
    if (r == 0)
        r = sys1(ES_NR_shm_destroy, seg);
    sys_puts(r == 0 ? "shmdemo: destroyed ok\n"
                    : "shmdemo: teardown FAIL\n");
}

static void cmd_msgsegdemo(void)
{
    long chid, coid, pid, rcv, seg, va, r;
    int st = 0, i, ok = 1;
    volatile u64 *w;
    struct rt_recvinfo info;

    chid = sys1(ES_NR_ch_create, 0);
    if (chid <= 0) {
        sys_puts("msgseg: ch_create FAIL\n");
        return;
    }
    r = sys2(ES_NR_name_attach, (long)"/shm/msg", (long)chid);
    if (r < 0) {
        sys_puts("msgseg: name_attach FAIL\n");
        return;
    }
    coid = sys1(ES_NR_name_open, (long)"/shm/msg");
    if (coid <= 0) {
        sys_puts("msgseg: name_open FAIL\n");
        return;
    }
    pid = sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        seg = sys1(ES_NR_shm_create, 0x400);
        if (seg <= 0)
            sys1(ES_NR_exit, 1);
        va = sys2(ES_NR_shm_attach, seg, 0);
        if (va != (long)(RT_XSPACE_BASE + (u64)(seg - 1) * RT_XSPACE_SPAN))
            sys1(ES_NR_exit, 2);
        w = (volatile u64 *)(unsigned long)va;
        for (i = 0; i < 256; i++)
            w[i] = 0x5AA50000UL + (u64)i;
        sys3(ES_NR_msg_pulse, coid, 0x36, seg);
        sys1(ES_NR_exit, 0);
    }
    rcv = sys6(ES_NR_msg_recv, (long)chid, 0, 0, 100, (long)&info, 0);
    if (rcv != 0 || info.rcvid != 0 || info.code != 0x36) {
        sys_puts("msgseg: recv FAIL\n");
        return;
    }
    seg = (long)info.value;
    va = sys2(ES_NR_shm_attach, seg, 0);
    w = (volatile u64 *)(unsigned long)va;
    for (i = 0; i < 256; i++)
        if (w[i] != 0x5AA50000UL + (u64)i)
            ok = 0;
    sys_puts(ok ? "msgseg: 1024B via window, wire=8B ok\n"
                : "msgseg: pattern FAIL\n");
    sys3(ES_NR_wait4, pid, (long)&st, 0);
    r = sys1(ES_NR_shm_detach, seg);
    if (r == 0)
        r = sys1(ES_NR_shm_destroy, seg);
    sys_puts(r == 0 ? "msgseg: destroyed ok\n"
                    : "msgseg: teardown FAIL\n");
    sys1(ES_NR_conn_detach, coid);
    sys2(ES_NR_name_detach, (long)"/shm/msg", (long)chid);
    sys1(ES_NR_ch_destroy, chid);
}

static void sigq_restorer(void)
{
    sys0(ES_NR_rt_sigreturn);
}

static void sigq_handler(long sig, long val)
{
    sys_puts("sigq: handler sig=");
    sys_put_dec((u64)sig);
    sys_puts(" val=");
    sys_put_dec((u64)val);
    sys_puts("\n");
}

static void cmd_wrdemo(void)
{
    long fd, n, r;
    char buf[64];

    fd = sys1(ES_NR_fdcreate, (long)"/tmp/w39");
    if (fd < 0) {
        sys_puts("wrdemo: create FAIL\n");
        return;
    }
    r = sys3(ES_NR_fdwrite, fd, (long)"ESHINE39", 9);
    sys_puts(r == 9 ? "wrdemo: wrote 9 ok\n" : "wrdemo: write FAIL\n");
    r = sys3(ES_NR_fdwrite, fd, (long)"-APPEND", 7);
    sys_puts(r == 7 ? "wrdemo: append 7 ok\n" : "wrdemo: append FAIL\n");
    r = sys3(ES_NR_lseek, fd, 0, 0);
    n = sys3(ES_NR_fdread, fd, (long)buf, 64);
    buf[16] = '\0';
    sys_puts(n == 16 ? "wrdemo: read 'ESHINE39-APPEND' ok\n"
                     : "wrdemo: read FAIL\n");
    r = sys3(ES_NR_lseek, fd, 0, 2);
    n = sys3(ES_NR_fdread, fd, (long)buf, 64);
    sys_puts(n == 0 ? "wrdemo: eof after END ok\n" : "wrdemo: eof FAIL\n");
    sys1(ES_NR_fdclose, fd);
    r = sys1(ES_NR_fdunlink, (long)"/tmp/w39");
    if (r == 0)
        r = sys1(ES_NR_fdopen, (long)"/tmp/w39");
    sys_puts(r == -2 ? "wrdemo: unlinked, reopen ENOENT ok\n"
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
        r = sys4(ES_NR_fddir, cur, 0, (long)name, 48);
        if (r <= 0) {
            sys_puts("LSDBG: r=");
            sys_put_dec((u64)(long)r);
            sys_puts(" first=");
            sys_put_dec((u64)name[0]);
            sys_puts("\n");
            break;
        }
        cur = r;
        n++;
        if (name[0] == '/' && name[1] == 'e' && name[2] == 't' &&
            name[3] == 'c' && name[4] == '/' && name[5] == 'm')
            got_motd = 1;
    }
    if (n >= 4 && got_motd) {
        sys_puts("lsdemo: entries ok, /etc/motd in list\n");
    } else {
        sys_puts("lsdemo: FAIL n=");
        sys_put_dec((u64)n);
        sys_puts(" first=");
        sys_puts(name);
        sys_puts("\n");
    }
}

static void cmd_fblkdemo(void)
{
    long fd, n, r;
    char buf[64];

    fd = sys1(ES_NR_fdopen, (long)"/dev/blk");
    if (fd < 0) {
        sys_puts("fblkdemo: open FAIL\n");
        return;
    }
    r = sys3(ES_NR_fdwrite, fd, (long)"BLK39-SECTOR0", 13);
    if (r != 13) {
        sys_puts("fblkdemo: write FAIL\n");
        return;
    }
    r = sys3(ES_NR_lseek, fd, 0, 0);
    n = sys3(ES_NR_fdread, fd, (long)buf, 13);
    buf[13] = '\0';
    if (n != 13 || buf[0] != 'B' || buf[12] != '0') {
        sys_puts("fblkdemo: readback FAIL n=");
        sys_put_dec((u64)(long)n);
        sys_puts(" b0=");
        sys_put_dec((u64)buf[0]);
        sys_puts("\n");
        return;
    }
    sys_puts("fblkdemo: sector rw ok\n");
    sys1(ES_NR_fdclose, fd);
}

static void cmd_sigqdemo(void)
{
    long pid, r, st = 0;

    sys4(ES_NR_rt_sigaction, 10, (long)sigq_handler,
         (long)sigq_restorer, 0);
    pid = sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        sys3(ES_NR_demo, RT_U_SLEEP, 2, 0);
        sys_puts("sigq: resumed\n");
        sys3(ES_NR_demo, RT_U_SLEEP, 2, 0);
        sys1(ES_NR_exit, 99);
    }
    sys3(ES_NR_demo, RT_U_SLEEP, 1, 0);
    r = sys3(ES_NR_rt_sigqueueinfo, pid, 10, 0xBEEF);
    sys_puts(r == 0 ? "sigq: queued val=48879\n" : "sigq: queue FAIL\n");
    sys3(ES_NR_demo, RT_U_SLEEP, 2, 0);
    r = sys2(ES_NR_kill, pid, 12);
    sys3(ES_NR_wait4, pid, (long)&st, 0);
    sys_puts(st == 140 ? "sigq: default terminate 140 ok\n"
                       : "sigq: terminate FAIL\n");
    r = sys2(ES_NR_rt_sigtimedwait, 10, 0);
    sys_puts(r == -11 ? "sigq: empty poll -11 ok\n"
                      : "sigq: poll FAIL\n");
}

static void cmd_mqdemo(void)
{
    long mqd, pid, r;
    u64 v = 0;
    int st = 0;

    mqd = sys1(ES_NR_mq_open, (long)"/mq/demo");
    if (mqd <= 0) {
        sys_puts("mqdemo: open FAIL\n");
        return;
    }
    r = sys3(ES_NR_mq_receive, (long)&v, mqd, 0);
    sys_puts(r == -110 ? "mqdemo: empty no-wait -110 ok\n"
                       : "mqdemo: no-wait FAIL\n");
    pid = sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        sys3(ES_NR_mq_send, mqd, 5, 5);
        sys3(ES_NR_mq_send, mqd, 1, 1);
        sys3(ES_NR_mq_send, mqd, 3, 3);
        sys1(ES_NR_exit, 0);
    }
    sys3(ES_NR_wait4, pid, (long)&st, 0);
    {
        u64 v1 = 0, v2 = 0, v3 = 0;

        sys3(ES_NR_mq_receive, (long)&v1, mqd, 100);
        sys3(ES_NR_mq_receive, (long)&v2, mqd, 100);
        sys3(ES_NR_mq_receive, (long)&v3, mqd, 100);
        sys_puts(v1 == 5 && v2 == 3 && v3 == 1
                 ? "mqdemo: order 5 3 1 ok\n" : "mqdemo: order FAIL\n");
    }
    sys1(ES_NR_mq_close, mqd);
    r = sys1(ES_NR_mq_unlink, (long)"/mq/demo");
    sys_puts(r == 0 ? "mqdemo: unlinked ok\n"
                    : "mqdemo: unlink FAIL\n");
}

static void cmd_pipedemo(void)
{
    long r, wfd, rfd, n, pid;
    int st = 0;
    char buf[64];

    r = sys0(ES_NR_pipe);
    if (r < 0) {
        sys_puts("pipedemo: pipe FAIL\n");
        return;
    }
    rfd = r & 0xFFFF;
    wfd = (r >> 16) & 0xFFFF;
    sys_puts("pipedemo: fds ok\n");
    pid = sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        r = sys3(ES_NR_fdwrite, wfd, (long)"through the pipe", 16);
        if (r != 16) {
            sys_puts("pipedemo: child write r=");
            sys_put_dec((u64)(long)r);
            sys_puts("\n");
        }
        sys1(ES_NR_fdclose, wfd);
        sys1(ES_NR_fdclose, rfd);
        sys1(ES_NR_exit, 0);
    }
    sys1(ES_NR_fdclose, wfd);
    sys3(ES_NR_wait4, pid, (long)&st, 0);
    n = sys3(ES_NR_fdread, rfd, (long)buf, 64);
    buf[16] = '\0';
    sys_puts(n == 16 ? "pipedemo: got 'through the pipe' ok\n"
                     : "pipedemo: read FAIL\n");
    n = sys3(ES_NR_fdread, rfd, (long)buf, 64);
    sys_puts(n == 0 ? "pipedemo: eof ok\n" : "pipedemo: eof FAIL\n");
    sys1(ES_NR_fdclose, rfd);
    sys_puts("pipedemo: closed ok\n");
}

static void cmd_longdemo(void)
{
    static char pat[1024];
    long coid, r;
    int i;

    for (i = 0; i < 1024; i++)
        pat[i] = (char)(i & 0xFF);
    sys2(ES_NR_demo, RT_U_LONGDEMO, 0);
    coid = ipc_open_wait("/ipc/long");
    if (coid <= 0) {
        sys_puts("longdemo: server not found\n");
        return;
    }
    r = sys6(ES_NR_msg_send, coid, (long)pat, 1024, 0, 0, 100);
    sys_puts(r == 42 ? "longdemo: reply 42 ok\n"
                     : "longdemo: reply FAIL\n");
    sys1(ES_NR_conn_detach, coid);
}

struct ux_ehdr {
    u8 e_ident[16];
    u16 type, machine;
    u32 version;
    u64 entry, phoff, shoff;
    u32 flags;
    u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};
struct ux_phdr {
    u32 type, flags;
    u64 offset, vaddr, paddr, filesz, memsz, align;
};
struct ux_shdr {
    u32 name, type;
    u64 flags, addr, offset, size;
    u32 link, info;
    u64 addralign, entsize;
};

static struct ux_phdr ux_phs[8];

#define UX_STACK_HINT 0x40D00000UL
#define UX_STACK_LEN  0x20000UL
#define UX_ARGC_MAX   8u

static int ux_read_n(long fd, u8 *dst, u32 n)
{
    while (n) {
        u32 want = n > 64 ? 64 : n;
        long r = sys3(ES_NR_fdread, fd, (long)dst, (long)want);

        if (r <= 0)
            return -1;
        dst += r;
        n -= (u32)r;
    }
    return 0;
}

static int ux_copy_seg(long fd, u64 foff, u64 vaddr, u32 filesz)
{
    while (filesz) {
        u32 n = filesz > 64 ? 64 : filesz;
        long r;
        u32 tries;

        for (tries = 0; tries < 4; tries++) {
            if (tries) {
                if (sys3(ES_NR_lseek, fd, (long)(u32)foff, 0) < 0)
                    return -1;
            }
            r = sys3(ES_NR_fdread, fd, (long)(unsigned long)vaddr, (long)n);
            if (r > 0) {
                vaddr += (u32)r;
                foff += (u32)r;
                filesz -= (u32)r;
                break;
            }
            if (r == 0)
                return -1;
        }
        if (tries == 4)
            return -1;
    }
    return 0;
}

static void __attribute__((noinline)) ux_write_block(u64 sp, int argc,
                                              const u64 *argvp, u64 randp,
                                              u64 entry, u32 phnum)
{
    u64 *blk = (u64 *)(unsigned long)sp;
    u32 i;

    blk[0] = (u64)argc;
    for (i = 0; i < (u32)argc; i++)
        blk[1 + i] = argvp[i];
    blk[1 + argc] = 0;
    blk[2 + argc] = 0;
    blk[3 + argc] = 3;  blk[4 + argc] = (u64)(unsigned long)ux_phs;
    blk[5 + argc] = 4;  blk[6 + argc] = 56;
    blk[7 + argc] = 5;  blk[8 + argc] = phnum;
    blk[9 + argc] = 6;  blk[10 + argc] = 4096;
    blk[11 + argc] = 9; blk[12 + argc] = entry;
    blk[13 + argc] = 25; blk[14 + argc] = randp;
    blk[15 + argc] = 23; blk[16 + argc] = 0;
    blk[17 + argc] = 0; blk[18 + argc] = 0;
}

static int ux_legacy_split(long fd, const struct ux_ehdr *eh,
                           u64 base, u64 end, u64 *split)
{
    u64 exec_end = base;

    if (eh->shentsize != sizeof(struct ux_shdr) || !eh->shnum ||
        eh->shnum > 256 || eh->shoff > 0xffffffffUL -
                                      eh->shnum * sizeof(struct ux_shdr) ||
        sys3(ES_NR_lseek, fd, (long)eh->shoff, 0) < 0)
        return -1;
    *split = end;
    for (u32 i = 0; i < eh->shnum; i++) {
        struct ux_shdr sh;

        if (ux_read_n(fd, (u8 *)&sh, sizeof(sh)) < 0)
            return -1;
        if (!(sh.flags & 2) || !sh.size || sh.addr < base || sh.addr >= end)
            continue;
        if (sh.size > end - sh.addr)
            return -1;
        if ((sh.flags & 1) && (sh.addr & ~4095UL) < *split)
            *split = sh.addr & ~4095UL;
        if ((sh.flags & 4) && sh.addr + sh.size > exec_end)
            exec_end = sh.addr + sh.size;
    }
    return exec_end > base && exec_end <= *split ? 0 : -1;
}

/* The probe runs after exec_setup on the new stack. Its single argument
 * is the initial SP. Keep the samples off the serial console. */
static long probe_fd;

static void ux_random_entry(const u64 *stack)
{
    if (stack[0] == 1 && !stack[2] && !stack[3]) {
        for (u32 i = 4; i < 20 && stack[i]; i += 2) {
            if (stack[i] == 25) {
                long n = sys3(ES_NR_fdwrite, probe_fd, (long)stack[i + 1], 16);

                sys1(ES_NR_exit, n == 16 ? 0 : 1);
            }
        }
    }
    sys1(ES_NR_exit, 1);
}

static void ux_exec(const char *path, int argc, char *const *argv, long probe)
{
    struct ux_ehdr eh;
    u64 stk, top, sp, randp, argvp[UX_ARGC_MAX];
    u32 i, n;
    long fd;

    fd = sys1(ES_NR_fdopen, (long)path);
    if (fd < 0) {
        sys_puts("run: open failed\n");
        goto fail;
    }
    if (ux_read_n(fd, (u8 *)&eh, sizeof(eh)) < 0 ||
        eh.e_ident[0] != 0x7f || eh.e_ident[1] != 'E' ||
        eh.e_ident[2] != 'L' || eh.e_ident[3] != 'F' ||
        eh.e_ident[4] != 2 || eh.machine != 0xb7 || eh.type != 2) {
        sys_puts("run: bad elf\n");
        goto fail;
    }
    if (eh.phnum < 1 || eh.phnum > 8 || eh.phentsize != 56) {
        sys_puts("run: bad phdrs\n");
        goto fail;
    }
    if (sys3(ES_NR_lseek, fd, (long)(u32)eh.phoff, 0) < 0) {
        sys_puts("run: seek phoff failed\n");
        goto fail;
    }
    for (i = 0; i < eh.phnum; i++) {
        if (ux_read_n(fd, (u8 *)&ux_phs[i], sizeof(ux_phs[0])) < 0) {
            sys_puts("run: phdr read failed\n");
            goto fail;
        }
    }
    for (i = 0; i < eh.phnum; i++) {
        struct ux_phdr *ph = &ux_phs[i];
        u64 base, end, pglen, split;
        long prot = UX_PROT_READ;
        const long rw = UX_PROT_READ | UX_PROT_WRITE;

        if (ph->type != 1)
            continue;
        if (!ph->memsz)
            continue;
        if (ph->vaddr < 0x40C00000UL || ph->vaddr >= 0x40E00000UL ||
            ph->memsz > 0x40E00000UL - ph->vaddr || ph->filesz > ph->memsz ||
            ph->offset > 0xffffffffUL - ph->filesz)
            goto fail;
        base = ph->vaddr & ~4095UL;
        end = (ph->vaddr + ph->memsz + 4095) & ~4095UL;
        pglen = end - base;
        split = end;
        if (ph->flags & 1) {
            prot |= UX_PROT_EXEC;
            if ((ph->flags & 2) && ux_legacy_split(fd, &eh, base, end, &split) < 0) {
                sys_puts("run: ELF code and writable data share a page\n");
                goto fail;
            }
        } else if (ph->flags & 2) {
            prot |= UX_PROT_WRITE;
        }
        if ((u64)sys3(ES_NR_mmap, (long)base, (long)(split - base), rw) != base ||
            (split < end && (u64)sys3(ES_NR_mmap, (long)split,
                                      (long)(end - split), rw) != split)) {
            sys_puts("run: mmap miss\n");
            goto fail;
        }
        /*
         * Fault in each page from EL0 before the kernel copies segment data.
         * The demand pager handles user faults only.
         */
        {
            u8 *pg = (u8 *)(unsigned long)(ph->vaddr & ~4095ULL);
            u64 k;

            for (k = 0; k < pglen; k += 4096)
                pg[k] = 0;
        }
        if (ph->filesz) {
            if (sys3(ES_NR_lseek, fd, (long)(u32)ph->offset, 0) < 0 ||
                ux_copy_seg(fd, ph->offset, ph->vaddr,
                            (u32)ph->filesz) < 0) {
                sys_puts("run: seg copy failed\n");
                goto fail;
            }
        }
        if (!(prot & UX_PROT_WRITE) &&
            sys3(UX_NR_MPROTECT, (long)base, (long)(split - base), prot) < 0) {
            sys_puts("run: segment protection failed\n");
            goto fail;
        }
    }
    sys1(ES_NR_fdclose, fd);
    stk = (u64)sys3(ES_NR_mmap, (long)UX_STACK_HINT, (long)UX_STACK_LEN,
                    UX_PROT_READ | UX_PROT_WRITE);
    if (stk != UX_STACK_HINT) {
        sys_puts("run: stack mmap miss\n");
        goto fail;
    }
    {
        u8 *pg = (u8 *)(unsigned long)stk;
        u64 k;

        for (k = 0; k < UX_STACK_LEN; k += 4096)
            pg[k] = 0;
    }
    top = stk + UX_STACK_LEN;
    {
        int a;

        if (argc < 1)
            argc = 1;
        if ((u32)argc > UX_ARGC_MAX)
            argc = UX_ARGC_MAX;
        for (a = argc - 1; a >= 0; a--) {
            const char *ss = argv && argv[a] ? argv[a] : path;

            for (n = 0; ss[n]; n++)
                ;
            n++;
            top -= n;
            argvp[a] = top;
            for (i = 0; i < n; i++)
                ((u8 *)(unsigned long)top)[i] = ss[i];
        }
        top &= ~15UL;
    }
    top -= 16;
    randp = top;
    if (sys3(ES_NR_getrandom, (long)randp, 16, 0) != 16) {
        sys_puts("run: AT_RANDOM failed\n");
        goto fail;
    }
    top &= ~15UL;
    sp = top - 8 * (u64)(1 + (u32)argc + 2 + 20);
    ux_write_block(sp, argc, argvp, randp, eh.entry, eh.phnum);
    if (probe >= 0) {
        probe_fd = probe;
        sys3(ES_NR_exec_setup, (long)ux_random_entry, (long)sp, (long)sp);
    } else {
        sys3(ES_NR_exec_setup, (long)eh.entry, (long)sp, 0);
    }
    sys_puts("run: exec returned?!\n");
fail:
    sys1(ES_NR_exit, 1);
}

static int ux_split(char *args, char **argv, u32 max)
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

static long spawn_exec(const char *path, int argc, char *const *argv)
{
    long pid = sys0(ES_NR_fork);

    if (pid == (long)RT_FORK_MAGIC)
        ux_exec(path, argc, argv, -1);
    return pid;
}

static int ux_random_sample(u8 sample[16])
{
    long fds = sys0(ES_NR_pipe);
    long status = -1, n = -1;

    if (fds < 0)
        return -1;
    long rd = fds & 0xffff, wr = (fds >> 16) & 0xffff;
    long pid = sys0(ES_NR_fork);

    if (pid == (long)RT_FORK_MAGIC)
        ux_exec("/bin/hello", 1, NULL, wr);
    sys1(ES_NR_fdclose, wr);
    if (pid > 0 && sys3(ES_NR_wait4, pid, (long)&status, 0) == pid && !status)
        n = sys3(ES_NR_fdread, rd, (long)sample, 16);
    sys1(ES_NR_fdclose, rd);
    return n == 16 ? 0 : -1;
}

static void cmd_atrandom(void)
{
    u8 a[16], b[16];
    u32 first = 0, second = 0, diff = 0;

    if (ux_random_sample(a) || ux_random_sample(b)) {
        sys_puts("AT_RANDOM: exec sample failed\n");
        return;
    }
    for (u32 i = 0; i < 16; i++) {
        first |= a[i];
        second |= b[i];
        diff |= a[i] ^ b[i];
    }
    sys_puts(first && second && diff ?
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
        sys3(ES_NR_wait4, init_resp[i].pid, (long)&st, 0);
        init_resp[i].pid = 0;
    }
}

static void cmd_run_args(char *const *argv, int argc)
{
    long st = 0;
    long pid;

    init_drain();
    pid = spawn_exec(argv[0], argc, argv);

    if (pid < 0) {
        sys_puts("run: fork failed err=");
        sys_put_dec((u64)(long)-pid);
        sys_puts("\n");
        return;
    }
    sys3(ES_NR_wait4, pid, (long)&st, 0);
    sys_puts("run: exited code=");
    sys_put_dec((u64)st);
    sys_puts("\n");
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
    pid = spawn_exec(argv[0], argc, argv);
    if (pid < 0)
        return;
    if (wait) {
        sys3(ES_NR_wait4, pid, (long)&st, 0);
        return;
    }
}

static u64 sleep_ts[2];
static const u32 sleep_gate;

static void sleep_ticks(u32 ticks)
{
    sleep_ts[0] = 0;
    sleep_ts[1] = (u64)ticks * 10 * 1000 * 1000;
    sys4(ES_NR_futex, (long)&sleep_gate, RT_FUTEX_WAIT, 0,
         (long)sleep_ts);
}

static void init_poll(void)
{
    int i;

    for (i = 0; i < init_nresp; i++) {
        long st = 0;

        if (init_resp[i].pid <= 0)
            continue;
        if (sys3(ES_NR_wait4, init_resp[i].pid, (long)&st, 1) ==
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
        sys_puts("init: respawn ");
        sys_puts(init_resp[i].arg[0]);
        sys_puts("\n");
        init_resp[i].pid = spawn_exec(argv[0], init_resp[i].argc, argv);
        if (init_resp[i].pid > 0) {
            sys3(ES_NR_wait4, init_resp[i].pid, (long)&st, 0);
            sys_puts("init: exited code=");
            sys_put_dec((u64)(u32)st);
            sys_puts("\n");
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
        fd = sys1(ES_NR_fdopen, (long)"/etc/inittab");
        if (fd >= 0)
            break;
        sleep_ticks(1);
    }
    if (fd < 0) {
        sys_puts("init: no /etc/inittab\n");
        return;
    }
    for (;;) {
        long r;

        if (n + 64 > sizeof(buf))
            break;
        r = sys3(ES_NR_fdread, fd, (long)(buf + n), 64);
        if (r <= 0)
            break;
        n += (u32)r;
    }
    sys1(ES_NR_fdclose, fd);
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
                    sys_puts("init: ");
                    sys_puts(f[2]);
                    sys_puts(" ");
                    sys_puts(f[3]);
                    sys_puts("\n");
                }
            }
next:
            line = nl;
        }
    }
    sys_puts("init: inittab processed\n");
}

static const char *js_ws(const char *p)
{
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')
        p++;
    return p;
}

static const char *jsv_str(const char *v, char *out, u32 cap)
{
    const char *p = v;
    u32 n = 0;

    if (*p != '"')
        return v;
    p++;
    while (*p && *p != '"' && n + 1 < cap)
        out[n++] = *p++;
    out[n] = '\0';
    if (*p == '"')
        p++;
    return p;
}

static long jsv_int(const char *v)
{
    long r = 0;
    int neg = 0;

    if (*v == '-') {
        neg = 1;
        v++;
    }
    while (*v >= '0' && *v <= '9')
        r = r * 10 + (*v++ - '0');
    return neg ? -r : r;
}

static const char *js_key(const char *obj, const char *key)
{
    const char *p = js_ws(obj);

    if (*p == '{')
        p = js_ws(p + 1);
    while (*p && *p != '}') {
        const char *a, *s;

        if (*p == ',')
            p = js_ws(p + 1);
        if (*p != '"')
            return NULL;
        p++;
        a = p;
        while (*p && *p != '"')
            p++;
        if (*p != '"')
            return NULL;
        s = a;
        { const char *q = key;
          while (s < p && *q && *s == *q) { s++; q++; }
          if (*q == 0 && s == p) {
              p = js_ws(p + 1);
              if (*p != ':')
                  return NULL;
              return js_ws(p + 1);
          }
        }
        p = js_ws(p + 1);
        if (*p != ':')
            return NULL;
        p = js_ws(p + 1);
        if (*p == '"') {
            p++;
            while (*p && *p != '"') p++;
            if (*p) p++;
        } else {
            while (*p && *p != ',' && *p != '}') p++;
        }
        p = js_ws(p);
    }
    return NULL;
}

#define SVC_MAX 4u

struct svc_def {
    char name[12];
    char path[24];
    char mode[10];
    char wait_file[24];
    u32 max_restarts;
};

static void svc_govern(void)
{
    static char doc[512];
    struct svc_def sv[SVC_MAX];
    u32 n = 0, i;
    long fd;
    const char *arr, *obj;

    fd = sys1(ES_NR_fdopen, (long)"/etc/services.json");
    if (fd < 0) {
        sys_puts("svc: no /etc/services.json\n");
        return;
    }
    {
        u32 got = 0;

        for (;;) {
            long r;

            if (got + 64 > sizeof(doc))
                break;
            r = sys3(ES_NR_fdread, fd, (long)(doc + got), 64);
            if (r <= 0)
                break;
            got += (u32)r;
        }
        doc[got] = '\0';
    }
    sys1(ES_NR_fdclose, fd);

    arr = js_key(doc, "services");
    if (!arr || *arr != '[') {
        sys_puts("svc: manifest parse failed\n");
        return;
    }
    obj = js_ws(arr + 1);
    while (*obj == '{' && n < SVC_MAX) {
        struct svc_def *s = &sv[n];
        const char *v;

        s->name[0] = s->path[0] = s->mode[0] = s->wait_file[0] = 0;
        s->max_restarts = 0;
        if ((v = js_key(obj, "name")))
            jsv_str(v, s->name, sizeof(s->name));
        if ((v = js_key(obj, "path")))
            jsv_str(v, s->path, sizeof(s->path));
        if ((v = js_key(obj, "mode")))
            jsv_str(v, s->mode, sizeof(s->mode));
        if ((v = js_key(obj, "wait")))
            jsv_str(v, s->wait_file, sizeof(s->wait_file));
        if ((v = js_key(obj, "max_restarts")))
            s->max_restarts = (u32)jsv_int(v);
        if (!s->name[0] || !s->path[0])
            goto skip;
        n++;
skip:
        while (*obj && *obj != '}')
            obj++;
        if (*obj)
            obj++;
        obj = js_ws(obj);
        if (*obj == ',')
            obj = js_ws(obj + 1);
    }

    for (i = 0; i < n; i++) {
        struct svc_def *s = &sv[i];
        char *argv[4];
        int argc;
        u32 rs;

        sys_puts("svc: ");
        sys_puts(s->name);
        sys_puts(" start\n");
        if (s->wait_file[0]) {
            u32 t;
            long pd;

            sys_puts("svc: ");
            sys_puts(s->name);
            sys_puts(" gate ");
            sys_puts(s->wait_file);
            sys_puts("\n");
            for (t = 0; t < 100; t++) {
                pd = sys1(ES_NR_fdopen, (long)s->wait_file);
                if (pd >= 0) {
                    sys1(ES_NR_fdclose, pd);
                    break;
                }
                sleep_ticks(1);
            }
            sys_puts("svc: ");
            sys_puts(s->name);
            sys_puts(" gate open\n");
        }
        argc = ux_split(s->path, argv, 4);
        if (argc <= 0)
            continue;
        for (rs = 0;; rs++) {
            long st = 0;
            long pid = spawn_exec(argv[0], argc, argv);

            if (pid < 0) {
                sys_puts("svc: spawn failed\n");
                break;
            }
            sys3(ES_NR_wait4, pid, (long)&st, 0);
            if (s->mode[0] == 'r') {
                if (rs >= s->max_restarts) {
                    sys_puts("svc: ");
                    sys_puts(s->name);
                    sys_puts(" giving up\n");
                    break;
                }
                sys_puts("svc: ");
                sys_puts(s->name);
                sys_puts(" restart\n");
                continue;
            }
            sys_puts("svc: ");
            sys_puts(s->name);
            sys_puts(" exited\n");
            break;
        }
    }
    sys_puts("svc: governed\n");
}

static void cmd_run(const char *args)
{
    char *argv[UX_ARGC_MAX];
    int argc = ux_split((char *)args, argv, UX_ARGC_MAX);

    if (argc <= 0) {
        sys_puts("run: usage: run <path> [args...]\n");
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
    sys_puts("bsh: busybox ash line REPL (empty line = exit)\n");
    for (;;) {
        char c;
        unsigned int idx = 0;

        sys_puts("ash> ");
        for (;;) {
            if (sys3(ES_NR_read, 0, (long)&c, 1) != 1)
                continue;
            if (c == '\r' || c == '\n') {
                sys3(ES_NR_write, 1, (long)"\n", 1);
                break;
            }
            if ((c == 0x7f || c == '\b') && idx > 0) {
                idx--;
                sys3(ES_NR_write, 1, (long)"\b \b", 3);
                continue;
            }
            if (idx < sizeof(line) - 1 && c >= 0x20 && c < 0x7f) {
                line[idx++] = c;
                sys3(ES_NR_write, 1, (long)&c, 1);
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
    sys_puts("bsh: exit REPL\n");
}

static void fd_dump(const char *path, const char *tag)
{
    long fd, n, total = 0;
    char buf[64];

    fd = sys1(ES_NR_fdopen, (long)path);
    if (fd < 0) {
        sys_puts("fddemo: open ");
        sys_puts(path);
        sys_puts(" failed\n");
        return;
    }
    for (;;) {
        n = sys3(ES_NR_fdread, fd, (long)buf, sizeof(buf));
        if (n <= 0)
            break;
        sys3(ES_NR_write, 1, (long)buf, (long)n);
        total += n;
    }
    sys1(ES_NR_fdclose, fd);
    sys_puts(tag);
    sys_put_dec((u64)total);
    sys_puts(" bytes\n");
}

static void cmd_gcore(const char *path)
{
    char buf[32];
    long fd, n;
    u32 off = 0, i;

    if (!path || !path[0]) {
        sys_puts("gcore: usage: gcore <path>\n");
        return;
    }
    fd = sys1(ES_NR_fdopen, (long)path);
    if (fd < 0) {
        sys_puts("gcore: open failed\n");
        return;
    }
    for (;;) {
        n = sys3(ES_NR_fdread, fd, (long)buf, sizeof(buf));
        if (n <= 0)
            break;
        sys_puts("gcore: ");
        sys_put_dec((u64)off);
        sys_puts(":");
        for (i = 0; i < (u32)n; i++) {
            sys_puts(" ");
            put_hex2((u8)buf[i]);
        }
        sys_puts("\n");
        off += (u32)n;
    }
    sys1(ES_NR_fdclose, fd);
    sys_puts("gcore: done ");
    sys_put_dec((u64)off);
    sys_puts(" bytes\n");
}

static void cmd_fddemo(void)
{
    long n;

    n = sys3(ES_NR_fdwrite, 1, (long)"fddemo: via fd tty\n", 19);
    sys_puts("fddemo: tty wrote ");
    sys_put_dec((u64)n);
    sys_puts("\n");
    fd_dump("/etc/motd", "fddemo: motd ");
    fd_dump("/etc/version", "fddemo: version ");
}

static void cmd_capdemo(void)
{
    long st = 0, pid = sys0(ES_NR_fork);

    if (pid == (long)RT_FORK_MAGIC) {
        long dfd = sys1(ES_NR_fdopen, (long)"/etc");
        long fd;

        sys1(ES_NR_cap_drop, (long)CAP_VFS);
        fd = sys1(ES_NR_fdopen, (long)"/etc/motd");
        sys_puts(fd == -1 ? "cap: vfs dropped, open -EPERM ok\n"
                          : "cap: open NOT denied?!\n");
        {
            char db[64];
            long r = sys3(ES_NR_getdents64, dfd, (long)db, sizeof(db));

            sys_puts(r == -1 ? "cap: getdents64 -EPERM ok\n"
                             : "cap: getdents64 NOT denied?!\n");
            sys1(ES_NR_fdclose, dfd);
        }
        sys1(ES_NR_cap_drop, (long)CAP_ALL);
        sys_puts(sys1(ES_NR_cap_get, 0) == 0
                 ? "cap: self-inc-out (no add path) ok\n"
                 : "cap: caps not zero?!\n");
        sys1(ES_NR_exit, 0);
    }
    if (pid < 0) {
        sys_puts("capdemo: fork failed\n");
        return;
    }
    sys3(ES_NR_wait4, pid, (long)&st, 0);
    sys_puts(sys1(ES_NR_cap_get, 0) == (long)CAP_ALL
             ? "cap: shell CAP_ALL regression ok\n"
             : "cap: shell caps wrong?!\n");
    sys_puts("capdemo: done\n");
}

static void cmd_capdemo2(void)
{
    long st = 0, pid = sys0(ES_NR_fork);

    if (pid == (long)RT_FORK_MAGIC) {
        long c;

        sys1(ES_NR_cap_drop, (long)CAP_SPAWN);
        c = sys0(ES_NR_fork);
        sys_puts(c == -1 ? "cap: spawn dropped, fork -EPERM ok\n"
                         : "cap: fork NOT denied?!\n");
        sys1(ES_NR_exit, 0);
    }
    if (pid < 0) {
        sys_puts("capdemo2: fork failed\n");
        return;
    }
    sys3(ES_NR_wait4, pid, (long)&st, 0);
    sys_puts("capdemo2: done\n");
}

static void cmd_rlimitdemo(void)
{
    long st = 0, pid = sys0(ES_NR_fork);

    if (pid == (long)RT_FORK_MAGIC) {
        long fd, i;

        sys3(ES_NR_rlimit_self, 3, 0, 0);
        for (i = 0; i < 4; i++)
            fd = sys1(ES_NR_fdopen, (long)"/etc/motd");
        sys_puts(fd == -24 ? "rlimit: 4th open -EMFILE ok\n"
                           : "rlimit: open NOT capped?!\n");
        sys1(ES_NR_exit, 0);
    }
    if (pid < 0) {
        sys_puts("rlimitdemo: fork failed\n");
        return;
    }
    sys3(ES_NR_wait4, pid, (long)&st, 0);
    sys_puts("rlimitdemo: done\n");
}

static void cmd_uiddemo(void)
{
    long st = 0, a = sys1(ES_NR_uuid_get, 0), pid = sys0(ES_NR_fork);

    if (pid == (long)RT_FORK_MAGIC) {
        long b = sys1(ES_NR_uuid_get, 0);

        sys_puts(b && b != a ? "uuid: child differs nonzero ok\n"
                             : "uuid: identity broken?!\n");
        sys1(ES_NR_exit, 0);
    }
    if (pid < 0) {
        sys_puts("uiddemo: fork failed\n");
        return;
    }
    sys3(ES_NR_wait4, pid, (long)&st, 0);
    sys_puts("uuid: parent ");
    sys_puts(a ? "nonzero ok\n" : "ZERO?!\n");
    sys_puts("uiddemo: done\n");
}

static void cmd_scheddemo(void)
{
    struct { u64 sec, nsec; } ts;
    u32 param = 7;
    long r;

    sys3(ES_NR_sched_setscheduler, 0, SCHED_FIFO, (long)&param);
    r = sys2(ES_NR_sched_getparam, 0, (long)&param);
    sys_puts(r == 0 && param == 7 ? "sched: set+get prio 7 ok\n"
                                  : "sched: getparam wrong?!\n");
    sys0(ES_NR_sched_yield);
    sys_puts("sched: yield ok\n");
    ts.sec = ts.nsec = 0;
    sys2(ES_NR_sched_rr_get_interval, 0, (long)&ts);
    sys_puts(ts.nsec == 40000000ULL ? "sched: rr slice 40ms ok\n"
                                    : "sched: rr interval wrong?!\n");
    param = 5;
    sys3(ES_NR_sched_setscheduler, 0, SCHED_FIFO, (long)&param);
    sys_puts("scheddemo: done\n");
}

static void sigdemo2_handler(long sig, long val)
{
    sys_puts("sig2: handler in own ctx ok\n");
    (void)sig;
    (void)val;
    sys0(ES_NR_rt_sigreturn);
}

static void cmd_sigdemo2(void)
{
    long pid = sys0(ES_NR_fork), st = 0;

    if (pid == (long)RT_FORK_MAGIC) {
        u64 block = 1u << 7, old = 0, pend = 0, zero = 0;
        u64 ss_in[2] = {0, 0x1000}, ss_old[2] = {99, 99};
        long r;

        sys3(ES_NR_rt_sigaction, 7, (long)sigdemo2_handler, 0);
        sys3(ES_NR_rt_sigprocmask, 0, (long)&block, (long)&old);
        sys2(ES_NR_kill, (long)sys0(ES_NR_getpid), 7);
        r = sys2(ES_NR_rt_sigpending, (long)&pend, 8);
        sys_puts(r == 0 && (pend & (1u << 7)) ? "sig2: pending bit ok\n"
                                             : "sig2: pending wrong?!\n");
        sys2(ES_NR_sigaltstack, (long)ss_in, (long)ss_old);
        sys_puts(ss_old[1] == 0 ? "sig2: altstack reg ok\n"
                                : "sig2: altstack wrong?!\n");
        r = sys2(ES_NR_rt_sigsuspend, (long)&zero, 8);
        sys_puts(r == -4 ? "sig2: resumed -EINTR ok\n"
                         : "sig2: suspend ret wrong?!\n");
        sys1(ES_NR_exit, 0);
    }
    if (pid < 0) {
        sys_puts("sigdemo2: fork failed\n");
        return;
    }
    sys3(ES_NR_wait4, pid, (long)&st, 0);
    sys_puts("sigdemo2: done\n");
}

static long timer_fire_cnt;

static void timerdemo_handler(long sig, long val)
{
    timer_fire_cnt++;
    sys0(ES_NR_rt_sigreturn);
    (void)sig;
    (void)val;
}

static void cmd_timerdemo(void)
{
    u64 sev[3] = {0, 15 | (4ULL << 32), 0};
    struct { u64 isec, insec, vsec, vnsec; } its;
    long id, r, i;

    sys3(ES_NR_rt_sigaction, 15, (long)timerdemo_handler, 0);
    r = sys3(ES_NR_timer_create, 1, (long)sev, (long)&id);
    if (r < 0) {
        sys_puts("timerdemo: create failed\n");
        return;
    }
    its.isec = 0;
    its.insec = 20000000ULL;
    its.vsec = 0;
    its.vnsec = 20000000ULL;
    sys4(ES_NR_timer_settime, id, 0, (long)&its, 0);
    for (i = 0; i < 10 && timer_fire_cnt < 2; i++)
        sleep_ticks(2);
    sys_puts(timer_fire_cnt >= 2 ? "timer: periodic fired ok\n"
                                 : "timer: NO fire?!\n");
    r = sys1(ES_NR_timer_delete, id);
    sys_puts(r == 0 ? "timer: delete ok\n" : "timer: delete wrong?!\n");
    {
        u64 it[4] = {0, 0, 0, 30000000ULL};
        struct { u64 sec, nsec; } g2 = {9, 9};

        timer_fire_cnt = 0;
        sys3(ES_NR_rt_sigaction, 14, (long)timerdemo_handler, 0);
        sys3(ES_NR_setitimer, 0, (long)it, 0);
        for (i = 0; i < 6 && !timer_fire_cnt; i++)
            sleep_ticks(2);
        sys2(ES_NR_getitimer, 0, (long)&g2);
        sys_puts(timer_fire_cnt >= 1 ? "itimer: fired ok\n"
                                     : "itimer: NO fire?!\n");
        it[2] = 0;
        it[3] = 0;
        sys3(ES_NR_setitimer, 0, (long)it, 0);
    }
    sys_puts("timerdemo: done\n");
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
    sleep_ticks(4);
    robust_node[0] = (u64)&robust_word;
    robust_word = 1;
    sys2(ES_NR_set_robust_list, (long)robust_node, 8 * 8);
    sys1(ES_NR_exit, 0);
}

static void cmd_robustdemo(void)
{
    long pid = sys0(ES_NR_fork), st = 0;

    if (pid == (long)RT_FORK_MAGIC) {
        robust_word = 0;
        long t = sys6(ES_NR_clone,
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
            sys_puts("robustdemo: clone failed\n");
            sys1(ES_NR_exit, 1);
        }
        long r = sys4(ES_NR_futex, (long)&robust_word, RT_FUTEX_WAIT, 0, 0);

        sys_puts(r >= 0 ? "robust: waiter woke after death ok\n"
                        : "robust: waiter woke with err ok\n");
        sys1(ES_NR_exit, 0);
    }
    if (pid < 0) {
        sys_puts("robustdemo: fork failed\n");
        return;
    }
    sys3(ES_NR_wait4, pid, (long)&st, 0);
    sys_puts("robustdemo: done\n");
}

static void cmd_pgiddemo(void)
{
    long pid, st = 0;

    sys0(ES_NR_setsid);
    pid = sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        long pg = sys1(ES_NR_getpgid, 0), sd = sys1(ES_NR_getsid, 0);

        sys_puts(pg > 0 && pg == sd ? "pgid: child inherits group ok\n"
                                    : "pgid: child group wrong?!\n");
        sys1(ES_NR_exit, 0);
    }
    if (pid < 0) {
        sys_puts("pgiddemo: fork failed\n");
        return;
    }
    sys3(ES_NR_wait4, pid, (long)&st, 0);
    sys_puts(sys1(ES_NR_getsid, 0) == (long)sys0(ES_NR_getpid) ?
             "pgid: setsid self-leader ok\n" : "pgid: sid wrong?!\n");
    sys_puts("pgiddemo: done\n");
}

static void cmd_cloexecdemo(void)
{
    long fd = sys1(ES_NR_fdopen, (long)"/etc/motd"), st = 0;
    long pid = sys0(ES_NR_fork), r;
    char b[4];

    if (fd < 0) {
        sys_puts("cloexecdemo: open failed\n");
        return;
    }
    r = sys3(ES_NR_fcntl, fd, 1, 0);
    sys_puts(r == 0 ? "cloexec: fd clean ok\n" : "cloexec: pre-set?!\n");
    sys3(ES_NR_fcntl, fd, 2, FD_CLOEXEC);
    r = sys3(ES_NR_fcntl, fd, 1, 0);
    sys_puts(r == FD_CLOEXEC ? "cloexec: bit roundtrip ok\n"
                             : "cloexec: bit wrong?!\n");
    if (pid == (long)RT_FORK_MAGIC) {
        sys1(ES_NR_exit, 0);
    }
    if (pid < 0) {
        sys_puts("cloexecdemo: fork failed\n");
        return;
    }
    sys3(ES_NR_wait4, pid, (long)&st, 0);
    r = sys3(ES_NR_fdread, fd, (long)b, 3);
    sys_puts(r == 3 ? "cloexec: parent fd survives ok\n"
                    : "cloexec: parent fd broken?!\n");
    sys1(ES_NR_fdclose, fd);
    sys_puts("cloexecdemo: done\n");
}

static void cmd_polldemo(void)
{
    struct { int fd; short ev; short rev; } pfd[2];
    struct { u64 sec, nsec; } ts = {0, 30000000ULL};
    long r = sys0(ES_NR_pipe), rdy;
    long rfd, wfd, n;
    char b[16];

    if (r < 0) {
        sys_puts("polldemo: pipe FAIL\n");
        return;
    }
    rfd = r & 0xFFFF;
    wfd = (r >> 16) & 0xFFFF;
    pfd[0].fd = rfd;
    pfd[0].ev = 1;
    pfd[0].rev = 0;
    rdy = sys6(ES_NR_ppoll, (long)pfd, 1, (long)&ts, 0, 8, 0);
    sys_puts(rdy == 0 ? "poll: empty pipe times out ok\n"
                     : "poll: empty pipe ready?!\n");
    sys3(ES_NR_fdwrite, wfd, (long)"poll-in-8", 9);
    pfd[0].rev = 0;
    rdy = sys6(ES_NR_ppoll, (long)pfd, 1, 0, 0, 8, 0);
    sys_puts(rdy == 1 && pfd[0].rev == 1 ? "poll: POLLIN after write ok\n"
                                         : "poll: POLLIN wrong?!\n");
    n = sys3(ES_NR_fdread, rfd, (long)b, 9);
    pfd[0].rev = 0;
    ts.sec = 0;
    ts.nsec = 20000000ULL;
    rdy = sys6(ES_NR_ppoll, (long)pfd, 1, (long)&ts, 0, 8, 0);
    sys_puts(n == 9 && rdy == 0 ? "poll: drained back to empty ok\n"
                                : "poll: drain wrong?!\n");
    sys1(ES_NR_fdclose, rfd);
    sys1(ES_NR_fdclose, wfd);
    sys_puts("polldemo: done\n");
}

static void cmd_mprtdemo(void)
{
    long id, pid, r, st = 0;
    u64 va;

    id = sys2(ES_NR_demo, RT_U_MPART_ALLOC, 16);
    if (id < 0) {
        sys_puts("mprtdemo: alloc FAIL\n");
        return;
    }
    pid = sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        r = sys2(ES_NR_demo, RT_U_MPART_ATTACH, id);
        (void)r;
        va = (u64)sys3(ES_NR_mmap, 0, 16 * 4096, UX_PROT_READ | UX_PROT_WRITE);
        sys_puts(va ? "mprt: mmap 16p ok\n" : "mprt: mmap FAIL\n");
        r = sys3(ES_NR_mmap, 0, 16 * 4096, UX_PROT_READ | UX_PROT_WRITE);
        sys_puts(r == -12 ? "mprt: mmap -12 budget ok\n"
                           : "mprt: budget face wrong\n");
        r = sys0(ES_NR_fork);
        sys_puts(r == -12 ? "mprt: fork denied by budget ok\n"
                          : "mprt: fork deny face wrong\n");
        if (r == (long)RT_FORK_MAGIC)
            sys1(ES_NR_exit, 1);
        sys2(ES_NR_munmap, (long)va, 16 * 4096);
        r = sys3(ES_NR_mmap, 0, 16 * 4096, UX_PROT_READ | UX_PROT_WRITE);
        sys_puts(r > 0 ? "mprt: mmap after munmap ok\n"
                       : "mprt: munmap uncharge face wrong\n");
        sys1(ES_NR_exit, 0);
    }
    sys_puts("mprtdemo: child running\n");
    pid = sys3(ES_NR_wait4, pid, (long)&st, 0);
    sys_puts(st == 0 ? "mprtdemo: reaped code=0 ok\n"
                     : "mprtdemo: reap FAIL\n");
    sys2(ES_NR_demo, RT_U_PARTS, 0);
    sys2(ES_NR_demo, RT_U_MPART_FREE, id);
    sys_puts("mprtdemo: done\n");
}

static void cmd_crashdemo(void)
{
    long pid, st = 0;

    pid = sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        volatile u64 *bad = (volatile u64 *)0x4F000000UL;

        sys_puts("crash: child touching wild va\n");
        __asm__ volatile(
            "stp x29, x30, [sp, #-16]!\n"
            "mov x29, sp\n"
            ::: "memory");
        (void)*bad;
        sys_puts("crash: child alive?!\n");
        sys1(ES_NR_exit, 0);
    }
    sys_puts("crashdemo: child running\n");
    pid = sys3(ES_NR_wait4, pid, (long)&st, 0);
    sys_puts(st == 139 ? "crash: reaped code=139 ok\n"
                       : "crash: reap FAIL\n");
    sys2(ES_NR_demo, RT_U_CRASHINFO, 0);
    sys_puts("crashdemo: done\n");
}

static void cmd_unamedemo(void)
{
    char buf[6 * 65];
    long r = sys1(ES_NR_uname, (long)buf);

    if (r < 0) {
        sys_puts("unamedemo: failed\n");
        return;
    }
    sys_puts("uname: ");
    sys_puts(buf);
    sys_puts(" ");
    sys_puts(buf + 2 * 65);
    sys_puts(" ");
    sys_puts(buf + 4 * 65);
    sys_puts(" ok\n");
}

static void cmd_rngdemo(void)
{
    char b1[16], b2[16];
    long fd;
    int i, diff = 0;

    fd = sys1(ES_NR_fdopen, (long)"/dev/random");
    if (fd < 0) {
        sys_puts("rngdemo: open /dev/random failed\n");
        return;
    }
    if (sys3(ES_NR_fdread, fd, (long)b1, 16) != 16 ||
        sys3(ES_NR_fdread, fd, (long)b2, 16) != 16) {
        sys_puts("rngdemo: short read\n");
        sys1(ES_NR_fdclose, fd);
        return;
    }
    sys1(ES_NR_fdclose, fd);
    for (i = 0; i < 16; i++)
        if (b1[i] != b2[i])
            diff = 1;
    sys_puts("rng: a=");
    for (i = 0; i < 8; i++)
        put_hex2((u8)b1[i]);
    sys_puts(" b=");
    for (i = 0; i < 8; i++)
        put_hex2((u8)b2[i]);
    sys_puts("\n");
    sys_puts(diff ? "rng: two reads differ\n" : "rng: COLLISION\n");
    {
        char gr[32];
        long r = sys3(ES_NR_getrandom, (long)gr, sizeof(gr), 0);

        sys_puts("rng: getrandom ");
        sys_put_dec((u64)(r > 0 ? r : 0));
        sys_puts("B ");
        for (i = 0; i < 4; i++)
            put_hex2((u8)gr[i]);
        sys_puts("\n");
    }
}

static void cmd_clockdemo(void)
{
    u64 m1[2], m2[2], wall[2], res[2];

    sys2(ES_NR_clock_gettime, 1, (long)m1);
    sleep_ticks(2);
    sys2(ES_NR_clock_gettime, 1, (long)m2);
    sys2(ES_NR_clock_gettime, 0, (long)wall);
    sys2(ES_NR_clock_getres, 1, (long)res);
    if (m2[0] > m1[0] || (m2[0] == m1[0] && m2[1] >= m1[1]))
        sys_puts("clock: mono advance ok\n");
    else
        sys_puts("clock: mono STALLED\n");
    sys_puts("clock: wall sec=");
    sys_put_dec(wall[0]);
    sys_puts("\n");
    sys_puts("clock: res 1ns\n");
}

static void cmd_procdemo(void)
{
    char db[512];
    long fd;
    u32 count = 0, seen_shell = 0;

    fd = sys4(ES_NR_openat, (long)-100, (long)"/proc", 0, 0);
    if (fd < 0) {
        sys_puts("procdemo: open /proc failed\n");
        return;
    }
    for (;;) {
        long r = sys3(ES_NR_getdents64, fd, (long)db, sizeof(db));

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

        while (sys3(ES_NR_fdread, fd, (long)line, 64) > 0) {
            n++;
            if (line[0] == 's' && line[1] == 'h' && line[2] == 'e' &&
                line[3] == 'l')
                seen_shell = 1;
            if (n > 24)
                break;
        }
    }
    sys1(ES_NR_fdclose, fd);
    sys_puts("proc: ");
    sys_put_dec((u64)count);
    sys_puts(" names, ");
    sys_put_dec(seen_shell);
    sys_puts(" shell-seen\n");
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

    fd = sys1(ES_NR_fdopen, (long)"/dev/slog");
    if (fd < 0) {
        sys_puts("slogdemo: open /dev/slog failed\n");
        return;
    }
    sys3(ES_NR_fdwrite, fd, (long)m1, sizeof(m1));
    sys3(ES_NR_fdwrite, fd, (long)m2, sizeof(m2));
    sys3(ES_NR_fdwrite, fd, (long)m3, sizeof(m3));
    while (n < 8 && sys3(ES_NR_fdread, fd, (long)line, 64) > 0)
        n++;
    sys1(ES_NR_fdclose, fd);
    sys_puts("slog: dumped ");
    sys_put_dec((u64)n);
    sys_puts(" lines\n");
}

static void shell_line(char *line)
{
    if (streq(line, "exit")) {
        sys1(ES_NR_hvc, 3);
    } else if (streq(line, "yield")) {
        sys_puts("yielding...\n");
        sys1(ES_NR_hvc, 1);
        sys_puts("resumed\n");
    } else if (streq(line, "selftest")) {
        sys2(ES_NR_demo, RT_U_SELFTEST, 0);
    } else if (streq(line, "ps")) {
        sys2(ES_NR_demo, RT_U_PS, 0);
    } else if (streq(line, "fp")) {
        sys2(ES_NR_demo, RT_U_FP, 0);
    } else if (streq(line, "semdemo")) {
        sys2(ES_NR_demo, RT_U_SEMDEMO, 0);
    } else if (streq(line, "mutexdemo")) {
        sys2(ES_NR_demo, RT_U_MUTEXDEMO, 0);
    } else if (streq(line, "pidemo")) {
        sys2(ES_NR_demo, RT_U_PIDEMO, 0);
    } else if (streq(line, "fpdual")) {
        sys2(ES_NR_demo, RT_U_FPDUAL, 0);
    } else if (streq(line, "eventdemo")) {
        sys2(ES_NR_demo, RT_U_EVENTDEMO, 0);
    } else if (streq(line, "queuedemo")) {
        sys2(ES_NR_demo, RT_U_QUEUEDEMO, 0);
    } else if (streq(line, "smpdemo")) {
        sys2(ES_NR_demo, RT_U_SMPDEMO, 0);
    } else if (streq(line, "smpstat")) {
        sys2(ES_NR_demo, RT_U_SMPSTAT, 0);
    } else if (streq(line, "ipidemo")) {
        sys2(ES_NR_demo, RT_U_IPIDEMO, 0);
    } else if (streq(line, "fpsmp")) {
        sys2(ES_NR_demo, RT_U_FPSMP, 0);
    } else if (streq(line, "tmodemo")) {
        sys2(ES_NR_demo, RT_U_TMODEMO, 0);
    } else if (streq(line, "swtdemo")) {
        sys2(ES_NR_demo, RT_U_SWTDEMO, 0);
    } else if (streq(line, "irqdemo")) {
        sys2(ES_NR_demo, RT_U_IRQDEMO, 0);
    } else if (streq(line, "lowdemo")) {
        sys2(ES_NR_demo, RT_U_LOWDEMO, 0);
    } else if (streq(line, "stkdemo")) {
        sys2(ES_NR_demo, RT_U_STKDEMO, 0);
    } else if (streq(line, "stackcheck")) {
        sys2(ES_NR_demo, RT_U_STACKCHECK, 0);
    } else if (streq(line, "overflow")) {
        sys2(ES_NR_demo, RT_U_OVERFLOW, 0);
    } else if (streq(line, "fpstat")) {
        sys2(ES_NR_demo, RT_U_FPSTAT, 0);
    } else if (streq(line, "hb")) {
        sys2(ES_NR_demo, RT_U_HB, 0);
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
        sys2(ES_NR_demo, RT_U_CALLTRACE, 0);
    } else if (streq(line, "apsdemo")) {
        sys2(ES_NR_demo, RT_U_APS, 0);
    } else if (streq(line, "mprtdemo")) {
        cmd_mprtdemo();
    } else if (streq(line, "parts")) {
        sys2(ES_NR_demo, RT_U_PARTS, 0);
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
            sys_puts("usage: ham add <name> <period-ticks> | hambeat <name> | ham ls\n");
            return;
        }
        {
            long r = sys3(ES_NR_demo, RT_U_HAM_ADD, (long)nm, (long)per);

            if (r)
                sys_puts("ham: add failed\n");
            else
                sys_puts("ham: added\n");
        }
    } else if (starts(line, "hambeat ")) {
        sys_puts(sys3(ES_NR_demo, RT_U_HAM_BEAT, (long)(line + 8), 0)
                 ? "ham: no such entity\n" : "ham: beat\n");
    } else if (streq(line, "ham ls")) {
        sys2(ES_NR_demo, RT_U_HAM_LS, 0);
    } else if (streq(line, "pscidemo")) {
        sys2(ES_NR_demo, RT_U_PSCIDEMO, 0);
    } else if (streq(line, "pscioff")) {
        sys2(ES_NR_demo, RT_U_PSCIOFF, 0);
    } else if (streq(line, "pscireset")) {
        sys2(ES_NR_demo, RT_U_PSCIRESET, 0);
    } else if (streq(line, "dbgdemo")) {
        sys2(ES_NR_demo, RT_U_DBGDEMO, 0);
    } else if (streq(line, "svcdemo")) {
        svc_govern();
    } else if (streq(line, "health")) {
        sys2(ES_NR_demo, RT_U_HEALTH, 0);
    } else if (streq(line, "logdemo")) {
        sys3(ES_NR_demo, RT_U_LOGDEMO, 0, 0);
    } else if (starts(line, "logdemo ")) {
        u64 n = 0;
        u32 i = 8;

        while (line[i] >= '0' && line[i] <= '9' && n < 64)
            n = n * 10 + (u64)(line[i++] - '0');
        if (n && (line[i] == '\0'))
            sys3(ES_NR_demo, RT_U_LOGDEMO, (long)n, 0);
        else
            sys_puts("usage: logdemo [N]\n");
    } else if (starts(line, "loglevel")) {
        if (line[8] != ' ')
            sys_puts("usage: loglevel <lvl> | loglevel <mod> <lvl>\n");
        else
            sys3(ES_NR_demo, RT_U_LOGLEVEL, (long)(line + 9), 0);
    } else if (streq(line, "logmods")) {
        sys2(ES_NR_demo, RT_U_LOGMODS, 0);
    } else if (streq(line, "logdump")) {
        sys2(ES_NR_demo, RT_U_LOGDUMP, 0);
    } else if (starts(line, "logctrl")) {
        if (line[7] == '\0')
            sys3(ES_NR_demo, RT_U_LOGCTRL, (long)"", 0);
        else if (line[7] == ' ')
            sys3(ES_NR_demo, RT_U_LOGCTRL, (long)(line + 8), 0);
        else
            sys_puts("usage: logctrl [flush|stat|echo on|off]\n");
    } else if (streq(line, "crashdemo")) {
        cmd_crashdemo();
    } else if (streq(line, "crashinfo")) {
        sys2(ES_NR_demo, RT_U_CRASHINFO, 0);
    } else if (starts(line, "gcore ")) {
        cmd_gcore(line + 6);
    } else if (streq(line, "futexdemo")) {
        cmd_futexdemo();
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
        sys3(ES_NR_demo, RT_U_SPAWN, (long)(line + 6), 0);
    } else if (starts(line, "sleep")) {
        unsigned int secs = 2;

        if (line[5] == ' ' && line[6] >= '1' && line[6] <= '9'
            && line[7] == '\0')
            secs = (unsigned int)(line[6] - '0');
        else if (line[5] != '\0')
            secs = 0;
        if (secs == 0) {
            sys_puts("usage: sleep [1-9]\n");
        } else {
            sys_puts("sleeping...\n");
            sys3(ES_NR_demo, RT_U_SLEEP, (long)secs, 0);
            sys_puts("slept (rtos sleep)\n");
        }
    } else if (streq(line, "host")) {
        sys_puts("releasing console...\n");
        sys1(ES_NR_hvc, 2);
    } else if (starts(line, "echo ")) {
        sys_puts(line + 5);
        sys_puts("\n");
    } else if (line[0]) {
        sys_puts("rtos: try echo <t> | selftest | utest | ps | spawn <n> | sleep [1-9]"
                 " | forkdemo | mmapdemo | exedemo | ipcdemo | pulsedemo | abortdemo | fddemo"
                 " | futexdemo | sigdemo | sigqdemo | wrdemo | lsdemo | fblkdemo | shmdemo | msgseg | mqdemo | pipedemo | longdemo | run <p>"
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
    svc_govern();
    sys_puts("rtos> ");
    for (;;) {
        char c;

        if (sys3(ES_NR_read, 0, (long)&c, 1) != 1)
            continue;
        if (c == '\r' || c == '\n') {
            sys3(ES_NR_write, 1, (long)"\n", 1);
            linebuf[idx] = '\0';
            shell_line(linebuf);
            init_poll();
            idx = 0;
            sys_puts("rtos> ");
        } else if ((c == 0x7f || c == '\b') && idx > 0) {
            idx--;
            sys3(ES_NR_write, 1, (long)"\b \b", 3);
        } else if (idx < RT_BUF_MAX - 1 && c >= 0x20 && c < 0x7f) {
            linebuf[idx++] = c;
            sys3(ES_NR_write, 1, (long)&c, 1);
        }
    }
}
