/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "drivers/include/vwdg.h"
#include "kernel/include/reboot_record.h"
#include "arch/arm64/include/mm.h"
#include "kernel/include/cntp.h"
#include "kernel/include/console.h"
#include "kernel/include/obs.h"
#include "kernel/include/elog.h"
#include "kernel/include/sched.h"
#include "kernel/include/shell.h"
#include "kernel/include/types.h"
#include "kernel/include/util.h"
#include "kernel/include/version.h"
#include "kernel/include/vm.h"
#include "drivers/include/gicv3.h"
#include "drivers/include/uart.h"
#include "drivers/include/timer.h"
#include "drivers/include/virtio_rng.h"
#include "drivers/include/virtio_con.h"
#include "drivers/include/virtio.h"
#include "drivers/include/virtio_vsock.h"
#include "platform/platform.h"

#define SHELL_BUF_MAX 64
#define SHELL_PROMPT "hypervisor> "

#define EDIT_CAP SHELL_BUF_MAX
#include "console_edit.h"
#include "shell_core.h"

static struct console_edit editor;

enum command_group {
    CMD_VM, CMD_CONFIG, CMD_INSPECT, CMD_RECOVERY, CMD_LOGS, CMD_SYSTEM,
};

static const char *const group_labels[] = {
    [CMD_VM] = "  VM:      ",
    [CMD_CONFIG] = "  Config:  ",
    [CMD_INSPECT] = "  Inspect: ",
    [CMD_RECOVERY] = "  Recovery:",
    [CMD_LOGS] = "  Logs:    ",
    [CMD_SYSTEM] = "  System:  ",
};

#ifdef ESHINE_IO_LINUX
#include "io/io.h"
static void run_ioswap(struct shell_call call)
{
    (void)call;
    console_puts(io_linux_swap() ? "NVMe assignments swapped\n" :
                                  "denied: both Linux slots must be dead and unreserved\n");
}
#endif

static shell_handler run_help;
static shell_handler run_version;
static shell_handler run_tick;
static shell_handler run_vmrx;
static shell_handler run_vmtrail;
static shell_handler run_vmcreate;
static shell_handler run_vmrun;
static shell_handler run_vmpause;
static shell_handler run_vmreset;
static shell_handler run_vmconsole;
static shell_handler run_vwdg;
static shell_handler run_rebootlog;
static shell_handler run_vmstat;
static shell_handler run_xvmacl;
static shell_handler run_vmnet;
static shell_handler run_vmdbg;
static shell_handler run_cntpstat;
static shell_handler run_vgicstat;
static shell_handler run_cpustat;
static shell_handler run_el2mmu;
static shell_handler run_board;
static shell_handler run_vms2;
static shell_handler run_gdump;
static shell_handler run_vdev;
static shell_handler run_logdemo;
static shell_handler run_loglevel;
static shell_handler run_logdump;
static shell_handler run_vmkill;
static shell_handler run_echo;

