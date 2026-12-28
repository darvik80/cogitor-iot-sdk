#!/bin/sh
# Dependency provisioning for cogitor-iot-sdk: read deps.lock, make the trees be
# there, and report where they are.
#
# Deliberately not wired into CMake. The SDK and its examples take dependencies by
# path (COGITOR_*_DIR, ARM_GNU_TOOLCHAIN_PATH), and a configure step that quietly
# downloads a TLS library is the opposite of what an embedded build should do. This
# script is the explicit act, run by a person or by a workflow, and its output is the
# path that goes into CMake.
#
# Commands
#   check                validate deps.lock: offline, no network, no filesystem
#   ensure <id|set|all>  fetch what is missing, verify what is present
#   update <id|set|all>  refetch even when the stamp says it is current
#   verify <id|set|all>  assert the on-disk trees match the lock: offline
#   path <id>[/<sub>]    print the directory an entry resolves to
#   env <id>             shell assignments putting a toolchain on PATH, for eval
#   image <id>           print a kind=container entry as image:tag
#   list [set]           one line per entry
#
# Environment
#   COGITOR_DEPS_DIR     deps root (default: <repo>/deps)
#   COGITOR_DEPS_LOCK    lock file (default: <repo>/deps.lock)
#   DEPS_OFFLINE=1       never touch the network; an unsatisfied entry fails
#   DEPS_SKIP_MIRROR=1   ignore the mirror key and use url only, for hosts that have no
#                        business reaching a self-hosted mirror
#   DEPS_DIR_<ID>        use this checkout instead of deps/ (uppercased, - becomes _)
#   GIT_DEPTH            clone depth (default 1; 0 for full history)
#
# POSIX sh only: the same file has to run on a GitHub runner, on the Docker runner of
# the self-hosted instance, and under Git Bash on Windows.

set -u

self=$0
root=$(CDPATH= cd -- "$(dirname -- "$self")/../.." && pwd)
LOCK=${COGITOR_DEPS_LOCK:-$root/deps.lock}
DEPS=${COGITOR_DEPS_DIR:-$root/deps}
DEPTH=${GIT_DEPTH:-1}
OFFLINE=${DEPS_OFFLINE:-0}
SKIP_MIRROR=${DEPS_SKIP_MIRROR:-0}
FORCE=0

die() { printf 'deps: error: %s\n' "$*" >&2; exit 1; }
say() { printf 'deps: %-12s %s\n' "$1" "$2"; }
note() { printf 'deps: %s\n' "$*"; }
warning() { printf 'deps: warning: %s\n' "$*" >&2; }

[ -f "$LOCK" ] || die "no lock file at $LOCK"

# ------------------------------------------------------------------ lock parsing

get() {
    awk -v want="$1" -v key="$2" '
        { line = $0 }
        line ~ /^[[:space:]]*#/ { next }
        line ~ /^[[:space:]]*$/ { next }
        line ~ /^[[:space:]]*\[/ {
            sub(/^[[:space:]]*\[/, "", line); sub(/\][[:space:]]*$/, "", line)
            cur = line; next
        }
        cur == want {
            eq = index(line, "=")
            if (eq == 0) next
            k = substr(line, 1, eq - 1); v = substr(line, eq + 1)
            gsub(/^[[:space:]]+/, "", k); gsub(/[[:space:]]+$/, "", k)
            gsub(/^[[:space:]]+/, "", v); gsub(/[[:space:]]+$/, "", v)
            if (k == key) { print v; exit }
        }
    ' "$LOCK"
}

ids() {
    awk '/^[[:space:]]*#/ { next }
         /^[[:space:]]*\[/ { line = $0; sub(/^[[:space:]]*\[/, "", line);
                             sub(/\][[:space:]]*$/, "", line); print line }' "$LOCK"
}

# Expand ids, set names and "all" into a plain, de-duplicated id list. No trailing
# filter: callers read this status through $(expand), and a pipeline would report the
# filter's status instead of the unknown-name error below.
expanded=
expand() {
    for arg in "$@"; do
        if [ "$arg" = all ]; then
            for id in $(ids); do add_id "$id"; done
            continue
        fi
        if [ -n "$(get "$arg" kind)" ]; then add_id "$arg"; continue; fi
        found=0
        for id in $(ids); do
            for s in $(get "$id" sets); do
                [ "$s" = "$arg" ] || continue
                add_id "$id"
                found=1
            done
        done
        [ "$found" = 1 ] || die "unknown dependency or set: $arg"
    done
}

add_id() {
    case " $expanded " in
        *" $1 "*) return 0 ;;
    esac
    expanded="$expanded $1"
    printf '%s\n' "$1"
}

# ------------------------------------------------------------------ small tools

host_platform() {
    case $(uname -s 2>/dev/null || echo unknown) in
        Linux) echo linux ;;
        Darwin) echo macos ;;
        MINGW*|MSYS*|CYGWIN*|Windows*) echo windows ;;
        *) echo unknown ;;
    esac
}

