/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
static u32 capability(u64 cfg, u32 id)
{
    u32 cap = REG32(cfg + 0x34) & 255;
    for (u32 n = 0; n < 48 && cap >= 64 && cap <= 0xf4 && !(cap & 3); n++) {
        u32 header = REG32(cfg + cap);
        if ((header & 255) == id)
            return cap;
        cap = (header >> 8) & 255;
    }
    return 0;
}

/* QEMU fixture only. The caller must quiesce I/O and stop bus mastering.
 * Keep MSI-X enabled as an observable reset witness. */
static bool reset_function(u64 cfg)
{
    u64 express = cfg + capability(cfg, 0x10);
    u64 msix = cfg + capability(cfg, 0x11);
    volatile u16 *control = (volatile u16 *)(express + 8);
    u32 identity = REG32(cfg);
    if (express == cfg || msix == cfg)
        return false;
    if (!(REG32(express + 4) & (1u << 28)) || (REG32(cfg + 4) & 6) ||
        !(REG32(msix) & (1u << 31)))
        return false;
    for (u32 n = 0; n < 100000; n++) {
        if (REG32(express + 8) & (1u << 21))
            continue; /* Transactions Pending */
        *control |= 0x8000;
        barrier_io();
        for (u32 j = 0; j < 100000; j++) {
            if (REG32(cfg) == identity && !(REG32(cfg + 4) & 6) &&
                !(*control & 0x8000) && !(REG32(msix) & (1u << 31)))
                return true;
        }
        return false;
    }
    return false;
}
