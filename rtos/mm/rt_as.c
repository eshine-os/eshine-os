/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "rtos.h"

#include "include/rt_exec.h"

#define AS_BLK_USER      1UL
#define AS_BLK_POOL_LO   2UL
#define AS_BLK_POOL_HI   5UL
#define AS_BLK_MMAP      6UL
#define AS_BLK_DTB       7UL
#define AS_BLK_XSPACE    8UL
#define AS_POOL_BASE     (RT_RAM_BASE + 0x00400000UL)
#define AS_POOL_PAGES    2048UL
#define AS_MMAP_BASE     RT_EXEC_BASE
#define AS_MMAP_END      RT_EXEC_END

#define AS_L2_SLOTS      24UL

#define AS_PAGE_ADDR    0x0000FFFFFFFFF000UL
#define AS_PAGE_PERMS   (AS_AP_BOTH | AS_AP_RO | AS_PXN | AS_UXN)
#define AS_LAZY_SHIFT   56
#define AS_LAZY_MARK    (1UL << 55)
#define AS_PROT_READ    1u
#define AS_PROT_WRITE   2u
#define AS_PROT_EXEC    4u

static void as_tlb_flush(void);
static void as_sync_icache(u64 start, u64 end);
static void as_zero(void *dst, u64 n)
{
    u8 *d = dst;

    while (n--)
        *d++ = 0;
}
static void as_copy(void *dst, const void *src, u64 n)
{
    const u8 *s = src;
    u8 *d = dst;

    while (n--)
        *d++ = *s++;
}

static struct rt_proc procs[RT_PROC_MAX];
static u32 asid_bitmap;
static unsigned long proc_slot_lock;
static u64 l0_pool[RT_PROC_MAX][512] __attribute__((aligned(4096)));
static u64 l1_pool[RT_PROC_MAX][512] __attribute__((aligned(4096)));
static u64 l2_pool[AS_L2_SLOTS][512] __attribute__((aligned(4096)));
static u32 l2_used;
static unsigned long l2_lock;
static int  l2_owner[AS_L2_SLOTS];
static u64 page_pool[AS_POOL_PAGES / 64];
static u8  page_ref[AS_POOL_PAGES];
static unsigned long as_pool_lock;
static unsigned long as_mmap_lock;

extern u64 *rt_mm0_l1_dev;
extern u64 *const rt_mm0_l0;
extern char __user_start[], __user_rw_start[], __user_end[];

static u32 as_alloc_asid(void)
{
    u32 i;

    for (i = 1; i < 16; i++)
        if (!(asid_bitmap & (1u << i))) {
            asid_bitmap |= 1u << i;
            return i;
        }
    return 0;
}

/* Recycle the ASID after flushing stale translations on exit. */
static void as_free_asid(u32 asid)
{
    u64 d = rt_spin_lock(&proc_slot_lock);

    if (asid && asid < 16)
        asid_bitmap &= ~(1u << asid);
    rt_spin_unlock(&proc_slot_lock, d);
}

static u64 *as_l2_alloc(int pid)
{
    u32 i;
    u64 d = rt_spin_lock(&l2_lock);

    for (i = 0; i < AS_L2_SLOTS; i++) {
        if (!(l2_used & (1u << i))) {
            l2_used |= 1u << i;
            l2_owner[i] = pid;
            rt_spin_unlock(&l2_lock, d);
            as_zero(l2_pool[i], sizeof(l2_pool[i]));
            return l2_pool[i];
        }
    }
    rt_spin_unlock(&l2_lock, d);
    return NULL;
}

static void as_l2_free(struct rt_proc *p)
{
    u32 i, bi;
    u64 d = rt_spin_lock(&l2_lock);

    for (i = 0; i < AS_L2_SLOTS; i++) {
        if ((l2_used & (1u << i)) && l2_owner[i] == p->pid) {
            l2_used &= ~(1u << i);
            l2_owner[i] = 0;
        }
    }
    rt_spin_unlock(&l2_lock, d);
    for (bi = 0; bi < UBLK_COUNT; bi++)
        p->l2[bi] = NULL;
}

static u64 as_pool_alloc(void)
{
    u64 daif = rt_spin_lock(&as_pool_lock);
    u32 i, j;

    for (i = 0; i < AS_POOL_PAGES / 64; i++) {
        if (page_pool[i] != ~0UL)
            for (j = 0; j < 64; j++)
                if (!(page_pool[i] & (1UL << j))) {
                    u64 idx = (u64)i * 64 + j;

                    page_pool[i] |= 1UL << j;
                    page_ref[idx] = 1u;
                    rt_spin_unlock(&as_pool_lock, daif);
                    return AS_POOL_BASE + idx * AS_PAGE;
                }
    }
    rt_spin_unlock(&as_pool_lock, daif);
    return 0;
}

static int as_pool_owned(u64 pa)
{
    return pa >= AS_POOL_BASE &&
           pa < AS_POOL_BASE + AS_POOL_PAGES * AS_PAGE;
}

int rt_as_pool_owned_pa(u64 pa)
{
    return (pa & (AS_PAGE - 1)) == 0 && as_pool_owned(pa);
}

static int as_pool_ref(u64 pa)
{
    u64 daif;
    u64 idx;

    if (!as_pool_owned(pa))
        return -1;
    idx = (pa - AS_POOL_BASE) / AS_PAGE;
    daif = rt_spin_lock(&as_pool_lock);
    if (!page_ref[idx] || page_ref[idx] == 255u) {
        rt_spin_unlock(&as_pool_lock, daif);
        return -1;
    }
    page_ref[idx]++;
    rt_spin_unlock(&as_pool_lock, daif);
    return 0;
}

