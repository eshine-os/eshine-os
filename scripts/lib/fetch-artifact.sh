# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
# Shared locked, checksum-verified, atomic artifact download helper.
# Source after scripts/env.sh:
#   . "$REPO/scripts/lib/fetch-artifact.sh"

_artifacts_json() {
    printf '%s\n' "${ESHINE_ARTIFACTS_JSON:-$REPO/tools/artifacts.json}"
}

artifact_field() { # artifact_field <key> <field>
    python3 - "$(_artifacts_json)" "$1" "$2" <<'PY'
import json, sys
with open(sys.argv[1], encoding="utf-8") as f:
    print(json.load(f)[sys.argv[2]][sys.argv[3]])
PY
}

artifact_verify_sha() { # artifact_verify_sha <key> <file>
    local expected
    [ -f "$2" ] || { echo "missing artifact: $2" >&2; return 1; }
    expected=$(artifact_field "$1" sha256)
    printf '%s  %s\n' "$expected" "$2" | sha256sum -c -
}

_fetch_download_to() { # _fetch_download_to <url> <tmp>
    local url="$1" tmp="$2"
    if curl -fL --retry 3 -o "$tmp" "$url" 2>/dev/null; then
        return 0
    fi
    rm -f -- "$tmp"
    if wget -q -T 120 -O "$tmp" "$url"; then
        return 0
    fi
    rm -f -- "$tmp"
    if [ -n "${ESHINE_PROXY:-}" ]; then
        if curl -fL --retry 3 -x "$ESHINE_PROXY" -o "$tmp" "$url" 2>/dev/null; then
            return 0
        fi
        rm -f -- "$tmp"
        case "$ESHINE_PROXY" in
            http://*|https://*)
                if wget -q -T 120 -e "https_proxy=$ESHINE_PROXY" \
                     -e "http_proxy=$ESHINE_PROXY" -O "$tmp" "$url"; then
                    return 0
                fi
                rm -f -- "$tmp"
                ;;
        esac
    fi
    echo "ERROR: cannot download $url (tried curl, wget${ESHINE_PROXY:+, ESHINE_PROXY})" >&2
    return 1
}

fetch_artifact() { # fetch_artifact <key> <dst> [cache_candidate ...]
    local key="$1" dst="$2"
    shift 2
    local dst_dir url expected
    dst_dir=$(dirname -- "$dst")
    mkdir -p -- "$dst_dir"

    (
        local tmp="" cand=""
        trap 'if [ -n "$tmp" ]; then rm -f -- "$tmp"; fi' EXIT
        exec 9>"${dst}.lock"
        flock --exclusive 9

        # Always verify digest on cache hits.
        if [ -f "$dst" ]; then
            if artifact_verify_sha "$key" "$dst" >/dev/null 2>&1; then
                exit 0
            fi
            echo "WARN: existing artifact failed sha256, keeping until replacement verifies: $dst" >&2
        fi

        expected=$(artifact_field "$key" sha256)
        for cand in "$@"; do
            [ -f "$cand" ] || continue
            tmp=$(mktemp -- "${dst}.tmp.XXXXXX")
            if cp -- "$cand" "$tmp" && printf '%s  %s\n' "$expected" "$tmp" | sha256sum -c - >/dev/null 2>&1; then
                mv -f -- "$tmp" "$dst"
                tmp=""
                exit 0
            fi
            rm -f -- "$tmp"
            tmp=""
        done

        url=$(artifact_field "$key" url)
        tmp=$(mktemp -- "${dst}.tmp.XXXXXX")
        if ! _fetch_download_to "$url" "$tmp"; then
            echo "  the pinned container runs with --network none: no DNS by design" >&2
            echo "  run 'make bootstrap' on the HOST, then retry" >&2
            exit 1
        fi
        if ! printf '%s  %s\n' "$expected" "$tmp" | sha256sum -c -; then
            echo "ERROR: sha256 mismatch for $url (preserving any previous $dst)" >&2
            exit 1
        fi
        mv -f -- "$tmp" "$dst"
        tmp=""
    )
}
