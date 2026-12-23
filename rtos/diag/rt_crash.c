/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "syscall/sys_internal.h"

#define RT_CRASH_MAX    2u
#define RT_CRASH_UWALK  4u

#define CR_U_LO 0x40200000ULL
#define CR_U_HI 0x40400000ULL
#define CR_M_LO 0x40C00000ULL
#define CR_M_HI 0x40E00000ULL

static int cr_in_user_window(u64 va)
{
    return (va >= CR_U_LO && va < CR_U_HI) ||
           (va >= CR_M_LO && va < CR_M_HI);
}

struct rt_crash {
    u32 used, dumped;
    u32 tick;
    int pid;
    char name[12];
    u64 esr, elr, far;
    u32 code;
    u64 x[7];
    u64 pc[RT_CRASH_UWALK];
    u32 nframes;
};

static struct rt_crash crash_ring[RT_CRASH_MAX];
static u32 crash_next;

static unsigned long crash_lock;

/* Non-waiting trylock: retry only spurious LL/SC stxr failures, never wait on a held lock. */
static int try_claim(unsigned long *lock)
{
    unsigned long old, failed;

    do {
        __asm__ volatile("ldaxr %0, [%2]\n"
                         "cbnz %0, 1f\n"
                         "stxr %w1, %3, [%2]\n"
                         "b 2f\n"
                         "1: clrex\n"
                         "mov %w1, #0\n"
                         "2:"
                         : "=&r"(old), "=&r"(failed)
                         : "r"(lock), "r"(1UL) : "memory");
        if (old)
            return 0;
    } while (failed);
    return 1;
}

static int crash_core_dump(const struct rt_crash *c, const u64 *frame);

static void crash_user_walk(struct rt_proc *p, u64 *frame,
                            struct rt_crash *c)
{
    u64 fp = frame[3 + 29];
    u32 n = 0;

    while (n < RT_CRASH_UWALK && cr_in_user_window(fp) && !(fp & 7) &&
           rt_as_user_mapped(p, fp) && rt_as_user_mapped(p, fp + 8)) {
        u64 pair[2], ret, nxt;

        if (sys_copy_from_user_checked(pair, (void *)fp, sizeof(pair)))
            break;
        nxt = pair[0];
        ret = pair[1];
        if (!cr_in_user_window(ret))
            break;
        c->pc[n++] = ret;
        if (nxt <= fp || nxt - fp > 0x10000)
            break;
        fp = nxt;
    }
    c->nframes = n;
}

void rt_crash_record(struct rt_proc *p, u64 *frame,
                     u64 esr, u64 elr, u64 far, u32 code)
{
    u64 d = rt_daif_save();
    struct rt_crash *c;
    u32 i;

    if (!try_claim(&crash_lock)) {
        rt_daif_load(d);
        return;
    }
    c = &crash_ring[crash_next % RT_CRASH_MAX];
    fd_zero(c, sizeof(*c));

    __atomic_store_n(&crash_next, crash_next + 1, __ATOMIC_RELEASE);
    if (!p || (p->caps & CAP_USER) != CAP_USER || (u32)p->pid - 1 >= RT_PROC_MAX) {
        rt_spin_unlock(&crash_lock, d);
        return;
    }
    c->used = 1;
    c->tick = (u32)rt_ticks;
    c->pid = p->pid;
    c->esr = esr;
    c->elr = elr;
    c->far = far;
    c->code = code;
    /* The padding after x0 shifts all subsequent registers. */
    c->x[0] = frame[2];
    for (i = 1; i < 6; i++)
        c->x[i] = frame[3 + i];
    c->x[6] = frame[3 + 29];
    for (i = 0; i + 1 < sizeof(c->name) && rt_cur->name[i]; i++)
        c->name[i] = rt_cur->name[i];
    c->name[i] = '\0';
    c->nframes = 0;
    crash_user_walk(p, frame, c);
    c->dumped = crash_core_dump(c, frame);
    rt_spin_unlock(&crash_lock, d);
}

