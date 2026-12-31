#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
# Exercise the real bootstrap dispatch with offline, recorded build steps.
set -euo pipefail
cd "$(dirname "$0")/../.."
work=${ESHINE_WORK:-$PWD/.work}
mkdir -p "$work/tmp"
tmp=$(mktemp -d "$(realpath "$work/tmp")/stamps-XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp"/{scripts/{build,lib},tools/{deps,image,ramfs/bin},3rd}
cp scripts/{bootstrap,env}.sh "$tmp/scripts/"
cp scripts/lib/work-paths.sh "$tmp/scripts/lib/"
cd "$tmp"
bootstrap() {
    env -i PATH="$PATH" ESHINE_WORK="$tmp/work" bash scripts/bootstrap.sh "$@"
}
reject() {
    if bootstrap "$@" >result 2>&1; then
        cat result
        exit 1
    fi
    cat result
}
printf 'artifact_field() { echo fixture; }\nfetch_artifact() { :; }\nartifact_verify_sha() { :; }\n' > scripts/lib/fetch-artifact.sh
printf 'udp-demo: ; @:\n' > Makefile
touch tools/deps/bundled.py 3rd/{musl,cjson,zlib}-fixture.tar.gz
touch tools/artifacts.json 3rd/manifest.yaml tools/image/check_initramfs.py
mkdir -p work/{linux/linux-6.6/arch/arm64/boot,musl-build/inst/lib,cjson-build,zlib-build}
fixture_files() { for file; do echo fixture > "$file"; done; }
fixture_files work/linux/linux-6.6/arch/arm64/boot/Image work/musl-build/inst/lib/musl-gcc.specs \
      work/cjson-build/libcjson.a work/zlib-build/libz.a tools/ramfs/bin/busybox
mkdir -p work/{cjson-build,zlib-build}/include work/musl-build/inst/{bin,include}
fixture_files work/cjson-build/include/cJSON.h work/zlib-build/include/{zlib,zconf}.h \
      work/musl-build/inst/{lib/libc.a,include/stdio.h,bin/musl-gcc}
for name in linux musl cjson zlib busybox; do
    script=tools/deps/build-$name.sh
    if [ "$name" = linux ]; then script=scripts/build/build-linux.sh; fi
    printf '#!/bin/bash\necho %s >> builds\n' "$name" > "$script"
    chmod +x "$script"
done
echo 'echo fixture > "$ESHINE_CJSON_DIR/include/cJSON.h"' >> tools/deps/build-cjson.sh
echo 'echo fixture > "$ESHINE_ZLIB_DIR/include/zconf.h"' >> tools/deps/build-zlib.sh
echo 'echo fixture > "$ESHINE_MUSL_DIR/inst/lib/libc.a"' >> tools/deps/build-musl.sh
printf '#!/bin/bash\ntouch "$ESHINE_INITRAMFS"\n' > scripts/build/build-initramfs.sh
chmod +x scripts/build/build-initramfs.sh
touch work/linux/initramfs.cpio
reject --check
grep -F 'busybox.sha256' result
mv work/zlib-build legacy-zlib
bootstrap --adopt --zlib legacy-zlib
bootstrap --check
echo '# changed' >> tools/deps/build-busybox.sh
reject --check
grep -F 'STALE: busybox' result

expect_builds() {
    : > builds
    bootstrap --fetch
    diff -u <(printf '%s\n' "$@" | sed '/^$/d') builds
}
expect_builds linux musl cjson zlib busybox
expect_builds
for name in linux cjson zlib busybox musl; do
    script=tools/deps/build-$name.sh
    if [ "$name" = linux ]; then script=scripts/build/build-linux.sh; fi
    echo '# changed' >> "$script"
    touch -r work/linux/initramfs.cpio "$script"
    reject --check
    grep -F "STALE: $name" result
    if [ "$name" = musl ]; then
        expect_builds musl cjson zlib busybox
    else
        expect_builds "$name"
    fi
done
echo changed >> 3rd/cjson-fixture.tar.gz
reject --check
grep -F 'STALE: cjson' result
expect_builds cjson
cp work/stamps/cjson.sha256 saved.stamp
echo 'test ! -e fail-build' >> tools/deps/build-cjson.sh
touch fail-build
reject --fetch
cmp saved.stamp work/stamps/cjson.sha256
reject --check
grep -F 'STALE: cjson' result
rm fail-build
expect_builds cjson
# A current recipe hash cannot replace a missing build output.
for output in cjson-build/include/cJSON.h zlib-build/include/zconf.h musl-build/inst/lib/libc.a; do
    rm "work/$output"
    reject --check
    grep -F "$output" result
    expect_builds "${output%%-*}"
    bootstrap --check
done
: > work/cjson-build/include/cJSON.h
reject --check
grep -F 'cjson-build/include/cJSON.h' result
expect_builds cjson
rm work/stamps/linux.sha256
reject --check
grep -F 'linux.sha256' result
echo 'bootstrap stamps: PASS'
