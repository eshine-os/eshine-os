/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */
#include <unistd.h>
#include <sys/syscall.h>

int main(void)
{
    static const char mark[] = "ESHINE40-INIT\n";
    static const char ok[] = "initmark: wrote /tmp/init40\n";
    static const char bad[] = "initmark: create failed\n";
    long fd = syscall(554, "/tmp/init40");

    if (fd < 0) {
        write(1, bad, sizeof(bad) - 1);
        return 1;
    }
    syscall(553, fd, mark, sizeof(mark) - 1);
    syscall(57, fd);
    write(1, ok, sizeof(ok) - 1);
    return 0;
}
