#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
# Enable the repository's commit-msg hook and Linux-style commit template.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
chmod +x "$ROOT/.githooks/commit-msg" "$ROOT/scripts/checks/check-commit-msg.py"
git -C "$ROOT" config core.hooksPath .githooks
git -C "$ROOT" config commit.template .gitmessage
echo "hooks installed: core.hooksPath=.githooks"
echo "template set: commit.template=.gitmessage"
echo "test: python3 scripts/checks/check-commit-msg.py --file .git/COMMIT_EDITMSG"