static void as_pool_free_if_owned(u64 desc)
{
    u64 pa = desc & AS_PAGE_ADDR;

    if (as_pool_owned(pa)) {
        u64 idx = (pa - AS_POOL_BASE) / AS_PAGE;
        u64 daif = rt_spin_lock(&as_pool_lock);

        if (page_ref[idx] > 1u) {
            page_ref[idx]--;
        } else {
            page_ref[idx] = 0;
            page_pool[idx / 64] &= ~(1UL << (idx % 64));
        }
        rt_spin_unlock(&as_pool_lock, daif);
    }
}

/* Translate sparse L1 block numbers only after checking the user window. */
static enum rt_user_table user_table(u32 bi)
{
    switch (bi) {
    case AS_BLK_USER: return UBLK_USER;
    case AS_BLK_MMAP: return UBLK_MMAP;
    case AS_BLK_XSPACE: return UBLK_XSPACE;
    default: return UBLK_COUNT;
    }
}

static u64 *as_pte(struct rt_proc *p, u64 va)
{
    u32 bi = (u32)((va >> 21) & 511);
    u32 pi = (u32)((va >> 12) & 511);

    enum rt_user_table slot = user_table(bi);

    if (slot == UBLK_COUNT)
        return NULL;
    if (!p->l2[slot]) {
        p->l2[slot] = as_l2_alloc(p->pid);
        if (!p->l2[slot])
            return NULL;
        p->l1[bi] = AS_TABLE_DESC((u64)p->l2[slot]);
    }
    return &p->l2[slot][pi];
}

static u64 as_page_perms(u32 prot)
{
    u64 perms = AS_PXN;

    if (prot)
        perms |= AS_AP_BOTH;
    if (!(prot & AS_PROT_WRITE))
        perms |= AS_AP_RO;
    if (!(prot & AS_PROT_EXEC))
        perms |= AS_UXN;
    return perms;
}

static u32 as_user_prot(u64 va)
{
    return AS_PROT_READ | (va < (u64)__user_rw_start ?
                          AS_PROT_EXEC : AS_PROT_WRITE);
}

static int as_map_page(struct rt_proc *p, u64 va, u64 pa, u64 perms)
{
    u64 *pte = as_pte(p, va);

    if (!pte)
        return -1;
    *pte = AS_PAGE_DESC(pa) | perms;
    return 0;
}

u32 rt_as_pages_used(void)
{
    u64 daif = rt_spin_lock(&as_pool_lock);
    u32 used = 0, i;

    for (i = 0; i < AS_POOL_PAGES / 64; i++) {
        u64 w = page_pool[i];

        while (w) {
            used += (u32)(w & 1UL);
            w >>= 1;
        }
    }
    rt_spin_unlock(&as_pool_lock, daif);
    return used;
}

u64 rt_as_page_alloc(void)
{
    return as_pool_alloc();
}

/* CREATE also describes an unused slot. Only RUN publishes a live leader. */
void rt_proc_publish(struct rt_proc *p)
{
    __atomic_store_n(&p->state, RT_PROC_RUN, __ATOMIC_RELEASE);
}

static u32 proc_state(const struct rt_proc *p)
{
    return __atomic_load_n(&p->state, __ATOMIC_ACQUIRE);
}

u32 rt_proc_count(void)
{
    u32 i, n = 0;

    for (i = 0; i < RT_PROC_MAX; i++)
        if (proc_state(&procs[i]) == RT_PROC_RUN)
            n++;
    return n;
}

int rt_as_user_mapped(struct rt_proc *p, u64 va)
{
    u32 bi = (u32)((va >> 21) & 511);
    u32 pi = (u32)((va >> 12) & 511);

    if (!p)
        return 0;
    if (bi != AS_BLK_USER && bi != AS_BLK_MMAP)
        return 0;
    return p->l2[user_table(bi)] && (p->l2[user_table(bi)][pi] & 1UL) != 0;
}

void rt_as_page_free(u64 pa)
{
    as_pool_free_if_owned(pa & ~0xFFFUL);
}

int rt_as_map_user(struct rt_proc *p, u64 va, u64 pa)
{
    return as_map_page(p, va, pa, as_page_perms(AS_PROT_READ | AS_PROT_WRITE));
}

static void rt_as_shm_clear(struct rt_proc *p, u64 start, u64 end)
{
    u32 bi = (u32)((start >> 21) & 511);
    u32 pi, pi_end = (u32)((end >> 12) & 511);

    if (bi != AS_BLK_XSPACE || !p->l2[UBLK_XSPACE])
        return;
    for (pi = (u32)((start >> 12) & 511); pi < pi_end; pi++)
        p->l2[UBLK_XSPACE][pi] = 0;
    as_tlb_flush();
}

long rt_as_attach_shm(struct rt_proc *p, u32 id, const u64 *pages, u32 count)
{
    u64 base = RT_XSPACE_BASE + (u64)(id - 1) * RT_XSPACE_SPAN;
    u64 d = rt_spin_lock(&as_mmap_lock);
    long result = -ES_ENOMEM;

    for (u32 i = 0; i < p->nvma; i++) {
        if (p->vma[i].kind == RT_VMA_SHM && p->vma[i].shm_id == id) {
            result = -ES_EEXIST;
            goto out;
        }
    }
    if (p->nvma >= RT_AS_VMA_MAX)
        goto out;
    for (u32 i = 0; i < count; i++) {
        if (rt_as_map_user(p, base + i * AS_PAGE, pages[i]) < 0) {
            if (i)
                rt_as_shm_clear(p, base, base + i * AS_PAGE);
            goto out;
        }
    }
    p->vma[p->nvma++] = (struct rt_vma){
        .start = base, .end = base + count * AS_PAGE,
        .kind = RT_VMA_SHM, .shm_id = id,
    };
    /* Publish the new leaves before a peer can use the attachment. */
    __asm__ volatile("dsb ishst" ::: "memory");
    result = (long)base;
out:
    rt_spin_unlock(&as_mmap_lock, d);
    return result;
}

