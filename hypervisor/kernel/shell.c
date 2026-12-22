/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "drivers/include/vwdg.h"
#include "kernel/include/reboot_record.h"
#include "arch/arm64/include/mm.h"
#include "kernel/include/cntp.h"
#include "kernel/include/console.h"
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
#include "drivers/include/virtio_vsock.h"
#include "platform/platform.h"

#define SHELL_BUF_MAX 64
#define SHELL_PROMPT "hypervisor> "

static char linebuf[SHELL_BUF_MAX];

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

struct shell_command {
    enum command_group group;
    const char *name;
    u8 min_args, max_args;
    const char *text;
};

static const struct shell_command command_help[] = {
    { CMD_VM, "vmstat", 0, 1, "Usage: vmstat [id]\n"
      "  Without an ID, list VM slots, states and scheduling counters.\n"
      "  With ID 0, 1 or 2, show state, generation, active vCPU mask,\n"
      "  reservation and CPU bindings for that VM.\n"
      "  Show current frame budget, accounted and remaining cycles, and throttle flag.\n"
      "  The tick limit can throttle a VM even when cycles remain.\n"
      "  Traps and exits sum all vCPUs this generation. MMIO counts dispatch attempts.\n"
      "  Software DMA rejects count failed private RAM translations this generation.\n" },
    { CMD_VM, "vmcreate", 1, 1, "Usage: vmcreate <id>\n  Create VM 0, 1, or 2.\n" },
    { CMD_VM, "vmrun", 1, 1, "Usage: vmrun <id>\n  Start or resume a VM in the background.\n" },
    { CMD_VM, "vmpause", 1, 1, "Usage: vmpause 1\n"
      "  Pause running VM1 between slices with idle devices and no armed timers.\n"
      "  Resume with vmrun 1.\n" },
    { CMD_VM, "vmreset", 1, 1, "Usage: vmreset 1\n"
      "  Rebuild paused VM1 and start a new generation.\n" },
    { CMD_VM, "vmkill", 1, 1, "Usage: vmkill <id>\n  Stop and tear down a VM.\n" },
    { CMD_VM, "vmconsole", 1, 1, "Usage: vmconsole <id|host>\n"
        "  Attach to a running VM or select the host console.\n"
        "  Ctrl-] returns to the hypervisor from a guest.\n"
        "  Ctrl-^ then 0, 1, or 2 switches VM consoles.\n"
        "  Ctrl-^ then h selects the host. Press Ctrl-^ twice to send it.\n" },
    { CMD_CONFIG, "xvmacl", 2, 2, "Usage: xvmacl <id> <on|off>\n"
        "  Grant or revoke access to the shared-memory window for VM 0 or 1.\n" },
    { CMD_CONFIG, "vmnet", 1, 1, "Usage: vmnet <on|off>\n"
        "  Configure the private VM0-VM2 Ethernet link before creating either VM.\n" },
    { CMD_INSPECT, "vmrx", 0, 0, "Usage: vmrx\n  Show console owner, UART RX queues and interrupt state.\n" },
    { CMD_INSPECT, "vmtrail", 0, 2, "Usage: vmtrail [N] [cpu0-3]\n"
        "  Show the latest scheduler trace entries, optionally filtered by CPU.\n"
        "  N defaults to 512. Use 0 to show the full trace buffer.\n" },
    { CMD_INSPECT, "vmdbg", 0, 0, "Usage: vmdbg\n  Show MDSCR for each vCPU.\n" },
    { CMD_INSPECT, "cntpstat", 0, 0, "Usage: cntpstat\n  Show CNTP virtualization and hardware isolation state.\n" },
    { CMD_INSPECT, "vgicstat", 0, 0, "Usage: vgicstat\n  Show vGIC list register, SPI bank, and overflow queue counters.\n" },
    { CMD_INSPECT, "vms2", 1, 1, "Usage: vms2 <id>\n  Show the Stage-2 RAM descriptor for a VM.\n" },
    { CMD_INSPECT, "el2mmu", 0, 0, "Usage: el2mmu\n  Show EL2 Stage-1 MMU settings and mappings.\n" },
    { CMD_INSPECT, "gdump", 1, 2, "Usage: gdump <hex-pa> [len-hex]\n"
        "  Dump guest RAM at a physical address, using bare hexadecimal digits.\n"
        "  Length defaults to 0x40 bytes and is capped at 0x400.\n" },
    { CMD_INSPECT, "vdev", 0, 4, "Usage: vdev [test|con <vm> <port> <msg>]\n"
        "  Show VirtIO RNG, Console and vsock statistics.\n  Use test for self-tests or con to queue console input.\n" },
    { CMD_RECOVERY, "vwdg", 0, 1, "Usage: vwdg [id]\n  Show watchdog deadlines. With an ID, arm or refresh the VM watchdog for one second.\n" },
    { CMD_RECOVERY, "rebootlog", 0, 0, "Usage: rebootlog\n  Show checked recovery records.\n" },
    { CMD_LOGS, "loglevel", 0, 2, "Usage: loglevel [[<module>] <level>]\n"
        "  With no arguments, list module and global log levels.\n"
        "  Set the global or module level: off, err, wrn, inf, dbg, trc (0-5).\n" },
    { CMD_LOGS, "logdump", 0, 0, "Usage: logdump\n  Print the hypervisor log buffer.\n" },
    { CMD_LOGS, "logdemo", 0, 0, "Usage: logdemo\n  Exercise log levels and rate limiting.\n" },
    { CMD_SYSTEM, "help", 0, 1, "Usage: help [command]\n"
        "  List commands or show usage for a single command.\n" },
    { CMD_SYSTEM, "version", 0, 0, "Usage: version\n  Show build and platform information.\n" },
    { CMD_SYSTEM, "board", 0, 0, "Usage: board\n  Show active Board HAL platform descriptor.\n" },
    { CMD_SYSTEM, "echo", 0, SHELL_BUF_MAX, "Usage: echo [text]\n  Print text back to the console.\n" },
    { CMD_SYSTEM, "tick", 0, 0, "Usage: tick\n  Show the hypervisor timer tick count.\n" },
};

