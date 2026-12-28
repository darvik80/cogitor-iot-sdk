#!/bin/sh
# Self-test for tools/ci/deps.sh: every branch of the lock parser and of each
# kind=git/archive/toolchain/container path, against local fixtures, with no network and
# no dependency on what happens to be installed on the machine. Run it with:
#
#   sh tools/ci/test_deps.sh
#
# The fixtures are a tagged git repository, a repository whose same tag names a
# different commit, a tree that lacks the probed file, and a tarball of known content
# and checksum — which is the whole surface deps.sh can get wrong about a dependency:
# which origin, which commit, which files, and the cases where it must refuse to touch
# anything.

set -u

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
deps="sh $here/deps.sh"
real_lock=$here/../../deps.lock

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT INT TERM

export GIT_AUTHOR_NAME=deps-test GIT_AUTHOR_EMAIL=deps@test.invalid
export GIT_COMMITTER_NAME=deps-test GIT_COMMITTER_EMAIL=deps@test.invalid
export GIT_CONFIG_NOSYSTEM=1
export HOME=$tmp
# The fixtures assume the default origin order and a shallow fetch, so whatever the caller
# has in the environment must not reach the script under test.
unset DEPS_SKIP_MIRROR GIT_DEPTH

fails=0
checks=0
note() { printf '%s
' "$*"; }
out=
rc=

pass() { checks=$((checks + 1)); }
bad() {
    checks=$((checks + 1))
    fails=$((fails + 1))
    printf 'FAIL %s\n' "$*" >&2
}

# url_of <path> — a file:// URL the platform's own tools can open.
url_of() {
    case $(uname -s) in
        MINGW*|MSYS*|CYGWIN*) printf 'file:///%s
' "$(cygpath -m "$1")" ;;
        *) printf 'file://%s
' "$1" ;;
    esac
}

lock_of() {
    printf '%s\n' "$1" > "$tmp/lock-$2"
    printf '%s\n' "$tmp/lock-$2"
}

# run <name> <expect: ok|fail> <needle|-> <lock> <root> [VAR=value ...] [--offline] -- <args...>
run() {
    name=$1 expect=$2 needle=$3 lock=$4 root=$5
    shift 5
    offline=0
    extra=
    while [ $# -gt 0 ]; do
        case $1 in
            --offline) offline=1; shift ;;
            --) shift; break ;;
            *) extra="$extra $1"; shift ;;
        esac
    done
    # shellcheck disable=SC2086
    out=$(env COGITOR_DEPS_LOCK="$lock" COGITOR_DEPS_DIR="$root" DEPS_OFFLINE=$offline \
          $extra $deps "$@" 2>&1)
    rc=$?
    case "$expect" in
        ok)
            if [ "$rc" -ne 0 ]; then bad "$name: expected success, got $rc: $out"; return 1; fi
            ;;
        fail)
            if [ "$rc" -eq 0 ]; then bad "$name: expected failure, got success: $out"; return 1; fi
            ;;
    esac
    if [ "$needle" != - ]; then
        if printf '%s\n' "$out" | grep -q -- "$needle"; then pass
        else bad "$name: output lacks '$needle': $out"; return 1; fi
    else
        pass
    fi
    return 0
}

# assert_lacks <name> <lock> <root> <absent> -- <args...>
assert_lacks() {
    name=$1 lock=$2 root=$3 absent=$4
    shift 4
    [ "${1:-}" = -- ] && shift
    # shellcheck disable=SC2086
    out=$(COGITOR_DEPS_LOCK="$lock" COGITOR_DEPS_DIR="$root" $deps "$@" 2>&1)
    if printf '%s\n' "$out" | grep -q -- "$absent"; then
        bad "$name: output unexpectedly contains '$absent': $out"
    else
        pass
    fi
}