int rt_as_detach_shm(struct rt_proc *p, u32 id)
{
    u64 d = rt_spin_lock(&as_mmap_lock);
    int result = -ES_EINVAL;

    for (u32 i = 0; i < p->nvma; i++) {
        if (p->vma[i].kind != RT_VMA_SHM || p->vma[i].shm_id != id)
            continue;
        rt_as_shm_clear(p, p->vma[i].start, p->vma[i].end);
        for (; i + 1 < p->nvma; i++)
            p->vma[i] = p->vma[i + 1];
        p->nvma--;
        result = 0;
        break;
    }
    rt_spin_unlock(&as_mmap_lock, d);
    return result;
}

static void as_tlb_flush(void)
{
    __asm__ volatile("dsb ishst\n\t"
                     "tlbi vmalle1is\n\t"
                     "dsb ish\n\t"
                     "isb" ::: "memory");
}

static void as_build_tables(struct rt_proc *p)
{
    u64 b;

    as_zero(p->l0, 512 * 8);
    as_zero(p->l1, 512 * 8);
    p->l0[0] = AS_TABLE_DESC((u64)rt_mm0_l1_dev);
    p->l0[1] = AS_TABLE_DESC((u64)p->l1);
    p->l1[0] = AS_BLOCK_EL1_DESC(RT_RAM_BASE);
    for (b = AS_BLK_POOL_LO; b <= AS_BLK_POOL_HI; b++)
        p->l1[b] = AS_BLOCK_EL1_DESC(RT_RAM_BASE + b * AS_BLOCK) | AS_PXN;
    p->l1[AS_BLK_DTB] = AS_BLOCK_EL1_RO(RT_RAM_BASE +
                                        AS_BLK_DTB * AS_BLOCK) | AS_PXN;
    p->l1[9] = AS_BLOCK_EL1_DESC(RT_XVM_BASE) | AS_PXN;
}

void rt_proc_lower_child_limit(struct rt_proc *p, u32 limit)
{
    u64 d = rt_spin_lock(&proc_slot_lock);

    if (limit && limit < p->max_child)
        p->max_child = limit;
    rt_spin_unlock(&proc_slot_lock, d);
}

int rt_proc_create(struct rt_proc *parent, rt_task_t *leader, struct rt_proc **out)
{
    u32 slot;
    struct rt_proc *p;
    u32 asid, limit = RT_PROC_CHILD_MAX;
    u64 d = rt_spin_lock(&proc_slot_lock);

    /* Charge CREATE through zombie, including concurrent unpublished forks.
     * The slot itself owns the charge, so abort and reap release it once. */
    if (parent) {
        u32 children = 0;

        limit = parent->max_child;
        for (u32 i = 0; i < RT_PROC_MAX; i++)
            if (procs[i].used && procs[i].parent == parent->pid)
                children++;
        if (proc_state(parent) != RT_PROC_RUN || children >= limit) {
            rt_spin_unlock(&proc_slot_lock, d);
            return -1;
        }
    }
    for (slot = 0; slot < RT_PROC_MAX; slot++)
        if (!procs[slot].used)
            break;
    if (slot == RT_PROC_MAX) {
        rt_spin_unlock(&proc_slot_lock, d);
        return -1;
    }
    p = &procs[slot];
    asid = as_alloc_asid();
    if (asid) {
        p->parent = parent ? parent->pid : 0;
        p->used = 1;
    }
    rt_spin_unlock(&proc_slot_lock, d);
    if (!asid)
        return -1;

    /* Keep the reservation and unpublished state intact while initializing. */
    u64 offset = __builtin_offsetof(struct rt_proc, pid);
    as_zero((u8 *)p + offset, sizeof(*p) - offset);
    p->pid = (int)slot + 1;
    p->asid = asid;
    p->l0 = l0_pool[slot];
    p->l1 = l1_pool[slot];
    p->caps = 0;
    {
        char ub[8];

        rt_rng_fill(ub, sizeof(ub));
        p->uuid = ((u64)ub[0] << 56) | ((u64)ub[1] << 48) |
                  ((u64)ub[2] << 40) | ((u64)ub[3] << 32) |
                  ((u64)ub[4] << 24) | ((u64)ub[5] << 16) |
                  ((u64)ub[6] << 8) | (u64)ub[7];
        if (!p->uuid)
            p->uuid = (u64)p->pid << 32 | 0xA41;
    }
    p->max_fd = RT_FD_MAX;
    p->max_child = limit;
    p->umask = 022u;
    p->cwd[0] = '/';
    p->cwd[1] = '\0';
    p->pgid = p->pid;
    p->sid = p->pid;
    p->mpart = -1;
    p->mpart_pages = 0;
    p->leader = leader;
    p->mmap_next = AS_MMAP_BASE;
    as_build_tables(p);
    *out = p;
    return 0;
}

u64 rt_proc_ttbr(struct rt_proc *p)
{
    return ((u64)p->asid << 48) | (u64)p->l0;
}

struct rt_proc *rt_proc_of(rt_task_t *t)
{
    return t ? t->proc : NULL;
}

