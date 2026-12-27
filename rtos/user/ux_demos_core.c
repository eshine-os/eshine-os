/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "ux_common.h"

void cmd_utest(void)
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
    ux_put_dec((u64)pid);
    ux_puts(" ni=");
    ux_put_dec((u64)(-ni));
    ux_puts(" tick=");
    ux_put_dec(si.tick);
    ux_puts(" ver=");
    ux_puts(si.ver);
    ux_puts("\n");
    if (ok)
        ux_puts("EL0 syscall OK\n");
    else
        ux_puts("EL0 syscall FAIL\n");
}

static u64 exit_stack[512] __attribute__((aligned(16)));
static u32 exit_stage, exit_case, exit_word, exit_dest;

static void exit_worker(void) __attribute__((noreturn));
static void exit_worker(void)
{
    u32 cpu = ~0u, mask = 2;
    u64 req[2] = {0, exit_case == 2 ? 2000000 :
                      exit_case == 5 ? 10000000 : 500000000};

    if (exit_case != 3 && ux_sys3(ES_NR_sched_setaffinity, 0, sizeof(mask), (long)&mask))
        goto fail;
    if (ux_sys2(ES_NR_getcpu, (long)&cpu, 0) || cpu != 1)
        goto fail;
    __atomic_store_n(&exit_stage, 1, __ATOMIC_RELEASE);
    if (exit_case == 1 || exit_case == 2 || exit_case == 5) {
        if (ux_sys4(ES_NR_clock_nanosleep, ES_CLOCK_MONOTONIC, 0, (long)req, 0))
            goto fail;
        __atomic_store_n(&exit_stage, 2, __ATOMIC_RELEASE);
    } else if (exit_case == 4) {
        if (ux_sys4(ES_NR_futex, (long)&exit_word, RT_FUTEX_WAIT, 0, 0) ||
            ux_sys2(ES_NR_getcpu, (long)&cpu, 0) || cpu != 0)
            goto fail;
        __atomic_store_n(&exit_stage, 2, __ATOMIC_RELEASE);
        ux_sys4(ES_NR_futex, (long)&exit_word, RT_FUTEX_WAIT, 0, 0);
    }
    for (;;)
        __asm__ volatile("yield");
fail:
    __atomic_store_n(&exit_stage, 99, __ATOMIC_RELEASE);
    for (;;)
        ux_sys1(ES_NR_exit, 1);
}

static int group_case(u32 mode)
{
    long child = ux_sys0(ES_NR_fork);
    u64 status = 0;

    if (child == (long)RT_FORK_MAGIC) {
        u32 mask = 2;
        long tid;

        exit_case = mode;
        exit_stage = exit_word = 0;
        tid = ux_sys6(ES_NR_clone, RT_CLONE_NEEDS, (long)(exit_stack + 512),
                      0, 0, 0, 0);
        if (!tid)
            exit_worker();
        if (tid < 0 || (mode == 3 &&
            ux_sys3(ES_NR_sched_setaffinity, tid, sizeof(mask), (long)&mask)))
            ux_sys1(ES_NR_exit_group, 1);
        for (u32 i = 0; i < RT_HZ; i++) {
            u32 stage = __atomic_load_n(&exit_stage, __ATOMIC_ACQUIRE);

            if (stage == 99)
                break;
            if (stage == 1 && mode == 4 && mask == 2) {
                /* Moving the waiter proves that it is actually blocked. */
                long moved = ux_sys6(ES_NR_futex, (long)&exit_word, RT_FUTEX_REQUEUE,
                                     0, 1, (long)&exit_dest, 0);

                if (!moved) {
                    ux_sys0(ES_NR_sched_yield);
                    continue;
                }
                mask = 1;
                if (moved != 1 || ux_sys3(ES_NR_sched_setaffinity, tid, sizeof(mask), (long)&mask) ||
                    ux_sys4(ES_NR_futex, (long)&exit_dest, RT_FUTEX_WAKE, 1, 0) != 1)
                    break;
            }
            if ((mode == 5 && stage) ||
                stage == ((mode == 2 || mode == 4) ? 2u : 1u))
                ux_sys1(ES_NR_exit_group, 51 + mode);
            ux_sleep_ticks(1);
        }
        ux_sys1(ES_NR_exit_group, 2);
    }
    return child > 0 && ux_sys3(ES_NR_wait4, child, (long)&status, 0) == child &&
           status == 51 + mode;
}

