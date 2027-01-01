#!/bin/sh
# Each snippet runs in its own process. Exact stdout, including final LF, is significant.
set -eu
usage() {
    echo "Usage: sh $0 RUBYNHO [--extended|--strict] or RUBY4=ruby sh $0 --oracle-only" >&2
    exit 2
}
[ "$#" -ge 1 ] && [ "$#" -le 2 ] || usage
vm=$1
mode=${2:-baseline}
jit=--jit
if [ "${RN_COMPAT_NATIVE:-0}" = 1 ]; then jit=--native-jit; fi
case "$mode" in baseline|--extended|--strict) ;; *) usage ;; esac
if [ "$vm" = --oracle-only ]; then
    [ "$#" = 1 ] && [ -n "${RUBY4:-}" ] || usage
    mode=--strict
elif ! command -v "$vm" >/dev/null; then
    echo "No Rubynho executable at $vm" >&2
    exit 2
fi
if [ -n "${RUBY4:-}" ]; then
    "$RUBY4" --disable-gems -e 'abort "RUBY4 must be Ruby 4.x" unless RUBY_VERSION.start_with?("4."); puts RUBY_DESCRIPTION'
fi

tmp=$(mktemp -d "${TMPDIR:-/tmp}/rubynho-compat.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
trap 'exit 2' HUP INT TERM
awk -v dir="$tmp" '
function fail() { print "Invalid case at " FILENAME ":" FNR > "/dev/stderr"; exit 2 }
function finish() {
    if (name == "") return
    if (!code || !expected) fail()
    close(input)
    close(output)
}
/^# case / {
    finish()
    if (NF != 4 || $3 !~ /^(baseline|extended)$/ || $4 !~ /^[a-z0-9-]+$/ || seen[$4]++) fail()
    name = $4
    input = dir "/" name ".rb"
    output = dir "/" name ".out"
    code = expected = 0
    print $3, name
    next
}
/^#=>($| )/ { print substr($0, 5) > output; expected++; next }
/^$/ { next }
{ if (name == "" || expected || FNR == 1) fail(); print > input; code++ }
END { finish(); if (name == "") fail() }
' "$(dirname "$0")"/cases/*.rb > "$tmp/list"

total=0 passed=0 unsupported=0 failed=0 status=0
while read -r suite name; do
    if [ "$mode" = baseline ] && [ "$suite" = extended ]; then continue; fi
    total=$((total + 1))
    source="$tmp/$name.rb"
    expected="$tmp/$name.out"
    if [ -n "${RUBY4:-}" ]; then
        if ! "$RUBY4" --disable-gems "$source" > "$tmp/oracle" ||
           ! diff -u "$expected" "$tmp/oracle"; then
            echo "Ruby 4 fixture mismatch: $name" >&2
            exit 2
        fi
    fi
    [ "$vm" != --oracle-only ] || continue
    if [ "${RN_COMPAT_BYTECODE:-0}" != 0 ]; then
        case "$RN_COMPAT_BYTECODE" in
            1) compile=--compile ;;
            2) compile=--compile-compact ;;
            *) echo 'RN_COMPAT_BYTECODE must be 0, 1 or 2' >&2; exit 2 ;;
        esac
        "$vm" "$compile" "$tmp/$name.rnyb" "$source"
        "$vm" -c --bytecode "$tmp/$name.rnyb" > "$tmp/check"
        set -- --bytecode "$tmp/$name.rnyb"
    else
        set -- "$source"
    fi
    result=pass
    for variant in "$jit" --no-jit; do
        actual="$tmp/$variant"
        rc=0
        (ulimit -t 5; ulimit -f 2048; exec "$vm" "$variant" "$@") > "$actual" 2> "$tmp/errors" || rc=$?
        if [ -s "$tmp/errors" ] &&
           grep -Eq 'AddressSanitizer|UndefinedBehaviorSanitizer|:[0-9]+:[0-9]+: runtime error:' "$tmp/errors"; then
            cat "$tmp/errors" >&2
            echo "Sanitizer diagnostic in $name ($variant)" >&2
            exit 1
        fi
        if [ "$rc" = 0 ]; then
            if ! cmp -s "$expected" "$actual"; then
                result=fail
                echo "FAIL $name ($variant): stdout differs"
                diff -u "$expected" "$actual" | head -n 12
            fi
        else
            if [ "$rc" -lt 126 ] &&
               grep -Eiq 'syntax|unsupported|not implemented|undefined method|[.]rb:[0-9]+:[0-9]+: (unexpected|expected|invalid)' "$tmp/errors"; then
                if [ "$result" != fail ]; then result=unsupported; fi
            else
                result=fail
                if [ "$rc" -ge 126 ]; then status=1; fi
            fi
            echo "$result $name ($variant, exit $rc): $(head -n 1 "$tmp/errors")"
        fi
        if [ "$variant" = "$jit" ]; then jit_rc=$rc; fi
    done
    if [ "$jit_rc" != "$rc" ] || ! cmp -s "$tmp/$jit" "$tmp/--no-jit"; then
        echo "FAIL $name: execution modes disagree"
        result=fail
        status=1
    fi
    case "$result" in
        pass) passed=$((passed + 1)); continue ;;
        unsupported) unsupported=$((unsupported + 1)) ;;
        fail) failed=$((failed + 1)) ;;
    esac
    if [ "$suite" = baseline ] || [ "$mode" = --strict ]; then status=1; fi
done < "$tmp/list"
[ "$total" -gt 0 ] || exit 2
if [ "$vm" = --oracle-only ]; then
    echo "Ruby 4 verified $total fixture outputs"
else
    echo "Ruby compatibility ($jit and --no-jit): $passed/$total passed, $unsupported unsupported, $failed failed"
fi
exit "$status"
