/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include "shell_core.h"

static const struct shell_command *lookup(const struct shell_table *table,
                                          const char *line, unsigned *offset)
{
    for (unsigned i = 0; i < table->count; i++) {
        const struct shell_command *cmd = &table->commands[i];
        unsigned n = 0;

        while (cmd->name[n] && cmd->name[n] == line[n])
            n++;
        if (cmd->name[n])
            continue;
        if (!offset) {
            if (!line[n])
                return cmd;
            continue;
        }
        switch (cmd->syntax) {
        case SHELL_OPTIONAL:
            if (line[n] && line[n] != ' ')
                continue;
            break;
        case SHELL_REQUIRED:
            if (line[n] != ' ')
                continue;
            n++;
            break;
        case SHELL_PREFIX:
            break;
        default:
            if (line[n])
                continue;
        }
        *offset = n;
        return cmd;
    }
    return 0;
}

const struct shell_command *shell_find(const struct shell_table *table, const char *name)
{
    return lookup(table, name, 0);
}

const char *shell_candidate(const struct shell_table *table, unsigned i)
{
    if (i >= table->count)
        return 0;
    const struct shell_command *cmd = &table->commands[i];

    return cmd->completion ? cmd->completion : cmd->name;
}

void shell_list(const struct shell_table *table, const char *const labels[], shell_output *out)
{
    for (unsigned i = 0; i < table->count; i++) {
        const struct shell_command *cmd = &table->commands[i];

        if (!i || cmd->group != table->commands[i - 1].group) {
            out("\n");
            out(labels[cmd->group]);
        }
        out("  ");
        out(cmd->name);
    }
}

enum shell_result shell_dispatch(const struct shell_table *table, char *line,
                                 unsigned capacity, shell_output *out)
{
    unsigned n = 0, offset;
    char *args = 0;

    while (n < capacity && line[n])
        n++;
    if (n == capacity)
        return SHELL_OVERFLOW;
    if (table->separator) {
        while (table->separator(line))
            line++;
        args = line;
        while (*args && !table->separator(args))
            args++;
        if (*args)
            *args++ = '\0';
        while (table->separator(args))
            args++;
    }
    if (!*line)
        return SHELL_EMPTY;
    const struct shell_command *cmd = lookup(table, line, &offset);

    if (!cmd) {
        table->unknown(line);
        return SHELL_UNKNOWN;
    }
    if (!args)
        args = line + offset;
    if (cmd->syntax == SHELL_WORDS) {
        unsigned argc = 0;
        char *end = args;

        for (char *p = args; *p; p++) {
            if (table->separator ? table->separator(p) : *p == ' ')
                continue;
            if (p == args || p[-1] == ' ')
                argc++;
            end = p + 1;
        }
        *end = '\0';
        if (argc < cmd->min_args || argc > cmd->max_args) {
            out(cmd->text);
            return SHELL_USAGE;
        }
    }
    cmd->run((struct shell_call){ args, cmd->text });
    return SHELL_OK;
}