static long wait_child, other_wait;
static u64 other_status;

static void scope_worker(void) __attribute__((noreturn));
static void scope_worker(void)
{
    if (exit_case == 3) {
        other_wait = ux_sys3(ES_NR_wait4, wait_child, (long)&other_status, 0);
        __atomic_store_n(&exit_stage, 1, __ATOMIC_RELEASE);
    } else {
        /* CLEAR_TID proves the original leader has taken its exit path. */
        if (exit_case != 0)
            while (__atomic_load_n(&exit_word, __ATOMIC_ACQUIRE))
                ux_sys4(ES_NR_futex, (long)&exit_word, RT_FUTEX_WAIT, 1, 0);
        if (exit_case != 1)
            ux_sys1(ES_NR_exit_group, 72);
    }
    for (;;)
        ux_sys1(ES_NR_exit, 73);
}

static int exit_scope(u32 mode)
{
    u64 status = 0;
    long tid, got;

    exit_case = mode;
    exit_stage = 0;
    wait_child = ux_sys0(ES_NR_fork);
    if (wait_child == (long)RT_FORK_MAGIC) {
        if (mode == 3) {
            ux_sleep_ticks(3);
            ux_sys1(ES_NR_exit, 74);
        }
        exit_word = 1;
        ux_sys1(ES_NR_set_tid_address, (long)&exit_word);
        tid = ux_sys6(ES_NR_clone, RT_CLONE_NEEDS, (long)(exit_stack + 512),
                      0, 0, 0, 0);
        if (!tid)
            scope_worker();
        if (tid < 0)
            ux_sys1(ES_NR_exit_group, 1);
        if (!mode)
            for (;;)
                ux_sys0(ES_NR_sched_yield);
        ux_sys1(ES_NR_exit, 71);
    }
    if (wait_child <= 0)
        return 0;
    if (mode == 3) {
        tid = ux_sys6(ES_NR_clone, RT_CLONE_NEEDS, (long)(exit_stack + 512),
                      0, 0, 0, 0);
        if (!tid)
            scope_worker();
        if (tid < 0)
            return 0;
    }
    got = ux_sys3(ES_NR_wait4, wait_child, (long)&status, 0);
    if (mode == 3) {
        while (!__atomic_load_n(&exit_stage, __ATOMIC_ACQUIRE))
            ux_sys0(ES_NR_sched_yield);
        return (got == wait_child && status == 74 && other_wait == -10) ||
               (other_wait == wait_child && other_status == 74 && got == -10);
    }
    return got == wait_child && status == (mode == 1 ? 71u : 72u) &&
           ux_sys3(ES_NR_wait4, wait_child, 0, 1) == -10;
}

void cmd_forkdemo(void)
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
        ux_put_dec((u64)pid);
        ux_puts(" code=");
        ux_put_dec(st);
        ux_puts("\n");
    }
    for (u32 i = 0; i < 6; i++) {
        if (!group_case(i)) {
            ux_puts("group: FAIL case=");
            ux_put_dec(i);
            ux_puts("\n");
            return;
        }
    }
    ux_puts("group: remote cancel expiry ready blocked race ok\n");
    for (u32 i = 0; i < 4; i++) {
        if (!exit_scope(i)) {
            ux_puts("scope: FAIL case=");
            ux_put_dec(i);
            ux_puts("\n");
            return;
        }
    }
    ux_puts("scope: member leader last wait ok\n");
}

void cmd_mmapdemo(void)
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