void rt_crash_show(void)
{
    u32 i, j;

    struct rt_crash copy[RT_CRASH_MAX];
    u64 d = rt_spin_lock(&crash_lock);
    u32 count = crash_next;

    for (i = 0; i < RT_CRASH_MAX; i++)
        copy[i] = crash_ring[(count + RT_CRASH_MAX - 1 - i) % RT_CRASH_MAX];
    rt_spin_unlock(&crash_lock, d);
    rt_puts_u64("crash: ", count, " record(s), ring ");
    rt_puts_u64("", (u64)RT_CRASH_MAX, "\n");
    for (i = 0; i < RT_CRASH_MAX; i++) {
        struct rt_crash *c = &copy[i];

        if (!c->used)
            continue;
        if (c->dumped)
            rt_puts_u64("crash: core dumped /var/core/core.", c->pid, "\n");
        else
            rt_puts("crash: core unavailable\n");
        rt_puts_u64("crash[", i, "]: pid ");
        rt_puts_u64("", (u64)(u32)c->pid, " ");
        rt_puts(c->name);
        rt_puts_u64(" code ", c->code, " tick ");
        rt_puts_u64("", c->tick, "\n");
        if (c->far || c->esr) {
            rt_puts_hex("  esr 0x", c->esr, "");
            rt_puts_hex(" elr 0x", c->elr, "");
            rt_puts_hex(" far 0x", c->far, "\n");
        } else {
            rt_puts("  (signal path, no hw triple)\n");
        }
        for (j = 0; j < c->nframes; j++) {
            rt_puts_hex("  #", j, " pc=0x");
            rt_puts_hex("", c->pc[j], "\n");
        }
        rt_puts_u64("  x0 0x", c->x[0], "");
        rt_puts_u64(" x1 0x", c->x[1], "");
        rt_puts_u64(" x2 0x", c->x[2], "");
        rt_puts_u64(" x29 0x", c->x[6], "\n");
    }
}

u32 rt_crash_count(void)
{
    return __atomic_load_n(&crash_next, __ATOMIC_ACQUIRE);
}

#define CE_NT_PRSTATUS  1u
#define CE_NT_ESHINE    0x50000064u

/* Match the Linux AArch64 user_pt_regs layout. */
struct ce_gregset {
    u64 regs[31];
    u64 sp;
    u64 pc, pstate;
};

/* Match the AArch64 NT_PRSTATUS layout even for fields we leave zero. */
struct ce_prstatus {
    u32 si_signo, si_code, si_errno;
    u16 cursig;
    u16 pad0;
    u64 pending, held;
    u32 pid, ppid, pgrp, sid;
    u64 utime[2], stime[2], cutime[2], cstime[2];
    struct ce_gregset g;
    u32 fpvalid;
    u32 pad1;
};

struct ce_ext {
    u32 code;
    u32 tick;
    u64 esr, elr, far;
    u32 nframes;
    u32 pad2;
    u64 frame_pc[RT_CRASH_UWALK];
};

_Static_assert(sizeof(struct ce_prstatus) == 392, "AArch64 prstatus");

struct ce_phdr {
    u32 type, flags;
    u64 off, va, pa, filesz, memsz, align;
};

struct ce_header {
    u8 ident[16];
    u16 type, machine;
    u32 version;
    u64 entry, phoff, shoff;
    u32 flags;
    u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
    struct ce_phdr ph[2];
};

_Static_assert(__builtin_offsetof(struct ce_header, ph) == 64, "ELF64 header");
_Static_assert(sizeof(struct ce_phdr) == 56, "ELF64 phdr");

struct ce_slot {
    unsigned long lock;
    u32 len;
    u8 data[RT_CORE_BYTES] __attribute__((aligned(8)));
};

static struct ce_slot cores[RT_PROC_MAX];
static struct ce_prstatus snapshots[RT_POOL_MAX];
static unsigned long snapshot_lock;

_Static_assert(sizeof(struct ce_header) + RT_POOL_MAX * (20 + sizeof(struct ce_prstatus)) +
               20 + 32 + 20 + sizeof(struct ce_ext) + 128 <= RT_CORE_BYTES,
               "core slot too small");

