/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_OBS_H
#define ESHINE_OBS_H

#include <stdbool.h>
#include "kernel/include/types.h"

void obs_cpu_init(u32 cpu);
void obs_vcpu_reset_vm(u32 id);
void obs_vcpu_mark_ready(u32 id, u32 vi, bool wakeup);
void obs_vcpu_park(u32 id, u32 vi);
void obs_enter_guest(u32 cpu, u32 id, u32 vi);
void obs_leave_guest(u32 cpu, u32 id, u32 vi);
void obs_enter_idle(u32 cpu);
void obs_leave_idle(u32 cpu);
void obs_count_tlbi_switch(u32 cpu);
void obs_count_tlbi_flush(void);
void obs_count_wakeup_sent(u32 cpu);
void obs_count_budget_exhausted(u32 id);
void obs_dump(void);

#endif /* ESHINE_OBS_H */