# mk_repo <dir> <content marker> — one commit tagged v1.0, then a second one on master
mk_repo() {
    repo=$1 marker=$2
    mkdir -p "$repo/src"
    printf '/* %s */\nint main(void){return 0;}\n' "$marker" > "$repo/src/thing.c"
    printf '%s\n' "$marker" > "$repo/README.md"
    (cd "$repo" && git init -q -b master . && git add -A && git commit -qm "initial" \
        && git tag v1.0 && printf 'tip\n' >> src/thing.c && git commit -qam "tip")
    # GitHub serves arbitrary commit ids; a plain local repo refuses them, and the
    # fetch-by-rev path under test is exactly that server capability.
    git -C "$repo" config uploadpack.allowAnySHA1InWant true
}

mk_tarball() {
    file=$1 dir=$2
    rm -rf "$tmp/pkg/$dir"
    mkdir -p "$tmp/pkg/$dir/src"
    printf 'content\n' > "$tmp/pkg/$dir/src/thing.c"
    printf 'h\n' > "$tmp/pkg/$dir/thing.h"
    tar -czf "$file" -C "$tmp/pkg" "$dir"
    sha_of_file=$(sha256sum "$file" | cut -d' ' -f1)
}

origin=$tmp/origin
mk_repo "$origin" origin
rev=$(git -C "$origin" rev-parse "v1.0^{commit}")

# Same tag name, different commit: the retagged-release case a lock exists to catch.
other=$tmp/other
mk_repo "$other" other

# A tree that has the tag but not the files the entry probes for.
wrong=$tmp/wrong
mkdir -p "$wrong"
printf 'x\n' > "$wrong/other.c"
(cd "$wrong" && git init -q -b master . && git add -A && git commit -qm "wrong tree" \
    && git tag v1.0)

# Annotated tags: ls-remote reports the tag object for refs/tags/X, and a lock that copies
# that value pins an id no checkout is ever at. mk_repo's tag is lightweight, so this
# fixture is the only offline way to separate the two.
annotated=$tmp/annotated
mk_repo "$annotated" annotated
git -C "$annotated" tag -af -m "annotated release" v2.0
arev=$(git -C "$annotated" rev-parse "v2.0^{commit}")
aobj=$(git -C "$annotated" rev-parse "v2.0")
[ "$arev" != "$aobj" ] || { printf 'the fixture did not produce an annotated tag\n' >&2; exit 1; }

good=$tmp/good.tar.gz
mk_tarball "$good" pkg-1.0
good_sha=$sha_of_file

# The toolchain releases are zips on Windows and tarballs elsewhere, so both unpacking
# branches have to be exercised on every platform, not whichever one the host needs.
mk_zip() {
    file=$1 dir=$2
    if command -v python3 >/dev/null 2>&1; then
        (cd "$tmp/pkg" && python3 - "$file" "$dir" <<'PY2'
import sys, zipfile, pathlib
out, top = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(out, "w") as z:
    for p in sorted(pathlib.Path(top).rglob("*")):
        z.write(p, p.as_posix())
PY2
        )
    elif command -v zip >/dev/null 2>&1; then
        (cd "$tmp/pkg" && zip -qr "$file" "$dir")
    else
        return 1
    fi
    sha_of_file=$(sha256sum "$file" | cut -d' ' -f1)
}

