/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Julian Chu */
#include <assert.h>
#include "io/ring.h"

int main(void)
{
    u32 smmu = 0, its = 0;
    for (u32 i = 0; i < 400; i++) {
        u32 s = smmu_next(smmu), t = its_next(its);
        assert(!smmu_full(smmu, smmu) && !its_full(its, its));
        assert(smmu_full(smmu, (i + 64) % 128));
        assert(its_full(its, (i + 1) % 128 * 32));
        assert(io_progress(smmu, smmu, s) == IO_PENDING);
        assert(io_progress(its, its, t) == IO_PENDING);
        assert(io_progress(s | (1U << 24), smmu, s) == IO_ERROR);
        assert(io_progress(t | 1U, its, t) == IO_ERROR);
        assert(io_progress((i + 1) % 128, smmu, s) == IO_DONE);
        assert(io_progress((i + 1) % 128 * 32, its, t) == IO_DONE);
        smmu = s;
        its = t;
    }
    return 0;
}
