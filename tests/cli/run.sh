#!/bin/sh
set -eu
exe=${1:-build/rubynho}
tmp=$(mktemp -d "${TMPDIR:-/tmp}/rubynho-cli.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT

fail() {
    printf 'CLI test failed: %s\n' "$*" >&2
    exit 1
}

expect() {
    expected=$1
    shift
    actual=$("$@") || fail "unexpected failure from $*"
    [ "$actual" = "$expected" ] || fail "$* printed '$actual', expected '$expected'"
}

reject() {
    result=0
    "$@" >"$tmp/out" 2>"$tmp/error" || result=$?
    case $result in
        1|2) ;;
        *) cat "$tmp/error" >&2; fail "unexpected status $result from $*" ;;
    esac
    [ -s "$tmp/error" ] || fail "no diagnostic from $*"
    if grep -Eq 'AddressSanitizer|UndefinedBehaviorSanitizer|runtime error:' "$tmp/error"; then
        cat "$tmp/error" >&2
        fail "sanitizer error from $*"
    fi
}

here=$(dirname "$0")
. "$here/valid.sh"
. "$here/errors.sh"
. "$here/bytecode.sh"
reject "$exe" --gc-step 0
reject "$exe" --gc-step garbage
expect 2000 "$exe" --gc-step 4 --stats -e 'i = 0; while i < 2000; a = [i]; i += 1; end; puts i' 2>"$tmp/gc"
grep -Eq 'gc_steps=[1-9][0-9]* gc_max_step=4 ' "$tmp/gc" || fail "incremental GC did not run"
printf '%s\n' 'CLI tests passed'