zipped=$tmp/good.zip
if mk_zip "$zipped" pkg-1.0; then
    zip_sha=$sha_of_file
    zip_lock=$(lock_of "[z]
kind   = archive
url    = $(url_of "$zipped")
sha256 = $zip_sha
strip  = 1
dir    = z
probe  = src/thing.c" zip)
    rootz=$tmp/root-zip
    run "zip unpacked with strip" ok "fetched" "$zip_lock" "$rootz" -- ensure z
    [ -f "$rootz/z/src/thing.c" ] && pass || bad "the zip payload did not land where strip promised"
    [ -d "$rootz/z/pkg-1.0" ] && bad "the zip wrapper directory survived" || pass
else
    note "skipped the zip branch: no python3 and no zip in PATH"
fi

# ------------------------------------------------------------------ the lock parser

run "the repository lock is valid" ok "lock ok" "$real_lock" "$tmp/unused" -- check

lock=$(lock_of '[x]
kind = bogus
url  = https://example.invalid/r.git
dir  = x
probe = f' unknown-kind)
run "unknown kind is rejected" fail "kind must be git/archive" "$lock" "$tmp/r" -- check

lock=$(lock_of '[Ya]
kind = git
url  = https://example.invalid/r.git
ref  = v1.0
dir  = ya
probe = f' upper-id)
run "uppercase id is rejected" fail "lowercase letters" "$lock" "$tmp/r" -- check

lock=$(lock_of '[z]
kind = git
url  = https://example.invalid/r.git
mirror = https://example.invalid/r.git
ref  = v1.0
dir  = z
probe = f' same-origin)
run "mirror equal to url is rejected" fail "same origin" "$lock" "$tmp/r" -- check

lock=$(lock_of '[z]
kind = git
url  = https://example.invalid/r.git
rev  = abc123
dir  = z
probe = f' short-rev)
run "abbreviated rev is rejected" fail "40-character" "$lock" "$tmp/r" -- check

lock=$(lock_of '[z]
kind = git
url  = https://example.invalid/r.git
dir  = z
probe = f' no-pin)
run "git entry without ref or rev is rejected" fail "needs ref, rev" "$lock" "$tmp/r" -- check

lock=$(lock_of '[z]
kind = archive
url  = https://example.invalid/a.tgz
sha256 = deadbeef
ref  = 1.0
dir  = z
probe = f' short-sha)
run "short sha256 is rejected" fail "64 hex" "$lock" "$tmp/r" -- check

lock=$(lock_of '[z]
kind = archive
url  = https://example.invalid/a.tgz
ref  = 1.0
dir  = z
probe = f' no-sha)
run "archive without sha256 is rejected" fail "needs a sha256" "$lock" "$tmp/r" -- check

lock=$(lock_of '[z]
kind = git
url  = https://example.invalid/r.git
ref  = v1.0
dir  = /abs/z
probe = f' abs-dir)
run "absolute dir is rejected" fail "relative to the deps root" "$lock" "$tmp/r" -- check

lock=$(lock_of '[z]
kind = git
url  = https://example.invalid/r.git
ref  = v1.0
dir  = ../z
probe = f' escape-dir)
run "escaping dir is rejected" fail "relative to the deps root" "$lock" "$tmp/r" -- check

lock=$(lock_of '[z]
kind = git
url  = https://example.invalid/r.git
ref  = v1.0
dir  = z
probe = ' no-probe)
run "missing probe is rejected" fail "probe is required" "$lock" "$tmp/r" -- check

lock=$(lock_of '[z]
kind = git
url  = https://example.invalid/r.git
ref  = v1.0
dir  = z
strip = many
probe = f' bad-strip)
run "non-numeric strip is rejected" fail "strip must be a number" "$lock" "$tmp/r" -- check

lock=$(lock_of '[z]
kind = toolchain
url  = https://example.invalid/z.tgz
sha256 = '"$good_sha"'
ref  = 1.0
dir  = z
probe = f' tc-version)
run "toolchain without version is rejected" fail "needs version" "$lock" "$tmp/r" -- check

lock=$(lock_of '[z]
kind = container
url  = espressif/idf
dir  = z' ct-tag)
run "container without a tag is rejected" fail "needs the tag" "$lock" "$tmp/r" -- check

lock=$(lock_of '[a]
kind = git
url  = https://example.invalid/a.git
ref  = v1.0
dir  = shared
probe = f
[b]
kind = git
url  = https://example.invalid/b.git
ref  = v1.0
dir  = shared
probe = f' dup-dir)
run "duplicate dir is rejected" fail "already used" "$lock" "$tmp/r" -- check

lock=$(lock_of '[a]
kind = git
url  = https://example.invalid/a.git
ref  = v1.0
dir  = a
probe = f
sets = a' set-collision)
run "set name colliding with an id is rejected" fail "collides" "$lock" "$tmp/r" -- check

# Two platform archives may share a directory because only one of them can apply.
lock=$(lock_of "[tl]
kind = toolchain
version = 15.2.1
url  = $(url_of "$good")
sha256 = $good_sha
ref  = 1.0
host = linux
dir  = toolchain/x
probe = src/thing.c
[tw]
kind = toolchain
version = 15.2.1
url  = $(url_of "$good")
sha256 = $good_sha
ref  = 1.0
host = windows
dir  = toolchain/x
probe = src/thing.c" shared-dir)
run "per-host entries may share a dir" ok "lock ok" "$lock" "$tmp/r" -- check

# ------------------------------------------------------------------ listing and paths

lock=$(lock_of "[freertos]
kind = git
url  = $(url_of "$origin")
ref  = v1.0
rev  = $rev
dir  = freertos
probe = src/thing.c
sets = example fs
[lwip]
kind = git
url  = $(url_of "$origin")
ref  = v1.0
rev  = $rev
dir  = lwip
probe = src/thing.c
sets = example
[outside]
kind = git
url  = $(url_of "$origin")
ref  = v1.0
rev  = $rev
dir  = outside
probe = src/thing.c
sets = other" listing)
root=$tmp/root-list
run "list shows every entry" ok "outside" "$lock" "$root" -- list
assert_lacks "a set does not pull in strangers" "$lock" "$root" outside -- list example
run "a set expands to its members" ok "lwip" "$lock" "$root" -- list example
run "unknown argument is named" fail "unknown dependency or set" "$lock" "$root" -- ensure nosuch
run "path resolves to the deps root" ok "root-list/freertos" "$lock" "$root" -- path freertos
run "path takes a subpath" ok "root-list/lwip/src/thing.c" "$lock" "$root" -- path lwip/src/thing.c
run "unknown id in path is named" fail "unknown dependency" "$lock" "$root" -- path nosuch
run "image of a git entry is refused" fail "not a kind=container" "$lock" "$root" -- image lwip
run "env of a git entry is refused" fail "not a kind=toolchain" "$lock" "$root" -- env lwip

# ------------------------------------------------------------------ kind: git

root=$tmp/root-git
lock=$(lock_of "[pinned]
kind   = git
url    = $(url_of "$origin")
ref    = v1.0
rev    = $rev
dir    = pinned
probe  = src/thing.c" pinned)
run "clone at a tag" ok "fetched" "$lock" "$root" -- ensure pinned
run "the stamp holds the commit" ok "$(printf '%.12s' "$rev")" "$lock" "$root" -- verify pinned
run "an already current tree is not refetched" ok "up-to-date" "$lock" "$root" -- ensure pinned
printf 'sentinel\n' > "$root/pinned/sentinel"
run "verify is quiet about a current tree" ok "verified" "$lock" "$root" -- verify pinned
[ -f "$root/pinned/sentinel" ] && pass || bad "the up-to-date path rewrote the working copy"
[ -f "$root/pinned/.cogitor-dep.stamp" ] && pass || bad "no stamp written next to the tree"
rm -f "$root/pinned/.cogitor-dep.stamp"
run "a valid tree without a stamp is kept" ok "up-to-date" "$lock" "$root" -- ensure pinned

# A branch followed to its tip: drift is reported, not fatal.
lock=$(lock_of "[branch]
kind   = git
url    = $(url_of "$origin")
ref    = master
rev    = $rev
policy = head
dir    = branch
probe  = src/thing.c" branch)
rootb=$tmp/root-branch
run "a moved branch is followed" ok "fetched" "$lock" "$rootb" -- ensure branch
run "and verify reports the drift" ok "warning" "$lock" "$rootb" -- verify branch
assert_lacks "without refetching on every call" "$lock" "$rootb" "cloning" -- ensure branch

# A branch that is not followed: the pin is the contract.
lock=$(lock_of "[frozen]
kind   = git
url    = $(url_of "$origin")
ref    = master
rev    = $rev
dir    = frozen
probe  = src/thing.c" frozen)
run "an unfollowed branch is refused" fail "the lock pins" "$lock" "$tmp/root-frozen" -- ensure frozen

# Same tag name on two repositories: only the pinned commit may be accepted.
lock=$(lock_of "[retagged]
kind   = git
url    = $(url_of "$other")
ref    = v1.0
rev    = $rev
dir    = retagged
probe  = src/thing.c" retagged)
run "a retagged release is refused" fail "the lock pins" "$lock" "$tmp/root-retag" -- ensure retagged

# Annotated tags, which is how FreeRTOS, lwIP and mbedTLS publish their releases: the lock
# must hold the commit the tag peels to, and a lock that copied the tag object id has to
# say so rather than just reporting a mismatch.
lock=$(lock_of "[atag]
kind   = git
url    = $(url_of "$annotated")
ref    = v2.0
rev    = $arev
dir    = atag
probe  = src/thing.c" atag)
rootat=$tmp/root-atag
run "an annotated tag pins to its commit" ok "fetched" "$lock" "$rootat" -- ensure atag
run "and verify agrees with it" ok "verified" "$lock" "$rootat" -- verify atag
lock=$(lock_of "[btag]
kind   = git
url    = $(url_of "$annotated")
ref    = v2.0
rev    = $aobj
dir    = btag
probe  = src/thing.c" btag)
run "a tag-object pin is named as the bug it is" fail "is a tag object naming $arev" \
    "$lock" "$tmp/root-btag" -- ensure btag

lock=$(lock_of "[noprobe]
kind = git
url  = $(url_of "$wrong")
ref  = v1.0
dir  = noprobe
probe = src/thing.c" noprobe)
run "a tree without the probe names it" fail "src/thing.c" "$lock" "$tmp/root-noprobe" -- ensure noprobe

lock=$(lock_of "[gone]
kind = git
url  = "$(url_of "$tmp/does-not-exist")"
ref  = v1.0
dir  = gone
probe = src" gone)
run "an unreachable origin fails" fail "no origin yielded" "$lock" "$tmp/root-gone" -- ensure gone
[ -e "$tmp/root-gone/gone" ] && bad "a partial tree was left behind" || pass

# Mirror first: the mirror carries the same tag at a different commit, so only the
# content of the resulting tree says which origin won.
lock=$(lock_of "[mirrored]
kind   = git
url    = $(url_of "$origin")
mirror = $(url_of "$other")
ref    = v1.0
rev    = $rev
policy = head
dir    = mirrored
probe  = src/thing.c" mirrored)
rootm=$tmp/root-mirror
run "the mirror is tried first" ok "fetched" "$lock" "$rootm" -- ensure mirrored
grep -q '/\* other \*/' "$rootm/mirrored/src/thing.c" 2>/dev/null && pass \
    || bad "the mirror was not the origin that filled the tree"

# DEPS_SKIP_MIRROR=1 is what keeps a hosted runner away from a self-hosted mirror: the
# same entry has to resolve to url's content, and say which one it declined.
rootms=$tmp/root-mirror-skip
run "the mirror can be declined" ok "mirror skipped" "$lock" "$rootms" DEPS_SKIP_MIRROR=1 -- ensure mirrored
grep -q '/\* origin \*/' "$rootms/mirrored/src/thing.c" 2>/dev/null && pass \
    || bad "DEPS_SKIP_MIRROR=1 still filled the tree from the mirror"

# Fetch by commit id, with no branch or tag to name it.
lock=$(lock_of "[bysha]
kind = git
url  = $(url_of "$origin")
rev  = $rev
dir  = bysha
probe = src/thing.c" bysha)
roots=$tmp/root-sha
run "fetch by commit id" ok "fetched" "$lock" "$roots" -- ensure bysha
run "commit pin verifies" ok "verified" "$lock" "$roots" -- verify bysha

# update must refetch even when the tree is current
lock=$(lock_of "[u]
kind = git
url  = $(url_of "$origin")
ref  = v1.0
rev  = $rev
dir  = u
probe = src/thing.c" update)
root2=$tmp/root-update
run "ensure populates the tree" ok "fetched" "$lock" "$root2" -- ensure u
printf 'sentinel\n' > "$root2/u/keepme"
run "update refetches" ok "fetched" "$lock" "$root2" -- update u
[ -f "$root2/u/keepme" ] && bad "update kept the old working copy" || pass

# offline mode
lock=$(lock_of "[o]
kind = git
url  = $(url_of "$origin")
ref  = v1.0
rev  = $rev
dir  = o
probe = src/thing.c" offline)
root3=$tmp/root-offline
run "offline without the tree fails" fail "DEPS_OFFLINE" "$lock" "$root3" --offline -- ensure o
run "online ensure fills it" ok "fetched" "$lock" "$root3" -- ensure o
run "offline with the tree passes" ok "up-to-date" "$lock" "$root3" --offline -- ensure o

# an override checkout belongs to a person, not to this script
override=$tmp/my-checkout
mkdir -p "$override/src"
printf 'local work\n' > "$override/src/thing.c"
printf 'do not touch\n' > "$override/untracked.txt"
lock=$(lock_of "[ov]
kind = git
url  = "$(url_of "$tmp/does-not-exist")"
ref  = v1.0
rev  = $rev
dir  = ov
probe = src/thing.c" override)
root4=$tmp/root-override
run "an override satisfies ensure" ok "override" "$lock" "$root4" DEPS_DIR_OV="$override" -- ensure ov
run "an override without the probe is refused" fail "points at" "$lock" "$root4" \
    DEPS_DIR_OV="$tmp/no-such-dir" -- ensure ov
run "update refuses to rewrite an override" fail "cannot rewrite" "$lock" "$root4" \
    DEPS_DIR_OV="$override" -- update ov
[ -f "$override/untracked.txt" ] && pass || bad "deps.sh deleted work in an override checkout"
[ ! -e "$root4/ov" ] && pass || bad "deps.sh fetched behind an override"
run "set expansion respects an override" ok "override" "$lock" "$root4" \
    DEPS_DIR_OV="$override" -- ensure ov ov

# ------------------------------------------------------------------ kind: archive

root5=$tmp/root-archive
lock=$(lock_of "[a]
kind   = archive
url    = $(url_of "$good")
sha256 = $good_sha
strip  = 1
dir    = a
probe  = src/thing.c" archive)
run "archive unpacked with strip" ok "fetched" "$lock" "$root5" -- ensure a
[ -f "$root5/a/src/thing.c" ] && pass || bad "strip did not lift the payload"
[ -d "$root5/a/pkg-1.0" ] && bad "the wrapper directory survived" || pass
run "an unpacked archive verifies" ok "verified" "$lock" "$root5" -- verify a
run "archive without strip lands the wrapper" ok "fetched" \
    "$(lock_of "[n]
kind   = archive
url    = $(url_of "$good")
sha256 = $good_sha
dir    = n
probe  = pkg-1.0/src/thing.c" nostrip)" "$root5" -- ensure n

lock=$(lock_of "[b]
kind   = archive
url    = $(url_of "$good")
sha256 = 0000000000000000000000000000000000000000000000000000000000000000
strip  = 1
dir    = b
probe  = src/thing.c" bad-sha)
run "a checksum mismatch is fatal" fail "checksum mismatch" "$lock" "$tmp/root-badsha" -- ensure b
[ -e "$tmp/root-badsha/b" ] && bad "unpacked despite a bad checksum" || pass
[ -f "$tmp/root-badsha/b/.cogitor-dep.stamp" ] && bad "stamped despite a bad checksum" || pass

# ------------------------------------------------------------------ kind: toolchain

fake=$tmp/fake-toolchain
mkdir -p "$fake/bin"
printf '#!/bin/sh\n[ "$1" = -dumpversion ] && echo 15.2.1\nexit 0\n' > "$fake/bin/arm-none-eabi-g++"
chmod +x "$fake/bin/arm-none-eabi-g++"

old=$tmp/old-toolchain
mkdir -p "$old/bin"
printf '#!/bin/sh\n[ "$1" = -dumpversion ] && echo 12.2.1\nexit 0\n' > "$old/bin/arm-none-eabi-g++"
chmod +x "$old/bin/arm-none-eabi-g++"

lock=$(lock_of "[tc]
kind    = toolchain
version = 15.2.1
url     = $(url_of "$good")
sha256  = $good_sha
strip   = 1
dir     = tc
probe   = bin/arm-none-eabi-g++" toolchain)
root6=$tmp/root-toolchain
run "a matching installed toolchain is reused" ok "installed" "$lock" "$root6" \
    ARM_GNU_TOOLCHAIN_PATH="$fake" -- ensure tc
envs=$(COGITOR_DEPS_LOCK="$lock" COGITOR_DEPS_DIR="$root6" ARM_GNU_TOOLCHAIN_PATH="$fake" \
       $deps env tc)
printf '%s\n' "$envs" | grep -q fake-toolchain && pass || bad "env named no root: $envs"
# A subshell: the point is that the two lines are evaluable, not that the test process
# inherits a modified PATH for the cases that follow.
if (eval "$envs"
    [ "$(command -v arm-none-eabi-g++ 2>/dev/null)" = "$fake/bin/arm-none-eabi-g++" ]); then
    pass
else
    bad "eval-ing deps.sh env did not put the toolchain on PATH: $envs"
fi
# The workflows put `path` into the runner's env files, which store a line verbatim: a
# quote in this answer would travel into the value and the toolchain would vanish.
p=$(COGITOR_DEPS_LOCK="$lock" COGITOR_DEPS_DIR="$root6" $deps path tc)
case $p in
    *\"*|*\'*) bad "path came back quoted: $p" ;;
    *) [ -n "$p" ] && pass || bad "path printed nothing for a resolved toolchain" ;;
esac
run "verify reports the compiler version" ok "GCC 15.2.1" "$lock" "$root6" \
    ARM_GNU_TOOLCHAIN_PATH="$fake" -- verify tc
run "a mismatched version is not reused" fail "DEPS_OFFLINE" "$lock" "$root6" \
    ARM_GNU_TOOLCHAIN_PATH="$old" --offline -- ensure tc
run "and the reason is stated" fail "wants 15.2.1" "$lock" "$root6" \
    ARM_GNU_TOOLCHAIN_PATH="$old" --offline -- ensure tc
run "an override is used for a toolchain too" ok "fake-toolchain" "$lock" "$root6" \
    DEPS_DIR_TC="$fake" --offline -- ensure tc

# ------------------------------------------------------------------ host gate

root7=$tmp/root-host
lock=$(lock_of "[x]
kind   = archive
url    = "$(url_of "$tmp/does-not-exist")"
sha256 = $good_sha
ref    = 1.0
host   = macos
dir    = x
probe  = f" hostgate)
case $(uname -s) in
    Darwin) native=macos; foreign=linux ;;
    Linux) native=linux; foreign=macos ;;
    *) native=windows; foreign=macos ;;
esac
run "an entry for another platform is skipped" ok "skipped" "$lock" "$root7" -- ensure x
run "and verify refuses to answer for it either" ok "skipped" "$lock" "$root7" -- verify x
lock=$(lock_of "[y]
kind   = archive
url    = $(url_of "$good")
sha256 = $good_sha
ref    = 1.0
host   = $foreign
dir    = y
probe  = src/thing.c" foreign)
run "and nothing is fetched for it" ok "skipped" "$lock" "$root7" -- ensure y
lock=$(lock_of "[z]
kind   = archive
url    = $(url_of "$good")
sha256 = $good_sha
ref    = 1.0
strip  = 1
host   = $native
dir    = z
probe  = src/thing.c" native)
run "an entry for this platform is fetched" ok "fetched" "$lock" "$root7" -- ensure z

# ------------------------------------------------------------------ kind: container

lock=$(lock_of "[idf]
kind    = container
url     = espressif/idf
ref     = release-v5.5
matches = 5.5" container)
run "image prints tag:ref" ok "espressif/idf:release-v5.5" "$lock" "$tmp/root-image" -- image idf
run "image of a git entry is refused" fail "not a kind=container" "$real_lock" "$tmp/root-image" -- image freertos
mkdir -p "$tmp/idf"
printf '5.5.0\n' > "$tmp/idf/version.txt"
run "verify accepts the running IDF" ok "verified" "$lock" "$tmp/root-image" \
    IDF_PATH="$tmp/idf" -- verify idf
printf 'v5.5.2\r\n' > "$tmp/idf/version.txt"
run "a v-prefixed CRLF version still reads as 5.5" ok "idf 5.5" "$lock" \
    "$tmp/root-image" IDF_PATH="$tmp/idf" -- verify idf
printf '4.4.9\n' > "$tmp/idf/version.txt"
run "verify rejects another IDF" fail "lock expects 5.5" "$lock" "$tmp/root-image" \
    IDF_PATH="$tmp/idf" -- verify idf
# The release image has no version.txt at all, which is the case that made the header the
# evidence source: without it, verify would call a correct container a failure.
rm -f "$tmp/idf/version.txt"
mkdir -p "$tmp/idf/components/esp_common/include"
printf '#define ESP_IDF_VERSION_MAJOR   5\n#define ESP_IDF_VERSION_MINOR   5\n#define ESP_IDF_VERSION_PATCH   1\n' \
    > "$tmp/idf/components/esp_common/include/esp_idf_version.h"
run "verify reads the version header when there is no version.txt" ok "idf 5.5" \
    "$lock" "$tmp/root-image" IDF_PATH="$tmp/idf" -- verify idf
printf '#define ESP_IDF_VERSION_MAJOR   5\n#define ESP_IDF_VERSION_MINOR   4\n' \
    > "$tmp/idf/components/esp_common/include/esp_idf_version.h"
run "and rejects the header's own answer" fail "reports 5.4" "$lock" "$tmp/root-image" \
    IDF_PATH="$tmp/idf" -- verify idf
# An image tag nobody has pulled: the last branch has to be reached by absence of
# evidence, not by whatever happens to be in the local docker cache.
ghost=$(lock_of "[idf]
kind    = container
url     = example.invalid/no-such-image
ref     = v0
matches = 5.5" container-ghost)
run "verify without any evidence fails" fail "neither a version the container reports" \
    "$ghost" "$tmp/root-image" IDF_PATH="$tmp/idf-gone" -- verify idf

# ------------------------------------------------------------------ verify vs. disk

root8=$tmp/root-verify
lock=$(lock_of "[v]
kind  = git
url   = $(url_of "$origin")
ref   = v1.0
rev   = $rev
dir   = v
probe = src/thing.c" verify)
run "verify before ensure fails" fail "is missing" "$lock" "$root8" -- verify v
run "ensure fills the tree" ok "fetched" "$lock" "$root8" -- ensure v
run "verify accepts it" ok "verified" "$lock" "$root8" -- verify v
printf 'moved\n' > "$root8/v/src/thing.c"
run "verify sees a modified file" ok "verified" "$lock" "$root8" -- verify v
rm -f "$root8/v/src/thing.c"
run "verify sees a deleted file" fail "has no" "$lock" "$root8" -- verify v
printf 'back\n' > "$root8/v/src/thing.c"
rm -rf "$root8/v/.git"
run "verify sees a stripped checkout" fail "not a git checkout" "$lock" "$root8" -- verify v
git -C "$root8/v" init -q 2>/dev/null
run "verify of an unknown id is named" fail "unknown dependency" "$lock" "$root8" -- verify nosuch

# ------------------------------------------------------------------ report

printf '%s\n' "deps self-test: $checks checks, $fails failures"
[ "$fails" -eq 0 ] || exit 1
