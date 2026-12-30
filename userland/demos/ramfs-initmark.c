/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include <unistd.h>
#include "rt_tool_abi.h"

int main(void)
{
    static const char mark[] = "ESHINE40-INIT\n";
    static const char ok[] = "initmark: wrote /tmp/init40\n";
    static const char bad[] = "initmark: create failed\n";
    long fd = syscall(ES_NR_fdcreate, "/tmp/init40");

    if (fd < 0) {
        write(1, bad, sizeof(bad) - 1);
        return 1;
    }
    long n = syscall(ES_NR_fdwrite, fd, mark, sizeof(mark) - 1);
    if (close(fd) || n != sizeof(mark) - 1) {
        static const char error[] = "initmark: write or close failed\n";

        write(1, error, sizeof(error) - 1);
        return 1;
    }
    write(1, ok, sizeof(ok) - 1);
    return 0;
}
