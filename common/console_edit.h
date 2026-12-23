/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#ifndef CONSOLE_EDIT_H
#define CONSOLE_EDIT_H

/* Each shell supplies EDIT_CAP and owns its state in its own address space. */
#define EDIT_HISTORY 16

struct console_edit {
    char line[EDIT_CAP], draft[EDIT_CAP], history[EDIT_HISTORY][EDIT_CAP];
    unsigned len, pos, draft_pos, next, count, back;
    char parameter;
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
    e->len = e->pos = e->back = 0;
    e->line[0] = 0;
    e->escape = ED_TEXT;
    e->overflow = false;
}

/* Positions are byte offsets. Avoid splitting UTF-8 host input. */
static bool edit_continuation(char c)
{
    return ((unsigned char)c & 0xc0) == 0x80;
}

static unsigned edit_next(const struct console_edit *e, unsigned pos)
{
    if (pos < e->len) {
        pos++;
        while (pos < e->len && edit_continuation(e->line[pos]))
            pos++;
    }
    return pos;
}

static unsigned edit_prev(const struct console_edit *e)
{
    unsigned pos = e->pos;

    if (pos) {
        pos--;
        while (pos && edit_continuation(e->line[pos]))
            pos--;
    }
    return pos;
}

static void edit_move(struct console_edit *e, unsigned pos, edit_output *out)
{
    if (pos == e->pos)
        return;
    if (pos > e->pos) {
        char saved = e->line[pos];

        e->line[pos] = 0;
        out(e->line + e->pos);
        e->line[pos] = saved;
    } else {
        /* One CSI sequence even for a long jump back to Home. */
        char seq[16];
        unsigned i = sizeof(seq), n = 0;

        for (unsigned j = pos; j < e->pos; j++)
            if (!edit_continuation(e->line[j]))
                n++;
        seq[--i] = 0;
        seq[--i] = 'D';
        do {
            seq[--i] = '0' + n % 10;
            n /= 10;
        } while (n);
        seq[--i] = '[';
        seq[--i] = '\033';
        out(seq + i);
    }
    e->pos = pos;
}

static void edit_tail(struct console_edit *e, unsigned target, edit_output *out)
{
    out(e->line + e->pos);
    e->pos = e->len;
    edit_move(e, target, out);
}

static void edit_insert(struct console_edit *e, const char *text, unsigned n,
                        edit_output *out)
{
    if (n >= EDIT_CAP - e->len) {
        e->overflow = true;
        return;
    }
    for (unsigned i = e->len + 1; i > e->pos; i--)
        e->line[i - 1 + n] = e->line[i - 1];
    for (unsigned i = 0; i < n; i++)
        e->line[e->pos + i] = text[i];
    e->len += n;
    edit_tail(e, e->pos + n, out);
}

/* Remove [start, end) and leave the cursor at start. */
static void edit_erase(struct console_edit *e, unsigned start, unsigned end,
                       edit_output *out)
{
    if (start == end)
        return;
    edit_move(e, start, out);
    unsigned dst = e->pos;

    for (unsigned i = end; i <= e->len; i++)
        e->line[dst++] = e->line[i];
    e->len -= end - e->pos;
    out("\033[K");
    edit_tail(e, e->pos, out);
}

static void edit_recall(struct console_edit *e, bool older, const char *prompt,
                        edit_output *out)
{
    if (older) {
        if (e->back == e->count)
            return;
        if (!e->back) {
            edit_copy(e->draft, e->line);
            e->draft_pos = e->pos;
        }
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
    out("\033[K");
    e->pos = 0;
    edit_tail(e, e->back ? e->len : e->draft_pos, out);
}

static void edit_complete(struct console_edit *e, const char *prompt,
                          edit_output *out, edit_candidate *candidate)
{
    unsigned word = e->pos, end = e->pos;
    const char *first = NULL;
    unsigned common = 0, matches = 0;

    while (word && e->line[word - 1] != ' ')
        word--;
    while (end < e->len && e->line[end] != ' ')
        end++;
    unsigned typed = end - word;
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
        /* Some completions include a separator for the next argument. */
        if (!pass && common > typed && first[common - 1] == ' ' &&
            e->line[end] == ' ')
            common--;
        if (pass) {
            out("\n");
            out(prompt);
            unsigned pos = e->pos;

            e->pos = 0;
            edit_tail(e, pos, out);
        } else if (common > typed && common - typed < EDIT_CAP - e->len) {
            edit_move(e, end, out);
            edit_insert(e, first + typed, common - typed, out);
            return;
        } else if (matches < 2) {
            return;
        } else {
            out("\n");
        }
    }
}