void rt_as_declare(struct rt_proc *p, u64 start, u64 end)
{
    if (p->nvma < RT_AS_VMA_MAX && start < end) {
        p->vma[p->nvma].start = start;
        p->vma[p->nvma].end = end;
        p->vma[p->nvma].kind = RT_VMA_IMAGE;
        p->vma[p->nvma].shm_id = 0;
        p->vma[p->nvma].flags = 0;
        p->nvma++;
    }
}

static int as_declare_vma(struct rt_proc *p, u64 start, u64 end,
                          enum rt_vma_kind kind, u32 flags)
{
    if (p->nvma >= RT_AS_VMA_MAX || start >= end)
        return -1;
    p->vma[p->nvma].start = start;
    p->vma[p->nvma].end = end;
    p->vma[p->nvma].kind = kind;
    p->vma[p->nvma].shm_id = 0;
    p->vma[p->nvma].flags = flags;
    p->nvma++;
    if ((kind == RT_VMA_ANON || kind == RT_VMA_FILE) &&
        rt_mpart_charge(p, (u32)((end - start) / AS_PAGE)) < 0) {
        p->nvma--;
        return -1;
    }
    return 0;
}

static struct rt_vma *as_vma_find(struct rt_proc *p, u64 va)
{
    u32 i;

    for (i = 0; i < p->nvma; i++)
        if (va >= p->vma[i].start && va < p->vma[i].end)
            return &p->vma[i];
    return NULL;
}

static int as_fault_page(struct rt_proc *p, const struct rt_vma *v,
                         u64 va, u64 esr)
{
    u64 *pte = as_pte(p, va), pg = va;
    u32 prot;

    if (!pte)
        return -1;
    if (*pte & AS_DESC_VALID)
        return 0;
    prot = v->kind != RT_VMA_IMAGE ? (u32)(*pte >> AS_LAZY_SHIFT) : as_user_prot(va);
    if (!prot || ((esr >> 26) == 0x20 && !(prot & AS_PROT_EXEC)) ||
        ((esr >> 26) == 0x24 && (esr & (1u << 6)) && !(prot & AS_PROT_WRITE)))
        return -1;
    if (v->kind != RT_VMA_IMAGE) {
        pg = as_pool_alloc();
        if (!pg)
            return -1;
        as_zero((void *)pg, AS_PAGE);
    }
    *pte = AS_PAGE_DESC(pg) | as_page_perms(prot);
    return 0;
}

int rt_pfault(u64 va, u64 esr)
{
    struct rt_proc *p = rt_proc_of(rt_cur);
    struct rt_vma *v;
    u64 daif;
    int rc = -1;

    if (!p)
        return -1;
    daif = rt_spin_lock(&as_mmap_lock);
    v = as_vma_find(p, va);
    va &= ~(AS_PAGE - 1);
    if (v && v->kind == RT_VMA_SHM) {
        u32 shm_id = v->shm_id;

        rt_spin_unlock(&as_mmap_lock, daif);
        rc = rt_shm_pfault(p, va, shm_id);
        if (rc == 0)
            as_tlb_flush();
        return rc;
    }
    if (v)
        rc = as_fault_page(p, v, va, esr);
    if (rc == 0)
        as_tlb_flush();
    rt_spin_unlock(&as_mmap_lock, daif);
    return rc;
}

void rt_proc_boot_shell(rt_task_t *shell)
{
    struct rt_proc *p;
    u64 va, end = ((u64)__user_end + AS_PAGE - 1) & ~(AS_PAGE - 1);

    if (rt_proc_create(NULL, shell, &p) < 0)
        rt_panic("proc: no slot for shell", 0);
    p->caps = CAP_ALL;
    rt_as_declare(p, (u64)__user_start & ~(AS_PAGE - 1), end);
    for (va = (u64)__user_start & ~(AS_PAGE - 1); va < end; va += AS_PAGE)
        if (as_map_page(p, va, va, as_page_perms(as_user_prot(va))) < 0)
            rt_panic("proc: shell map fail", 0);
    p->console_shell = true;
    shell->proc = p;
    shell->ttbr = rt_proc_ttbr(p);
    shell->tid = (u64)p->pid;
    rt_proc_publish(p);
}

/* Copy private pages eagerly at fork. */
int rt_proc_fork_as(struct rt_proc *parent, struct rt_proc *child)
{
    u32 i, bi, pi;

    child->mmap_next = parent->mmap_next;
    child->mpart = parent->mpart;
    child->caps = __atomic_load_n(&parent->caps, __ATOMIC_ACQUIRE) & CAP_USER;
    child->pgid = parent->pgid;
    child->sid = parent->sid;
    {
        char ub[8];

        rt_rng_fill(ub, sizeof(ub));
        child->uuid = ((u64)ub[0] << 56) | ((u64)ub[1] << 48) |
                      ((u64)ub[2] << 40) | ((u64)ub[3] << 32) |
                      ((u64)ub[4] << 24) | ((u64)ub[5] << 16) |
                      ((u64)ub[6] << 8) | (u64)ub[7];
        if (!child->uuid)
            child->uuid = (u64)child->pid << 32 | 0xA41;
    }
    for (i = 0; i < parent->nvma; i++) {
        if (parent->vma[i].kind == RT_VMA_SHM) {
            /* Each inherited SHM VMA owns its reference immediately. */
            if (rt_shm_attach(child, parent->vma[i].shm_id, 0) < 0)
                return -1;
            continue;
        }
        if (as_declare_vma(child, parent->vma[i].start,
                           parent->vma[i].end, parent->vma[i].kind,
                           parent->vma[i].flags) < 0)
            return -1;
    }
    for (u32 slot = UBLK_USER; slot <= UBLK_MMAP; slot++) {
        bi = slot == UBLK_USER ? AS_BLK_USER : AS_BLK_MMAP;
        if (!parent->l2[slot])
            continue;
        for (pi = 0; pi < 512; pi++) {
            u64 desc = parent->l2[slot][pi];
            u64 sva, pg;
            struct rt_vma *v;

            if (!desc)
                continue;
            sva = RT_RAM_BASE + ((u64)bi << 21) + ((u64)pi << 12);
            if (!(desc & AS_DESC_VALID)) {
                u64 *pte = as_pte(child, sva);

                if (!pte)
                    return -1;
                *pte = desc;
                continue;
            }
            v = as_vma_find(parent, sva);
            if (v && (v->kind == RT_VMA_FILE ||
                      (v->kind == RT_VMA_ANON && (v->flags & ES_MAP_SHARED)))) {
                u64 pa = desc & AS_PAGE_ADDR;

                if (as_pool_ref(pa) < 0)
                    return -1;
                if (as_map_page(child, sva, pa, desc & AS_PAGE_PERMS) < 0) {
                    as_pool_free_if_owned(pa);
                    return -1;
                }
                continue;
            }
            pg = as_pool_alloc();
            if (!pg)
                return -1;
            as_copy((void *)pg, (void *)(desc & AS_PAGE_ADDR), AS_PAGE);
            if (as_map_page(child, sva, pg, desc & AS_PAGE_PERMS) < 0) {
                as_pool_free_if_owned(pg);
                return -1;
            }
        }
    }
    return 0;
}