env_key_of() { printf 'DEPS_DIR_%s' "$(printf '%s' "$1" | tr 'a-z-' 'A-Z_')"; }

# An entry built for another operating system is neither fetchable nor true here, so
# both commands stand it down. Without the gate in verify, the linux and windows
# toolchain entries — which share one directory — would each answer for the other.
host_applies() {
    want=$(get "$1" host)
    [ -z "$want" ] || [ "$want" = "$(host_platform)" ] \
        && { return 0; }
    say skipped "$1 (for $want, this is $(host_platform))"
    return 1
}

override_of() { eval "printf '%s' \"\${$(env_key_of "$1"):-}\""; }

dir_of() {
    arg=$1
    id=${arg%%/*}
    sub=${arg#*/}
    base=$(override_of "$id")
    [ -n "$base" ] || base="$DEPS/$(get "$id" dir)"
    if [ "$sub" = "$id" ]; then printf '%s\n' "$base"
    else printf '%s\n' "$base/$sub"; fi
}

has_probes() {
    tree=$1
    for p in $2; do
        # A toolchain unpacked on Windows carries .exe suffixes the lock does not.
        [ -e "$tree/$p" ] || [ -e "$tree/$p.exe" ] || return 1
    done
    return 0
}

stamp_file() { printf '%s/.cogitor-dep.stamp' "$1"; }

short() { printf '%.12s' "$1"; }

write_stamp() {
    printf 'id=%s\nkind=%s\nref=%s\nresolved=%s\nlockrev=%s\npolicy=%s\n' \
        "$1" "$2" "$3" "$4" "$5" "$6" > "$(stamp_file "$7")" \
        || die "$1: cannot write the stamp in $7"
}

sha_of() {
    if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -d' ' -f1
    elif command -v shasum >/dev/null 2>&1; then shasum -a 256 "$1" | cut -d' ' -f1
    elif command -v openssl >/dev/null 2>&1; then openssl dgst -sha256 "$1" | awk '{print $NF}'
    fi
}

download_to() {
    if command -v curl >/dev/null 2>&1; then curl -fsSL --retry 3 --max-time 1800 -o "$2" "$1"
    elif command -v wget >/dev/null 2>&1; then wget -q -O "$2" "$1"
    else return 3
    fi
}

# Paths printed for a build system, not for this shell: a native Windows CMake reads
# /d/... as D:\d\..., so under MSYS the answer is converted on the way out.
printable() {
    case $(host_platform) in
        windows)
            if command -v cygpath >/dev/null 2>&1; then cygpath -m "$1"; return 0; fi
            ;;
    esac
    printf '%s
' "$1"
}

origins_of() {
    mirror=$(get "$1" mirror)
    for u in $mirror $(get "$1" url); do
        if [ "$SKIP_MIRROR" = 1 ] && [ "$u" = "$mirror" ]; then
            printf 'deps: mirror skipped for %s (DEPS_SKIP_MIRROR=1)\n' "$1" >&2
            continue
        fi
        printf '%s\n' "$u"
    done
}

