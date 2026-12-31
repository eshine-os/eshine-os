#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
# Populate the single work root (ESHINE_WORK) with external artifacts.
#
# Modes:
#   --adopt   copy artifacts from user-supplied legacy directories into
#             ESHINE_WORK (migration-only; no network, no baked-in paths)
#   --fetch   download pinned sources and build everything (network)
#   --all     adopt when legacy inputs are given, otherwise fetch
#   --check   verify outputs and recipe stamps without rebuilding (default)
#   --with-yocto  also adopt/fetch poky and the yocto build tree
set -euo pipefail
REPO="$(cd "$(dirname "$0")/.." && pwd)"
. "$REPO/scripts/env.sh"
. "$REPO/scripts/lib/fetch-artifact.sh"

MODE=check
WITH_YOCTO=0
LEGACY="${ESHINE_LEGACY_ROOT:-}"
LEGACY_MUSL="${ESHINE_LEGACY_MUSL_DIR:-}"
LEGACY_CJSON="${ESHINE_LEGACY_CJSON_DIR:-}"
LEGACY_ZLIB="${ESHINE_LEGACY_ZLIB_DIR:-}"

usage() {
    cat <<'EOF'
usage: scripts/bootstrap.sh [mode] [options]

modes:
  --adopt   copy legacy artifacts and baseline unstamped outputs (offline)
  --fetch   download pinned sources and build everything (network)
  --all     adopt if legacy inputs are given, otherwise fetch
  --check   verify outputs and recipe stamps without rebuilding (default)

options:
  --from DIR     legacy root containing eshine-linux/ (and optionally
                 poky/, eshine-yocto-build/)
  --musl DIR     legacy musl build directory
  --cjson DIR    legacy cJSON build directory
  --zlib DIR     legacy zlib build directory
  --with-yocto   also adopt/fetch poky and the Yocto build tree

env equivalents: ESHINE_LEGACY_ROOT, ESHINE_LEGACY_MUSL_DIR,
  ESHINE_LEGACY_CJSON_DIR, ESHINE_LEGACY_ZLIB_DIR
EOF
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --adopt|--fetch|--all|--check) MODE="${1#--}"; shift ;;
        --from)
            [ "$#" -ge 2 ] || { usage >&2; exit 2; }
            LEGACY="$2"; shift 2 ;;
        --musl)
            [ "$#" -ge 2 ] || { usage >&2; exit 2; }
            LEGACY_MUSL="$2"; shift 2 ;;
        --cjson)
            [ "$#" -ge 2 ] || { usage >&2; exit 2; }
            LEGACY_CJSON="$2"; shift 2 ;;
        --zlib)
            [ "$#" -ge 2 ] || { usage >&2; exit 2; }
            LEGACY_ZLIB="$2"; shift 2 ;;
        --with-yocto) WITH_YOCTO=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "unknown argument: $1" >&2; usage >&2; exit 2 ;;
    esac
done

sha_of() {  # sha_of <artifact-key>
    artifact_field "$1" sha256
}

url_of() {
    artifact_field "$1" url
}

check_sha() {  # check_sha <artifact-key> <file>
    artifact_verify_sha "$1" "$2"
}

cp_n() {  # cp_n <src> <dst>; no-clobber across coreutils versions
    cp --update=none "$1" "$2" 2>/dev/null || cp -n "$1" "$2"
}

copy_tree() {  # copy_tree <src> <dst>; hardlink when possible, never clobber
    [ -d "$1" ] || return 0
    mkdir -p "$2"
    cp -al --update=none "$1"/. "$2"/ 2>/dev/null || \
        cp -a --update=none "$1"/. "$2"/ 2>/dev/null || \
        cp -a "$1"/. "$2"/
}

download() {  # download <key> <dst>
    fetch_artifact "$1" "$2"
}

