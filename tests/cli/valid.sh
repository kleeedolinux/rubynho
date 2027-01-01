# Sourced by run.sh. Keep options after the program in Ruby's ARGV.
printf '%s\n' 'puts 6 * 7' >"$tmp/program file.rb"
expect 42 "$exe" "$tmp/program file.rb"
printf '%s\n' 'puts 42' | expect 42 "$exe"
expect 42 "$exe" - <"$tmp/program file.rb"
expect '' "$exe" </dev/null
expect 'Syntax OK' "$exe" -c "$tmp/program file.rb"
expect 'Syntax OK' "$exe" -c -e 'puts "must not run"'
expect 42 "$exe" --no-jit -e 'puts 40 + 2'
expect 42 "$exe" --jit -e 'puts 7 * 6'
expect abc "$exe" --output 4 -e 'puts "abc"'

printf '%s\n' 'puts ARGV[0]' 'puts ARGV[1]' >"$tmp/args.rb"
expect 'two words
--help' "$exe" -- "$tmp/args.rb" 'two words' --help
expect '-v' "$exe" -e 'puts ARGV[0]' -- -v

"$exe" --help >"$tmp/help" || fail '--help failed'
grep -q 'Usage:' "$tmp/help" || fail 'missing usage text'
engine_version=$("$exe" -e 'puts RUBY_ENGINE_VERSION') || fail 'missing engine version'
expect "Rubynho $engine_version" "$exe" --version
expect 42 "$exe" --stats -e 'puts 42' 2>"$tmp/stats"
grep -q '^rubynho: ' "$tmp/stats" || fail 'missing statistics on stderr'

# Exercise source buffer growth and preserve argument bytes without shell parsing.
awk 'BEGIN { for (i=0; i<500; i++) print "# test comment"; print "puts 42" }' >"$tmp/long.rb"
expect 42 "$exe" "$tmp/long.rb"
expect 'a; b *' "$exe" --memory 16777216 --depth 16 --output 128 --steps 5000 -e 'puts ARGV[0]' 'a; b *'

# A hot loop must preserve its result in each execution mode, including fallback.
loop='i = 0; sum = 0; while i < 1000; sum += i; i += 1; end; puts sum'
for mode in --jit --no-jit --native-jit; do
    expect 499500 "$exe" "$mode" -e "$loop"
done
expect 499500 "$exe" --stats --jit -e "$loop" 2>"$tmp/stats"
grep -Eq 'jit_entries=[1-9]' "$tmp/stats" || fail 'portable JIT did not run'
grep -q 'jit_native_entries=0' "$tmp/stats" || fail 'portable mode entered native code'
expect 499500 "$exe" --stats --no-jit -e "$loop" 2>"$tmp/stats"
grep -q 'jit_compiles=0' "$tmp/stats" || fail '--no-jit compiled code'
