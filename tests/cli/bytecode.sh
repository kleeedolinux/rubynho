# Sourced by run.sh. Only explicitly marked inputs use the bytecode loader.
src="$tmp/program with args.rb"
artifact="$tmp/program with args.rnb"
cat >"$src" <<'RUBY'
def greet(name)
  "Hello " + name
end
puts greet(ARGV[0])
puts ARGV[1]
puts __FILE__
RUBY
expect '' "$exe" --compile "$artifact" "$src"
[ -s "$artifact" ] || fail 'missing bytecode'
expect 'Bytecode OK' "$exe" -c --bytecode "$artifact"
expect "Hello two words
--stats
$src" "$exe" --bytecode "$artifact" 'two words' --stats
reject "$exe" "$artifact"
reject "$exe" --bytecode "$src"
compact="$tmp/small.rnb"
expect '' "$exe" --compile-compact "$compact" "$src"
[ "$(wc -c < "$compact")" -lt "$(wc -c < "$artifact")" ] || fail 'compact image did not shrink'
expect 'Bytecode OK' "$exe" -c --bytecode "$compact"
expect "Hello two words
--stats
$src" "$exe" --bytecode "$compact" 'two words' --stats
reject "$exe" --compile-compact "$compact" -e '1'
reject "$exe" --compile-compact "$tmp/no.rnb" --compile "$tmp/no2.rnb" "$src"
reject "$exe" --compile-compact "$tmp/no.rnb" --bytecode "$artifact"
reject "$exe" -c --compile-compact "$tmp/no.rnb" -e '1'
reject "$exe" --compile-compact
expect '' "$exe" --compile-compact "$tmp/lines.rnb" -e 'x=4

x / 0'
reject "$exe" --bytecode "$tmp/lines.rnb"
grep -q -- '-e:3:' "$tmp/error" || fail 'lost compact source line'

# Compiling cannot overwrite an existing file or follow an output symlink.
cp "$artifact" "$tmp/first.rnb"
reject "$exe" --compile "$artifact" -e 'puts 1'
cmp "$artifact" "$tmp/first.rnb" || fail 'overwrote bytecode'
ln -s "$artifact" "$tmp/link.rnb"
reject "$exe" --compile "$tmp/link.rnb" -e 'puts 2'
cmp "$artifact" "$tmp/first.rnb" || fail 'followed output symlink'
reject "$exe" --compile "$src" "$src"
reject "$exe" --compile "$tmp/failed.rnb" -e '1 +'
reject "$exe" --steps 1 --compile "$tmp/failed.rnb" "$src"
[ ! -e "$tmp/failed.rnb" ] || fail 'partial bytecode left after failure'

# Inline source and stdin both support binary strings.
printf '%s\n' 'print "a\0b"' | expect '' "$exe" --compile "$tmp/binary.rnb" -
"$exe" --bytecode "$tmp/binary.rnb" >"$tmp/binary.out"
printf 'a\000b' >"$tmp/binary.expected"
cmp "$tmp/binary.expected" "$tmp/binary.out" || fail 'binary string mismatch'
expect '' "$exe" --compile "$tmp/hot.rnb" -e 'i = 0; while i < 2000; i += 1; end; puts i'
for mode in --no-jit --jit --native-jit; do
    expect 2000 "$exe" "$mode" --stats --bytecode "$tmp/hot.rnb" 2>"$tmp/stats"
    reject "$exe" "$mode" --steps 1000 --bytecode "$tmp/hot.rnb"
    grep -q 'instruction limit' "$tmp/error" || fail "bytecode budget did not apply with $mode"
done
for key in cache_hits cache_misses shape_count shape_hits specialized_ops inlined_calls gc_steps gc_max_step; do
    grep -Eq " $key=[0-9]+" "$tmp/stats" || fail "missing --stats counter $key"
done
reject "$exe" --memory 1 --bytecode "$tmp/hot.rnb"
reject "$exe" --output 1 --bytecode "$tmp/hot.rnb"
reject "$exe" --steps 1 -c --bytecode "$tmp/hot.rnb"

# Check mode and execution both reject damaged artifacts.
dd if="$artifact" of="$tmp/short.rnb" bs=1 count=12 2>/dev/null
printf 'x' >>"$tmp/first.rnb"
for input in "$tmp/first.rnb" "$tmp/short.rnb"; do
    reject "$exe" -c --bytecode "$input"
    reject "$exe" --bytecode "$input"
    [ ! -s "$tmp/out" ] || fail 'damaged bytecode ran'
done

reject "$exe" --compile
reject "$exe" --bytecode
reject "$exe" --bytecode -
reject "$exe" --bytecode "$tmp/missing.rnb"
reject "$exe" --compile "$tmp/conflict.rnb" --bytecode "$artifact"
reject "$exe" -c --compile "$tmp/conflict.rnb" -e '1'
reject "$exe" --compile "$tmp/conflict.rnb" "$src" unexpected
