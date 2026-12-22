/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#ifndef GUEST_LIFECYCLE_H
#define GUEST_LIFECYCLE_H

/* HVC #6: x0 = operation, x1 = own VMID. Returns ~0 on denial. */
#define VM_SELF_SHUTDOWN 1UL
#define VM_SELF_PAUSE    2UL
#define VM_SELF_REBOOT   3UL
#define VM_SELF_FEED     4UL

#endif /* GUEST_LIFECYCLE_H */