# A caller-supplied checkout is read-only from here on: it belongs to a person who is
# editing that repository, and nothing in this script may rewrite or delete it.
override_note() {
    id=$1 dir=$2 probe=$3
    has_probes "$dir" "$probe" \
        || die "$id: $(env_key_of "$id") points at $dir which has no $probe"
    say override "$id $dir"
    return 0
}

# ------------------------------------------------------------------ kind: git

fetch_git_tree() {
    url=$1 ref=$2 rev=$3 dir=$4
    tmp="$dir.tmp.$$"
    rm -rf "$tmp"
    if [ "$DEPTH" = 0 ]; then depth_arg=; else depth_arg="--depth $DEPTH"; fi
    if [ -n "$ref" ]; then
        # shellcheck disable=SC2086
        git clone -q $depth_arg --branch "$ref" "$url" "$tmp" 2>/dev/null \
            || { rm -rf "$tmp"; return 1; }
    else
        # No ref means the pin is a commit id: fetch that object directly, so a moved
        # branch cannot change what lands in the tree.
        git init -q "$tmp" || { rm -rf "$tmp"; return 1; }
        git -C "$tmp" remote add origin "$url" || { rm -rf "$tmp"; return 1; }
        # shellcheck disable=SC2086
        git -C "$tmp" fetch -q $depth_arg origin "$rev" 2>/dev/null \
            || { rm -rf "$tmp"; return 1; }
        git -C "$tmp" checkout -q FETCH_HEAD || { rm -rf "$tmp"; return 1; }
    fi
    rm -rf "$dir" && mv "$tmp" "$dir"
}

head_of() { git -C "$1" rev-parse HEAD 2>/dev/null || echo ""; }

# 0 = acceptable, 1 = the pin is broken, with the reason already printed.
pin_holds() {
    id=$1 head=$2
    want=$(get "$id" rev)
    [ -z "$want" ] && return 0
    [ "$head" = "$want" ] && return 0
    if [ "$(get "$id" policy)" = head ]; then
        warning "$id: $(get "$id" ref) is at ${head:-nothing}, the lock was cut at $want"
        return 0
    fi
    return 1
}

# A broken freeze pin has two ordinary causes and they need different fixes, so the
# message names the one it can prove from the tree it just fetched: rev pointing at an
# annotated tag object instead of the commit that tag peels to is a lock bug, while a
# checkout that simply sits elsewhere means the ref moved.
pin_advice() {
    id=$1 dir=$2
    rev=$(get "$id" rev)
    [ -n "$rev" ] || return 0
    type=$(git -C "$dir" cat-file -t "$rev" 2>/dev/null || echo "")
    [ "$type" = tag ] || return 0
    printf ', and %s is a tag object naming %s — the lock must hold the commit' \
        "$rev" "$(git -C "$dir" rev-parse "$rev^{commit}" 2>/dev/null || echo nothing)"
}

ensure_git() {
    id=$1
    dir=$(dir_of "$id")
    probe=$(get "$id" probe)
    ref=$(get "$id" ref)
    rev=$(get "$id" rev)

    if [ -n "$(override_of "$id")" ]; then
        [ "$FORCE" = 0 ] || die "$id: update cannot rewrite an override checkout"
        override_note "$id" "$dir" "$probe"
        return 0
    fi

    if [ -e "$dir/.git" ] && [ "$FORCE" = 0 ]; then
        head=$(head_of "$dir")
        if [ -n "$head" ] && has_probes "$dir" "$probe" && pin_holds "$id" "$head"; then
            say up-to-date "$id $(short "$head")"
            return 0
        fi
    fi
    [ "$OFFLINE" = 1 ] && die "$id: $dir is not usable and DEPS_OFFLINE=1"

    mkdir -p "$(dirname "$dir")" || die "$id: cannot create $(dirname "$dir")"
    for url in $(origins_of "$id"); do
        say cloning "$id from $url"
        fetch_git_tree "$url" "$ref" "$rev" "$dir" || continue
        head=$(head_of "$dir")
        has_probes "$dir" "$probe" \
            || die "$id: $url yielded a tree with no $probe — not the tree this entry describes"
        pin_holds "$id" "$head" \
            || die "$id: $url is at ${head:-nothing}, the lock pins $rev$(pin_advice "$id" "$dir") — retarget the lock or the url"
        write_stamp "$id" git "$ref" "$head" "$rev" "$(get "$id" policy)" "$dir"
        say fetched "$id $(short "$head")"
        return 0
    done
    die "$id: no origin yielded the tree"
}

