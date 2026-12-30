/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"
#include "sys_internal.h"
#include "miniuart.h"

static int syscall_fault_probe(void)
{
    extern char __user_start[];
    u64 args[RT_FRAME_WORDS] = {0};
    u64 *frame = args;
    u64 rx = (u64)__user_start;

    FR(0) = 0;
    if (sys_nanosleep(frame) != -ES_EFAULT ||
        sys_name_open(frame) != -ES_EFAULT ||
        sys_futex(frame) != -ES_EFAULT ||
        sys_timer_create(frame) != -ES_EFAULT ||
        sys_setitimer(frame) != -ES_EFAULT)
        return -1;
    FR(0) = 1;
    if (sys_timer_settime(frame) != -ES_EFAULT)
        return -1;
    FR(0) = 0;
    FR(1) = rx;
    if (sys_clock_gettime(frame) != -ES_EFAULT ||
        sys_clock_getres(frame) != -ES_EFAULT ||
        sys_getcpu(frame) != -ES_EFAULT ||
        sys_sigaltstack(frame) != -ES_EFAULT ||
        sys_getitimer(frame) != -ES_EFAULT)
        return -1;
    FR(0) = rx;
    if (sys_uname(frame) != -ES_EFAULT)
        return -1;
    rt_puts("secprobe: syscall EFAULT ok\n");
    return 0;
}

/* Keep the diagnostic heartbeat tied to an explicit console sleep.
 * The line editor also sleeps internally while waiting for input. */
static unsigned console_sleepers;
static unsigned long console_sleep_lock;

bool rt_console_sleeping(void)
{
    u64 d = rt_spin_lock(&console_sleep_lock);
    bool sleeping = console_sleepers != 0;

    rt_spin_unlock(&console_sleep_lock, d);
    return sleeping;
}

static void k_selftest(void)
{
    u64 sum = 0;
    unsigned int i;

    for (i = 0; i < 100; i++) {
        if (rt_cur->proc && (rt_cur->proc->console_shell ||
                            rt_console_foreground(rt_cur->proc)) && rt_take_ctrl_c()) {
            rt_puts("^C\n");
            return;
        }
        sum += i;
        __asm__ volatile("" : "+r"(sum));
        uart_putc('.');
    }
    if (sum == 4950)
        rt_puts("\nselftest OK\n");
    else
        rt_puts("\nselftest FAIL\n");
}

static const char *wsrc_name(u32 w)
{
    static const char *const n[] = {
        [RT_WSRC_NONE]    = "-",
        [RT_WSRC_RX]      = "rx",
        [RT_WSRC_SEM]     = "sem",
        [RT_WSRC_MUT]     = "mut",
        [RT_WSRC_FUTX]    = "futx",
        [RT_WSRC_FPI]     = "fpi",
        [RT_WSRC_MSG]     = "msg",
        [RT_WSRC_SLEEP]   = "slep",
        [RT_WSRC_HRTIMER] = "hrt",
    };

    return w < (u32)(sizeof(n) / sizeof(n[0])) && n[w] ? n[w] : "?";
}

static void k_ps(void)
{
    unsigned int idx;
    rt_task_t *t = rt_ps_first(&idx);
    rt_puts("ps: task table (prio 0 high)\n");
    while (t) {
        if (t->state != RT_FREE && t->state != RT_DEAD) {
            rt_puts("  ");
            rt_puts(t->name);
            rt_puts(" prio ");
            rt_puts_u64("", t->prio, "");
            rt_puts("  ");
            rt_puts(rt_state_name(t->state));
            rt_puts(" blk ");
            rt_puts(wsrc_name(t->wait_src));
            rt_puts(" stk ");
            if (idx < RT_POOL_MAX)
                rt_puts_u64("", rt_cur_stack_margin(idx), "");
            else
                rt_puts("-");
            rt_puts("\n");
        }
        t = rt_ps_next(&idx);
    }
}

static void k_stackcheck(void)
{
    unsigned int idx = 0;
    int bad = 0;
    rt_task_t *t = rt_ps_first(&idx);

    while (t) {
        if (t->state != RT_FREE && t->state != RT_DEAD &&
            idx < RT_POOL_MAX) {
            rt_puts("stk: ");
            rt_puts(t->name);
            rt_puts_u64(" margin ", rt_cur_stack_margin(idx), "\n");
            if (rt_stack_slot_ok(idx) == 0) {
                rt_puts("stk: magic BAD in ");
                rt_puts(t->name);
                rt_puts("\n");
                bad = 1;
            }
        }
        t = rt_ps_next(&idx);
    }
    if (!bad)
        rt_puts("stk: magic ok\n");
}