static const struct shell_command *find_command(const char *name)
{
    for (u32 i = 0; i < sizeof(command_help) / sizeof(command_help[0]); i++) {
        if (strncmp(name, command_help[i].name, SHELL_BUF_MAX) == 0)
            return &command_help[i];
    }
    return NULL;
}

static void cmd_help(const char *args)
{
    if (!*args) {
        console_puts("Hypervisor commands");
        for (u32 i = 0; i < sizeof(command_help) / sizeof(command_help[0]); i++) {
            const struct shell_command *entry = &command_help[i];

            if (!i || entry->group != command_help[i - 1].group) {
                console_putc('\n');
                console_puts(group_labels[entry->group]);
            }
            console_puts("  ");
            console_puts(entry->name);
        }
        console_puts("\n\n"
            "  Details: help <command>  (e.g. help vmconsole)\n"
            "  Console: Ctrl-] returns here from a guest.\n");
        return;
    }

    const struct shell_command *cmd = find_command(args);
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
    console_puts("  smp:         4 pCPUs (CPU0: host+vm0.v0+vm1; CPU1/2: vm2 via PSCI;\n");
    console_puts("                CPU3: vm0.v1 dedicated pump via PSCI cpu_on)\n");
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
        struct sched_frt_stat st;

        sched_frt_snapshot(id, &st);
        console_puts("  vm");
        util_putdec(id);
        console_puts(": budget=");
        util_putdec((u32)st.budget_ticks);
        console_puts(" used=");
        util_putdec((u32)st.used_ticks);
        console_puts(" throttled=");
        util_putdec((u32)st.throttled);
        console_puts(" load=");
        util_putdec(st.load_pct);
        console_puts("%\n");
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
    if (sched_console_owner->wait_state == 1UL)
        sched_console_owner->wait_state = 0UL;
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

static void dispatch(char *line)
{
    while (normalize_separator(line))
        line++;
    if (!*line)
        return;
    char *args = line;
    while (*args && !normalize_separator(args))
        args++;
    if (*args)
        *args++ = '\0';
    while (normalize_separator(args))
        args++;

    const struct shell_command *cmd = find_command(line);
    if (!cmd) {
        console_puts("unknown command: ");
        console_puts(line);
        console_puts(" (try help)\n");
        return;
    }
    if (strncmp(line, "echo", SHELL_BUF_MAX) == 0) {
        cmd_echo(args);
        return;
    }

    unsigned argc = 0;
    char *end = args;
    for (char *p = args; *p; p++) {
        if (normalize_separator(p))
            continue;
        if (p == args || p[-1] == ' ')
            argc++;
        end = p + 1;
    }
    *end = '\0';
    if (argc < cmd->min_args || argc > cmd->max_args) {
        console_puts(cmd->text);
        return;
    }

    if (strncmp(line, "help", 64) == 0) {
        cmd_help(args);
    } else if (strncmp(line, "version", 64) == 0) {
        cmd_version();
    } else if (strncmp(line, "tick", 64) == 0) {
        cmd_tick();
    } else if (strncmp(line, "vmrx", 64) == 0) {
        vm_rx_dump();
    } else if (strncmp(line, "vmtrail", 64) == 0) {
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
                console_puts(cmd->text);
                return;
            }
            while (*p == ' ')
                p++;
        }
        vm_trail_dump(n, cpu_f);
    } else if (strncmp(line, "vmcreate", 64) == 0) {
        bool ok;
        u32 id = parse_id(args, &ok);

        if (ok)
            vm_create(id);
        else
            console_puts("usage: vmcreate <id>\n");
    } else if (strncmp(line, "vmrun", 64) == 0) {
        bool ok;
        u32 id = parse_id(args, &ok);

        if (ok)
            vm_start(id);
        else
            console_puts("usage: vmrun <id>\n");
    } else if (strncmp(line, "vmpause", 64) == 0) {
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
    } else if (strncmp(line, "vmreset", 64) == 0) {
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
    } else if (strncmp(line, "vmconsole", 64) == 0) {
        if (strncmp(args, "host", 64) == 0) {
            console_to_host();
        } else {
            bool ok;
            u32 id = parse_id(args, &ok);

            if (ok && id < ESHINE_MAX_VMS)
                console_to_vm(id);
            else
                console_puts("usage: vmconsole <id|host>\n");
        }
    } else if (strncmp(line, "vwdg", 64) == 0) {
        if (!argc) {
            vwdg_dump();
        } else {
            bool ok;
            u32 id = parse_id(args, &ok);

            console_puts(ok && vwdg_arm(id) ? "watchdog armed\n" : "watchdog denied\n");
        }
    } else if (strncmp(line, "rebootlog", 64) == 0) {
        reboot_record_dump();
    } else if (strncmp(line, "vmstat", 64) == 0) {
        if (!argc) {
            cmd_vmstat();
        } else {
            bool ok;
            u32 id = parse_id(args, &ok);

            if (!ok || !vm_info_dump(id))
                console_puts(cmd->text);
        }
    } else if (strncmp(line, "xvmacl", 6) == 0 && line[6] == '\0') {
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
            console_puts("usage: xvmacl <id> <on|off> (id 0|1)\n");
        }
    } else if (strncmp(line, "vmnet", 64) == 0) {
        bool on = strncmp(args, "on", 64) == 0;

        if (!on && strncmp(args, "off", 64) != 0)
            console_puts("usage: vmnet <on|off>\n");
        else if (vm_net_configure(on) != 0)
            console_puts("vmnet: stop VM0 and VM2 first\n");
        else
            console_puts(on ? "vmnet: private link enabled\n" :
                              "vmnet: private link disabled\n");
    } else if (strncmp(line, "vmdbg", 64) == 0) {
        vm_dbg_dump();
    } else if (strncmp(line, "cntpstat", 64) == 0) {
        cntp_dump();
    } else if (strncmp(line, "vgicstat", 64) == 0) {
        vgic_dump_stats();
    } else if (strncmp(line, "el2mmu", 64) == 0) {
        el2_mmu_dump();
    } else if (strncmp(line, "board", 64) == 0) {
        cmd_board();
    } else if (strncmp(line, "vms2", 64) == 0) {
        bool ok;
        u32 id = parse_id(args, &ok);

        if (ok && id < ESHINE_MAX_VMS)
            vm_s2_ram_dump(id);
        else
            console_puts("usage: vms2 <id>\n");
    } else if (strncmp(line, "gdump", 64) == 0) {
        u64 pa, ln = 0x40;
        const char *p = args;

        if (!parse_uint(&p, 16, &pa)) {
            console_puts(cmd->text);
            return;
        }
        while (*p == ' ')
            p++;
        if (*p && !parse_uint(&p, 16, &ln)) {
            console_puts(cmd->text);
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
            console_puthex(pa + o);
            console_puts(": ");
            for (u32 k = 0; k < 16u && o + k < ln; k++) {
                const u8 *b = (const u8 *)(pa + o + k);

                console_puthex(*b & 0xFFu);
                console_puts(" ");
            }
            console_puts("\n");
        }
    } else if (strncmp(line, "vdev", 64) == 0) {
        if (!*args) {
            console_puts("vdev:\n");
            for (u32 id = 0; id < ESHINE_MAX_VMS; id++) {
                virtio_rng_dump(id);
                virtio_con_dump(id);
            }
            virtio_vsock_dump();
        } else if (strncmp(args, "test", 64) == 0) {
            virtio_ext_selftest();
        } else if (strncmp(args, "con ", 4) == 0) {
            const char *p = args + 4;
            u64 vmid, port;

            while (*p == ' ')
                p++;
            if (!parse_uint(&p, 10, &vmid) || vmid >= ESHINE_MAX_VMS) {
                console_puts(cmd->text);
                return;
            }
            while (*p == ' ')
                p++;
            if (!parse_uint(&p, 10, &port) || port >= VIRTIO_CON_MAX_PORTS) {
                console_puts(cmd->text);
                return;
            }
            while (*p == ' ')
                p++;
            if (!*p) {
                console_puts(cmd->text);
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
            console_puts(cmd->text);
        }
    } else if (strncmp(line, "logdemo", 64) == 0) {
        elog_logdemo();
    } else if (strncmp(line, "loglevel", 64) == 0) {
        elog_loglevel_args(args);
    } else if (strncmp(line, "logdump", 64) == 0) {
        elog_logdump();
    } else if (strncmp(line, "vmkill", 64) == 0) {
        bool ok;
        u32 id = parse_id(args, &ok);

        if (ok)
            vm_kill(id);
        else
            console_puts("usage: vmkill <id>\n");
    }
}

