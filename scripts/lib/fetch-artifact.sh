# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 Julian Chu
# Shared locked, checksum-verified, resumable, multi-mirror artifact download helper.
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

artifact_urls() { # artifact_urls <key>
    python3 - "$(_artifacts_json)" "$1" "${ESHINE_FETCH_MIRROR:-}" <<'PY'
import json, os, sys
from urllib.parse import urlparse

with open(sys.argv[1], encoding="utf-8") as f:
    entry = json.load(f)[sys.argv[2]]

mirror_base = sys.argv[3].strip().rstrip("/")
archive = entry.get("archive") or os.path.basename(urlparse(entry["url"]).path)

candidates = []
if mirror_base and archive:
    candidates.append(f"{mirror_base}/{archive}")
if entry.get("url"):
    candidates.append(entry["url"])
for mirror in entry.get("mirrors", []):
    if isinstance(mirror, str) and mirror.strip():
        candidates.append(mirror.strip())

seen = set()
for url in candidates:
    if url not in seen:
        seen.add(url)
        print(url)
PY
}

artifact_archive() { # artifact_archive <key>
    python3 - "$(_artifacts_json)" "$1" <<'PY'
import json, os, sys
from urllib.parse import urlparse

with open(sys.argv[1], encoding="utf-8") as f:
    entry = json.load(f)[sys.argv[2]]
print(entry.get("archive") or os.path.basename(urlparse(entry["url"]).path))
PY
}

artifact_verify_sha() { # artifact_verify_sha <key> <file>
    local expected
    [ -f "$2" ] || { echo "missing artifact: $2" >&2; return 1; }
    expected=$(artifact_field "$1" sha256)
    printf '%s  %s\n' "$expected" "$2" | sha256sum -c -
}

_fetch_progress_mode() {
    case "${ESHINE_FETCH_PROGRESS:-auto}" in
        bar) printf 'bar\n' ;;
        none) printf 'none\n' ;;
        *)
            if [ -t 2 ]; then
                printf 'bar\n'
            else
                printf 'none\n'
            fi
            ;;
    esac
}

_fetch_curl_once() { # _fetch_curl_once <url> <part> <is_last> <allow_resume> <mode>
    local url="$1" part="$2" is_last="$3" allow_resume="$4" mode="$5"
    local connect_timeout="${ESHINE_FETCH_CONNECT_TIMEOUT:-15}"
    local speed_limit="${ESHINE_FETCH_SPEED_LIMIT:-32768}"
    local speed_time="${ESHINE_FETCH_SPEED_TIME:-15}"
    local -a args=(-fL --connect-timeout "$connect_timeout")
    local rc=0 http_code=""

    if [ "$mode" = "bar" ]; then
        args+=(--progress-bar)
    else
        args+=(-sS)
    fi

    if [ -n "${ESHINE_PROXY:-}" ]; then
        args+=(-x "$ESHINE_PROXY")
    fi

    if [ "$is_last" = "1" ]; then
        args+=(--retry 3)
    else
        args+=(--retry 1)
        if [ "$speed_limit" -gt 0 ] 2>/dev/null && [ "$speed_time" -gt 0 ] 2>/dev/null; then
            args+=(--speed-limit "$speed_limit" --speed-time "$speed_time")
        fi
    fi

    if [ "$allow_resume" = "1" ]; then
        if [ -s "$part" ]; then
            args+=(-C -)
        elif [ -f "$part" ]; then
            rm -f -- "$part"
        fi
    fi

    http_code=$(curl "${args[@]}" -o "$part" -w '%{http_code}' "$url") || rc=$?
    printf '%s %s\n' "$rc" "$http_code"
}

_fetch_wget_once() { # _fetch_wget_once <url> <part> <is_last> <allow_resume> <mode>
    local url="$1" part="$2" is_last="$3" allow_resume="$4" mode="$5"
    local connect_timeout="${ESHINE_FETCH_CONNECT_TIMEOUT:-15}"
    local -a args=(--timeout="$connect_timeout" -O "$part")
    local tries=1

    if [ "$is_last" = "1" ]; then
        tries=3
    fi
    args+=(--tries="$tries")

    if [ "$mode" = "bar" ]; then
        args+=(--progress=bar:force:noscroll)
    else
        args+=(--no-verbose)
    fi

    if [ "$allow_resume" = "1" ]; then
        if [ -s "$part" ]; then
            args+=(-c)
        elif [ -f "$part" ]; then
            rm -f -- "$part"
        fi
    fi

    if [ -n "${ESHINE_PROXY:-}" ]; then
        case "$ESHINE_PROXY" in
            http://*|https://*)
                args+=(-e "https_proxy=$ESHINE_PROXY" -e "http_proxy=$ESHINE_PROXY")
                ;;
            *)
                echo "WARN: wget fallback ignores non-HTTP ESHINE_PROXY=$ESHINE_PROXY" >&2
                ;;
        esac
    fi

    wget "${args[@]}" "$url"
}

