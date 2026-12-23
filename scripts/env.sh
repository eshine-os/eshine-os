#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
# Central host-independent environment. Source from bash/sh scripts:
#   . "$(dirname "$0")/env.sh"
# All external artifacts, build state, sockets, and logs live under
# ESHINE_WORK (default <repo>/.work). No $HOME or fixed /tmp paths.

REPO=$(cd "$(dirname "$0")/.." && pwd)
. "$REPO/scripts/lib/work-paths.sh"