void cmd_mmapflagsdemo(void)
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
                 *(volatile u64 *)shrd == 0xBBBBBBBBBBBBBBBBULL;
        }
        if (ok) {
            /* Reap and reuse the first free slot. The second child must
             * see the parent copy and the previous shared write. */
            long next = ux_sys0(ES_NR_fork);

            if (next == (long)RT_FORK_MAGIC) {
                int inherited = *(volatile u64 *)priv == 0x1111222233334444ULL &&
                                *(volatile u64 *)shrd == 0xBBBBBBBBBBBBBBBBULL;

                *(volatile u64 *)priv = 1;
                *(volatile u64 *)shrd = 2;
                ux_sys1(ES_NR_exit, inherited ? 0 : 1);
            }
            cst = 1;
            ok = next > 0 && ux_sys3(ES_NR_wait4, next, (long)&cst, 0) == next &&
                 next == cpid && cst == 0 &&
                 *(volatile u64 *)priv == 0x1111222233334444ULL &&
                 *(volatile u64 *)shrd == 2 &&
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
        ux_put_dec((u64)va);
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
    ux_put_dec((u64)child);
    ux_puts(" status=139\n");
}

void cmd_secprobe(void)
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
    ux_put_dec((u64)arg);
    ux_puts("\n");
    ux_sys1(ES_NR_exit, 0);
}

void cmd_exedemo(void)
{
    volatile u64 anchor = 0;

    long pid = ux_sys0(ES_NR_fork);
    if (pid != (long)RT_FORK_MAGIC) {
        long status = 0;

        if (pid < 0 || ux_sys3(ES_NR_wait4, pid, (long)&status, 0) != pid || status)
            ux_puts("exec: phase2 failed\n");
        return;
    }
    ux_sys3(ES_NR_exec_setup, (u64)exe_phase2,
         ((u64)&anchor - 256) & ~15UL, 0x2A);
    ux_puts("exec: NOT REACHED\n");
    ux_sys1(ES_NR_exit, 1);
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

void cmd_ipcdemo(void)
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
        ux_put_dec((u64)rv);
        ux_puts(" dt=");
        ux_put_dec(t1 - t0);
        ux_puts(" ticks\n");
    } else {
        ux_puts("ipcdemo: send failed ");
        ux_put_dec((u64)r);
        ux_puts("\n");
    }
    ux_sys1(ES_NR_conn_detach, coid);
}

void cmd_pulsedemo(void)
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

void cmd_abortdemo(void)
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

void cmd_futexdemo(void)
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
        ux_put_dec(t1 - t0);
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
        ux_put_dec(t1 - t0);
        ux_puts("\n");
    } else {
        ux_puts("futexdemo: timeout FAIL\n");
    }
}

static u32 sig_word;

static void sig_handler(long sig)
{
    ux_puts("sig: handler ran sig=");
    ux_put_dec((u64)sig);
    ux_puts("\n");
    sig_word = 1;
    ux_sys0(ES_NR_rt_sigreturn);
}

/* Publish readiness after the last SVC. Only an IRQ can return this
 * CPU-bound child to the signal delivery path. */
