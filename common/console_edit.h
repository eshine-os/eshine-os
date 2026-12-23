/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#ifndef CONSOLE_EDIT_H
#define CONSOLE_EDIT_H

/* Each shell supplies EDIT_CAP and owns its state in its own address space. */
#define EDIT_HISTORY 16

struct console_edit {
    char line[EDIT_CAP], draft[EDIT_CAP], history[EDIT_HISTORY][EDIT_CAP];
    unsigned len, next, count, back;
    enum { ED_TEXT, ED_ESC, ED_CSI, ED_SKIP } escape;
    bool overflow;
};

typedef void edit_output(const char *);
typedef const char *edit_candidate(const char *line, unsigned word, unsigned index);

static unsigned edit_copy(char *dst, const char *src)
{
    unsigned i = 0;

    while (src[i]) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = 0;
    return i;
}

static void edit_reset(struct console_edit *e)
{
    e->len = e->back = 0;
    e->line[0] = 0;
    e->escape = ED_TEXT;
    e->overflow = false;
}

static void edit_recall(struct console_edit *e, bool older, const char *prompt,
                        edit_output *out)
{
    if (older) {
        if (e->back == e->count)
            return;
        if (!e->back)
            edit_copy(e->draft, e->line);
        e->back++;
    } else {
        if (!e->back)
            return;
        e->back--;
    }
    unsigned slot = (e->next + EDIT_HISTORY - e->back) % EDIT_HISTORY;

    e->len = edit_copy(e->line, e->back ? e->history[slot] : e->draft);
    out("\r");
    out(prompt);
    out(e->line);
    out("\033[K");
}

static void edit_complete(struct console_edit *e, const char *prompt,
                          edit_output *out, edit_candidate *candidate)
{
    unsigned word = e->len;
    const char *first = NULL;
    unsigned common = 0, matches = 0;

    while (word && e->line[word - 1] != ' ')
        word--;
    unsigned typed = e->len - word;
    for (unsigned pass = 0; pass < 2; pass++) {
        for (unsigned i = 0; ; i++) {
            const char *name = candidate(e->line, word, i);
            unsigned n = 0;

            if (!name)
                break;
            while (n < typed && name[n] == e->line[word + n])
                n++;
            if (n != typed)
                continue;
            if (pass) {
                out(name);
                out("  ");
            } else if (++matches == 1) {
                first = name;
                while (name[common])
                    common++;
            } else {
                while (n < common && name[n] == first[n])
                    n++;
                common = n;
            }
        }
        if (pass) {
            out("\n");
            out(prompt);
            out(e->line);
        } else if (common > typed && word + common < EDIT_CAP) {
            unsigned old = e->len;

            while (e->len < word + common) {
                e->line[e->len] = first[e->len - word];
                e->len++;
            }
            e->line[e->len] = 0;
            out(e->line + old);
            return;
        } else if (matches < 2) {
            return;
        } else {
            out("\n");
        }
    }
}

/* Save the original line before the shell tokenizes it in place. */
static bool edit_key(struct console_edit *e, char c, const char *prompt,
                     edit_output *out, edit_candidate *candidate)
{
    if (c == '\r' || c == '\n') {
        out("\n");
        if (e->overflow) {
            out("line too long, discarded\n");
            edit_reset(e);
            out(prompt);
            return false;
        }
        if (e->len) {
            edit_copy(e->history[e->next], e->line);
            e->next = (e->next + 1) % EDIT_HISTORY;
            if (e->count < EDIT_HISTORY)
                e->count++;
        }
        return true;
    }
    if (e->overflow)
        return false;
    if (c == 0x1b) {
        e->escape = ED_ESC;
    } else if (e->escape == ED_ESC) {
        e->escape = (c == '[' || c == 'O') ? ED_CSI : ED_TEXT;
    } else if (e->escape != ED_TEXT) {
        if (e->escape == ED_CSI && (c == 'A' || c == 'B'))
            edit_recall(e, c == 'A', prompt, out);
        e->escape = c >= 0x40 && c <= 0x7e ? ED_TEXT : ED_SKIP;
    } else if (c == '\t') {
        edit_complete(e, prompt, out, candidate);
    } else if (c == 0x7f || c == '\b') {
        if (e->len) {
            e->line[--e->len] = 0;
            out("\b \b");
        }
    } else if ((unsigned char)c >= ' ') {
        if (e->len == EDIT_CAP - 1) {
            e->overflow = true;
        } else {
            e->line[e->len++] = c;
            e->line[e->len] = 0;
            out(e->line + e->len - 1);
        }
    }
    return false;
}
#endif
