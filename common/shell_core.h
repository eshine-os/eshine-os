/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#ifndef ESHINE_SHELL_CORE_H
#define ESHINE_SHELL_CORE_H

struct shell_call {
    char *args;
    const char *usage;
};

typedef void shell_handler(struct shell_call);
typedef void shell_output(const char *);

enum shell_syntax {
    SHELL_WORDS,       /* Normalize separators and enforce argument limits. */
    SHELL_VERBATIM,    /* Skip initial separators only. */
    SHELL_EXACT,       /* Match the complete line. */
    SHELL_OPTIONAL,    /* Keep the optional leading space to distinguish an empty tail. */
    SHELL_REQUIRED,    /* Require a space, even for an empty tail. */
    SHELL_PREFIX,      /* Handler validates the entire suffix. */
};

struct shell_command {
    unsigned group;
    const char *name;
    unsigned char min_args, max_args;
    shell_handler *run;
    const char *text;
    enum shell_syntax syntax;
    const char *completion;
};

struct shell_table {
    const struct shell_command *commands;
    unsigned count;
    /* A null callback preserves literal input, including leading spaces. */
    _Bool (*separator)(char *);
    shell_output *unknown;
};

enum shell_result { SHELL_EMPTY, SHELL_UNKNOWN, SHELL_USAGE, SHELL_OK, SHELL_OVERFLOW };

const struct shell_command *shell_find(const struct shell_table *table, const char *name);
const char *shell_candidate(const struct shell_table *table, unsigned i);
void shell_list(const struct shell_table *table, const char *const labels[], shell_output *out);
enum shell_result shell_dispatch(const struct shell_table *table, char *line,
                                 unsigned capacity, shell_output *out);

#endif