static void sig_irq_demo(void)
{
    long seg = ux_sys1(ES_NR_shm_create, 0x400);
    long va, pid, st = 0;
    u64 mask = RT_SIG_FIXED, actual = 0;
    u32 *ready;
    int sent = 0;

    if (seg <= 0)
        goto fail;
    va = ux_sys2(ES_NR_shm_attach, seg, 0);
    if (va < 0) {
        ux_sys1(ES_NR_shm_destroy, seg);
        goto fail;
    }
    ready = (u32 *)va;
    __atomic_store_n(ready, 0, __ATOMIC_RELEASE);
    pid = ux_sys0(ES_NR_fork);
    if (pid == (long)RT_FORK_MAGIC) {
        long self = ux_sys0(ES_NR_getpid);

        if (ux_sys4(ES_NR_rt_sigaction, RT_SIG_KILL, RT_SIG_IGN, 0, 0) != -ES_EINVAL ||
            ux_sys4(ES_NR_rt_sigaction, RT_SIG_STOP, RT_SIG_IGN, 0, 0) != -ES_EINVAL ||
            ux_sys3(ES_NR_rt_sigprocmask, 0, (long)&mask, 0) ||
            ux_sys3(ES_NR_rt_sigprocmask, 0, 0, (long)&actual) ||
            (actual & mask) ||
            ux_sys2(ES_NR_kill, self, RT_SIG_STOP) != -ES_ENOSYS ||
            ux_sys4(ES_NR_rt_sigaction, 10, RT_SIG_IGN, 0, 0) ||
            ux_sys2(ES_NR_kill, self, 10)) {
            __atomic_store_n(ready, 2, __ATOMIC_RELEASE);
            ux_sys1(ES_NR_exit, 1);
        }
        __atomic_store_n(ready, 1, __ATOMIC_RELEASE);
        for (;;)
            __asm__ volatile("yield");
    }
    if (pid > 0) {
        while (!__atomic_load_n(ready, __ATOMIC_ACQUIRE))
            ux_sys0(ES_NR_sched_yield);
        if (__atomic_load_n(ready, __ATOMIC_ACQUIRE) == 1)
            sent = !ux_sys2(ES_NR_kill, pid, RT_SIG_KILL);
        ux_sys3(ES_NR_wait4, pid, (long)&st, 0);
    }
    ux_sys1(ES_NR_shm_detach, seg);
    ux_sys1(ES_NR_shm_destroy, seg);
    if (sent && st == 137) {
        ux_puts("sig: ignored signal and IRQ kill 137 ok\n");
        return;
    }
fail:
    ux_puts("sig: IRQ delivery FAIL\n");
}

void cmd_sigdemo(void)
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
            ux_put_dec((u64)(-r));
            ux_puts("\n");
        } else {
            ux_puts("sig: futex r=");
            ux_put_dec((u64)r);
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
    sig_irq_demo();
}

void cmd_shmdemo(void)
{
    long seg, va, pid, r;
    u64 st = 0;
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

void cmd_msgsegdemo(void)
{
    long chid, coid, pid, rcv, seg, va, r;
    u64 st = 0;
    int i, ok = 1;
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
        /* Fork delegates the connection, never channel administration. */
        if (ux_sys1(ES_NR_ch_destroy, chid) >= 0 ||
            ux_sys1(ES_NR_name_detach, (long)"/shm/msg") >= 0 ||
            ux_sys6(ES_NR_msg_recv, chid, 0, 0, 0, (long)&info, 0) != -ES_EINVAL)
            ux_sys1(ES_NR_exit, 3);
        seg = ux_sys1(ES_NR_shm_create, 0x400);
        if (seg <= 0)
            ux_sys1(ES_NR_exit, 1);
        va = ux_sys2(ES_NR_shm_attach, seg, 0);
        if (va != (long)(RT_XSPACE_BASE + (u64)(seg - 1) * RT_XSPACE_SPAN))
            ux_sys1(ES_NR_exit, 2);
        w = (volatile u64 *)(unsigned long)va;
        for (i = 0; i < 256; i++)
            w[i] = 0x5AA50000UL + (u64)i;
        if (ux_sys3(ES_NR_msg_pulse, coid, 0x36, seg) ||
            ux_sys1(ES_NR_conn_detach, coid) ||
            ux_sys3(ES_NR_msg_pulse, coid, 0x36, seg) >= 0)
            ux_sys1(ES_NR_exit, 4);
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
    if (ux_sys3(ES_NR_wait4, pid, (long)&st, 0) != pid)
        st = 1;
    r = ux_sys1(ES_NR_shm_detach, seg);
    if (r == 0)
        r = ux_sys1(ES_NR_shm_destroy, seg);
    ux_puts(r == 0 ? "msgseg: destroyed ok\n"
                    : "msgseg: teardown FAIL\n");
    if (st || ux_sys1(ES_NR_name_open, (long)"/dev/ramfs") >= 0 ||
        ux_sys3(ES_NR_msg_pulse, coid, RT_PULSE_UNBLOCK, 0) != -ES_EPERM ||
        ux_sys3(ES_NR_msg_pulse, coid, 42, 0) ||
        ux_sys6(ES_NR_msg_recv, chid, 0, 0, 0, (long)&info, 0) ||
        info.code != 42 || ux_sys1(ES_NR_ch_destroy, chid))
        goto ownership_fail;
    chid = ux_sys1(ES_NR_ch_create, 0);
    if (chid <= 0 || ux_sys2(ES_NR_name_attach, (long)"/shm/msg", chid) ||
        ux_sys3(ES_NR_msg_pulse, coid, 0x36, 0) >= 0 ||
        ux_sys1(ES_NR_conn_detach, coid) ||
        ux_sys1(ES_NR_ch_destroy, chid))
        goto ownership_fail;
    ux_puts("msgseg: ownership and restart ok\n");
    return;
ownership_fail:
    ux_puts("msgseg: ownership FAIL\n");
}

static void sigq_restorer(void)
{
    ux_sys0(ES_NR_rt_sigreturn);
}

static void sigq_handler(long sig, long val)
{
    ux_puts("sigq: handler sig=");
    ux_put_dec((u64)sig);
    ux_puts(" val=");
    ux_put_dec((u64)val);
    ux_puts("\n");
}

static int file_identity(void);

void cmd_wrdemo(void)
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
    ux_puts(file_identity() ? "wrdemo: identity ok\n" : "wrdemo: identity FAIL\n");
}

