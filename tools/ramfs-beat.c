/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include <unistd.h>

int main(void)
{
    static const char m[] = "respawn beat\n";

    write(1, m, sizeof(m) - 1);
    return 42;
}
