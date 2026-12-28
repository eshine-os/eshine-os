/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "drivers/include/vuart.h"
#include "kernel/include/console.h"
#include "kernel/include/spinlock.h"
#include "kernel/include/util.h"

#include "drivers/include/pl011_regs.h"

static struct virtio_lat_stats vuart_lat;

const struct virtio_lat_stats *vuart_lat_stats(void)
{
    return &vuart_lat;
}

static u64 vuart_lock(struct vuart *vu)
{
    return el2_spin_acquire(&vu->lock, false, false);
}

static void vuart_unlock(struct vuart *vu, u64 flags)
{
    el2_spin_release(&vu->lock, flags, false);
}

void vuart_init(struct vuart *vu)
{
    u64 flags = vuart_lock(vu);

    vu->rx_h = 0;
    vu->rx_t = 0;
    vu->tx_len = 0;
    vu->tx_tagged = false;
    vu->imsc = 0;
    vu->ris = 0;
    vu->cr = 0x300u;
    vu->ibrd = 0;
    vu->fbrd = 0;
    vu->lcr_h = 0;
    vu->ifls = 0x12u;
    vu->dmacr = 0;
    vu->flush_at = 0;
    vuart_unlock(vu, flags);
}

void vuart_rx_push(struct vuart *vu, char c)
{
    u64 t_enter = virtio_lat_now();
    u64 t_lock, t_unlock, flags;
    u32 h, n;
    bool full = false;

    flags = vuart_lock(vu);
    t_lock = virtio_lat_now();
    h = vu->rx_h;
    n = (h + 1) % VUART_RX_SIZE;
    if (n != vu->rx_t) {
        vu->rx[h] = c;
        __atomic_store_n(&vu->rx_h, n, __ATOMIC_RELEASE);
        __atomic_store_n(&vu->ris, vu->ris | IRQ_RX, __ATOMIC_RELEASE);
    } else {
        full = true;
    }
    t_unlock = virtio_lat_now();
    vuart_unlock(vu, flags);
    virtio_lat_record_phase(&vuart_lat, VIRTIO_LAT_LOCK_HOLD, t_unlock - t_lock);
    virtio_lat_record_phase(&vuart_lat, VIRTIO_LAT_IRQ_OFF, t_unlock - t_lock);
    virtio_lat_record_outcome(&vuart_lat, full ? VIRTIO_IO_BUSY : VIRTIO_IO_OK,
                              virtio_lat_now() - t_enter, 0, 0, 0);
}

bool vuart_rx_has_data(const struct vuart *vu)
{
    return __atomic_load_n(&vu->rx_h, __ATOMIC_ACQUIRE) !=
           __atomic_load_n(&vu->rx_t, __ATOMIC_ACQUIRE);
}

static u32 vuart_rx_pop(struct vuart *vu)
{
    u32 t = vu->rx_t;
    u32 c = (u32)(u8)vu->rx[t];

    __atomic_store_n(&vu->rx_t, (t + 1) % VUART_RX_SIZE, __ATOMIC_RELEASE);
    return c;
}

/* Snapshot TX bytes out under vu->lock, then emit under console_lock() outside it. */
static u32 vuart_tx_take_locked(struct vuart *vu, char *dst, bool *tagged_out)
{
    u32 i, len = vu->tx_len;

    if (len == 0) {
        *tagged_out = false;
        return 0;
    }
    if (len > VUART_TX_SIZE)
        len = VUART_TX_SIZE;
    for (i = 0; i < len; i++)
        dst[i] = vu->tx[i];
    *tagged_out = vu->tx_tagged;
    vu->tx_len = 0;
    return len;
}

static void vuart_tx_emit_snapshot(const char *buf, u32 len,
                                   bool tagged, u32 vmid)
{
    u64 t0;
    u32 i;

    if (len == 0)
        return;
    t0 = virtio_lat_now();
    console_lock();
    if (tagged) {
        console_puts("[vm");
        util_putdec(vmid);
        console_puts("] ");
    }
    for (i = 0; i < len; i++)
        console_putc(buf[i]);
    if (tagged && buf[len - 1] != '\n')
        console_putc('\n');
    console_unlock();
    virtio_lat_record_phase(&vuart_lat, VIRTIO_LAT_LOG_OUT,
                            virtio_lat_now() - t0);
}