static const struct shell_command command_help[] = {
    { CMD_VM, "vmstat", 0, 1, run_vmstat, "Usage: vmstat [id]\n"
      "  Without an ID, list VM slots, states and scheduling counters.\n"
      "  With ID 0, 1 or 2, show state, generation, active vCPU mask,\n"
      "  reservation and CPU bindings for that VM.\n"
      "  Show current frame budget, accounted and remaining cycles, and throttle flag.\n"
      "  The tick limit can throttle a VM even when cycles remain.\n"
      "  Traps and exits sum all vCPUs this generation. MMIO counts dispatch attempts.\n"
      "  Software DMA rejects count failed private RAM translations this generation.\n", SHELL_WORDS, NULL },
#ifdef ESHINE_IO_LINUX
    { CMD_VM, "ioswap", 0, 0, run_ioswap, "Usage: ioswap\n  Exchange NVMe functions after killing both Linux VMs. Disk contents follow the function.\n", SHELL_WORDS, NULL },
#endif
    { CMD_VM, "vmcreate", 1, 1, run_vmcreate, "Usage: vmcreate <id>\n  Create VM 0, 1, or 2.\n", SHELL_WORDS, NULL },
    { CMD_VM, "vmrun", 1, 1, run_vmrun, "Usage: vmrun <id>\n  Start or resume a VM in the background.\n", SHELL_WORDS, NULL },
    { CMD_VM, "vmpause", 1, 1, run_vmpause, "Usage: vmpause 1\n"
      "  Pause running VM1 between slices with idle devices and no armed timers.\n"
      "  Resume with vmrun 1.\n", SHELL_WORDS, NULL },
    { CMD_VM, "vmreset", 1, 1, run_vmreset, "Usage: vmreset 1\n"
      "  Rebuild paused VM1 and start a new generation.\n", SHELL_WORDS, NULL },
    { CMD_VM, "vmkill", 1, 1, run_vmkill, "Usage: vmkill <id>\n  Stop and tear down a VM.\n", SHELL_WORDS, NULL },
    { CMD_VM, "vmconsole", 1, 1, run_vmconsole, "Usage: vmconsole <id|host>\n"
        "  Attach to a running VM or select the host console.\n"
        "  Ctrl-] returns to the hypervisor from a guest.\n"
        "  Ctrl-^ then 0, 1, or 2 switches VM consoles.\n"
        "  Ctrl-^ then h selects the host. Press Ctrl-^ twice to send it.\n", SHELL_WORDS, NULL },
    { CMD_CONFIG, "xvmacl", 2, 2, run_xvmacl, "Usage: xvmacl <id> <on|off>\n"
        "  Grant or revoke access to the shared-memory window for VM 0 or 1.\n", SHELL_WORDS, NULL },
    { CMD_CONFIG, "vmnet", 1, 1, run_vmnet, "Usage: vmnet <on|off>\n"
        "  Configure the private VM0-VM2 Ethernet link before creating either VM.\n", SHELL_WORDS, NULL },
    { CMD_INSPECT, "vmrx", 0, 0, run_vmrx, "Usage: vmrx\n  Show console owner, UART RX queues and interrupt state.\n", SHELL_WORDS, NULL },
    { CMD_INSPECT, "vmtrail", 0, 2, run_vmtrail, "Usage: vmtrail [N] [cpu0-3]\n"
        "  Show the latest scheduler trace entries, optionally filtered by CPU.\n"
        "  N defaults to 512. Use 0 to show the full trace buffer.\n", SHELL_WORDS, NULL },
    { CMD_INSPECT, "vmdbg", 0, 0, run_vmdbg, "Usage: vmdbg\n  Show MDSCR for each vCPU.\n", SHELL_WORDS, NULL },
    { CMD_INSPECT, "cntpstat", 0, 0, run_cntpstat, "Usage: cntpstat\n  Show CNTP virtualization and hardware isolation state.\n", SHELL_WORDS, NULL },
    { CMD_INSPECT, "vgicstat", 0, 0, run_vgicstat, "Usage: vgicstat\n  Show vGIC list register, SPI bank, and overflow queue counters.\n", SHELL_WORDS, NULL },
    { CMD_INSPECT, "cpustat", 0, 0, run_cpustat, "Usage: cpustat\n  Show per-pCPU and per-vCPU runtime, ready-wait, exit, TLBI, and wakeup counters.\n", SHELL_WORDS, NULL },
    { CMD_INSPECT, "vms2", 1, 1, run_vms2, "Usage: vms2 <id>\n  Show the Stage-2 RAM descriptor for a VM.\n", SHELL_WORDS, NULL },
    { CMD_INSPECT, "el2mmu", 0, 0, run_el2mmu, "Usage: el2mmu\n  Show EL2 Stage-1 MMU settings and mappings.\n", SHELL_WORDS, NULL },
    { CMD_INSPECT, "gdump", 1, 2, run_gdump, "Usage: gdump <hex-pa> [len-hex]\n"
        "  Dump guest RAM at a physical address, using bare hexadecimal digits.\n"
        "  Length defaults to 0x40 bytes and is capped at 0x400.\n", SHELL_WORDS, NULL },
    { CMD_INSPECT, "vdev", 0, 4, run_vdev, "Usage: vdev [test|lat|con <vm> <port> <msg>]\n"
        "  Show VirtIO RNG, Console and vsock statistics.\n  Use test for self-tests or con to queue console input.\n", SHELL_WORDS, NULL },
    { CMD_RECOVERY, "vwdg", 0, 1, run_vwdg, "Usage: vwdg [id]\n  Show watchdog deadlines. With an ID, arm or refresh the VM watchdog for one second.\n", SHELL_WORDS, NULL },
    { CMD_RECOVERY, "rebootlog", 0, 0, run_rebootlog, "Usage: rebootlog\n  Show checked recovery records.\n", SHELL_WORDS, NULL },
    { CMD_LOGS, "loglevel", 0, 2, run_loglevel, "Usage: loglevel [[<module>] <level>]\n"
        "  With no arguments, list module and global log levels.\n"
        "  Set the global or module level: off, err, wrn, inf, dbg, trc (0-5).\n", SHELL_WORDS, NULL },
    { CMD_LOGS, "logdump", 0, 0, run_logdump, "Usage: logdump\n  Print the hypervisor log buffer.\n", SHELL_WORDS, NULL },
    { CMD_LOGS, "logdemo", 0, 0, run_logdemo, "Usage: logdemo\n  Exercise log levels and rate limiting.\n", SHELL_WORDS, NULL },
    { CMD_SYSTEM, "help", 0, 1, run_help, "Usage: help [command]\n"
        "  List commands or show usage for a single command.\n", SHELL_WORDS, NULL },
    { CMD_SYSTEM, "version", 0, 0, run_version, "Usage: version\n  Show build and platform information.\n", SHELL_WORDS, NULL },
    { CMD_SYSTEM, "board", 0, 0, run_board, "Usage: board\n  Show active Board HAL platform descriptor.\n", SHELL_WORDS, NULL },
    { CMD_SYSTEM, "echo", 0, SHELL_BUF_MAX, run_echo, "Usage: echo [text]\n  Print text back to the console.\n", SHELL_VERBATIM, NULL },
    { CMD_SYSTEM, "tick", 0, 0, run_tick, "Usage: tick\n  Show the hypervisor timer tick count.\n", SHELL_WORDS, NULL },
};

