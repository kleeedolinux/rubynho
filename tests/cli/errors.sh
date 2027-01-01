# Sourced by run.sh. Keep failing programs finite even if limits regress.
reject "$exe" --unknown
reject "$exe" -e
reject "$exe" "$tmp/missing.rb"

for flag in --steps --memory --output --depth; do
    reject "$exe" "$flag"
    for value in '' 0 -1 +1 ' 1' '1 ' 1x 18446744073709551616; do
        reject "$exe" "$flag" "$value" -e '1'
    done
done

reject "$exe" -e '1 +'
reject "$exe" -c -e '1 +'
reject "$exe" -e '1 / 0'
reject "$exe" --memory 1 -e '1'
reject "$exe" --memory 1048576 -e '"abc" * 1048576'
grep -q 'memory limit' "$tmp/error" || fail 'allocation budget did not apply'
for mode in --jit --no-jit --native-jit; do
    reject "$exe" "$mode" --steps 1000 -e 'i = 0; while i < 1000; i += 1; end'
    grep -q 'instruction limit' "$tmp/error" || fail "instruction budget did not apply with $mode"
done
reject "$exe" --output 3 -e 'puts "abcd"'
grep -q 'output limit' "$tmp/error" || fail 'output budget did not apply'
[ "$(wc -c <"$tmp/out")" -le 3 ] || fail 'wrote beyond output limit'
reject "$exe" --depth 2 -e 'def down(n); if n > 0; down(n - 1); end; end; down(8)'
grep -q 'call depth limit' "$tmp/error" || fail 'call depth did not apply'
reject "$exe" -e 'File.read(ARGV[0])' "$tmp/program file.rb"
reject "$exe" -e 'ENV["PATH"]'
reject "$exe" -e 'Process.pid'

# Do not silently truncate at embedded NULs or trust unbounded input files.
printf 'puts 1\000puts 2\n' >"$tmp/nul.rb"
reject "$exe" "$tmp/nul.rb"
dd if=/dev/zero of="$tmp/large.rb" bs=1048576 count=4 2>/dev/null
printf '\n' >>"$tmp/large.rb"
reject "$exe" "$tmp/large.rb"

# Explicit syntax checks report source locations and avoid running earlier code.
printf '%s\n' 'puts 1' 'x = )' >"$tmp/syntax.rb"
reject "$exe" -c "$tmp/syntax.rb"
[ ! -s "$tmp/out" ] || fail 'syntax check ran invalid program'
grep -q 'syntax.rb:2:' "$tmp/error" || fail 'missing syntax error location'