u64 vuart_mmio_read(struct vuart *vu, u64 off)
{
    switch (off) {
    case UART_DR: {
        u64 v, flags, t_lock, t_unlock;

        flags = vuart_lock(vu);
        t_lock = virtio_lat_now();
        v = (vu->rx_h != vu->rx_t) ? vuart_rx_pop(vu) : 0UL;
        /* Keep RX pending while unread bytes remain. */
        __atomic_store_n(&vu->ris, (vu->rx_h != vu->rx_t) ? IRQ_RX : 0u,
                         __ATOMIC_RELEASE);
        t_unlock = virtio_lat_now();
        vuart_unlock(vu, flags);
        virtio_lat_record_phase(&vuart_lat, VIRTIO_LAT_LOCK_HOLD,
                                t_unlock - t_lock);
        virtio_lat_record_phase(&vuart_lat, VIRTIO_LAT_IRQ_OFF,
                                t_unlock - t_lock);
        return v;
    }
    case UART_IMSC:
        return __atomic_load_n(&vu->imsc, __ATOMIC_ACQUIRE);
    case UART_RIS:
        return __atomic_load_n(&vu->ris, __ATOMIC_ACQUIRE);
    case UART_MIS:
        return __atomic_load_n(&vu->ris, __ATOMIC_ACQUIRE) &
               __atomic_load_n(&vu->imsc, __ATOMIC_ACQUIRE);
    case UART_CR:
        return __atomic_load_n(&vu->cr, __ATOMIC_ACQUIRE);
    case UART_IBRD:
        return __atomic_load_n(&vu->ibrd, __ATOMIC_RELAXED);
    case UART_FBRD:
        return __atomic_load_n(&vu->fbrd, __ATOMIC_RELAXED);
    case UART_LCRH:
        return __atomic_load_n(&vu->lcr_h, __ATOMIC_RELAXED);
    case UART_IFLS:
        return __atomic_load_n(&vu->ifls, __ATOMIC_RELAXED);
    case UART_DMACR:
        return __atomic_load_n(&vu->dmacr, __ATOMIC_RELAXED);
    case UART_FR:
        return vuart_rx_has_data(vu) ? 0UL : FR_RXFE;
    case 0xFE0: return 0x11UL;         /* PL011 peripheral ID 0x00141011 */
    case 0xFE4: return 0x10UL;
    case 0xFE8: return 0x14UL;
    case 0xFEC: return 0x00UL;
    case 0xFF0: return 0x0DUL;
    case 0xFF4: return 0xF0UL;
    case 0xFF8: return 0x05UL;
    case 0xFFC: return 0xB1UL;
    default:
        return 0UL;
    }
}