void shell_run(void)
{
    u32 idx = 0;
    enum { TEXT, ESCAPE, CONTROL_SEQUENCE } input_state = TEXT;

    console_puts("Commands: help (list)  vmstat (VMs)  version (build)\n");
    console_puts(SHELL_PROMPT);
    for (;;) {
        int ch;

        vwdg_poll();
        ch = uart_getc_poll();

        if (ch >= 0) {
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
                    console_to_vm((u32)(c - '0'));
                    continue;
                }
                if (c == 'h') {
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
                if (v->wait_state == 1UL)
                    v->wait_state = 0UL;
                {
                    u64 rpr, ctl, pmr;

                    __asm__ volatile("mrs %0, icc_rpr_el1" : "=r"(rpr));
                    __asm__ volatile("mrs %0, icc_ctlr_el1" : "=r"(ctl));
                    __asm__ volatile("mrs %0, icc_pmr_el1" : "=r"(pmr));
                    trail_add(9, rpr, (ctl << 32) | (pmr << 16) | v->wait_reason);
                }
                if (vm->vmid == 2)
                    sched_poke_cpu(1);
                continue;
            }
            if (c == '\r' || c == '\n') {
                input_state = TEXT;
                console_putc('\n');
                linebuf[idx] = '\0';
                dispatch(linebuf);
                idx = 0;
                if (!sched_console_owner)
                    console_puts(SHELL_PROMPT);
            } else if (c == 0x1b) {
                input_state = ESCAPE;
            } else if (input_state == ESCAPE) {
                input_state = (c == '[' || c == 'O') ? CONTROL_SEQUENCE : TEXT;
            } else if (input_state == CONTROL_SEQUENCE) {
                if (c >= 0x40 && c <= 0x7e)
                    input_state = TEXT;
            } else if (c == 0x7f || c == '\b') {
                if (idx) {
                    idx--;
                    console_puts("\b \b");
                }
            } else if (idx < SHELL_BUF_MAX - 1 && (c == '\t' || (u8)c >= ' ')) {
                linebuf[idx++] = c;
                console_putc(c);
            }
            continue;
        }
        (void)sched_pump();
    }
}