static bool normalize_separator(char *p);

static void host_unknown(const char *name)
{
    console_puts("unknown command: ");
    console_puts(name);
    console_puts(" (try help)\n");
}

static const struct shell_table host_table = {
    command_help, sizeof(command_help) / sizeof(command_help[0]),
    normalize_separator, host_unknown,
};

static const char *host_candidate(const char *line, unsigned word, unsigned i)
{
    while (word && *line == ' ') {
        line++;
        word--;
    }
    if (word && (word != 5 || strncmp(line, "help ", 5)))
        return NULL;
    if (word && i == host_table.count)
        return "keys";
    return shell_candidate(&host_table, i);
}

static void cmd_help(const char *args)
{
    if (!*args) {
        console_puts("Hypervisor commands");
        shell_list(&host_table, group_labels, console_puts);
        console_puts("\n"
            "  help <command>  Up/Down: history  Tab: complete  help keys: editing shortcuts\n"
            "  Console: Ctrl-^ (Ctrl-Shift-6), then 0/1/2 switches to a running VM.\n"
            "           Ctrl-] or Ctrl-^ then h returns to the hypervisor.\n");
        return;
    }

    if (strncmp(args, "keys", SHELL_BUF_MAX) == 0) {
        console_puts(edit_help);
        console_puts("Interruptible dumps: vmtrail, gdump, logdump. VM lifecycle operations cannot be interrupted.\n");
        return;
    }
    const struct shell_command *cmd = shell_find(&host_table, args);
    if (cmd) {
        console_puts(cmd->text);
        return;
    }
    console_puts("No help for that command. Type help to list commands.\n");
}

static void cmd_version(void)
{
    console_puts(ESHINE_BANNER "\n");
    console_puts("  hypervisor:  " ESHINE_VERSION_STR "\n");
    console_puts("  rtos:        eshine-rtos on VM0 (bitmap+tick+sync+per-task FP, dual-core SMP)\n");
    console_puts("  smp:         " PLAT_SMP_SUMMARY "\n");
    console_puts("  guest-linux: Linux 6.6 LTS + busybox PID 1 userland (slot 2)\n");
}

