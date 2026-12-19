/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#pragma once
#include "kernel/include/types.h"
#include <stdbool.h>

extern char __reboot_page[];
void reboot_record_save(u32 id, u32 reason, u32 count);
void reboot_record_dump(void);
