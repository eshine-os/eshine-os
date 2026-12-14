/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_ELOG_H
#define ESHINE_ELOG_H

void elog_logdemo(void);
void elog_loglevel_args(const char *args);
void elog_logmods(void);
void elog_logdump(void);
unsigned int elog_mod_count(void);

#endif /* ESHINE_ELOG_H */