static void cmd_board(void)
{
    console_puts("board: " PLAT_NAME " (" PLAT_BOARD_ID ")\n");
    console_puts("  ram:    base=0x");
    console_puthex(PLAT_RAM_BASE);
    console_puts(" size=0x");
    console_puthex(PLAT_RAM_SIZE);
    console_puts("\n  gic:    gicd=0x");
    console_puthex(PLAT_GICD_BASE);
    console_puts(" gicr=0x");
    console_puthex(PLAT_GICR_RD_BASE);
    console_puts(" stride=0x");
    console_puthex(PLAT_GICR_STRIDE);
    console_puts("\n  uart:   base=0x");
    console_puthex(PLAT_UART_BASE);
    console_puts(" irq=");
    util_putdec((u32)PLAT_IRQ_SPI_UART);
    console_puts(" drv=");
    console_puts(uart_name());
    for (u32 cpu = 0; cpu < PLAT_HOST_CPUS; cpu++) {
        u32 drops = __atomic_load_n(&uart_tx_drops[cpu], __ATOMIC_RELAXED);

        if (drops) {
            console_puts(" tx_drops_cpu");
            util_putdec(cpu);
            console_puts("=");
            util_putdec(drops);
        }
    }
    console_puts("\n  guest virtio: blk=0x");
    console_puthex(VIRTIO_BASE);
    console_puts(" net=0x");
    console_puthex(VIRTIO_NET_BASE);
    console_puts("\n");
}

static void cmd_echo(const char *args)
{
    console_puts(args);
    console_putc('\n');
}

static void cmd_tick(void)
{
    console_puts("ticks: ");
    util_putdec((u32)timer_ticks());
    console_puts(" (");
    util_putdec((u32)timer_hz());
    console_puts(" Hz, ");
    util_putdec((u32)timer_now_ms());
    console_puts(" ms)\n");
}

static void cmd_vmstat(void)
{
    u32 id;

    vm_list();
    console_puts("preempts: ");
    util_putdec((u32)sched_preempts);
    console_puts("  ");
    cmd_tick();
    console_puts("vm-preempts: vm0=");
    util_putdec((u32)vm_preempts_of(0));
    console_puts(" vm1=");
    util_putdec((u32)vm_preempts_of(1));
    console_puts(" vm2=");
    util_putdec((u32)vm_preempts_of(2));
    console_puts("\nquanta: vm0=");
    util_putdec((u32)vm_quanta_of(0));
    console_puts(" vm1=");
    util_putdec((u32)vm_quanta_of(1));
    console_puts(" vm2=");
    util_putdec((u32)vm_quanta_of(2));
    console_puts("\nfrt: frame=");
    util_putdec((u32)SCHED_MAJOR_FRAME_MS);
    console_puts("ms (");
    util_putdec((u32)SCHED_MAJOR_FRAME_TICKS);
    console_puts(" ticks)\n");
    for (id = 0; id < ESHINE_MAX_VMS; id++) {
        u32 count = PLAT_PER_VCPU ? vm_vcpu_count(id) : 1;

        for (u32 vi = 0; vi < count; vi++) {
            struct sched_frt_stat st;

            sched_frt_snapshot(id, vi, &st);
            console_puts("  vm");
            util_putdec(id);
            if (vi) {
                console_puts(".vcpu");
                util_putdec(vi);
            }
            console_puts(": budget=");
            util_putdec((u32)st.budget_ticks);
            console_puts(" used=");
            util_putdec((u32)st.used_ticks);
            console_puts(" throttled=");
            util_putdec((u32)st.throttled);
            console_puts(" load=");
            util_putdec(st.load_pct);
            console_puts("%");
            if (PLAT_PER_VCPU) {
                console_puts(" vcpu=");
                util_putdec(vi);
                console_puts(st.budget_ticks ? " budget" : " dedicated");
            }
            console_puts("\n");
        }
    }
}

