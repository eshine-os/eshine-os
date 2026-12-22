/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_PL011_REGS_H
#define ESHINE_PL011_REGS_H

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

#define LCRH_FEN      (1u << 6)
#define LCRH_WLEN_8N1 (3u << 5)

#endif