adopting=0
adopt() {
    adopting=1
    echo "== adopt: legacy artifacts -> $ESHINE_WORK =="
    if [ -z "$LEGACY$LEGACY_MUSL$LEGACY_CJSON$LEGACY_ZLIB" ]; then
        echo "adopt: no legacy inputs; pass --from/--musl/--cjson/--zlib" >&2
        exit 2
    fi
    if [ -n "$LEGACY" ] && [ -d "$LEGACY/eshine-linux" ]; then
        for f in linux-6.6.tar.xz "$(artifact_field busybox archive)"; do
            [ -f "$LEGACY/eshine-linux/$f" ] && \
                cp_n "$LEGACY/eshine-linux/$f" "$ESHINE_DOWNLOAD_DIR/$f"
        done
        copy_tree "$LEGACY/eshine-linux/linux-6.6" \
                  "$ESHINE_LINUX_DIR/linux-6.6"
        if [ -f "$LEGACY/eshine-linux/linux-6.6/arch/arm64/boot/Image" ]; then
            mkdir -p "$ESHINE_LINUX_DIR/linux-6.6/arch/arm64/boot"
            cp_n "$LEGACY/eshine-linux/linux-6.6/arch/arm64/boot/Image" \
                 "$ESHINE_LINUX_DIR/linux-6.6/arch/arm64/boot/Image"
        fi
        [ -f "$LEGACY/eshine-linux/initramfs.cpio" ] && \
            cp_n "$LEGACY/eshine-linux/initramfs.cpio" \
                 "$ESHINE_LINUX_DIR/initramfs.cpio"
    fi
    [ -n "$LEGACY_MUSL" ] && copy_tree "$LEGACY_MUSL" "$ESHINE_MUSL_DIR"
    [ -n "$LEGACY_CJSON" ] && copy_tree "$LEGACY_CJSON" "$ESHINE_CJSON_DIR"
    [ -n "$LEGACY_ZLIB" ] && copy_tree "$LEGACY_ZLIB" "$ESHINE_ZLIB_DIR"
    if [ "$WITH_YOCTO" = 1 ]; then
        if [ -n "$LEGACY" ]; then
            copy_tree "$LEGACY/poky" "$ESHINE_POKY_DIR"
            copy_tree "$LEGACY/eshine-yocto-build" "$ESHINE_YOCTO_BUILD"
        else
            echo "skip yocto adopt: --from is not set" >&2
        fi
    fi
}

manifest_files=("$REPO/tools/artifacts.json" "$REPO/3rd/manifest.yaml")
linux_inputs=("${manifest_files[@]}" "$REPO/scripts/build/build-linux.sh")
musl_inputs=("${manifest_files[@]}" "$REPO/tools/deps/bundled.py" "$REPO"/3rd/musl-*.tar.gz "$REPO/tools/deps/build-musl.sh")
cjson_inputs=("$REPO"/3rd/cjson-*.tar.gz "${musl_inputs[@]}" "$REPO/tools/deps/build-cjson.sh")
zlib_inputs=("$REPO"/3rd/zlib-*.tar.gz "${musl_inputs[@]}" "$REPO/tools/deps/build-zlib.sh")
busybox_inputs=("${musl_inputs[@]}" "$REPO/tools/deps/build-busybox.sh")

stamp_of() {  # stamp_of <file...>
    sha256sum "$@" | sha256sum | awk '{print $1}'
}

# A recipe stamp covers inputs. Check the installed files separately,
# including headers consumed by make demos after an incremental restore.
recipe_outputs() {
    local file
    case "$1" in
        linux)   set -- "$ESHINE_LINUX_IMAGE" ;;
        musl)    set -- "$ESHINE_MUSL_DIR/inst"/{bin/musl-gcc,lib/musl-gcc.specs,lib/libc.a,include/stdio.h} ;;
        cjson)   set -- "$ESHINE_CJSON_DIR"/{libcjson.a,include/cJSON.h} ;;
        zlib)    set -- "$ESHINE_ZLIB_DIR"/{libz.a,include/zlib.h,include/zconf.h} ;;
        busybox) set -- "$ESHINE_BUSYBOX" ;;
        *) return 1 ;;
    esac
    for file; do
        [ -f "$file" ] && [ -s "$file" ] || { echo "MISSING: $file" >&2; return 1; }
    done
}

stamp_fresh() {  # stamp_fresh <name> <input...>
    local stamp_file="$ESHINE_WORK/stamps/$1.sha256" expected
    [ -f "$stamp_file" ] && recipe_outputs "$1" || return 1
    shift
    expected=$(stamp_of "$@") || return 1
    [ "$(cat "$stamp_file")" = "$expected" ]
}

stamp_write() {  # stamp_write <name> <input...>
    local stamp_file="$ESHINE_WORK/stamps/$1.sha256"
    recipe_outputs "$1" || return 1
    shift
    mkdir -p "$ESHINE_WORK/stamps"
    stamp_of "$@" > "$stamp_file"
    rm -f "${stamp_file%.sha256}.adopted"
}

