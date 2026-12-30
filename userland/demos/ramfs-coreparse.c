/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 Julian Chu */

#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>

#include "rt_core_abi.h"

/* Linux AArch64 register order. */
struct gregset {
    unsigned long long regs[31];
    unsigned long long sp, pc, pstate;
};

struct prstatus {
    unsigned int si_signo, si_code, si_errno;
    unsigned short cursig;
    unsigned short pad0;
    unsigned long long pending, held;
    unsigned int pid, ppid, pgrp, sid;
    unsigned long long utime[2], stime[2], cutime[2], cstime[2];
    struct gregset g;
    unsigned int fpvalid, pad1;
};

struct eshine_ext {
    unsigned int code, tick;
    unsigned long long esr, elr, far;
    unsigned int nframes, pad2;
    unsigned long long frame_pc[RT_CRASH_UWALK];
};

static unsigned int rd16(const unsigned char *p)
{
    return (unsigned int)p[0] | ((unsigned int)p[1] << 8);
}

static unsigned int rd32(const unsigned char *p)
{
    return rd16(p) | (rd16(p + 2) << 16);
}

static unsigned long long rd64(const unsigned char *p)
{
    return (unsigned long long)rd32(p) |
           ((unsigned long long)rd32(p + 4) << 32);
}

int main(int argc, char **argv)
{
    static unsigned char buf[RT_CORE_BYTES + 1];
    unsigned long long total = 0;
    unsigned int i;
    int fd;

    if (argc < 2) {
        printf("usage: %s <core-path>\n", argv[0]);
        return 2;
    }
    fd = open(argv[1], O_RDONLY);
    if (fd < 0) {
        printf("coredump: open %s failed\n", argv[1]);
        return 1;
    }
    for (;;) {
        long n = read(fd, buf + total, sizeof(buf) - total);

        if (n < 0) {
            printf("coredump: read failed\n");
            close(fd);
            return 1;
        }
        if (n == 0)
            break;
        total += (unsigned long long)n;
        if (total >= sizeof(buf))
            break;
    }
    close(fd);

    if (total < 64 + 56) {
        printf("coredump: too small (%llu bytes)\n", total);
        return 1;
    }
    if (buf[0] != 0x7f || buf[1] != 'E' || buf[2] != 'L' || buf[3] != 'F' ||
        buf[4] != 2 || buf[5] != 1) {
        printf("coredump: bad elf magic/class/data\n");
        return 1;
    }
    if (rd16(buf + 16) != 4 || rd16(buf + 18) != 183) {
        printf("coredump: not ET_CORE/EM_AARCH64\n");
        return 1;
    }
    unsigned int count = rd16(buf + 56);
    const unsigned char *ph = buf + 64;
    unsigned int pos = 176;
    unsigned int threads = 0, aux = 0, ext = 0, ids[RT_CORE_THREADS];
    struct eshine_ext ex = {0};
    unsigned long long sp = 0;

    _Static_assert(sizeof(struct prstatus) == 392, "AArch64 prstatus");
    if (total >= sizeof(buf) || total < pos || buf[6] != 1 ||
        rd32(buf + 20) != 1 || rd64(buf + 24) || rd64(buf + 32) != 64 ||
        rd16(buf + 52) != 64 || rd16(buf + 54) != 56 ||
        (count != 1 && count != 2) || rd32(ph) != 4 || rd32(ph + 4) ||
        rd64(ph + 8) != pos || rd64(ph + 16) || rd64(ph + 24) ||
        rd64(ph + 32) > total - pos || rd64(ph + 40) || rd64(ph + 48) != 4)
        goto bad;
    unsigned int end = pos + rd64(ph + 32);
    while (pos < end) {
        const unsigned char *n = buf + pos;
        struct prstatus pr;

        if (end - pos < 20 || rd32(n) != 5 || memcmp(n + 12, "CORE", 5))
            goto bad;
        unsigned int size = rd32(n + 4), type = rd32(n + 8);
        pos += 20;
        if (size > end - pos)
            goto bad;
        if (type == CE_NT_PRSTATUS && size == sizeof(pr) && threads < RT_CORE_THREADS) {
            memcpy(&pr, buf + pos, sizeof(pr));
            for (i = 0; i < threads; i++)
                if (ids[i] == pr.pid)
                    goto bad;
            if (!pr.pid)
                goto bad;
            if (!threads)
                sp = pr.g.sp;
            ids[threads++] = pr.pid;
            printf("coredump: pid=%u cursig=%u pc=0x%llx sp=0x%llx\n",
                   pr.pid, (unsigned)pr.cursig, pr.g.pc, pr.g.sp);
        } else if (type == 6 && size == 32 && !aux &&
                   rd64(buf + pos) == 6 && rd64(buf + pos + 8) == 4096 &&
                   !rd64(buf + pos + 16) && !rd64(buf + pos + 24)) {
            aux = 1;
        } else if (type == CE_NT_ESHINE && size == sizeof(ex) && !ext) {
            memcpy(&ex, buf + pos, sizeof(ex));
            ext = 1;
        } else {
            goto bad;
        }
        pos += size;
    }
    if (!threads || !aux || !ext || ex.nframes > RT_CRASH_UWALK)
        goto bad;
    if (count == 2) {
        ph += 56;
        if (rd32(ph) != 1 || rd32(ph + 4) != 4 || rd64(ph + 8) != end ||
            rd64(ph + 16) != sp || rd64(ph + 24) || total == end ||
            rd64(ph + 32) != total - end || rd64(ph + 40) != total - end ||
            rd64(ph + 48) != 1 || total - end > RT_CORE_STACK ||
            total - end > 4096 - (sp & 4095))
            goto bad;
    } else if (total != end) {
        goto bad;
    }
    printf("coredump: threads=%u auxv=4096 loads=%u\n", threads, count - 1);
    printf("coredump: esr=0x%llx elr=0x%llx far=0x%llx tick=%u\n",
           ex.esr, ex.elr, ex.far, ex.tick);
    printf("coredump: frames=%u", ex.nframes);
    for (i = 0; i < ex.nframes; i++)
        printf(" 0x%llx", ex.frame_pc[i]);
    printf("\n");
    return 0;
bad:
    puts("coredump: invalid ELF64 core");
    return 1;
}