static int check_read(long fd, long count, const char *want, u32 expected)
{
    char buf[65];

    buf[expected] = 0x55;
    if (ux_sys3(ES_NR_fdread, fd, (long)buf, count) != expected ||
        buf[expected] != 0x55)
        return 0;
    for (u32 i = 0; i < expected; i++)
        if (buf[i] != want[i])
            return 0;
    return 1;
}

static int file_identity(void)
{
    const long at = ES_AT_FDCWD;
    const long a = (long)"/tmp/old4", b = (long)"/tmp/new4";
    long fd = ux_sys1(ES_NR_fdcreate, a);
    long second = ux_sys1(ES_NR_fdopen, a);
    long dup = ux_sys1(ES_NR_dup, second);
    long src = ux_sys1(ES_NR_fdcreate, b);
    long fresh, dir;
    char cwd[RT_FD_DATA];

    if (fd < 0 || second < 0 || dup < 0 || src < 0 ||
        ux_sys3(ES_NR_fdwrite, fd, (long)"abc", 3) != 3 ||
        ux_sys3(ES_NR_fdwrite, src, (long)"xy", 2) != 2 ||
        ux_sys4(ES_NR_renameat, at, b, at, a) ||
        !check_read(second, 1, "a", 1) || !check_read(dup, 1, "b", 1) ||
        ux_sys3(ES_NR_lseek, fd, 0, 1) != 3)
        return 0;
    fresh = ux_sys1(ES_NR_fdopen, a);
    if (fresh < 0 || ux_sys1(ES_NR_fdunlink, a) ||
        !check_read(fresh, 2, "xy", 2) || ux_sys1(ES_NR_fdclose, second) ||
        ux_sys1(ES_NR_fdclose, fd) || !check_read(dup, 1, "c", 1) ||
        ux_sys1(ES_NR_fdclose, dup) || ux_sys1(ES_NR_fdclose, src) ||
        ux_sys1(ES_NR_fdclose, fresh))
        return 0;
    fd = ux_sys1(ES_NR_fdcreate, a);
    if (fd < 0 || !check_read(fd, 1, "", 0) || ux_sys1(ES_NR_fdclose, fd) ||
        ux_sys1(ES_NR_fdunlink, a) || ux_sys3(ES_NR_mkdirat, at, a, 0755))
        return 0;
    dir = ux_sys4(ES_NR_openat, at, a, ES_O_DIRECTORY, 0);
    if (dir < 0 || ux_sys1(ES_NR_fchdir, dir) ||
        ux_sys4(ES_NR_renameat, at, a, at, b) ||
        ux_sys2(ES_NR_getcwd, (long)cwd, sizeof(cwd)) != 10 || cwd[5] != 'n')
        return 0;
    fd = ux_sys4(ES_NR_openat, at, (long)"x", ES_O_CREAT | 2, 0600);
    fresh = ux_sys4(ES_NR_openat, dir, (long)"x", 0, 0);
    return fd >= 0 && fresh >= 0 && !ux_sys1(ES_NR_fdclose, fd) &&
           !ux_sys1(ES_NR_fdclose, fresh) &&
           !ux_sys3(ES_NR_unlinkat, dir, (long)"x", 0) &&
           !ux_sys3(ES_NR_unlinkat, at, b, ES_AT_REMOVEDIR) &&
           ux_sys2(ES_NR_getcwd, (long)cwd, sizeof(cwd)) == -ES_ENOENT &&
           !ux_sys1(ES_NR_chdir, (long)"/") && !ux_sys1(ES_NR_fdclose, dir);
}