# ------------------------------------------------------------------ kind: archive

unpack_into() {
    archive=$1 dir=$2 strip=$3
    [ -n "$strip" ] || strip=0
    rm -rf "$dir"
    mkdir -p "$dir" || return 1
    # The caller keeps the download under a name that carries the origin's suffix,
    # because the bytes alone do not say which of the two release formats they are.
    case "$archive" in
        *.zip)
            tmp="$dir.unpacked.$$"
            mkdir -p "$tmp" || return 1
            unzip -q "$archive" -d "$tmp" || { rm -rf "$tmp"; return 1; }
            src=$tmp
            if [ "$strip" -gt 0 ]; then
                src=$(find "$tmp" -mindepth "$strip" -maxdepth "$strip" -type d | head -1)
                [ -n "$src" ] || { rm -rf "$tmp"; return 1; }
            fi
            find "$src" -mindepth 1 -maxdepth 1 -exec mv {} "$dir/" \; \
                || { rm -rf "$tmp"; return 1; }
            rm -rf "$tmp"
            ;;
        *)
            if [ "$strip" -gt 0 ]; then
                tar -xf "$archive" -C "$dir" --strip-components="$strip" || return 1
            else
                tar -xf "$archive" -C "$dir" || return 1
            fi
            ;;
    esac
    return 0
}

fetch_file_tree() {
    id=$1 dir=$2
    sha=$(get "$id" sha256)
    probe=$(get "$id" probe)

    if [ -n "$(override_of "$id")" ]; then
        [ "$FORCE" = 0 ] || die "$id: update cannot rewrite an override directory"
        override_note "$id" "$dir" "$probe"
        return 0
    fi

    command -v curl >/dev/null 2>&1 || command -v wget >/dev/null 2>&1 \
        || die "$id: neither curl nor wget is available"
    [ "$OFFLINE" = 1 ] && die "$id: $dir is not usable and DEPS_OFFLINE=1"

    mkdir -p "$(dirname "$dir")" || die "$id: cannot create $(dirname "$dir")"
    for url in $(origins_of "$id"); do
        # Keep the release's own suffix: it is what tells tar from unzip below.
        tmp="$DEPS/.download.$$${url##*/}"
        say downloading "$id $(basename "$url")"
        download_to "$url" "$tmp" || { warning "$id: cannot download $url"; rm -f "$tmp"; continue; }
        got=$(sha_of "$tmp")
        if [ -n "$sha" ] && [ "$got" != "$sha" ]; then
            rm -f "$tmp"
            die "$id: checksum mismatch: got ${got:-nothing}, the lock says $sha"
        fi
        unpack_into "$tmp" "$dir" "$(get "$id" strip)" \
            || { rm -f "$tmp"; die "$id: cannot unpack $url"; }
        rm -f "$tmp"
        has_probes "$dir" "$probe" \
            || die "$id: $dir has no $probe after unpacking $url"
        write_stamp "$id" "$(get "$id" kind)" "$(get "$id" ref)" "${got:-unsigned}" "$sha" \
            "$(get "$id" policy)" "$dir"
        say fetched "$id $dir"
        return 0
    done
    die "$id: no origin yielded the archive"
}

# ------------------------------------------------------------------ kind: toolchain