/* Keep only the physical address until all CPUs have retired the old
 * translations. The caller holds as_mmap_lock for this entire range. */
static void as_release_mmap(struct rt_proc *p, u64 start, u64 end)
{
    u64 *table = p->l2[UBLK_MMAP];

    if (!table || start == end)
        return;
    for (u64 va = start; va < end; va += AS_PAGE)
        table[(va >> 12) & 511] &= AS_PAGE_ADDR;
    as_tlb_flush();
    for (u64 va = start; va < end; va += AS_PAGE) {
        u64 *entry = &table[(va >> 12) & 511];

        as_pool_free_if_owned(*entry);
        *entry = 0;
    }
}

int rt_as_munmap(struct rt_proc *p, u64 start, u64 len)
{
    u32 i;
    u64 aligned, end;
    u64 daif;
    int rc = -1;

    if (!len || (start & (AS_PAGE - 1)) || start < AS_MMAP_BASE ||
        start >= AS_MMAP_END || len > AS_MMAP_END - start)
        return -1;
    aligned = (len + AS_PAGE - 1) & ~(AS_PAGE - 1);
    if (aligned > AS_MMAP_END - start)
        return -1;
    end = start + aligned;
    daif = rt_spin_lock(&as_mmap_lock);

    for (i = 0; i < p->nvma; i++) {
        if (p->vma[i].kind == RT_VMA_SHM)
            continue;
        if (p->vma[i].start == start && p->vma[i].end == end) {
            as_release_mmap(p, start, end);
            if (p->vma[i].kind == RT_VMA_ANON || p->vma[i].kind == RT_VMA_FILE)
                rt_mpart_uncharge(p,
                    (u32)((p->vma[i].end - p->vma[i].start) / AS_PAGE));
            for (; i + 1 < p->nvma; i++)
                p->vma[i] = p->vma[i + 1];
            p->nvma--;
            rc = 0;
            break;
        }
    }
    rt_spin_unlock(&as_mmap_lock, daif);
    return rc;
}

static int as_vma_hits(struct rt_proc *p, u64 s, u64 e)
{
    u32 i;

    for (i = 0; i < p->nvma; i++)
        if (p->vma[i].start < e && s < p->vma[i].end)
            return 1;
    return 0;
}

static u64 as_scan_free(struct rt_proc *p, u64 start, u64 limit, u64 len)
{
    u64 cand = start;

    while (cand <= limit && len <= limit - cand) {
        u64 next = 0;
        u32 i;

        for (i = 0; i < p->nvma; i++) {
            if (p->vma[i].start < cand + len && cand < p->vma[i].end) {
                if (p->vma[i].end > next)
                    next = p->vma[i].end;
            }
        }
        if (!next)
            return cand;
        cand = next;
    }
    return 0;
}

static long as_select_va(struct rt_proc *p, u64 hint, u64 len, u32 flags,
                         u64 *va_out)
{
    u64 va;

    if (flags & ES_MAP_FIXED) {
        if (!hint || (hint & (AS_PAGE - 1)) || hint < AS_MMAP_BASE ||
            hint >= AS_MMAP_END || len > AS_MMAP_END - hint)
            return -ES_EINVAL;
        if (as_vma_hits(p, hint, hint + len))
            return -ES_EEXIST;
        *va_out = hint;
        return 0;
    }
    /*
     * Honor aligned hints in free space so the loader can place ELF segments.
     */
    if (hint >= AS_MMAP_BASE && hint <= AS_MMAP_END - len &&
        (hint & (AS_PAGE - 1)) == 0 && !as_vma_hits(p, hint, hint + len)) {
        *va_out = hint;
        return 0;
    }
    va = as_scan_free(p, p->mmap_next, AS_MMAP_END, len);
    if (!va)
        va = as_scan_free(p, AS_MMAP_BASE, AS_MMAP_END, len);
    if (!va)
        return -ES_ENOMEM;
    *va_out = va;
    return 0;
}