static u32 parse_id(const char *s, bool *ok)
{
    if (s[0] >= '0' && s[0] <= '9' && s[1] == '\0') {
        *ok = true;
        return (u32)(s[0] - '0');
    }
    *ok = false;
    return 0;
}

static void console_to_host(void)
{
    if (sched_console_owner) {
        struct eshine_vm *vm = vm_of_vcpu(sched_console_owner);

        vm->vu.flush_at = 0;
        vuart_tx_flush(&vm->vu, (u32)vm->vmid);
    }
    sched_console_owner = NULL;
    console_puts("console -> host\n");
}

static void console_to_vm(u32 id)
{
    struct eshine_vm *vm = vm_of_vcpu(vm_vcpu(id));

    if (vm->state != VM_RUNNING) {
        console_puts("vm");
        util_putdec(id);
        console_puts(": denied: not running (vmrun first)\n");
        return;
    }
    sched_console_owner = vm_vcpu(id);
    if (psci_vcpu_can_wake_wfi(sched_console_owner->psci_state) &&
        sched_console_owner->wait_state == 1UL) {
        sched_console_owner->wait_state = 0UL;
        obs_vcpu_mark_ready(id, 0U, true);
    }
    console_puts("console -> vm\n");
    /* Publish the new console owner before flushing buffered output. */
    vm->vu.flush_at = 0;
    vuart_tx_flush(&vm->vu, id);
}

static char vmkey_pending;

/*
 * Parse one complete unsigned argument, leaving the cursor at its delimiter.
 */
static bool parse_uint(const char **cursor, unsigned base, u64 *result)
{
    const char *p = *cursor;
    u64 value = 0;
    while (*p && *p != ' ') {
        unsigned digit;
        if (*p >= '0' && *p <= '9')
            digit = *p - '0';
        else if (*p >= 'a' && *p <= 'f')
            digit = *p - 'a' + 10;
        else if (*p >= 'A' && *p <= 'F')
            digit = *p - 'A' + 10;
        else
            return false;
        if (digit >= base || value > (~(u64)0 - digit) / base)
            return false;
        value = value * base + digit;
        p++;
    }
    if (p == *cursor)
        return false;
    *cursor = p;
    *result = value;
    return true;
}

/*
 * Treat pasted nonbreaking and full-width spaces as token separators.
 * Normalize in place so existing argument handlers can scan ASCII spaces.
 */
static bool normalize_separator(char *p)
{
    if (*p == '\t')
        *p = ' ';
    else if ((u8)p[0] == 0xc2 && (u8)p[1] == 0xa0)
        p[0] = p[1] = ' ';
    else if ((u8)p[0] == 0xe3 && (u8)p[1] == 0x80 && (u8)p[2] == 0x80)
        p[0] = p[1] = p[2] = ' ';
    return *p == ' ';
}

static void run_help(struct shell_call call)
{
    const char *args = call.args;

    cmd_help(args);
}

static void run_version(struct shell_call call)
{
    (void)call;
    cmd_version();
}

static void run_tick(struct shell_call call)
{
    (void)call;
    cmd_tick();
}

static void run_vmrx(struct shell_call call)
{
    (void)call;
    vm_rx_dump();
}

static void run_vmtrail(struct shell_call call)
{
    const char *args = call.args;

    u32 n = 512;
    int cpu_f = -1;
    bool got_count = false;
    const char *p = args;
    while (*p) {
        u64 count;
        if (cpu_f < 0 && strncmp(p, "cpu", 3) == 0 &&
            p[3] >= '0' && p[3] <= '3' && (!p[4] || p[4] == ' ')) {
            cpu_f = p[3] - '0';
            p += 4;
        } else if (!got_count && parse_uint(&p, 10, &count) && count <= ~(u32)0) {
            n = (u32)count;
            got_count = true;
        } else {
            console_puts(call.usage);
            return;
        }
        while (*p == ' ')
            p++;
    }
    vm_trail_dump(n, cpu_f);
}

static void run_vmcreate(struct shell_call call)
{
    const char *args = call.args;

    bool ok;
    u32 id = parse_id(args, &ok);

    if (ok)
        vm_create(id);
    else
        console_puts(call.usage);
}