static void k_spawned_task(void *arg)
{
    rt_puts((const char *)arg);
    rt_puts(": hello from task\n");
}

static void k_spawn(const char *uname)
{
    static char spawn_name[12];
    const char *nm = uname;
    unsigned int i;

    for (i = 0; i < sizeof(spawn_name) - 1 && nm[i]; i++)
        spawn_name[i] = nm[i];
    spawn_name[i] = '\0';
    if (i == 0) {
        rt_puts("usage: spawn <name>\n");
    } else if (!rt_task_create(spawn_name, k_spawned_task, spawn_name, 8)) {
        rt_puts("spawn: pool full\n");
    }
}

static void k_fpstat(void)
{
    rt_puts_u64("lazy: ", rt_fp_stat_total(), " switches, ");
    rt_puts_u64("", rt_fp_saves, " fp-saves\n");
}

static long sys_demo_string(long id, u64 uptr, u32 period)
{
    char args[64];

    if (sys_copy_in_str(args, uptr, sizeof(args)))
        return -ES_EFAULT;
    switch (id) {
    case RT_U_SPAWN:    k_spawn(args); break;
    case RT_U_LOGLEVEL: k_loglevel_args(args); break;
    case RT_U_LOGCTRL:  k_logctrl(args); break;
    case RT_U_HAM_ADD:  return k_ham_add(args, period);
    case RT_U_HAM_BEAT: return k_ham_beat(args);
    }
    return 0;
}

