#!/bin/sh
# Compare complete images with the same relative source paths and line data.
set -eu
exe=${1:-build/rubynho}
tmp=$(mktemp -d "${TMPDIR:-/tmp}/rubynho-images.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
here=$(dirname "$0")
v1=0
v2=0
printf '%-14s%12s%12s\n' 'workload' 'v1 (bytes)' 'v2 (bytes)'
benchmark() {
    input="$here/$1.rb"
    "$exe" --compile "$tmp/$1.v1" "$input"
    "$exe" --compile-compact "$tmp/$1.v2" "$input"
    printf '%s\n' "$2" > "$tmp/expected"
    for image in "$tmp/$1.v1" "$tmp/$1.v2"; do
        "$exe" --bytecode "$image" > "$tmp/actual"
        cmp "$tmp/expected" "$tmp/actual"
    done
    before=$(wc -c < "$tmp/$1.v1")
    after=$(wc -c < "$tmp/$1.v2")
    v1=$((v1 + before))
    v2=$((v2 + after))
    printf '%-14s%12d%12d\n' "$1" "$before" "$after"
}
. "$here/workloads.sh"
printf '%-14s%12d%12d\n' total "$v1" "$v2"