static void run_vmrun(struct shell_call call)
{
    const char *args = call.args;

    bool ok;
    u32 id = parse_id(args, &ok);

    if (ok)
        vm_start(id);
    else
        console_puts(call.usage);
}

static void run_vmpause(struct shell_call call)
{
    const char *args = call.args;

    bool ok;
    u32 id = parse_id(args, &ok);

    if (!ok)
        console_puts("usage: vmpause 1\n");
    else if (vm_pause(id)) {
        console_lock();
        console_puts("vm");
        util_putdec(id);
        console_puts(": denied: pause unavailable\n");
        console_unlock();
    }
}

static void run_vmreset(struct shell_call call)
{
    const char *args = call.args;

    bool ok;
    u32 id = parse_id(args, &ok);

    if (!ok) {
        console_puts("usage: vmreset 1\n");
    } else {
        int status = vm_reset(id);

        console_lock();
        console_puts("vm");
        util_putdec(id);
        if (status < 0)
            console_puts(": denied: reset unavailable\n");
        else
            console_puts(status ? ": host reset failed\n" : ": host reset complete\n");
        console_unlock();
    }
}

static void run_vmconsole(struct shell_call call)
{
    const char *args = call.args;

    if (strncmp(args, "host", 64) == 0) {
        console_to_host();
    } else {
        bool ok;
        u32 id = parse_id(args, &ok);

        if (ok && id < ESHINE_MAX_VMS)
            console_to_vm(id);
        else
            console_puts(call.usage);
    }
}

static void run_vwdg(struct shell_call call)
{
    const char *args = call.args;

    if (!*args) {
        vwdg_dump();
    } else {
        bool ok;
        u32 id = parse_id(args, &ok);

        console_puts(ok && vwdg_arm(id) ? "watchdog armed\n" : "watchdog denied\n");
    }
}

static void run_rebootlog(struct shell_call call)
{
    (void)call;
    reboot_record_dump();
}

static void run_vmstat(struct shell_call call)
{
    const char *args = call.args;

    if (!*args) {
        cmd_vmstat();
    } else {
        bool ok;
        u32 id = parse_id(args, &ok);

        if (!ok || !vm_info_dump(id))
            console_puts(call.usage);
    }
}

static void run_xvmacl(struct shell_call call)
{
    const char *args = call.args;

    const char *p = args;
    u32 id;
    int on = -1;

    if (p[0] >= '0' && p[0] <= '9' && (p[1] == ' ' || p[1] == '\0')) {
        id = (u32)(p[0] - '0');
        p++;
        while (*p == ' ')
            p++;
        if (p[0] == 'o' && p[1] == 'n' && (p[2] == '\0' || p[2] == ' '))
            on = 1;
        else if (p[0] == 'o' && p[1] == 'f' && p[2] == 'f'
                 && (p[3] == '\0' || p[3] == ' '))
            on = 0;
    }
    if (on >= 0 && id < ESHINE_MAX_VMS && (id == 0 || id == 1)) {
        if (vm_xvm_acl(id, (u32)on) == 0)
            console_puts(on ? "xvm: window granted\n"
                            : "xvm: window revoked\n");
    } else {
        console_puts(call.usage);
    }
}

static void run_vmnet(struct shell_call call)
{
    const char *args = call.args;

    bool on = strncmp(args, "on", 64) == 0;

    if (!on && strncmp(args, "off", 64) != 0)
        console_puts(call.usage);
    else if (vm_net_configure(on) != 0)
        console_puts("vmnet: stop VM0 and VM2 first\n");
    else
        console_puts(on ? "vmnet: private link enabled\n" :
                          "vmnet: private link disabled\n");
}

static void run_vmdbg(struct shell_call call)
{
    (void)call;
    vm_dbg_dump();
}

static void run_cntpstat(struct shell_call call)
{
    (void)call;
    cntp_dump();
}

static void run_vgicstat(struct shell_call call)
{
    (void)call;
    vgic_dump_stats();
}

