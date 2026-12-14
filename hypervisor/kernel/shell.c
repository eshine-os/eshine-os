/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "arch/arm64/include/mm.h"
#include "kernel/include/console.h"
#include "kernel/include/elog.h"
#include "kernel/include/sched.h"
#include "kernel/include/shell.h"
#include "kernel/include/types.h"
#include "kernel/include/util.h"
#include "kernel/include/version.h"
#include "kernel/include/vm.h"
#include "drivers/include/uart.h"
#include "drivers/include/timer.h"
#include "platform/platform.h"

#define SHELL_BUF_MAX 64
#define SHELL_PROMPT "hypervisor> "

static char linebuf[SHELL_BUF_MAX];

struct shell_command {
    const char *name;
    u8 min_args, max_args;
    const char *text;
};

static const struct shell_command command_help[] = {
    { "vmls", 0, 0, "Usage: vmls\n  List VM slots and their current state.\n" },
    { "vmcreate", 1, 1, "Usage: vmcreate <id>\n  Create VM 0, 1, or 2.\n" },
    { "vmrun", 1, 1, "Usage: vmrun <id>\n  Start or resume a VM in the background.\n" },
    { "vmconsole", 1, 1, "Usage: vmconsole <id|host>\n"
        "  Attach to a running VM or select the host console.\n"
        "  Ctrl-] returns to the hypervisor from a guest.\n"
        "  Ctrl-^ then 0, 1, or 2 switches VM consoles.\n"
        "  Ctrl-^ then h selects the host. Press Ctrl-^ twice to send it.\n" },
    { "vmstat", 0, 0, "Usage: vmstat\n  Show VM states and scheduling counters.\n" },
    { "vmkill", 1, 1, "Usage: vmkill <id>\n  Stop and tear down a VM.\n" },
    { "xvmacl", 2, 2, "Usage: xvmacl <id> <on|off>\n"
        "  Grant or revoke access to the shared-memory window for VM 0 or 1.\n" },
    { "vmnet", 1, 1, "Usage: vmnet <on|off>\n"
        "  Configure the private VM0-VM2 Ethernet link before creating either VM.\n" },
    { "vmrx", 0, 0, "Usage: vmrx\n  Show VM console receive counters.\n" },
    { "vmtrail", 0, 2, "Usage: vmtrail [N] [cpu0-3]\n"
        "  Show the latest scheduler trace entries, optionally filtered by CPU.\n"
        "  N defaults to 512. Use 0 to show the full trace buffer.\n" },
    { "vmdbg", 0, 0, "Usage: vmdbg\n  Show per-VM debug register state.\n" },
    { "vms2", 1, 1, "Usage: vms2 <id>\n  Show the Stage-2 RAM descriptor for a VM.\n" },
    { "el2mmu", 0, 0, "Usage: el2mmu\n  Show EL2 Stage-1 MMU settings and mappings.\n" },
    { "board", 0, 0, "Usage: board\n  Show active Board HAL platform descriptor.\n" },
    { "gdump", 1, 2, "Usage: gdump <hex-pa> [len-hex]\n"
        "  Dump guest RAM at a physical address, using bare hexadecimal digits.\n"
        "  Length defaults to 0x40 bytes and is capped at 0x400.\n" },
    { "logmods", 0, 0, "Usage: logmods\n  List log modules and their levels.\n" },
    { "loglevel", 1, 2, "Usage: loglevel [<module>] <level>\n"
        "  Set the global or module level: off, err, wrn, inf, dbg, trc (0-5).\n" },
    { "logdump", 0, 0, "Usage: logdump\n  Print the hypervisor log buffer.\n" },
    { "logdemo", 0, 0, "Usage: logdemo\n  Exercise log levels and rate limiting.\n" },
    { "help", 0, 1, "Usage: help [command]\n"
        "  List commands or show usage for a single command.\n" },
    { "version", 0, 0, "Usage: version\n  Show build and platform information.\n" },
    { "echo", 0, SHELL_BUF_MAX, "Usage: echo [text]\n  Print text back to the console.\n" },
    { "state", 0, 0, "Usage: state\n  Demonstrate the VM lifecycle state machine.\n" },
    { "tick", 0, 0, "Usage: tick\n  Show the hypervisor timer tick count.\n" },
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
        console_puts(
            "Hypervisor commands\n"
            "  VM:      vmls  vmcreate  vmrun  vmconsole  vmstat  vmkill  xvmacl  vmnet\n"
            "  Inspect: vmrx  vmtrail  vmdbg  vms2  el2mmu  board  gdump\n"
            "  Logs:    logmods  loglevel  logdump  logdemo\n"
            "  System:  help  version  echo  state  tick\n"
            "\n"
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
    console_puts(PLAT_UART_NAME);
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

static void cmd_state(void)
{
    vm_state_demo();
}

static void cmd_tick(void)
{
    console_puts("ticks: ");
    util_putdec((u32)timer_ticks());
    console_puts("\n");
}

static void cmd_vmstat(void)
{
    vm_list();
    console_puts("preempts: ");
    util_putdec((u32)sched_preempts);
    console_puts("  ticks: ");
    util_putdec((u32)timer_ticks());
    console_puts("\nvm-preempts: vm0=");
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
    console_puts("\n");
}

/* 单数字 id 解析("0"/"1");其余拒绝 */
static u32 parse_id(const char *s, bool *ok)
{
    if (s[0] >= '0' && s[0] <= '9' && s[1] == '\0') {
        *ok = true;
        return (u32)(s[0] - '0');
    }
    *ok = false;
    return 0;
}

/* 站26:console 切换公共体——vmconsole 命令与 Ctrl-^ 快捷键共用
 * 同一函数=零行为差异(状态门/owner 落位/唤醒/消息/冲刷次序全同;
 * 被拒不夺台=当前 owner 原位)。 */
static void console_to_host(void)
{
    if (sched_console_owner) {
        struct eshine_vm *vm = vm_of_vcpu(sched_console_owner);

        vm->vu.flush_at = 0;        /* 站23C:即冲口同步熄武装(评审 c) */
        vuart_tx_flush(&vm->vu, (u32)vm->vmid);
    }
    sched_console_owner = NULL;
    console_puts("console -> host\n");
}

static void console_to_vm(u32 id)
{
    struct eshine_vm *vm = vm_of_vcpu(vm_vcpu(id));

    /* 状态门(第六站 bug 修复):只有 RUNNING 的 VM 消费输入,
     * owner 指给非 RUNNING 的 VM = 所有输入入环无人读,且
     * vmconsole host 自救同样被路由——终端永久锁死。默认拒绝,
     * 宿主命令面永远可用(vmconsole host 无条件)。 */
    if (vm->state != VM_RUNNING) {
        console_puts("vm");
        util_putdec(id);
        console_puts(": denied: not running (vmrun first)\n");
        return;
    }
    /* 新 owner 若在 WAIT 即唤醒(RX 等待者输入已可入环;
     * TIMER 等待者醒后自查 wake_count,空转一轮无害)。 */
    sched_console_owner = vm_vcpu(id);
    if (sched_console_owner->wait_state == 1UL)
        sched_console_owner->wait_state = 0UL;
    console_puts("console -> vm\n");
    /* 站20:半行冲刷移到 owner 落位与切换消息之后——旧序
     * (先冲再切)下,三核并发里新 owner 的在途半行会被
     * "console -> vm" 消息从中间劈开(busybox 提示符
     * "~ # " 无换行,恰跨切换即碎,门禁 [62] 锚实测)。
     * 新序:消息先行,半行整体随冲刷(或首笔 fg 直写)在后
     * 面世,字节序恒完整。 */
    vm->vu.flush_at = 0;            /* 站23C:即冲口同步熄武装(评审 c) */
    vuart_tx_flush(&vm->vu, id);
}

/* 站26:控制台快捷键前缀态——Ctrl-^(0x1e)+ 0|1|2(切 vm)/h(回
 * 宿主);双击=字面 0x1e 递当前 owner。选型见站 spec:0x1d 逃生
 * 契约不动,0x1c 是 SIGQUIT 不可偷,0x1e 与 0x1d 字节相邻且无
 * TTY 信号绑定(Linux tty/readline/vi 全不用,vm0 壳 0x20-0x7e
 * 过滤器零成本),前缀键有 QEMU Ctrl-A/tmux/screen 先例。
 * 语义(QEMU 同律):未绑定键=前缀取消、本键照常处理(误触零
 * 损坏);0x1d 逃生优先级恒高(前缀态随夺回清零)。 */
static char vmkey_pending;

/* Parse one complete unsigned argument, leaving the cursor at its delimiter. */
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

/* Treat pasted nonbreaking and full-width spaces as token separators.
 * Normalize in place so existing argument handlers can scan ASCII spaces. */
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
    } else if (strncmp(line, "state", 64) == 0) {
        cmd_state();
    } else if (strncmp(line, "tick", 64) == 0) {
        cmd_tick();
    } else if (strncmp(line, "vmls", 64) == 0) {
        vm_list();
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
            vm_start(id);               /* 异步:置 RUNNING 立即回,泵接管 */
        else
            console_puts("usage: vmrun <id>\n");
    } else if (strncmp(line, "vmconsole", 64) == 0) {
        if (strncmp(args, "host", 64) == 0) {
            console_to_host();
        } else {
            bool ok;
            u32 id = parse_id(args, &ok);

            if (ok && id < ESHINE_MAX_VMS)
                console_to_vm(id);      /* 站26:公共体(快捷键同源) */
            else
                console_puts("usage: vmconsole <id|host>\n");
        }
    } else if (strncmp(line, "vmstat", 64) == 0) {
        cmd_vmstat();
    } else if (strncmp(line, "xvmacl", 6) == 0 && line[6] == '\0') {
        /* 站54:xvmacl <id> <on|off>——safeshm 窗 fail-closed 门
         * (parse_id 只吃单字符;自解析 id+词) */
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
        vm_dbg_dump();                /* 站53:per-VM mdscr 槽倾倒 */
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
    } else if (strncmp(line, "logdemo", 64) == 0) {
        elog_logdemo();
    } else if (strncmp(line, "loglevel", 64) == 0) {
        elog_loglevel_args(args);
    } else if (strncmp(line, "logmods", 64) == 0) {
        elog_logmods();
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

/* 泵主循环:shell 即最高优先级任务——owner=host 时有输入则处理(命令=
 * 原子段,泵停摆),无输入则泵一轮(每个就绪 VM 一个量子);owner=guest
 * 时宿主恒排空 RX 入 owner 的 vuart 环(shell 即仲裁者,第六站)。命令
 * 之间的输入响应性=泵的量子粒度。 */
void shell_run(void)
{
    u32 idx = 0;
    enum { TEXT, ESCAPE, CONTROL_SEQUENCE } input_state = TEXT;

    console_puts("Commands: help (list)  vmls (VMs)  version (build)\n");
    console_puts(SHELL_PROMPT);
    for (;;) {
        int ch = uart_getc_poll();     /* 恒排空:按 owner 路由,不再门控 */

        if (ch >= 0) {
            char c = (char)ch;

            /* 站十五:逃生字符 0x1d(Ctrl-])= 宿主夺回路由(垫 Xen/ssh
             * 惯例)。owner 改显式接管后(泵撤 TIMER 自动归还),被
             * 占控台的唯一解:裸机客有 host(HVC#4)自报归还,真 Linux
             * 没有——没有它,壳用户永远进不去(owner 总被 tick 睡眠
             * 收走);有了它,卡死的 owned 客也夺不宿主的面。
             * 站26:逃生优先级恒高于快捷键前缀态(前缀态随夺回清零)。 */
            if (sched_console_owner && c == 0x1d) {
                struct eshine_vm *vm = vm_of_vcpu(sched_console_owner);

                vm->vu.flush_at = 0;    /* 站23C:即冲口同步熄武装(评审 c) */
                vuart_tx_flush(&vm->vu, (u32)vm->vmid);
                sched_console_owner = NULL;
                console_puts("console -> host (escape)\n");
                console_puts(SHELL_PROMPT);
                vmkey_pending = 0;
                continue;
            }
            /* 站26:控制台快捷键前缀机(语义 QEMU Ctrl-A 同律)——
             * pending:0|1|2 切 vm,h 回宿主;其余一律清 pending 后
             * fall-through 本键照常处理(未绑定=取消;双击 0x1e=
             * 字面,落回下方 owner 推环路径,复用站 24 推环唤醒
             * 不变量全路径零复制;owner 缺席时字面无处递,按未绑定
             * 同律进宿主行编辑——误触零损坏,不吞字节)。 */
            if (vmkey_pending) {
                vmkey_pending = 0;
                if (c >= '0' && c < (char)('0' + ESHINE_MAX_VMS)) {
                    console_to_vm((u32)(c - '0'));
                    continue;
                }
                if (c == 'h') {
                    console_to_host();
                    /* 站26 补:与逃生路同律,回宿主即印提示符
                     *(用户巡壳实测报告"最后界面卡住"——逃生/h 两路
                     * 无提示符的静止屏是卡死观感的主因之一;命令路径
                     * 的提示符由 dispatch 流程补,勿入公共函数免双印) */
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

                /* 前台 guest 的输入入其 vuart 环(RIS 置位);RXIM 使能
                 * 时泵入口见 irq_ready 即注 LR1,无需显式标志。
                 * 站24B:输入⇒runnable 不变量——唤醒去 reason 门
                 * (旧门只认 WAIT_RX;真 Linux 恒 vtimer armed,泊
                 * 位分类恒 TIMER,输入只能等客自家 vtimer=深睡秒级
                 * ~永不,[41]/[76] 输入蒸发家族+用户卡顿座报告定
                 * 谳)。WFI "pending 即醒"语义补全:环有数据即有
                 * 活,TIMER 泊亦醒,醒后泵入口注入 LR1 消费。 */
                vuart_rx_push(&vm->vu, c);
                /* 评审 Dekker 补:环写(锁内,release 出锁)与
                 * 停泊侧 wait_state 写皆普通存取——对侧载可先行满足
                 * 读到旧值=双侧皆漏(推环读得"未泊"不醒+泊位侧读
                 * 得"环空"不返 runnable,同拍即丢唤醒)。两侧各补
                 * dmb ish:存后读前立障,至少一侧必见对侧写。
                 * push 侧锁内 release 只序本侧先前访存,不序本侧
                 * 后续的 wait_state 读——独立补障,勿倚锁。 */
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
                    sched_poke_cpu1();  /* 站十八D:RX 直通 CPU1 专泵 */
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