# Reuse is gated on version, not on presence: apt's arm-none-eabi-g++ exists on these
# images and is not the compiler the reported image sizes came from.
toolchain_root() {
    id=$1
    want=$(get "$id" version)
    for cand in "$(override_of "$id")" "${ARM_GNU_TOOLCHAIN_PATH:-}"; do
        [ -n "$cand" ] || continue
        if [ -f "$cand/bin/arm-none-eabi-g++" ] || [ -f "$cand/bin/arm-none-eabi-g++.exe" ]; then
            ver=$("$cand/bin/arm-none-eabi-g++" -dumpversion 2>/dev/null || echo unknown)
            case "$ver" in
                "$want"|"$want".*) printf '%s\n' "$cand"; return 0 ;;
            esac
            warning "$id: $cand reports GCC $ver, the lock wants $want"
        fi
    done
    gxx=$(command -v arm-none-eabi-g++ 2>/dev/null || echo "")
    if [ -n "$gxx" ]; then
        ver=$("$gxx" -dumpversion 2>/dev/null || echo unknown)
        case "$ver" in
            "$want"|"$want".*) dirname "$(dirname "$gxx")"; return 0 ;;
        esac
    fi
    return 1
}

ensure_toolchain() {
    id=$1
    dir=$(dir_of "$id")
    [ "$FORCE" = 0 ] || { note "$id: refetching the toolchain"; fetch_file_tree "$id" "$dir"; return; }
    if found=$(toolchain_root "$id"); then
        say installed "$id GCC $(get "$id" version) at $found"
        return 0
    fi
    if [ -d "$dir/bin" ] && has_probes "$dir" "$(get "$id" probe)"; then
        ver=$("$dir/bin/arm-none-eabi-g++" -dumpversion 2>/dev/null || echo unknown)
        [ "$ver" = "$(get "$id" version)" ] && { say up-to-date "$id $dir"; return 0; }
    fi
    fetch_file_tree "$id" "$dir"
}

# ------------------------------------------------------------------ kind: container

image_of() { printf '%s:%s\n' "$(get "$1" url)" "$(get "$1" ref)"; }

# What the running container really is, as major.minor, or nothing when there is no
# evidence. The espressif/idf image ships no version.txt, so the header the SDK's ESP-IDF
# port compiles against is the source that is always there; a source checkout has the
# text file and possibly not the header, so both are tried.
container_version() {
    [ -n "${IDF_PATH:-}" ] || return 1
    if [ -f "$IDF_PATH/version.txt" ]; then
        ver=$(tr -d '\r' < "$IDF_PATH/version.txt" | head -1 | sed 's/^v//' | cut -d. -f1,2)
        [ -n "$ver" ] || return 1
        printf '%s\n' "$ver"
        return 0
    fi
    hdr="$IDF_PATH/components/esp_common/include/esp_idf_version.h"
    [ -f "$hdr" ] || return 1
    major=$(sed -n 's/^#define ESP_IDF_VERSION_MAJOR[[:space:]]*\([0-9][0-9]*\).*/\1/p' "$hdr")
    minor=$(sed -n 's/^#define ESP_IDF_VERSION_MINOR[[:space:]]*\([0-9][0-9]*\).*/\1/p' "$hdr")
    [ -n "$major" ] && [ -n "$minor" ] || return 1
    printf '%s.%s\n' "$major" "$minor"
}

ensure_container() {
    id=$1
    tag=$(image_of "$id")
    if ! command -v docker >/dev/null 2>&1; then
        # Inside the job container there is no docker client; verify is the check that
        # matters there, and the image is by definition already running.
        say skipped "$id (no docker client; running image may be $tag)"
        return 0
    fi
    if docker image inspect "$tag" >/dev/null 2>&1; then
        say present "$id $tag"
        return 0
    fi
    [ "$OFFLINE" = 1 ] && die "$id: image $tag is not pulled and DEPS_OFFLINE=1"
    say pulling "$id $tag"
    docker pull -q "$tag" >/dev/null || die "$id: docker pull $tag failed"
}

# ------------------------------------------------------------------ commands

ensure_one() {
    id=$1
    kind=$(get "$id" kind)
    [ -n "$kind" ] || die "unknown dependency: $id"
    host_applies "$id" || return 0
    case "$kind" in
        git) ensure_git "$id" ;;
        archive) fetch_file_tree "$id" "$(dir_of "$id")" ;;
        toolchain) ensure_toolchain "$id" ;;
        container) ensure_container "$id" ;;
        *) die "$id: unsupported kind '$kind'" ;;
    esac
}