static void fill_status(struct ce_prstatus *pr, rt_task_t *t, const u64 *f)
{
    fd_zero(pr, sizeof(*pr));
    pr->pid = t->tid;
    pr->ppid = t->proc->parent;
    pr->pgrp = t->proc->pgid;
    pr->sid = t->proc->sid;
    for (u32 i = 0; i < 31; i++)
        pr->g.regs[i] = i ? f[3 + i] : f[2];
    pr->g.sp = t->usp;
    pr->g.pc = f[0];
    pr->g.pstate = f[1];
}

/* Only the owner or the creator of an unpublished task supplies a frame. */
static struct rt_proc *owners[RT_POOL_MAX];

void rt_crash_snapshot(rt_task_t *t, const u64 *frame)
{
    int i = rt_task_slot(t);
    u64 d;

    if (i < 0)
        return;
    d = rt_spin_lock(&snapshot_lock);
    if (frame && t->proc && (t->proc->caps & CAP_USER) == CAP_USER) {
        fill_status(&snapshots[i], t, frame);
        owners[i] = t->proc;
    } else {
        owners[i] = NULL;
        fd_zero(&snapshots[i], sizeof(snapshots[i]));
    }
    rt_spin_unlock(&snapshot_lock, d);
}

/* Descriptors have four-byte alignment, including the first register set. */
static u32 note(u8 *dst, u32 type, const void *src, u32 size)
{
    u32 *n = (u32 *)(void *)dst;

    n[0] = 5;
    n[1] = size;
    n[2] = type;
    for (u32 i = 0; i < 8; i++)
        dst[12 + i] = i < 4 ? "CORE"[i] : 0;
    for (u32 i = 0; i < size; i++)
        dst[20 + i] = ((const u8 *)src)[i];
    return 20 + size;
}

static int crash_core_dump(const struct rt_crash *c, const u64 *frame)
{
    struct ce_slot *slot = &cores[c->pid - 1];
    u8 *buf = slot->data;
    struct ce_header *h = (void *)buf;
    struct ce_prstatus pr;
    struct ce_ext ex = { .code = c->code, .tick = c->tick, .esr = c->esr,
                         .elr = c->elr, .far = c->far, .nframes = c->nframes };
    const u64 aux[] = { 6, 4096, 0, 0 }; /* AT_PAGESZ, AT_NULL */
    u32 pos = sizeof(*h);
    u64 d = rt_daif_save();

    if (!try_claim(&slot->lock)) {
        rt_daif_load(d);
        return 0;
    }
    slot->len = 0;
    *h = (struct ce_header){
        .ident = { 0x7f, 'E', 'L', 'F', 2, 1, 1 },
        .type = 4, .machine = 183, .version = 1,
        .phoff = 64, .ehsize = 64, .phentsize = sizeof(h->ph[0]), .phnum = 1
    };
    fill_status(&pr, rt_cur, frame);
    pr.si_signo = pr.cursig = c->code & 127u;
    pos += note(buf + pos, CE_NT_PRSTATUS, &pr, sizeof(pr));
    if (!try_claim(&snapshot_lock)) {
        rt_spin_unlock(&slot->lock, d);
        return 0;
    }
    for (u32 i = 0; i < RT_POOL_MAX; i++)
        if (owners[i] == rt_cur->proc && snapshots[i].pid != pr.pid)
            pos += note(buf + pos, CE_NT_PRSTATUS, &snapshots[i], sizeof(pr));
    rt_spin_unlock(&snapshot_lock, d);
    pos += note(buf + pos, 6, aux, sizeof(aux));
    for (u32 i = 0; i < c->nframes; i++)
        ex.frame_pc[i] = c->pc[i];
    pos += note(buf + pos, CE_NT_ESHINE, &ex, sizeof(ex));
    h->ph[0] = (struct ce_phdr){ .type = 4, .off = sizeof(*h),
                                .filesz = pos - sizeof(*h), .align = 4 };
    /* Include only the readable part of the faulting user stack page. */
    u64 sp = pr.g.sp;
    u32 n = 4096 - (sp & 4095);

    if (n > 128)
        n = 128;
    if (cr_in_user_window(sp) && rt_as_user_mapped(rt_cur->proc, sp) &&
        !sys_copy_from_user_checked(buf + pos, (void *)sp, n)) {
        h->phnum++;
        h->ph[1] = (struct ce_phdr){ 1, 4, pos, sp, 0, n, n, 1 };
        pos += n;
    }
    slot->len = pos;
    rt_spin_unlock(&slot->lock, d);
    return 1;
}

