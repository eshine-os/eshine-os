/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "drivers/include/vwdg.h"
#include "kernel/include/console.h"
#include "kernel/include/err_handler.h"
#include "kernel/include/vm_internal.h"

struct watchdog {
    bool armed;
    u64 deadline;
};

static struct watchdog timers[ESHINE_MAX_VMS];

static u64 counter(void)
{
    u64 now;

    __asm__ volatile("isb; mrs %0, cntpct_el0" : "=r"(now));
    return now;
}

static bool refresh(u32 id, bool arm)
{
    u64 flags, freq, now;
    bool ok;

    if (id >= ESHINE_MAX_VMS)
        return false;
    flags = vm_slot_lock(id);
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
    now = counter();
    ok = freq && !vm_life[id].reserved && vm_table[id].state == VM_RUNNING &&
         (timers[id].armed ? (long long)(now - timers[id].deadline) < 0 : arm);
    if (ok) {
        timers[id].deadline = now + freq; /* One physical second. */
        timers[id].armed = true;
    }
    vm_slot_unlock(id, flags);
    return ok;
}

bool vwdg_arm(u32 id) { return refresh(id, true); }
bool vwdg_feed(u32 id) { return refresh(id, false); }

bool vwdg_armed_locked(u32 id)
{
    return id < ESHINE_MAX_VMS && timers[id].armed;
}

void vwdg_disarm_locked(u32 id)
{
    if (id < ESHINE_MAX_VMS)
        timers[id].armed = false;
}

void vwdg_poll(void)
{
    for (u32 id = 0; id < ESHINE_MAX_VMS; id++) {
        u64 flags = vm_slot_lock(id);
        bool finish = false;

        if (timers[id].armed && !vm_life[id].reserved &&
            vm_table[id].state == VM_RUNNING &&
            (long long)(counter() - timers[id].deadline) >= 0) {
            vwdg_disarm_locked(id);
            finish = err_timeout_locked(id);
        }
        vm_slot_unlock(id, flags);
        if (finish)
            vm_finish_drain(id, VCPU_RESET);
    }
}

void vwdg_dump(void)
{
    for (u32 id = 0; id < ESHINE_MAX_VMS; id++) {
        u64 flags = vm_slot_lock(id);
        struct watchdog t = timers[id];

        vm_slot_unlock(id, flags);
        console_puts("vwdg vm");
        console_putc('0' + id);
        console_puts(t.armed ? " armed deadline=" : " disarmed\n");
        if (t.armed) {
            console_puthex(t.deadline);
            console_puts("\n");
        }
    }
}