long rt_as_mmap_flags(struct rt_proc *p, u64 hint, u64 len, u32 prot,
                      u32 flags)
{
    u64 va, end, *pte, daif;
    long rc;

    if (!p || !len || len > AS_MMAP_END - AS_MMAP_BASE)
        return (flags & ES_MAP_FIXED) ? -ES_EINVAL : -ES_ENOMEM;
    if (prot > (AS_PROT_READ | AS_PROT_WRITE | AS_PROT_EXEC) ||
        (prot & (AS_PROT_WRITE | AS_PROT_EXEC)) ==
        (AS_PROT_WRITE | AS_PROT_EXEC))
        return -ES_EINVAL;
    len = (len + AS_PAGE - 1) & ~(AS_PAGE - 1);
    daif = rt_spin_lock(&as_mmap_lock);
    rc = as_select_va(p, hint, len, flags, &va);
    if (rc < 0)
        goto out;
    end = va + len;
    pte = as_pte(p, va);
    if (!pte || as_declare_vma(p, va, end, RT_VMA_ANON, flags) < 0) {
        rc = -ES_ENOMEM;
        goto out;
    }
    if (flags & ES_MAP_SHARED) {
        u64 perms = as_page_perms(prot);
        u64 a;

        for (a = va; a < end; a += AS_PAGE) {
            u64 pg = as_pool_alloc();

            if (!pg) {
                as_release_mmap(p, va, a);
                p->nvma--;
                rt_mpart_uncharge(p, (u32)(len / AS_PAGE));
                rc = -ES_ENOMEM;
                goto out;
            }
            as_zero((void *)pg, AS_PAGE);
            if (prot & AS_PROT_EXEC)
                as_sync_icache(pg, pg + AS_PAGE);
            *pte++ = AS_PAGE_DESC(pg) | perms;
        }
        as_tlb_flush();
    } else {
        for (u64 a = va; a < end; a += AS_PAGE)
            *pte++ = AS_LAZY_MARK | ((u64)prot << AS_LAZY_SHIFT);
    }
    if ((!(flags & ES_MAP_FIXED) || va == p->mmap_next) && p->mmap_next < end)
        p->mmap_next = end;
    rc = (long)va;
out:
    rt_spin_unlock(&as_mmap_lock, daif);
    return rc;
}

long rt_as_mmap_file_pages(struct rt_proc *p, u64 hint, u64 len, u32 prot,
                           u32 flags, const u64 *pages, u32 npages)
{
    u64 va, end, *pte, perms, daif;
    long rc;

    if (!p || !len || !pages || !npages || len > AS_MMAP_END - AS_MMAP_BASE)
        return -ES_EINVAL;
    if (prot > (AS_PROT_READ | AS_PROT_WRITE | AS_PROT_EXEC) ||
        (prot & (AS_PROT_WRITE | AS_PROT_EXEC)) ==
        (AS_PROT_WRITE | AS_PROT_EXEC))
        return -ES_EINVAL;
    if (prot & AS_PROT_WRITE)
        return -ES_EACCES;
    len = (len + AS_PAGE - 1) & ~(AS_PAGE - 1);
    if (len != (u64)npages * AS_PAGE)
        return -ES_EINVAL;
    perms = as_page_perms(prot);
    daif = rt_spin_lock(&as_mmap_lock);
    rc = as_select_va(p, hint, len, flags, &va);
    if (rc < 0)
        goto out;
    end = va + len;
    pte = as_pte(p, va);
    if (!pte || as_declare_vma(p, va, end, RT_VMA_FILE, flags) < 0) {
        rc = -ES_ENOMEM;
        goto out;
    }
    for (u32 i = 0; i < npages; i++) {
        if (prot & AS_PROT_EXEC)
            as_sync_icache(pages[i], pages[i] + AS_PAGE);
        *pte++ = AS_PAGE_DESC(pages[i]) | perms;
    }
    as_tlb_flush();
    if ((!(flags & ES_MAP_FIXED) || va == p->mmap_next) && p->mmap_next < end)
        p->mmap_next = end;
    rc = (long)va;
out:
    rt_spin_unlock(&as_mmap_lock, daif);
    return rc;
}

u64 rt_as_mmap_prot(struct rt_proc *p, u64 hint, u64 len, u32 prot)
{
    long rc = rt_as_mmap_flags(p, hint, len, prot,
                               ES_MAP_PRIVATE | ES_MAP_ANONYMOUS);

    return rc > 0 ? (u64)rc : 0;
}

u64 rt_as_mmap(struct rt_proc *p, u64 hint, u64 len)
{
    return rt_as_mmap_prot(p, hint, len, AS_PROT_READ | AS_PROT_WRITE);
}

static void as_sync_icache(u64 start, u64 end)
{
    u64 ctr, stride;

    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    stride = 4UL << ((ctr >> 16) & 15);
    for (u64 a = start; a < end; a += stride)
        __asm__ volatile("dc cvau, %0" :: "r"(a) : "memory");
    __asm__ volatile("dsb ish" ::: "memory");
    stride = 4UL << (ctr & 15);
    for (u64 a = start; a < end; a += stride)
        __asm__ volatile("ic ivau, %0" :: "r"(a) : "memory");
    __asm__ volatile("dsb ish\n\tisb" ::: "memory");
}

