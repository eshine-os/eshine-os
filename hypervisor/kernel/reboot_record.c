/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "kernel/include/reboot_record.h"
#include "kernel/include/console.h"
#include "kernel/include/vm.h"

#define MAGIC 0x52425431U

struct reboot_record {
    u32 magic, vmid, reason, boot_count, crc32;
};

static struct reboot_record records[ESHINE_MAX_VMS]
    __attribute__((section(".reboot_record")));

static u32 checksum(const struct reboot_record *r)
{
    const u8 *bytes = (const u8 *)r;
    u32 crc = ~0U;

    for (u32 i = 0; i < __builtin_offsetof(struct reboot_record, crc32); i++) {
        crc ^= bytes[i];
        for (u32 j = 0; j < 8; j++)
            crc = (crc >> 1) ^ (0xedb88320U & -(crc & 1U));
    }
    return ~crc;
}

/* Writer holds the slot lock. Only the final magic publishes a valid record. */
void reboot_record_save(u32 id, u32 reason, u32 count)
{
    struct reboot_record r = { MAGIC, id, reason, count, 0 };
    volatile struct reboot_record *dst = &records[id];

    dst->magic = 0;
    __asm__ volatile("dsb ishst" ::: "memory");
    dst->vmid = id;
    dst->reason = reason;
    dst->boot_count = count;
    dst->crc32 = checksum(&r);
    __asm__ volatile("dsb ishst" ::: "memory");
    dst->magic = MAGIC;
}

void reboot_record_dump(void)
{
    for (u32 id = 0; id < ESHINE_MAX_VMS; id++) {
        u64 flags = vm_slot_lock(id);
        struct reboot_record r = records[id];

        vm_slot_unlock(id, flags);
        console_lock();
        console_puts("reboot vm");
        console_putc('0' + id);
        if (r.magic != MAGIC || r.vmid != id || checksum(&r) != r.crc32) {
            console_puts(" empty or invalid\n");
        } else {
            console_puts(" reason=");
            console_puthex(r.reason);
            console_puts(" boot_count=");
            console_puthex(r.boot_count);
            console_puts(" crc32=");
            console_puthex(r.crc32);
            console_puts("\n");
        }
        console_unlock();
    }
}