static int socket_bounds(void)
{
    const char addr[] = "\1\0/tmp/read-bounds";
    long listener = ux_sys3(ES_NR_socket, 1, 1, 0);
    long client = ux_sys3(ES_NR_socket, 1, 1, 0);
    long peer = -1;
    char data[65];
    int ok = 0;

    if (listener < 0 || client < 0 ||
        ux_sys3(ES_NR_bind, listener, (long)addr, sizeof(addr)) ||
        ux_sys2(ES_NR_listen, listener, 1) ||
        ux_sys3(ES_NR_connect, client, (long)addr, sizeof(addr)))
        goto out;
    peer = ux_sys3(ES_NR_accept, listener, 0, 0);
    if (peer < 0)
        goto out;
    for (u32 i = 0; i < sizeof(data); i++)
        data[i] = (char)(i + 1);
    ok = ux_sys3(ES_NR_fdwrite, client, (long)data, 45) == 44 &&
         ux_sys3(ES_NR_fdwrite, client, (long)(data + 44), 21) == 21 &&
         check_read(peer, 0, data, 0) && check_read(peer, 65, data, 64) &&
         check_read(peer, 64, data + 64, 1);
out:
    if (peer >= 0)
        ux_sys1(ES_NR_fdclose, peer);
    if (client >= 0)
        ux_sys1(ES_NR_fdclose, client);
    if (listener >= 0)
        ux_sys1(ES_NR_fdclose, listener);
    return ok;
}

static int block_bounds(long fd)
{
    /* Read the reference in request-sized chunks without extra writes. */
    char data[64];

    if (ux_sys3(ES_NR_lseek, fd, 0, 0) ||
        ux_sys3(ES_NR_fdread, fd, (long)data, 44) != 44 ||
        ux_sys3(ES_NR_fdread, fd, (long)(data + 44), 20) != 20)
        return 0;
    const u32 sizes[] = {44, 45, 64, 65};
    for (u32 i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        long n = sizes[i];
        long expected = n > 64 ? 64 : n;

        if (ux_sys3(ES_NR_lseek, fd, 0, 0) ||
            !check_read(fd, 0, data, 0) ||
            !check_read(fd, n, data, expected) ||
            ux_sys3(ES_NR_lseek, fd, 0, 1) != expected)
            return 0;
    }
    return ux_sys3(ES_NR_lseek, fd, 449, 0) == 449 &&
           ux_sys3(ES_NR_fdread, fd, (long)data, 64) == -ES_EINVAL &&
           ux_sys3(ES_NR_lseek, fd, 0, 1) == 449;
}

static int check_dir_record(const char *leaf)
{
    char record[64];
    long fd = ux_sys1(ES_NR_fdopen, (long)"/tmp");
    int ok = 0;

    if (fd < 0)
        return 0;
    if (ux_sys3(ES_NR_getdents64, fd, (long)record, 0) != -ES_EFAULT ||
        ux_sys3(ES_NR_getdents64, fd, (long)record, 1) != -ES_EINVAL)
        goto out;
    for (;;) {
        long n = ux_sys3(ES_NR_getdents64, fd, (long)record, sizeof(record));

        if (n < 24 || n > 64 || n != (u8)record[16] || record[17] ||
            record[n - 1] || (n & 7))
            break;
        if (ux_streq(record + 19, leaf)) {
            ok = n == 64 && record[18] == 8;
            break;
        }
    }
out:
    ux_sys1(ES_NR_fdclose, fd);
    return ok;
}