fetch() {
    echo "== fetch: pinned sources -> $ESHINE_WORK =="
    download linux "$ESHINE_DOWNLOAD_DIR/linux-6.6.tar.xz"
    check_sha linux "$ESHINE_DOWNLOAD_DIR/linux-6.6.tar.xz"
    local bb_archive
    bb_archive=$(artifact_field busybox archive)
    download busybox "$ESHINE_DOWNLOAD_DIR/$bb_archive"
    check_sha busybox "$ESHINE_DOWNLOAD_DIR/$bb_archive"
    if stamp_fresh linux "${linux_inputs[@]}"; then
        echo "skip (fresh): linux"
    else
        if [ ! -d "$ESHINE_LINUX_DIR/linux-6.6" ]; then
            tar -C "$ESHINE_LINUX_DIR" -xf \
                "$ESHINE_DOWNLOAD_DIR/linux-6.6.tar.xz"
        fi
        "$REPO/scripts/build/build-linux.sh"
        stamp_write linux "${linux_inputs[@]}"
    fi
    if stamp_fresh musl "${musl_inputs[@]}"; then
        echo "skip (fresh): musl"
    else
        "$REPO/tools/deps/build-musl.sh"
        stamp_write musl "${musl_inputs[@]}"
    fi
    if stamp_fresh cjson "${cjson_inputs[@]}"; then
        echo "skip (fresh): cjson"
    else
        "$REPO/tools/deps/build-cjson.sh"
        stamp_write cjson "${cjson_inputs[@]}"
    fi
    if stamp_fresh zlib "${zlib_inputs[@]}"; then
        echo "skip (fresh): zlib"
    else
        "$REPO/tools/deps/build-zlib.sh"
        stamp_write zlib "${zlib_inputs[@]}"
    fi
    if stamp_fresh busybox "${busybox_inputs[@]}"; then
        echo "skip (fresh): busybox"
    else
        "$REPO/tools/deps/build-busybox.sh"
        stamp_write busybox "${busybox_inputs[@]}"
    fi
    make -C "$REPO" udp-demo
    "$REPO/scripts/build/build-initramfs.sh"
    if [ "$WITH_YOCTO" = 1 ]; then
        "$REPO/scripts/build/setup-yocto.sh"
    fi
}

check_recipe() {
    local name=$1 base="$ESHINE_WORK/stamps/$1" expected
    shift
    if [ -e "$base.sha256" ]; then
        if stamp_fresh "$name" "$@"; then
            echo "ok: $name"
            return 0
        fi
    else
        recipe_outputs "$name" || return 1
        # Only explicit migration may establish a baseline. Never use it
        # to skip an actual build in --fetch, or mask a stale build stamp.
        expected=$(stamp_of "$@") || return 1
        if [ -f "$base.adopted" ]; then
            if [ "$(cat "$base.adopted")" = "$expected" ]; then
                echo "ok (adopted): $name"
                return 0
            fi
        elif [ "$adopting" = 1 ]; then
            mkdir -p "$ESHINE_WORK/stamps" || return 1
            echo "$expected" > "$base.adopted" || return 1
            echo "adopted: $name"
            return 0
        else
            echo "MISSING: $base.sha256" >&2
            return 1
        fi
    fi
    echo "STALE: $name recipe changed" >&2
    return 1
}

check() {
    local rc=0 f
    check_recipe linux "${linux_inputs[@]}" || rc=1
    check_recipe musl "${musl_inputs[@]}" || rc=1
    check_recipe cjson "${cjson_inputs[@]}" || rc=1
    check_recipe zlib "${zlib_inputs[@]}" || rc=1
    check_recipe busybox "${busybox_inputs[@]}" || rc=1
    if [ ! -f "$ESHINE_INITRAMFS" ]; then
        echo "MISSING: $ESHINE_INITRAMFS" >&2
        rc=1
    else
        echo "ok: $ESHINE_INITRAMFS"
        python3 "$REPO/tools/image/check_initramfs.py" "$ESHINE_INITRAMFS" \
            --udp --fresh || rc=1
        for f in "$REPO/scripts/build/build-initramfs.sh" "$REPO/tools/image/mkinitcpio.py" \
                 "$REPO/tools/image/cpio_newc.py" "$REPO/userland/demos/ramfs-udpdemo.c" \
                 "$REPO/userland/linker.lds"; do
            if [ "$f" -nt "$ESHINE_INITRAMFS" ]; then
                echo "STALE: initramfs predates $f" >&2
                rc=1
            fi
        done
    fi
    if [ "$WITH_YOCTO" = 1 ] && [ ! -d "$ESHINE_POKY_DIR/bitbake" ]; then
        echo "MISSING: $ESHINE_POKY_DIR/bitbake (yocto)" >&2; rc=1
    fi
    [ "$rc" = 0 ] && echo "work root ready: $ESHINE_WORK"
    return "$rc"
}

case "$MODE" in
    adopt) adopt; check ;;
    fetch) fetch; check ;;
    all)
        if [ -n "$LEGACY$LEGACY_MUSL$LEGACY_CJSON$LEGACY_ZLIB" ]; then
            adopt
        else
            fetch
        fi
        check ;;
    check) check ;;
esac
