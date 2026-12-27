#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
# Reproducible build/verify in the pinned toolchain container.
set -e
REPO="$(cd "$(dirname "$0")/.." && pwd)"
. "$REPO/scripts/env.sh"

ENGINE="${ESHINE_CONTAINER_ENGINE:-docker}"
IMAGE="${ESHINE_CONTAINER_IMAGE:-eshine-build:$(cat "$REPO/VERSION")}"
cmd="${1:-help}"
shift || true

build() {
    "$ENGINE" build -t "$IMAGE" -f "$REPO/docker/Dockerfile.build" \
        ${ESHINE_PROXY:+--build-arg http_proxy="$ESHINE_PROXY" \
                        --build-arg https_proxy="$ESHINE_PROXY"} "$REPO"
}

run_with_net() {
    local net="$1"
    shift
    mkdir -p "$ESHINE_WORK/home" "$ESHINE_WORK/tmp"
    # Attach stdin for interactive QEMU sessions only.
    local tty=()
    if [ -t 0 ]; then tty=(-i); fi
    if [ -t 0 ] && [ -t 1 ]; then tty=(-i -t); fi
    local -a proxy_env=()
    local var
    for var in ESHINE_PROXY ESHINE_FETCH_MIRROR ESHINE_FETCH_PROGRESS \
               http_proxy https_proxy HTTP_PROXY HTTPS_PROXY no_proxy NO_PROXY; do
        if [ -n "${!var:-}" ]; then
            proxy_env+=(-e "$var=${!var}")
        fi
    done
    "$ENGINE" run --rm --network "$net" \
        --user "$(id -u):$(id -g)" \
        ${tty[@]+"${tty[@]}"} \
        -v "$REPO:/src" -v "$ESHINE_WORK:/work" \
        -e ESHINE_WORK=/work -e HOME=/work/home -e TMPDIR=/work/tmp \
        ${proxy_env[@]+"${proxy_env[@]}"} \
        -w /src "$IMAGE" "$@"
}

run() {
    run_with_net "${ESHINE_CONTAINER_NETWORK:-none}" "$@"
}

bootstrap_in_container() {
    run_with_net "${ESHINE_BOOTSTRAP_NETWORK:-bridge}" bash -ec \
        'scripts/bootstrap.sh --fetch && make -j"$(nproc)" prepare-8c4g'
}

case "$cmd" in
    pull)
        image="${ESHINE_CONTAINER_IMAGE:-ghcr.io/eshine-os/eshine-build:latest}"
        "$ENGINE" pull "$image"
        printf 'ESHINE_CONTAINER_ENGINE=%q ESHINE_CONTAINER_IMAGE=%q scripts/container.sh run-lite\n' \
            "$ENGINE" "$image" ;;
    build) build ;;
    make) run make "$@" ;;
    shell) run bash ;;
    bootstrap) bootstrap_in_container ;;
    run-lite)
        run bash -ec 'export ESHINE_PROFILE=4c; make -j"$(nproc)" && make run-lite' ;;
    run)
        # Check and bootstrap inside the container so hosts without cross-gcc
        # or Linux build tools never fail; keep QEMU execution offline.
        if ! run bash -ec 'scripts/bootstrap.sh --check && test -s /work/linux/linux-6.6-rt15/arch/arm64/boot/Image' >/dev/null 2>&1; then
            echo "== work root incomplete; fetching & building both Linux guests inside container ==" >&2
            bootstrap_in_container || exit 1
        fi
        run make run ;;
    verify)
        # The verifier's own preflight decides which artifacts this run
        # needs; use selftest to prepare BusyBox on a clean work root.
        run make ESHINE_PROFILE=4c -B -j"$(nproc)"
        run make -j"$(nproc)" ESHINE_PROFILE=8c4g all
        run python3 tools/verify/gate_suite.py "$@" ;;
    selftest)
        build
        run_with_net "${ESHINE_BOOTSTRAP_NETWORK:-bridge}" make prepare-smoke
        run make -j"$(nproc)" verify-fast ;;
    help|*)
        cat <<EOF
usage: scripts/container.sh <command>
  pull                  fetch the prebuilt toolchain image and show how to run it
  build                 build the pinned toolchain image
  bootstrap             build both Linux kernels, musl and both initramfs images inside container
  make [args]           run make inside the container
  run-lite              instant QEMU boot (EL2 + VM0 RTOS + VM1, no Linux download)
  run                   full QEMU boot (auto-bootstraps both Linux guests)
  verify [--suite ...|--gates ...]  in-container build + verify (preflight-driven)
  selftest              build image, prepare BusyBox, run strict 4c smoke
  shell                 interactive shell in the container
environment: ESHINE_CONTAINER_ENGINE (docker/podman), ESHINE_WORK,
  ESHINE_CONTAINER_IMAGE, ESHINE_CONTAINER_NETWORK (default none),
  ESHINE_BOOTSTRAP_NETWORK (default bridge), ESHINE_PROXY, ESHINE_FETCH_MIRROR
EOF
        ;;
esac
