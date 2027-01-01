#!/bin/sh
# Process timings include startup, compilation and VM teardown.
set -eu
exe=${1:-build/rubynho}
repeats=${REPEATS:-5}
here=$(dirname "$0")
if [ "$exe" = --paired ]; then
    host=${2:?missing paired benchmark host}
    printf 'Median CPU time after compilation, 21 alternating pairs, microseconds\n'
    printf '%-14s%14s%14s\n' workload mruby Rubynho
    benchmark() { "$host" "$1" "$2" < "$here/$1.rb"; }
    . "$here/workloads.sh"
    exit 0
fi
if [ "$exe" = --embedded ]; then
    host=${2:?missing benchmark host}
    printf 'Median CPU time for rn_pcall in microseconds, 21 trials, default JIT\n'
    printf '%-14s%12s%16s%14s\n' workload us work_units jit_entries
    benchmark() { "$host" "$1" "$2" < "$here/$1.rb"; }
    . "$here/workloads.sh"
    exit 0
fi
tmp=$(mktemp -d "${TMPDIR:-/tmp}/rubynho-bench.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
${CC:-cc} -O2 -std=c11 "$here/time.c" -o "$tmp/time"

if [ -n "${PAIR_MRUBY:-}" ]; then
    if [ -n "${BASELINE:-}" ]; then
        echo 'Choose either PAIR_MRUBY or BASELINE.' >&2
        exit 1
    fi
    "$PAIR_MRUBY" --version
    "$exe" --version
    printf 'Default modes, median wall time in ms, %s alternating trials per engine\n' "$repeats"
    printf '%-14s%12s%12s\n' 'workload' 'mruby' 'Rubynho'
elif [ -n "${BASELINE:-}" ]; then
    printf 'Baseline %s, current %s\n' "$BASELINE" "$exe"
    printf 'Default JIT, median wall time in ms, %s alternating trials per build\n' "$repeats"
    printf '%-14s%12s%12s\n' 'workload' 'baseline' 'current'
else
    if [ -z "${MRUBY:-}" ]; then
        if [ -x build/reference/mruby ]; then
            MRUBY=build/reference/mruby
        else
            MRUBY=$(command -v mruby || :)
        fi
    fi
    "$exe" --version
    if [ -n "$MRUBY" ]; then "$MRUBY" --version; fi
    printf 'Median wall time in ms, %s trials per cell (lower is faster)\n' "$repeats"
    printf '%-14s%12s%12s' 'workload' 'VM' 'JIT'
    if [ "${NATIVE:-0}" = 1 ]; then printf '%12s' 'native'; fi
    if [ -n "$MRUBY" ]; then printf '%12s' 'mruby'; fi
    printf '\n'
fi

# Keep diagnostic printing outside all timed processes.
measure_jit() {
    engine=$1
    counter=$2
    if ! "$exe" --steps 100000000 "$engine" --stats "$script" >"$tmp/out" 2>"$tmp/stats"; then
        cat "$tmp/stats" >&2
        exit 1
    fi
    [ "$(cat "$tmp/out")" = "$expected" ] || { echo "Unexpected result: $script" >&2; exit 1; }
    grep -q " $counter=" "$tmp/stats" || { echo "Missing counter: $counter" >&2; exit 1; }
    value=$("$tmp/time" "$repeats" "$expected" "$exe" --steps 100000000 "$engine" "$script")
    if grep -q " $counter=0" "$tmp/stats"; then value="${value}*"; fi
    printf '%12s' "$value"
}

measure() {
    value=$("$tmp/time" "$repeats" "$expected" "$@")
    printf '%12s' "$value"
}

benchmark() {
    expected=$2
    script="$here/$1.rb"
    printf '%-14s' "$1"
    if [ -n "${PAIR_MRUBY:-}" ]; then
        "$tmp/time" --pair "$repeats" "$expected" "$PAIR_MRUBY" "$exe" "$script"
        return
    fi
    if [ -n "${BASELINE:-}" ]; then
        "$tmp/time" --pair "$repeats" "$expected" "$BASELINE" "$exe" --steps 100000000 --jit "$script"
        return
    fi
    measure "$exe" --steps 100000000 --no-jit "$script"
    measure_jit --jit jit_entries
    if [ "${NATIVE:-0}" = 1 ]; then
        measure_jit --native-jit jit_native_entries
    fi
    if [ -n "$MRUBY" ]; then measure "$MRUBY" "$script"; fi
    printf '\n'
}

. "$here/workloads.sh"
if [ -z "${BASELINE:-}" ] && [ -z "${PAIR_MRUBY:-}" ]; then
    printf '%s\n' '* Requested JIT backend was not entered during an untimed check.'
fi
