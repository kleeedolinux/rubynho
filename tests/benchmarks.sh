#!/bin/sh
set -eu
exe=${1:-build/rubynho}
here=$(dirname "$0")/../bench
tmp=$(mktemp -d "${TMPDIR:-/tmp}/rubynho-bench.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
count=0
run() {
    "$exe" --steps 100000000 --stats "$@" >"$tmp/out" 2>"$tmp/stats" || {
        cat "$tmp/stats" >&2; exit 1
    }
    units=$(sed -n 's/^rubynho: instructions=\([0-9][0-9]*\) .*/\1/p' "$tmp/stats")
    test -n "$units"
}
check() {
    run "$@"
    cmp "$tmp/expected" "$tmp/out"
    work=$((units - loading))
    if [ "$work" != "${baseline:-$work}" ]; then
        echo "$*: expected $baseline work units, got $work" >&2; exit 1
    fi
    baseline=$work
}
benchmark() {
    input="$here/$1.rb"
    printf '%s\n' "$2" >"$tmp/expected"
    baseline=
    run -c "$input"; loading=$units
    for mode in --no-jit --jit --native-jit; do check "$mode" "$input"; done
    for flag in --compile --compile-compact; do
        image="$tmp/$1$flag"
        "$exe" "$flag" "$image" "$input"
        run -c --bytecode "$image"; loading=$units
        check --jit --bytecode "$image"
    done
    count=$((count + 1))
}
. "$here/workloads.sh"
printf '%d benchmarks matched output and execution work in all five modes\n' "$count"
