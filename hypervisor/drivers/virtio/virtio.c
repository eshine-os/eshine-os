/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "drivers/include/virtio.h"
#include "kernel/include/util.h"
#include "kernel/include/vm.h"

#include "drivers/include/virtio_host.h"
#include "drivers/include/virtio_vsock.h"
#include "drivers/include/vuart.h"
#include "kernel/include/console.h"

static void dump_lat_row(const char *name, const struct virtio_lat_stats *s)
{
    console_puts("  lat[");
    console_puts(name);
    console_puts("]: ok=");
    util_putdec((u32)__atomic_load_n(&s->calls_ok, __ATOMIC_RELAXED));
    console_puts(" busy=");
    util_putdec((u32)__atomic_load_n(&s->calls_busy, __ATOMIC_RELAXED));
    console_puts(" to=");
    util_putdec((u32)__atomic_load_n(&s->calls_timeout, __ATOMIC_RELAXED));
    console_puts(" err=");
    util_putdec((u32)__atomic_load_n(&s->calls_error, __ATOMIC_RELAXED));
    console_puts(" max_tot=0x");
    console_puthex(__atomic_load_n(&s->max_total_ticks, __ATOMIC_RELAXED));
    console_puts(" irq=0x");
    console_puthex(__atomic_load_n(&s->max_phase_ticks[VIRTIO_LAT_IRQ_OFF],
                                   __ATOMIC_RELAXED));
    console_puts(" lock=0x");
    console_puthex(__atomic_load_n(&s->max_phase_ticks[VIRTIO_LAT_LOCK_HOLD],
                                   __ATOMIC_RELAXED));
    console_puts(" hw=0x");
    console_puthex(__atomic_load_n(&s->max_phase_ticks[VIRTIO_LAT_HW_WAIT],
                                   __ATOMIC_RELAXED));
    console_puts(" log=0x");
    console_puthex(__atomic_load_n(&s->max_phase_ticks[VIRTIO_LAT_LOG_OUT],
                                   __ATOMIC_RELAXED));
    console_puts(" first_err=");
    util_putdec(__atomic_load_n(&s->first_err, __ATOMIC_RELAXED));
    console_puts(" to_last=0x");
    console_puthex(__atomic_load_n(&s->timeout_ticks_last, __ATOMIC_RELAXED));
    console_puts(" to_lim=0x");
    console_puthex(__atomic_load_n(&s->timeout_limit_ticks, __ATOMIC_RELAXED));
    console_puts("\n");
}

void virtio_lat_dump(void)
{
    console_puts("vdev-lat:\n");
    dump_lat_row("host_blk", host_blk_lat_stats());
    dump_lat_row("host_net", host_net_lat_stats());
    dump_lat_row("blk", virtio_blk_lat_stats());
    dump_lat_row("vsock", virtio_vsock_lat_stats());
    dump_lat_row("vuart", vuart_lat_stats());
}
