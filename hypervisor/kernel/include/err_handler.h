/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#pragma once
#include "kernel/include/types.h"
#include <stdbool.h>

struct vcpu;
enum err_class {
    ERR_UNDEF, ERR_MEM_S2, ERR_SYSREG, ERR_VWDG_TIMEOUT, ERR_SERROR,
    ERR_INTERNAL, ERR_SHUTDOWN, ERR_REBOOT, ERR_HOST_RESET,
    ERR_UNSUPPORTED_EXEC
};
enum err_action {
    ACTION_HALT_DEAD, ACTION_AUTO_REBOOT, ACTION_INJECT_ABORT
};

void err_self_service(struct vcpu *v) __attribute__((noreturn));
void err_guest_fatal(struct vcpu *v, enum err_class fault);
void err_guest_fault(struct vcpu *v, u64 esr);
void err_system(struct vcpu *v, bool reboot) __attribute__((noreturn));
bool err_timeout_locked(u32 id);
u64 err_drain_locked(u32 id, u64 reason);
void err_clear_budget_locked(u32 id);
