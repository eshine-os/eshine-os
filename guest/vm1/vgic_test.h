/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#ifndef VM1_VGIC_TEST_H
#define VM1_VGIC_TEST_H

void vgic_test_irq(unsigned int id);
void cmd_vgictest(void);
void cmd_vgicprio(void);
void cmd_vgicyield(void);
void cmd_vgicdrop(void);

#endif