verify_one() {
    id=$1
    kind=$(get "$id" kind)
    [ -n "$kind" ] || die "unknown dependency: $id"

    # Both toolchain entries share one directory, so without this gate the Windows
    # install answers for the linux entry (and the other way round) with a version
    # the other host never ran.
    host_applies "$id" || return 0

    if [ "$kind" = container ]; then
        tag=$(image_of "$id")
        matches=$(get "$id" matches)
        if ver=$(container_version); then
            [ "$ver" = "$matches" ] \
                || die "$id: this container reports $ver, the lock expects $matches ($tag)"
            say verified "$id $ver ($tag)"
            return 0
        fi
        command -v docker >/dev/null 2>&1 \
            && docker image inspect "$tag" >/dev/null 2>&1 \
            && { say verified "$id $tag present"; return 0; }
        die "$id: neither a version the container reports nor the image $tag is visible here"
    fi

    dir=$(dir_of "$id")
    probe=$(get "$id" probe)

    # A toolchain may live entirely outside the deps root, so its check runs before the
    # directory assertion that applies to fetched trees.
    if [ "$kind" = toolchain ]; then
        found=$(toolchain_root "$id") || found=$dir
        [ -d "$found" ] \
            || die "$id: $dir is missing — run: sh $self ensure $id"
        ver=$("$found/bin/arm-none-eabi-g++" -dumpversion 2>/dev/null || echo unknown)
        [ "$ver" = "$(get "$id" version)" ] \
            || die "$id: $found reports GCC $ver, the lock wants $(get "$id" version)"
        say verified "$id GCC $ver at $found"
        return 0
    fi

    [ -d "$dir" ] || die "$id: $dir is missing — run: sh $self ensure $id"
    has_probes "$dir" "$probe" \
        || die "$id: $dir has no $probe — not the tree this entry describes"

    case "$kind" in
        git)
            head=$(head_of "$dir")
            [ -n "$head" ] || die "$id: $dir is not a git checkout"
            pin_holds "$id" "$head" \
                || die "$id: $dir is at $head, the lock pins $(get "$id" rev)$(pin_advice "$id" "$dir")"
            say verified "$id $(short "$head")"
            ;;
        *) say verified "$id $dir" ;;
    esac
}