static void run_cpustat(struct shell_call call)
{
    (void)call;
    obs_dump();
}

static void run_el2mmu(struct shell_call call)
{
    (void)call;
    el2_mmu_dump();
}

static void run_board(struct shell_call call)
{
    (void)call;
    cmd_board();
}

static void run_vms2(struct shell_call call)
{
    const char *args = call.args;

    bool ok;
    u32 id = parse_id(args, &ok);

    if (ok && id < ESHINE_MAX_VMS)
        vm_s2_ram_dump(id);
    else
        console_puts(call.usage);
}

static void run_gdump(struct shell_call call)
{
    const char *args = call.args;

    u64 pa, ln = 0x40;
    const char *p = args;

    if (!parse_uint(&p, 16, &pa)) {
        console_puts(call.usage);
        return;
    }
    while (*p == ' ')
        p++;
    if (*p && !parse_uint(&p, 16, &ln)) {
        console_puts(call.usage);
        return;
    }
    if (ln > 0x400)
        ln = 0x400;
    if (!vm_guest_ram_contains(pa, ln)) {
        console_puts("gdump: range outside guest RAM\n");
        return;
    }
    console_puts("gdump @");
    console_puthex(pa);
    console_puts(" len=");
    console_puthex(ln);
    console_puts("\n");
    for (u64 o = 0; o < ln; o += 16UL) {
        if (shell_interrupted())
            break;
        console_puthex(pa + o);
        console_puts(": ");
        for (u32 k = 0; k < 16u && o + k < ln; k++) {
            const u8 *b = (const u8 *)(pa + o + k);

            console_puthex(*b & 0xFFu);
            console_puts(" ");
        }
        console_puts("\n");
    }
}

static void run_vdev(struct shell_call call)
{
    const char *args = call.args;

    if (!*args) {
        console_puts("vdev:\n");
        for (u32 id = 0; id < ESHINE_MAX_VMS; id++) {
            virtio_rng_dump(id);
            virtio_con_dump(id);
        }
        virtio_vsock_dump();
    } else if (strncmp(args, "test", 64) == 0) {
        virtio_ext_selftest();
    } else if (strncmp(args, "lat", 64) == 0) {
        virtio_lat_dump();
    } else if (strncmp(args, "con ", 4) == 0) {
        const char *p = args + 4;
        u64 vmid, port;

        while (*p == ' ')
            p++;
        if (!parse_uint(&p, 10, &vmid) || vmid >= ESHINE_MAX_VMS) {
            console_puts(call.usage);
            return;
        }
        while (*p == ' ')
            p++;
        if (!parse_uint(&p, 10, &port) || port >= VIRTIO_CON_MAX_PORTS) {
            console_puts(call.usage);
            return;
        }
        while (*p == ' ')
            p++;
        if (!*p) {
            console_puts(call.usage);
            return;
        }
        {
            u8 buf[64];
            u32 n = 0;
            struct eshine_vm *vm = vm_of_vcpu(vm_vcpu((u32)vmid));

            while (*p && n + 1u < sizeof(buf))
                buf[n++] = (u8)*p++;
            buf[n++] = '\n';
            if (virtio_con_push_rx(vm, (u32)port, buf, n))
                console_puts("vdev: con rx queued\n");
            else
                console_puts("vdev: con rx full\n");
        }
    } else {
        console_puts(call.usage);
    }
}

static void run_logdemo(struct shell_call call)
{
    (void)call;
    elog_logdemo();
}

static void run_loglevel(struct shell_call call)
{
    const char *args = call.args;

    elog_loglevel_args(args);
}

static void run_logdump(struct shell_call call)
{
    (void)call;
    elog_logdump();
}

static void run_vmkill(struct shell_call call)
{
    const char *args = call.args;

    bool ok;
    u32 id = parse_id(args, &ok);

    if (ok)
        vm_kill(id);
    else
        console_puts(call.usage);
}

static void run_echo(struct shell_call call)
{
    const char *args = call.args;

    cmd_echo(args);
}

/* Hold typeahead until the command returns. Stop draining at capacity
 * so normal input and console escapes stay in order. */
