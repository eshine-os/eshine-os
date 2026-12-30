# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
"""Nearest-rank percentiles for sorted, nonempty measurements."""


def rank(values, percentile):
    return values[(percentile * len(values) - 1) // 100]