cmd_check() {
    seen_ids=
    seen_dirs=
    count=0
    for id in $(ids); do
        count=$((count + 1))
        case "$id" in
            *[!a-z0-9_-]*) die "section name [$id] must be lowercase letters, digits, - or _" ;;
        esac
        case " $seen_ids " in
            *" $id "*) die "duplicate section [$id]" ;;
        esac
        seen_ids="$seen_ids $id"

        kind=$(get "$id" kind)
        case "$kind" in
            git|archive|toolchain|container) ;;
            *) die "$id: kind must be git/archive/toolchain/container, got '$kind'" ;;
        esac
        [ -n "$(get "$id" url)" ] || die "$id: url is required"
        [ "$(get "$id" mirror)" != "$(get "$id" url)" ] \
            || die "$id: mirror and url name the same origin"
        case "$(get "$id" policy)" in
            ''|freeze|head) ;; *) die "$id: policy must be freeze or head" ;;
        esac
        case "$(get "$id" host)" in
            ''|linux|macos|windows) ;; *) die "$id: host must be linux, macos or windows" ;;
        esac
        strip=$(get "$id" strip)
        case "$strip" in
            ''|*[!0-9]*) [ -z "$strip" ] || die "$id: strip must be a number, got '$strip'" ;;
        esac

        ref=$(get "$id" ref)
        rev=$(get "$id" rev)
        if [ -n "$rev" ]; then
            case "$rev" in
                *[!0-9a-f]*) die "$id: rev must be lowercase hex, got '$rev'" ;;
            esac
            [ "${#rev}" = 40 ] || die "$id: rev '$rev' is not a full 40-character commit id"
        fi

        case "$kind" in
            git) [ -n "$ref$rev" ] || die "$id: a git entry needs ref, rev, or both" ;;
            archive|toolchain)
                sha=$(get "$id" sha256)
                [ -n "$sha" ] || die "$id: $kind needs a sha256 to be reproducible"
                case "$sha" in
                    *[!0-9a-f]*) die "$id: sha256 must be lowercase hex, got '$sha'" ;;
                esac
                [ "${#sha}" = 64 ] || die "$id: sha256 '$sha' is not 64 hex characters"
                ;;
            toolchain) : ;;
        esac
        [ "$kind" != toolchain ] || [ -n "$(get "$id" version)" ] \
            || die "$id: a toolchain entry needs version for reuse to mean anything"

        [ "$kind" != container ] || [ -n "$(get "$id" ref)" ] \
            || die "$id: a container entry needs the tag in ref"

        dir=$(get "$id" dir)
        if [ "$kind" != container ]; then
            case "$dir" in
                '') die "$id: dir is required" ;;
                /*|*..*) die "$id: dir must be relative to the deps root, got '$dir'" ;;
            esac
            # Two platform archives may unpack into one directory: only one of them can
            # apply to a given machine, so the pair is keyed by host as well as dir.
            key="$dir:$(get "$id" host)"
            case " $seen_dirs " in
                *" $key "*) die "$id: dir '$dir' is already used by another entry" ;;
            esac
            seen_dirs="$seen_dirs $key"
            [ -n "$(get "$id" probe)" ] \
                || die "$id: probe is required, so a missing tree names itself"
        fi

        for s in $(get "$id" sets); do
            case "$s" in
                "$id") die "$id: set name '$s' collides with a dependency id" ;;
            esac
        done
    done
    [ "$count" -gt 0 ] || die "no sections found in $LOCK"
    note "lock ok: $count entries"
}

cmd_list() {
    wanted=$(expand "${1:-all}") || exit 1
    for id in $wanted; do
        printf '%-18s %-10s %-24s %-8s %s\n' "$id" "$(get "$id" kind)" \
            "$(get "$id" ref)" "$(printf '%s' "$(get "$id" rev)" | cut -c1-8)"             "$(get "$id" dir)"
    done
}

usage() {
    sed -n '/^# Commands$/,/^# POSIX sh only/p' "$self" \
        | sed -e 's/^# \{0,1\}//' -e '/^# POSIX sh only/d'
    exit 2
}

[ $# -ge 1 ] || usage
command=$1
shift
case "$command" in
    check) cmd_check ;;
    list) cmd_list "$@" ;;
    path)
        [ $# -ge 1 ] || die "path needs <id>[/<sub>]"
        [ -n "$(get "${1%%/*}" kind)" ] || die "unknown dependency: ${1%%/*}"
        printable "$(dir_of "$1")"
        ;;
    image)
        [ $# -eq 1 ] || die "image needs one <id>"
        [ "$(get "$1" kind)" = container ] || die "$1: not a kind=container entry"
        image_of "$1"
        ;;
    env)
        [ $# -eq 1 ] || die "env needs one <id>"
        [ "$(get "$1" kind)" = toolchain ] || die "$1: not a kind=toolchain entry"
        found=$(toolchain_root "$1") || found=$(dir_of "$1")
        # The root is printed the way a native build system reads it, while the PATH entry
        # stays in this shell's form. The quotes are load-bearing for `eval` — a Windows
        # root sits under "Program Files" — and a runner env file stores the line verbatim,
        # so it would carry those quotes into the value: workflows take the directory from
        # `path` and write it unquoted to $GITHUB_ENV/$GITHUB_PATH instead.
        printf "export ARM_GNU_TOOLCHAIN_PATH='%s'\n" "$(printable "$found")"
        printf 'export PATH="%s:%s"\n' "$found/bin" "$PATH"
        ;;
    ensure|update)
        [ "$command" = update ] && FORCE=1
        [ $# -ge 1 ] || die "$command needs <id|set|all>"
        wanted=$(expand "$@") || exit 1
        for id in $wanted; do ensure_one "$id"; done
        ;;
    verify)
        [ $# -ge 1 ] || die "verify needs <id|set|all>"
        wanted=$(expand "$@") || exit 1
        for id in $wanted; do verify_one "$id"; done
        ;;
    *) usage ;;
esac