void vuart_mmio_write(struct vuart *vu, u32 vmid, u64 off, u64 val, bool fg)
{
    char c = (char)val;
    char pre_buf[VUART_TX_SIZE];
    char out_buf[VUART_TX_SIZE];
    u32 pre_len = 0, out_len = 0;
    bool pre_tagged = false, out_tagged = false;
    u64 t_enter, t_lock, t_unlock, flags;

    switch (off) {
    case UART_IMSC:
        __atomic_store_n(&vu->imsc, (u32)val & IRQ_RX, __ATOMIC_RELEASE);
        return;
    case UART_ICR: {
        flags = vuart_lock(vu);
        t_lock = virtio_lat_now();
        u32 ris = vu->ris & ~((u32)val & IRQ_RX);

        /* Keep RX pending if unread bytes raced with ICR clear. */
        if (vu->rx_h != vu->rx_t)
            ris |= IRQ_RX;
        __atomic_store_n(&vu->ris, ris, __ATOMIC_RELEASE);
        t_unlock = virtio_lat_now();
        vuart_unlock(vu, flags);
        virtio_lat_record_phase(&vuart_lat, VIRTIO_LAT_LOCK_HOLD,
                                t_unlock - t_lock);
        virtio_lat_record_phase(&vuart_lat, VIRTIO_LAT_IRQ_OFF,
                                t_unlock - t_lock);
        return;
    }
    case UART_CR:
        flags = vuart_lock(vu);
        __atomic_store_n(&vu->cr, (u32)val, __ATOMIC_RELEASE);
        vuart_unlock(vu, flags);
        return;
    case UART_IBRD:
        __atomic_store_n(&vu->ibrd, (u32)val, __ATOMIC_RELAXED);
        return;
    case UART_FBRD:
        __atomic_store_n(&vu->fbrd, (u32)val, __ATOMIC_RELAXED);
        return;
    case UART_LCRH:
        __atomic_store_n(&vu->lcr_h, (u32)val, __ATOMIC_RELAXED);
        return;
    case UART_IFLS:
        __atomic_store_n(&vu->ifls, (u32)val, __ATOMIC_RELAXED);
        return;
    case UART_DMACR:
        __atomic_store_n(&vu->dmacr, (u32)val, __ATOMIC_RELAXED);
        return;
    case UART_DR:
        break;
    default:
        return;
    }

    t_enter = virtio_lat_now();
    flags = vuart_lock(vu);
    t_lock = virtio_lat_now();
    /* Early console writes may precede UART enable. */
    if ((vu->cr & CR_TXE) == 0u) {
        t_unlock = virtio_lat_now();
        vuart_unlock(vu, flags);
        virtio_lat_record_phase(&vuart_lat, VIRTIO_LAT_LOCK_HOLD,
                                t_unlock - t_lock);
        virtio_lat_record_phase(&vuart_lat, VIRTIO_LAT_IRQ_OFF,
                                t_unlock - t_lock);
        virtio_lat_record_outcome(&vuart_lat, VIRTIO_IO_OK,
                                  virtio_lat_now() - t_enter, vmid, 0, 0);
        return;
    }
    if (vu->tx_len >= VUART_TX_SIZE)
        pre_len = vuart_tx_take_locked(vu, pre_buf, &pre_tagged);
    if (fg)
        vu->tx_tagged = false;
    else if (vu->tx_len == 0)
        vu->tx_tagged = true;
    vu->tx[vu->tx_len++] = c;
    if (c == '\n' || vu->tx_len >= VUART_TX_SIZE)
        out_len = vuart_tx_take_locked(vu, out_buf, &out_tagged);
    t_unlock = virtio_lat_now();
    vuart_unlock(vu, flags);

    virtio_lat_record_phase(&vuart_lat, VIRTIO_LAT_LOCK_HOLD,
                            t_unlock - t_lock);
    virtio_lat_record_phase(&vuart_lat, VIRTIO_LAT_IRQ_OFF,
                            t_unlock - t_lock);
    vuart_tx_emit_snapshot(pre_buf, pre_len, pre_tagged, vmid);
    vuart_tx_emit_snapshot(out_buf, out_len, out_tagged, vmid);
    virtio_lat_record_outcome(&vuart_lat, VIRTIO_IO_OK,
                              virtio_lat_now() - t_enter, vmid, 0, 0);
}

void vuart_tx_flush(struct vuart *vu, u32 vmid)
{
    char buf[VUART_TX_SIZE];
    u32 len;
    bool tagged = false;
    u64 t_enter = virtio_lat_now();
    u64 flags, t_lock, t_unlock;

    flags = vuart_lock(vu);
    t_lock = virtio_lat_now();
    len = vuart_tx_take_locked(vu, buf, &tagged);
    t_unlock = virtio_lat_now();
    vuart_unlock(vu, flags);

    virtio_lat_record_phase(&vuart_lat, VIRTIO_LAT_LOCK_HOLD,
                            t_unlock - t_lock);
    virtio_lat_record_phase(&vuart_lat, VIRTIO_LAT_IRQ_OFF,
                            t_unlock - t_lock);
    vuart_tx_emit_snapshot(buf, len, tagged, vmid);
    virtio_lat_record_outcome(&vuart_lat, VIRTIO_IO_OK,
                              virtio_lat_now() - t_enter, vmid, 0, 0);
}

bool vuart_rx_irq_ready(const struct vuart *vu)
{
    u32 cr = __atomic_load_n(&vu->cr, __ATOMIC_ACQUIRE);
    u32 imsc = __atomic_load_n(&vu->imsc, __ATOMIC_ACQUIRE);
    u32 ris = __atomic_load_n(&vu->ris, __ATOMIC_ACQUIRE);

    return (cr & (CR_UARTEN | CR_RXE)) == (CR_UARTEN | CR_RXE) &&
           (imsc & ris & IRQ_RX) != 0u;
}