static void edit_sequence(struct console_edit *e, char c, const char *prompt,
                          edit_output *out)
{
    if (c < 0x40 || c > 0x7e) {
        if (!e->parameter && c >= '1' && c <= '8')
            e->parameter = c;
        else
            e->escape = ED_SKIP;
        return;
    }
    bool skip = e->escape == ED_SKIP;

    e->escape = ED_TEXT;
    if (skip)
        return;
    if (e->parameter) {
        if (c != '~')
            return;
        c = e->parameter;
    }
    switch (c) {
    case 'A': case 'B':
        edit_recall(e, c == 'A', prompt, out);
        break;
    case 'C':
        edit_move(e, edit_next(e, e->pos), out);
        break;
    case 'D':
        edit_move(e, edit_prev(e), out);
        break;
    case 'H': case '1': case '7':
        edit_move(e, 0, out);
        break;
    case 'F': case '4': case '8':
        edit_move(e, e->len, out);
        break;
    case '3':
        edit_erase(e, e->pos, edit_next(e, e->pos), out);
        break;
    }
}

static unsigned edit_word_start(const struct console_edit *e)
{
    unsigned pos = e->pos;

    while (pos && e->line[pos - 1] == ' ')
        pos--;
    while (pos && e->line[pos - 1] != ' ')
        pos--;
    return pos;
}

#define EDIT_CTRL(key) ((key) & 0x1f)

static const char edit_help[] =
    "Left/Right move  Up/Down history  Tab complete  Backspace/Delete erase\n"
    "Ctrl+A or Home   Move to the start of the line\n"
    "Ctrl+E or End    Move to the end of the line\n"
    "Ctrl+U           Delete from the cursor back to the start\n"
    "Ctrl+K           Delete from the cursor to the end\n"
    "Ctrl+W           Delete the previous word\n"
    "Ctrl+C           Cancel input or interrupt a foreground command\n"
    "Ctrl+L           Clear the screen and redraw the line\n";

/* Save the original line before the shell tokenizes it in place. */
static bool edit_key(struct console_edit *e, char c, const char *prompt,
                     edit_output *out, edit_candidate *candidate)
{
    /* Cancellation also recovers from overflow or a partial escape. */
    if (c == EDIT_CTRL('C')) {
        edit_reset(e);
        out("^C\n");
        out(prompt);
        return false;
    }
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
        e->parameter = 0;
        e->escape = (c == '[' || c == 'O') ? ED_CSI : ED_TEXT;
    } else if (e->escape != ED_TEXT) {
        edit_sequence(e, c, prompt, out);
    } else if (c == EDIT_CTRL('A')) {
        edit_move(e, 0, out);
    } else if (c == EDIT_CTRL('E')) {
        edit_move(e, e->len, out);
    } else if (c == EDIT_CTRL('U')) {
        edit_erase(e, 0, e->pos, out);
    } else if (c == EDIT_CTRL('K')) {
        edit_erase(e, e->pos, e->len, out);
    } else if (c == EDIT_CTRL('W')) {
        edit_erase(e, edit_word_start(e), e->pos, out);
    } else if (c == EDIT_CTRL('L')) {
        unsigned pos = e->pos;

        out("\033[2J\033[H");
        out(prompt);
        e->pos = 0;
        edit_tail(e, pos, out);
    } else if (c == '\t') {
        edit_complete(e, prompt, out, candidate);
    } else if (c == 0x7f || c == '\b') {
        edit_erase(e, edit_prev(e), e->pos, out);
    } else if ((unsigned char)c >= ' ') {
        edit_insert(e, &c, 1, out);
    }
    return false;
}
#endif