_fetch_url_to_part() { # _fetch_url_to_part <url> <part> <is_last>
    local url="$1" part="$2" is_last="$3"
    local mode result rc http_code

    mode=$(_fetch_progress_mode)
    if command -v curl >/dev/null 2>&1; then
        result=$(_fetch_curl_once "$url" "$part" "$is_last" 1 "$mode")
        rc=${result%% *}
        http_code=${result#* }
        # curl returns rc=0 for HTTP 416 with -C - (assuming the file is
        # already complete); restart cleanly without Range on 416 or rc=33.
        if [ "$rc" = "33" ] || [ "$http_code" = "416" ]; then
            echo "WARN: range rejected (curl rc=$rc, http=$http_code); restarting $part" >&2
            rm -f -- "$part"
            result=$(_fetch_curl_once "$url" "$part" "$is_last" 0 "$mode")
            rc=${result%% *}
            if [ "$rc" = "0" ]; then
                return 0
            fi
            return 1
        fi
        if [ "$rc" = "0" ]; then
            return 0
        fi
        return 1
    fi

    if command -v wget >/dev/null 2>&1; then
        if _fetch_wget_once "$url" "$part" "$is_last" 1 "$mode"; then
            return 0
        fi
        return 1
    fi

    echo "ERROR: neither curl nor wget is available" >&2
    return 1
}

fetch_artifact() { # fetch_artifact <key> <dst> [cache_candidate ...]
    local key="$1" dst="$2"
    shift 2
    local dst_dir
    dst_dir=$(dirname -- "$dst")
    mkdir -p -- "$dst_dir"

    (
        local tmp="" part="${dst}.part" cand="" expected="" archive=""
        local -a urls=()
        local total=0 idx=0 url="" is_last=0 part_bytes=0
        trap 'if [ -n "$tmp" ]; then rm -f -- "$tmp"; fi' EXIT
        exec 9>"${dst}.lock"
        flock --exclusive 9

        archive=$(artifact_archive "$key")

        # Always verify digest on cache hits.
        if [ -f "$dst" ]; then
            if artifact_verify_sha "$key" "$dst" >/dev/null 2>&1; then
                rm -f -- "$part"
                echo "== fetch: $key ($archive) cached: $dst ==" >&2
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
                rm -f -- "$part"
                echo "== fetch: $key ($archive) reused: $cand ==" >&2
                exit 0
            fi
            rm -f -- "$tmp"
            tmp=""
        done

        # Reuse an already-complete partial file if its digest matches.
        if [ -s "$part" ]; then
            if printf '%s  %s\n' "$expected" "$part" | sha256sum -c - >/dev/null 2>&1; then
                mv -f -- "$part" "$dst"
                echo "== fetch: $key ($archive) ready ==" >&2
                exit 0
            fi
        fi

        mapfile -t urls < <(artifact_urls "$key")
        total=${#urls[@]}
        if [ "$total" -eq 0 ]; then
            echo "ERROR: no download URLs configured for $key" >&2
            exit 1
        fi

        for url in "${urls[@]}"; do
            idx=$((idx + 1))
            if [ "$idx" -eq "$total" ]; then
                is_last=1
            else
                is_last=0
            fi
            if [ -s "$part" ]; then
                part_bytes=$(stat -c %s "$part" 2>/dev/null || wc -c < "$part" | tr -d ' ')
                echo "== fetch: $key ($archive) [$idx/$total] <- $url (resuming from $part_bytes bytes) ==" >&2
            else
                echo "== fetch: $key ($archive) [$idx/$total] <- $url ==" >&2
            fi

            if _fetch_url_to_part "$url" "$part" "$is_last"; then
                if printf '%s  %s\n' "$expected" "$part" | sha256sum -c - >&2; then
                    mv -f -- "$part" "$dst"
                    echo "== fetch: $key ($archive) ready ==" >&2
                    exit 0
                fi
                echo "WARN: sha256 mismatch from $url; discarding $part" >&2
                rm -f -- "$part"
            else
                if [ "$is_last" = "1" ]; then
                    echo "WARN: failed from $url (no more mirrors)" >&2
                else
                    echo "WARN: failed from $url; trying next mirror" >&2
                fi
            fi
        done

        echo "ERROR: cannot download $key ($archive) from $total source(s)${ESHINE_PROXY:+ via ESHINE_PROXY}" >&2
        echo "  the pinned container runs with --network none: no DNS by design" >&2
        echo "  run 'make bootstrap' on the HOST, then retry" >&2
        exit 1
    )
}
