/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#pragma once
#include "kernel/include/types.h"
#include <stdbool.h>

bool vwdg_arm(u32 id);
bool vwdg_feed(u32 id);
bool vwdg_armed_locked(u32 id);
void vwdg_disarm_locked(u32 id);
void vwdg_poll(void);
void vwdg_dump(void);