static int directory_bounds(void)
{
    const char path[] = "/tmp/01234567890123456789012345678901234567";
    char name[48];
    long cur = 0, fd = ux_sys1(ES_NR_fdcreate, (long)path);
    int found = 0;

    _Static_assert(sizeof(path) == RT_FD_DATA, "maximum RAMFS path");
    if (fd < 0)
        return 0;
    ux_sys1(ES_NR_fdclose, fd);
    for (;;) {
        long next = ux_sys4(ES_NR_fddir, cur, 0, (long)name, sizeof(name));

        if (next <= cur) {
            found = next == 0 && found == 1;
            break;
        }
        if (name[sizeof(path) - 1] == 0 && ux_streq(name, path))
            found++;
        cur = next;
    }
    found = found && check_dir_record(path + 5);
    return ux_sys1(ES_NR_fdunlink, (long)path) == 0 && found;
}

void cmd_lsdemo(void)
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
            ux_put_dec((u64)(long)r);
            ux_puts(" first=");
            ux_put_dec((u64)name[0]);
            ux_puts("\n");
            break;
        }
        cur = r;
        n++;
        if (name[0] == '/' && name[1] == 'e' && name[2] == 't' &&
            name[3] == 'c' && name[4] == '/' && name[5] == 'm')
            got_motd = 1;
    }
    ux_puts(directory_bounds() ? "lsdemo: bounds ok\n" : "lsdemo: bounds FAIL\n");
    if (n >= 4 && got_motd) {
        ux_puts("lsdemo: entries ok, /etc/motd in list\n");
    } else {
        ux_puts("lsdemo: FAIL n=");
        ux_put_dec((u64)n);
        ux_puts(" first=");
        ux_puts(name);
        ux_puts("\n");
    }
}

void cmd_fblkdemo(void)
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
        ux_put_dec((u64)(long)n);
        ux_puts(" b0=");
        ux_put_dec((u64)buf[0]);
        ux_puts("\n");
        return;
    }
    ux_puts(block_bounds(fd) ? "fblkdemo: bounds ok\n" : "fblkdemo: bounds FAIL\n");
    ux_puts(socket_bounds() ? "socket: bounds ok\n" : "socket: bounds FAIL\n");
    ux_puts("fblkdemo: sector rw ok\n");
    ux_sys1(ES_NR_fdclose, fd);
}

void cmd_sigqdemo(void)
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

void cmd_mqdemo(void)
{
    long mqd, pid, r;
    u64 v = 0;
    u64 st = 0;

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

void cmd_pipedemo(void)
{
    long r, wfd, rfd, n, pid;
    u64 st = 0;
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
            ux_put_dec((u64)(long)r);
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

void cmd_longdemo(void)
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

void cmd_atrandom(void)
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

void cmd_fddemo(void)
{
    long n;

    n = ux_sys3(ES_NR_fdwrite, 1, (long)"fddemo: via fd tty\n", 19);
    ux_puts("fddemo: tty wrote ");
    ux_put_dec((u64)n);
    ux_puts("\n");
    ux_fd_dump("/etc/motd", "fddemo: motd ");
    ux_fd_dump("/etc/version", "fddemo: version ");
}

void cmd_capdemo(void)
{
    long st = 0, pid = ux_sys0(ES_NR_fork);

    if (pid == (long)RT_FORK_MAGIC) {
        long dfd = ux_sys1(ES_NR_fdopen, (long)"/etc");
        long fd;

        ux_sys1(ES_NR_cap_drop, (long)CAP_VFS);
        if (ux_sys2(ES_NR_demo, RT_U_OVERFLOW, 0) == -ES_EPERM &&
            ux_sys2(ES_NR_demo, RT_U_CRASHINFO, 0) == -ES_EPERM)
            ux_puts("cap: diagnostics denied ok\n");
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

void cmd_capdemo2(void)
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

void cmd_rlimitdemo(void)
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

void cmd_uiddemo(void)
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

