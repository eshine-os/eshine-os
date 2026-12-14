/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include "drivers/include/vuart.h"
#include "kernel/include/console.h"
#include "kernel/include/util.h"

#define UART_DR   0x00UL
#define UART_FR   0x18UL
#define UART_IBRD 0x24UL
#define UART_FBRD 0x28UL
#define UART_LCRH 0x2CUL
#define UART_CR   0x30UL
#define UART_IFLS 0x34UL
#define UART_IMSC 0x38UL
#define UART_RIS  0x3CUL
#define UART_MIS  0x40UL
#define UART_ICR  0x44UL
#define UART_DMACR 0x48UL
#define FR_RXFE   (1u << 4)
#define FR_TXFF   (1u << 5)
#define IRQ_RX    (1u << 4)
#define CR_UARTEN 0x001u
#define CR_TXE    0x100u
#define CR_RXE    0x200u

void vuart_init(struct vuart *vu)
{
    console_lock();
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
    console_unlock();
}

void vuart_rx_push(struct vuart *vu, char c)
{
    u32 n;

    console_lock();
    n = (vu->rx_h + 1) % VUART_RX_SIZE;
    if (n != vu->rx_t) {
        vu->rx[vu->rx_h] = c;
        vu->rx_h = n;
        vu->ris |= IRQ_RX;
    }
    console_unlock();
}

bool vuart_rx_has_data(const struct vuart *vu)
{
    return vu->rx_h != vu->rx_t;
}

static u32 vuart_rx_pop(struct vuart *vu)
{
    u32 c = (u32)(u8)vu->rx[vu->rx_t];

    vu->rx_t = (vu->rx_t + 1) % VUART_RX_SIZE;
    return c;
}

static void vuart_tx_emit(struct vuart *vu, u32 vmid)
{
    u32 i;

    if (vu->tx_len == 0)
        return;
    console_lock();
    if (vu->tx_tagged) {
        console_puts("[vm");
        util_putdec(vmid);
        console_puts("] ");
    }
    for (i = 0; i < vu->tx_len; i++)
        console_putc(vu->tx[i]);
    vu->tx_len = 0;
    console_unlock();
}

u64 vuart_mmio_read(struct vuart *vu, u64 off)
{
    switch (off) {
    case UART_DR: {
        u64 v;

        console_lock();
        v = vuart_rx_has_data(vu) ? vuart_rx_pop(vu) : 0UL;
        /* Keep RX pending while unread bytes remain. */
        vu->ris = vuart_rx_has_data(vu) ? IRQ_RX : 0u;
        console_unlock();
        return v;
    }
    case UART_IMSC:
        return vu->imsc;
    case UART_RIS:
        return vu->ris;
    case UART_MIS:
        return vu->ris & vu->imsc;
    case UART_CR:
        return vu->cr;
    case UART_IBRD:
        return vu->ibrd;
    case UART_FBRD:
        return vu->fbrd;
    case UART_LCRH:
        return vu->lcr_h;
    case UART_IFLS:
        return vu->ifls;
    case UART_DMACR:
        return vu->dmacr;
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

    if (off == UART_IMSC) {
        vu->imsc = (u32)val & IRQ_RX;
        return;
    }
    if (off == UART_ICR) {
        vu->ris &= ~((u32)val & IRQ_RX);
        return;
    }
    if (off == UART_CR) {
        vu->cr = (u32)val;
        return;
    }
    if (off == UART_IBRD) {
        vu->ibrd = (u32)val;
        return;
    }
    if (off == UART_FBRD) {
        vu->fbrd = (u32)val;
        return;
    }
    if (off == UART_LCRH) {
        vu->lcr_h = (u32)val;
        return;
    }
    if (off == UART_IFLS) {
        vu->ifls = (u32)val;
        return;
    }
    if (off == UART_DMACR) {
        vu->dmacr = (u32)val;
        return;
    }
    if (off != UART_DR)
        return;
    /* Early console writes may precede UART enable. */
    if ((vu->cr & CR_TXE) == 0u)
        return;
    if (fg) {
        console_lock();
        vu->tx_tagged = false;
        vu->tx[vu->tx_len++] = c;
        console_unlock();
        if (c == '\n' || vu->tx_len == VUART_TX_SIZE)
            vuart_tx_emit(vu, vmid);
        return;
    }
    console_lock();
    if (vu->tx_len == 0)
        vu->tx_tagged = true;
    vu->tx[vu->tx_len++] = c;
    if (c == '\n' || vu->tx_len == VUART_TX_SIZE) {
        console_unlock();
        vuart_tx_emit(vu, vmid);
        return;
    }
    console_unlock();
}

void vuart_tx_flush(struct vuart *vu, u32 vmid)
{
    vuart_tx_emit(vu, vmid);
}

bool vuart_rx_irq_ready(const struct vuart *vu)
{
    return (vu->cr & (CR_UARTEN | CR_RXE)) == (CR_UARTEN | CR_RXE) &&
           (vu->imsc & vu->ris & IRQ_RX) != 0u;
}