static char pending[SHELL_BUF_MAX];
static u32 pending_at, pending_len;
static int interrupted;

int shell_interrupted(void)
{
    while (!interrupted && pending_len < sizeof(pending)) {
        int ch = uart_getc_poll();

        if (ch < 0)
            break;
        if (ch == 3) {
            pending_at = pending_len = 0;
            interrupted = 1;
            break;
        }
        pending[pending_len++] = (char)ch;
    }
    return interrupted;
}

void shell_run(void)
{
    bool was_idle = false;

    console_puts("Commands: help (list)  vmstat (VMs)  version (build)\n");
    console_puts(SHELL_PROMPT);
    for (;;) {
        int ch;

        vwdg_poll();
        if (pending_at < pending_len) {
            ch = (u8)pending[pending_at++];
            if (pending_at == pending_len)
                pending_at = pending_len = 0;
        } else {
            ch = uart_getc_poll();
        }

        if (ch >= 0) {
            if (was_idle) {
                obs_leave_idle(0U);
                was_idle = false;
            }
            char c = (char)ch;

            if (sched_console_owner && c == 0x1d) {
                struct eshine_vm *vm = vm_of_vcpu(sched_console_owner);

                vm->vu.flush_at = 0;
                vuart_tx_flush(&vm->vu, (u32)vm->vmid);
                sched_console_owner = NULL;
                console_puts("console -> host (escape)\n");
                console_puts(SHELL_PROMPT);
                vmkey_pending = 0;
                continue;
            }
            if (vmkey_pending) {
                vmkey_pending = 0;
                if (c >= '0' && c < (char)('0' + ESHINE_MAX_VMS)) {
                    edit_reset(&editor);
                    console_to_vm((u32)(c - '0'));
                    continue;
                }
                if (c == 'h') {
                    edit_reset(&editor);
                    console_to_host();
                    console_puts(SHELL_PROMPT);
                    continue;
                }
            } else if (c == 0x1e) {
                vmkey_pending = 1;
                continue;
            }
            if (sched_console_owner) {
                struct vcpu *v = sched_console_owner;
                struct eshine_vm *vm = vm_of_vcpu(v);

                vuart_rx_push(&vm->vu, c);
                /*
                 * Pair with the barrier in vm.c so either the producer sees
                 * the waiter or the waiter sees the queued byte.
                 */
                __asm__ volatile("dmb ish");
                if (psci_vcpu_can_wake_wfi(v->psci_state) &&
                    v->wait_state == 1UL) {
                    v->wait_state = 0UL;
                    obs_vcpu_mark_ready((u32)vm->vmid, (u32)v->idx, true);
                }
                {
                    u64 rpr, ctl, pmr;

                    __asm__ volatile("mrs %0, icc_rpr_el1" : "=r"(rpr));
                    __asm__ volatile("mrs %0, icc_ctlr_el1" : "=r"(ctl));
                    __asm__ volatile("mrs %0, icc_pmr_el1" : "=r"(pmr));
                    trail_add(9, rpr, (ctl << 32) | (pmr << 16) | v->wait_reason);
                }
                sched_poke_cpu(vm_host_cpu(vm->vmid, v->idx));
                continue;
            }
            /* Keep Tab as a separator after a complete host command. */
            if (c == '\t' && editor.escape == ED_TEXT &&
                editor.pos == editor.len && shell_find(&host_table, editor.line))
                c = ' ';
            if (edit_key(&editor, c, SHELL_PROMPT, console_puts, host_candidate)) {
                char cmd[SHELL_BUF_MAX];

                edit_copy(cmd, editor.line);
                edit_reset(&editor);
                interrupted = 0;
                shell_dispatch(&host_table, cmd, sizeof(cmd), console_puts);
                if (interrupted)
                    console_puts("^C\n");
                if (!sched_console_owner)
                    console_puts(SHELL_PROMPT);
            }
            continue;
        }
        if (sched_pump()) {
            if (was_idle) {
                obs_leave_idle(0U);
                was_idle = false;
            }
        } else if (!was_idle) {
            obs_enter_idle(0U);
            was_idle = true;
        }
    }
}