/* Only the RAMFS service consumes completed images. */
u32 rt_core_take(u32 pid, u8 *dst)
{
    struct ce_slot *slot = &cores[pid - 1];
    u64 d = rt_spin_lock(&slot->lock);
    u32 n = slot->len;

    for (u32 i = 0; i < n; i++)
        dst[i] = slot->data[i];
    slot->len = 0;
    rt_spin_unlock(&slot->lock, d);
    return n;
}

#define KD_MAGIC 0x504d444bu
struct panic_summary {
    u32 magic, version, cpu, task, len;
    char name[12];
    u64 tick, daif, current_el, pc, sp;
    u64 gpr[31];
    char tail[1024];
    u32 crc;
};

extern struct panic_summary __kdump;
_Static_assert(sizeof(__kdump) <= 4096, "panic page overflow");

static u32 summary_crc(const struct panic_summary *s)
{
    const u8 *p = (const u8 *)s;
    u32 crc = ~0u;

    for (u32 i = sizeof(s->magic); i < __builtin_offsetof(struct panic_summary, crc); i++) {
        crc ^= p[i];
        for (u32 j = 0; j < 8; j++)
            crc = (crc >> 1) ^ (0xedb88320u & -(crc & 1u));
    }
    return ~crc;
}

int rt_kdump_save(void)
{
    static unsigned long owner;
    struct panic_summary *s = &__kdump;
    rt_task_t *t = rt_cur;

    rt_panic_eoi();
    if (!try_claim(&owner))
        return 0;
    __atomic_store_n(&s->magic, 0, __ATOMIC_SEQ_CST);
    fd_zero(s, sizeof(*s));
    s->version = 1;
    s->cpu = rt_cpu_id();
    s->task = t ? (u32)rt_task_slot(t) : ~0u;
    if (s->task < RT_POOL_MAX && !t->el0)
        for (u32 i = 0; i + 1 < sizeof(s->name) && t->name[i]; i++)
            s->name[i] = t->name[i];
    s->tick = rt_ticks;
    /* Only EL1 control state. Never retain a user return frame or GPRs. */
    __asm__ volatile("mrs %0, daif" : "=r"(s->daif));
    __asm__ volatile("mrs %0, CurrentEL" : "=r"(s->current_el));
    s->pc = (u64)__builtin_return_address(0);
    s->sp = (u64)rt_cur_sp();
    s->len = rt_log_tail(s->tail);
    s->crc = summary_crc(s);
    __atomic_store_n(&s->magic, KD_MAGIC, __ATOMIC_RELEASE);
    __asm__ volatile("dsb sy" ::: "memory");
    rt_kdump_show(false);
    return 1;
}

void rt_kdump_show(bool logs)
{
    const struct panic_summary *s = &__kdump;

    if (__atomic_load_n(&s->magic, __ATOMIC_ACQUIRE) != KD_MAGIC ||
        s->version != 1 || s->len > sizeof(s->tail) || s->crc != summary_crc(s)) {
        rt_puts_hex("kdump: unavailable ", 0, "\n");
        return;
    }
    rt_puts_hex("kdump: magic=0x", s->magic, " crc32=ok\n");
    rt_puts_hex("kdump: task=0x", s->task, "");
    rt_puts_hex(" cpu=0x", s->cpu, "");
    rt_puts_hex(" el=0x", s->current_el, "");
    rt_puts_hex(" pc=0x", s->pc, "");
    rt_puts_hex(" tail=0x", s->len, "\n");
    rt_puts_hex("kdump: crc32=0x", s->crc, "\n");
    if (logs) {
        rt_puts_hex("kdump: tick=0x", s->tick, "");
        rt_puts_hex(" daif=0x", s->daif, "");
        rt_puts_hex(" sp=0x", s->sp, "\n");
        rt_puts("kdump: task name=");
        rt_puts(s->name[0] && !s->name[11] ? s->name : "?");
        rt_puts("\nkdump: log tail\n");
        rt_puts_n(s->tail, s->len);
        rt_puts("\nkdump: end\n");
    }
}