int rt_as_mprotect(struct rt_proc *p, u64 start, u64 len, u32 prot)
{
    struct rt_vma *v;
    u64 *pte, end, daif, perms = as_page_perms(prot);
    int rc = -1, revoked = 0;

    if (!len || (start & (AS_PAGE - 1)) || start < AS_MMAP_BASE ||
        start >= AS_MMAP_END || len > AS_MMAP_END - start)
        return -1;
    end = start + ((len + AS_PAGE - 1) & ~(AS_PAGE - 1));
    daif = rt_spin_lock(&as_mmap_lock);
    v = as_vma_find(p, start);
    if (!v || (v->kind != RT_VMA_ANON && v->kind != RT_VMA_FILE) || end > v->end)
        goto out;
    if (v->kind == RT_VMA_FILE && (prot & AS_PROT_WRITE)) {
        rc = -ES_EACCES;
        goto out;
    }
    pte = as_pte(p, start);
    if (!pte)
        goto out;
    for (u64 *entry = pte; entry < pte + (end - start) / AS_PAGE; entry++) {
        if ((*entry & AS_DESC_VALID) &&
            (((prot & AS_PROT_EXEC) && !(*entry & AS_AP_RO)) ||
             ((prot & AS_PROT_WRITE) && !(*entry & AS_UXN)))) {
            *entry |= AS_AP_RO | AS_UXN;
            revoked = 1;
        }
    }
    if (revoked)
        as_tlb_flush();
    for (u64 va = start; va < end; va += AS_PAGE, pte++) {
        if (!(*pte & AS_DESC_VALID)) {
            *pte = AS_LAZY_MARK | ((u64)prot << AS_LAZY_SHIFT);
            continue;
        }
        if ((prot & AS_PROT_EXEC) && (*pte & AS_UXN))
            as_sync_icache(va, va + AS_PAGE);
        *pte = (*pte & ~AS_PAGE_PERMS) | perms;
    }
    as_tlb_flush();
    rc = 0;
out:
    rt_spin_unlock(&as_mmap_lock, daif);
    return rc;
}

int rt_as_secprobe(struct rt_proc *p, u64 va, u32 prot)
{
    const u64 *kernel = (const u64 *)(rt_mm0_l0[1] & AS_PAGE_ADDR);
    const u64 nx = AS_DESC_VALID | AS_PXN | AS_UXN;
    const u64 rx = AS_DESC_VALID | AS_NG | AS_PXN | AS_AP_BOTH | AS_AP_RO;
    const u64 rw = AS_DESC_VALID | AS_NG | AS_PXN | AS_UXN | AS_AP_BOTH;
    const u64 expected = (prot & AS_PROT_EXEC) ? rx : rw;
    const u32 el1_blocks[] = {2, 3, 4, 5, AS_BLK_DTB, 9};
    u32 pi = (u32)((va >> 12) & 511);
    u64 mask = AS_PAGE_PERMS | AS_DESC_VALID | AS_NG;
    u64 *user = p->l2[UBLK_USER], *mmap = p->l2[UBLK_MMAP];
    u32 data = (u32)(((u64)__user_rw_start >> 12) & 511);

    u64 active;

    __asm__ volatile("mrs %0, ttbr0_el1" : "=r"(active));
    if (!p->asid || active != rt_proc_ttbr(p))
        return -1;
    if (va < AS_MMAP_BASE || va >= AS_MMAP_END || !user || !mmap ||
        (mmap[pi] & mask) != expected ||
        (user[0] & mask) != rx || (user[data] & mask) != rw)
        return -1;
    for (u32 i = 0; i < sizeof(el1_blocks) / sizeof(el1_blocks[0]); i++) {
        u32 b = el1_blocks[i];

        u64 expected_block = nx | (b == AS_BLK_DTB ? AS_AP_RO : 0);

        if ((kernel[b] & mask) != expected_block ||
            (p->l1[b] & mask) != expected_block)
            return -1;
    }
    return 0;
}

struct rt_proc *rt_proc_zombie_find(struct rt_proc *parent, int pid)
{
    u32 i;

    for (i = 0; i < RT_PROC_MAX; i++) {
        if (proc_state(&procs[i]) == RT_PROC_ZOMBIE &&
            procs[i].parent == parent->pid && (pid == -1 || procs[i].pid == pid))
            return &procs[i];
    }
    return NULL;
}

void rt_proc_reap(struct rt_proc *p)
{
    u64 d = rt_spin_lock(&proc_slot_lock);

    __atomic_store_n(&p->state, RT_PROC_CREATE, __ATOMIC_RELEASE);
    /* A reused PID must not inherit children or reservations. */
    for (u32 i = 0; i < RT_PROC_MAX; i++)
        if (procs[i].used && procs[i].parent == p->pid)
            procs[i].parent = 0;
    p->used = 0;
    rt_spin_unlock(&proc_slot_lock, d);
}

static u32 rt_proc_child_count(struct rt_proc *p)
{
    u32 i, n = 0;

    if (!p)
        return 0;
    for (i = 0; i < RT_PROC_MAX; i++)
        if (proc_state(&procs[i]) != RT_PROC_CREATE && procs[i].parent == p->pid)
            n++;
    return n;
}

long rt_proc_child_alive(struct rt_proc *p, int pid)
{
    u32 state;

    if (pid == -1)
        return rt_proc_child_count(p) != 0;
    if (pid <= 0 || (u32)pid > RT_PROC_MAX)
        return 0;
    state = proc_state(&procs[pid - 1]);
    return (state == RT_PROC_RUN || state == RT_PROC_EXITING) &&
           procs[pid - 1].parent == p->pid;
}

struct rt_proc *rt_proc_lookup(int pid)
{
    if (pid <= 0 || (u32)pid > RT_PROC_MAX)
        return NULL;
    struct rt_proc *p = &procs[pid - 1];

    return proc_state(p) == RT_PROC_RUN ? p : NULL;
}

/*
 * Drop shared references before reclaiming private pages. The segment owns
 * its backing pages.
 */