long sys_demo(u64 *frame)
{
    long id = (long)FR(0);

    switch (id) {
    case RT_U_HAM_ARM:
    case RT_U_HAM_POLL:
    case RT_U_HAM_EXIT:
    case RT_U_HAM_ADD:
    case RT_U_HAM_LS:
        if (!rt_cur->proc || !(rt_cur->proc->caps & CAP_HAM_ADMIN))
            return -ES_EPERM;
        break;
    case RT_U_PSCIDEMO:
    case RT_U_PSCIOFF:
    case RT_U_PSCIRESET:
        if (!rt_cur->proc || !(rt_cur->proc->caps & CAP_XVM_ADMIN))
            return -ES_EPERM;
        break;
    case RT_U_SPAWN:
        if (!rt_cur->proc || !(rt_cur->proc->caps & CAP_SPAWN))
            return -ES_EPERM;
        break;
    }
    switch (id) {
    case RT_U_HAM_ARM: {
        struct ham_policy policy;

        if (sys_copy_from_user_checked(&policy, (const void *)FR(1), sizeof(policy)))
            return -ES_EFAULT;
        return k_ham_arm(&policy, FR(2), FR(3));
    }
    case RT_U_HAM_POLL:
    case RT_U_HAM_EXIT:
        return k_ham_event(id == RT_U_HAM_EXIT, FR(1));
    case RT_U_SECPROBE:
        if (!rt_cur->proc || !sys_mmap_prot_ok(FR(2)))
            return -ES_EINVAL;
        if (rt_as_secprobe(rt_cur->proc, FR(1), (u32)FR(2)))
            return -1;
        return (FR(2) & ES_PROT_EXEC) ? syscall_fault_probe() : 0;
    case RT_U_SELFTEST:  k_selftest();   break;
    case RT_U_PS:         k_ps();         break;
    case RT_U_SPAWN:
    case RT_U_LOGLEVEL:
    case RT_U_LOGCTRL:
    case RT_U_HAM_ADD:
    case RT_U_HAM_BEAT:
        return sys_demo_string(id, FR(1), (u32)FR(2));
    case RT_U_FP:
        if (rt_task_create("fptest", rt_fp_task, NULL, 12))
            rt_puts("fp: task spawned\n");
        else
            rt_puts("fp: pool full\n");
        break;
    case RT_U_SEMDEMO:    rt_demo_sem();   break;
    case RT_U_MUTEXDEMO:  rt_demo_mutex(); break;
    case RT_U_PIDEMO:     rt_demo_pi();    break;
    case RT_U_FPDUAL:     rt_demo_fpdual();break;
    case RT_U_EVENTDEMO:  rt_demo_event(); break;
    case RT_U_QUEUEDEMO:  rt_demo_queue(); break;
    case RT_U_SMPDEMO:    rt_demo_smp();   break;
    case RT_U_SMPSTAT:    rt_demo_smpstat(); break;
    case RT_U_IPIDEMO:    rt_demo_ipi();   break;
    case RT_U_FPSMP:      rt_demo_fpsmp(); break;
    case RT_U_TMODEMO:    rt_demo_tmo();   break;
    case RT_U_SWTDEMO:    rt_demo_swt();   break;
    case RT_U_IRQDEMO:    rt_demo_irq();   break;
    case RT_U_LOWDEMO:    rt_demo_low();   break;
    case RT_U_STKDEMO:    rt_demo_stk();   break;
    case RT_U_STACKCHECK: k_stackcheck(); break;
    case RT_U_OVERFLOW:
        if (!rt_admin_overflow_allowed())
            return -ES_EPERM;
        rt_demo_overflow();
        break;
    case RT_U_FPSTAT:     k_fpstat();      break;
    case RT_U_HB:
        rt_puts_u64("rtos: alive tick=", rt_ticks, "\n");
        break;
    case RT_U_SLEEP:
        if (rt_cur->proc && (rt_cur->proc->console_shell ||
                            rt_console_foreground(rt_cur->proc))) {
            u64 end = rt_ticks + FR(1) * RT_HZ;

            long rc = 0;

            u64 d = rt_spin_lock(&console_sleep_lock);

            console_sleepers++;
            rt_spin_unlock(&console_sleep_lock, d);
            while ((s64)(end - rt_ticks) > 0) {
                if (rt_take_ctrl_c()) {
                    rc = -ES_EINTR;
                    break;
                }
                rt_sleep_ticks(1);
            }
            d = rt_spin_lock(&console_sleep_lock);
            console_sleepers--;
            rt_spin_unlock(&console_sleep_lock, d);
            return rc;
        } else {
            rt_sleep_ticks((u64)FR(1) * RT_HZ);
        }
        break;
    case RT_U_IPCDEMO:
        if (!rt_task_create("ipcspin", rt_msg_demo_spinner,
                            (void *)30UL, 6))
            rt_puts("ipc: spinner full\n");
        if (!rt_task_create("ipcsrv", rt_msg_demo_server, NULL, 20))
            rt_puts("ipc: server full\n");
        break;
    case RT_U_PULSEDEMO:
        if (!rt_task_create("pulsesrv", rt_msg_pulse_server, NULL, 8))
            rt_puts("ipc: pulse server full\n");
        break;
    case RT_U_LONGDEMO:
        if (!rt_task_create("longsrv", rt_msg_long_server, NULL, 8))
            rt_puts("ipc: long server full\n");
        break;
    case RT_U_CALLTRACE:
        rt_calltrace();
        break;
    case RT_U_ABORTDEMO:
        if (!rt_task_create("abortsrv", rt_msg_abort_server, NULL, 8))
            rt_puts("ipc: abort server full\n");
        break;
    case RT_U_FUPOKE:
        rt_futex_poke(rt_cur->proc, FR(1), FR(2) ? FR(2) : 30);
        break;
    case RT_U_APS:
        rt_aps_demo();
        break;
    case RT_U_MPART_ALLOC:
        return rt_mpart_alloc("mpdemo", (u32)FR(1));
    case RT_U_MPART_ATTACH:
        rt_mpart_attach(rt_cur->proc, (int)FR(1));
        break;
    case RT_U_MPART_FREE:
        rt_mpart_free((int)FR(1));
        break;
    case RT_U_TASK_PRIO: {
        struct rt_proc *p = rt_cur->proc;
        u64 who = FR(1);
        unsigned int idx;
        rt_task_t *cand;

        if (!p)
            return -ES_EINVAL;
        if (!who)
            return (long)__atomic_load_n(&rt_cur->prio, __ATOMIC_RELAXED);
        for (cand = rt_ps_first(&idx); cand; cand = rt_ps_next(&idx)) {
            if (rt_task_is_live(cand) && cand->proc == p &&
                cand->tid == who)
                return (long)__atomic_load_n(&cand->prio, __ATOMIC_RELAXED);
        }
        return -ES_ESRCH;
    }
    case RT_U_LOGDEMO:    k_logdemo(FR(1)); break;
    case RT_U_LOGMODS:    k_logmods();      break;
    case RT_U_LOGDUMP:    k_logdump();      break;
    case RT_U_HAM_LS:      k_ham_ls();    break;
    case RT_U_DBGDEMO:     k_dbgdemo();   break;
    case RT_U_PSCIDEMO:    k_pscidemo();  break;
    case RT_U_PSCIOFF:     k_pscioff();   break;
    case RT_U_PSCIRESET:   k_pscireset(); break;
    case RT_U_PARTS:
        rt_cpart_show();
        rt_mpart_show();
        break;
    case RT_U_CRASHINFO:
        if (!rt_cur->proc || rt_cur->proc->caps != CAP_ALL)
            return -1;
        if (FR(1))
            rt_kdump_show(true);
        else
            rt_crash_show();
        break;
    case RT_U_HEALTH:
        rt_health_show();
        break;

    default:
        return -ES_EINVAL;
    }
    return 0;
}