static void as_drop_image(struct rt_proc *p)
{
    u32 pi;

    p->l1[AS_BLK_USER] = 0;
    p->l1[AS_BLK_MMAP] = 0;
    p->l1[AS_BLK_XSPACE] = 0;
    as_tlb_flush();
    for (u32 i = 0; i < p->nvma; i++)
        if (p->vma[i].kind == RT_VMA_SHM)
            rt_shm_put(p->vma[i].shm_id);
    for (u32 slot = UBLK_USER; slot <= UBLK_MMAP; slot++) {
        if (!p->l2[slot])
            continue;
        for (pi = 0; pi < 512; pi++) {
            if (p->l2[slot][pi] & 1UL)
                as_pool_free_if_owned(p->l2[slot][pi]);
            p->l2[slot][pi] = 0;
        }
    }
    if (p->l2[UBLK_XSPACE])
        as_zero(p->l2[UBLK_XSPACE], AS_PAGE);
    p->nvma = 0;
}

/* A single-threaded caller stages all pages before retiring its old image.
 * Keep the PID, ASID, partition and kernel mappings across the replacement. */
int rt_as_exec_install(struct rt_proc *p, const struct rt_exec_image *image)
{
    u32 old = p->mpart_pages;
    u32 extra = image->npages > old ? image->npages - old : 0;
    u64 *table = p->l2[UBLK_MMAP];

    if (rt_mpart_charge(p, extra) < 0)
        return -ES_ENOMEM;
    if (!table) {
        table = as_l2_alloc(p->pid);
        if (!table) {
            rt_mpart_uncharge(p, extra);
            return -ES_ENOMEM;
        }
    }

    /* Nothing below can fail. Walk old user pointers before breaking the
     * translations, and flush remote TLBs before recycling any old page. */
    rt_robust_exit_walk(p, rt_cur);
    as_drop_image(p);
    if (old > image->npages)
        rt_mpart_uncharge(p, old - image->npages);
    p->l2[UBLK_MMAP] = table;
    p->mmap_next = AS_MMAP_BASE;
    for (u32 i = 0; i < image->count; i++) {
        u64 start = image->ranges[i].start, end = image->ranges[i].end;
        u64 perms = as_page_perms(image->ranges[i].prot);

        p->vma[p->nvma++] = (struct rt_vma){
            .start = start, .end = end, .kind = RT_VMA_ANON,
            .flags = ES_MAP_PRIVATE | ES_MAP_ANONYMOUS,
        };
        for (u64 va = start; va < end; va += AS_PAGE) {
            u32 idx = rt_exec_index(va);

            table[idx] = AS_PAGE_DESC(image->pages[idx]) | perms;
        }
        if (end > p->mmap_next)
            p->mmap_next = end;
    }
    p->brk = p->mmap_next;
    p->l1[AS_BLK_MMAP] = AS_TABLE_DESC((u64)table);
    if (p->l2[UBLK_XSPACE])
        p->l1[AS_BLK_XSPACE] = AS_TABLE_DESC((u64)p->l2[UBLK_XSPACE]);
    as_tlb_flush();
    for (u32 i = 0; i < image->count; i++)
        if (image->ranges[i].prot & AS_PROT_EXEC)
            as_sync_icache(image->ranges[i].start, image->ranges[i].end);
    return 0;
}

void rt_proc_exit(struct rt_proc *p, int code)
{
    p->exit_code = code;
    rt_mpart_exit_all(p);
    /* A failed fork tears down an unpublished child on the parent's CPU.
     * Only the exiting task must stop restoring this root before the
     * broadcast invalidation in as_drop_image and subsequent ASID reuse. */
    if (rt_cur->proc == p) {
        u64 d = rt_daif_save();

        rt_cur->ttbr = 0;
        __asm__ volatile("msr ttbr0_el1, %0\n\tisb"
                         :: "r"((u64)rt_mm0_l0) : "memory");
        rt_daif_load(d);
    }
    as_drop_image(p);
    as_l2_free(p);
    as_free_asid(p->asid);
    p->asid = 0;
}

/* Inspect existing translations without allocating tables or faulting pages in. */
static bool exec_page(struct rt_proc *p, u64 va, bool code)
{
    if (va < RT_RAM_BASE || va >= AS_MMAP_END)
        return false;
    u32 bi = (u32)((va - RT_RAM_BASE) / AS_BLOCK);
    if (bi != AS_BLK_USER && bi != AS_BLK_MMAP)
        return false;
    u64 *table = p->l2[user_table(bi)];
    if (!table)
        return false;
    u64 desc = table[(va >> 12) & 511];

    if (!(desc & AS_DESC_VALID))
        return (desc & AS_LAZY_MARK) &&
               ((desc >> AS_LAZY_SHIFT) & (code ? AS_PROT_EXEC : AS_PROT_READ));
    if (!(desc & AS_AP_BOTH))
        return false;
    return !code || (desc & (AS_UXN | AS_AP_RO)) == AS_AP_RO;
}

bool rt_as_exec_valid(struct rt_proc *p, u64 entry, u64 sp)
{
    if ((entry & 3) || !sp || (sp & 15))
        return false;
    u64 d = rt_spin_lock(&as_mmap_lock);
    /* SP can point just past the mapping. Leaf code can use a read-only stack. */
    bool valid = exec_page(p, entry, true) && exec_page(p, sp - 1, false);

    rt_spin_unlock(&as_mmap_lock, d);
    return valid;
}

long sys_exec_setup_impl(u64 *frame, u64 entry, u64 sp,
                         u64 a0, u64 a1, u64 a2, u64 a3)
{
    frame[0] = entry;
    frame[1] = 0;
    frame[2] = a0;
    frame[3] = 0;
    frame[4] = a1;
    frame[5] = a2;
    frame[6] = a3;
    for (u32 i = 7; i < 34; i++)
        frame[i] = 0;
    rt_cur->usp = sp;
    return (long)a0;
}
