# Method inline caches

The interpreter remembers Ruby method resolutions at individual call sites.
Two sends of the same name can therefore use different methods without
evicting each other on every iteration. Each hit still executes the method
with the current receiver and arguments.

## Try a polymorphic call

Build with `make`, then run the same call instruction with two alternating
receiver classes.

```sh
build/rubynho --stats --no-jit -e '
class First
  def amount
    1
  end
end
class Second
  def amount
    2
  end
end

a = First.new
b = Second.new
total = 0
i = 0
while i < 250000
  total += a.amount
  tmp = a
  a = b
  b = tmp
  i += 1
end
puts total
'
```

The program prints `375000`. With the default memory budget and no
intervening collections, `amount` has two cold misses and 249,998 hits.
The final `puts` is a built-in and contributes one more miss.

`rn_stats(L)` and `--stats` expose cumulative counters for each state.
`cache_hits` counts successful site probes and `cache_misses` counts
probes that required full dispatch. A miss may still benefit from the
separate name cache. Both counters exclude sends that bypass site probing,
such as calls with explicit blocks, splats, keyword arguments, setters using
assignment syntax, class receivers and instances with singleton methods.
The inline caches work with either JIT setting.

## Storage and correctness

Each state has 16 weak entries organized into eight pairs. An instruction
selects a pair using the bytecode offset and caller's code length. A hit
requires the exact caller function, instruction offset, receiver class and
immutable method symbol. Two distinct classes can share a pair. A third
entry replaces the older insertion. Collisions can increase misses.

On a miss, ordinary dispatch runs first. A successful send can install a
Ruby bytecode method only if the name cache still holds the matching
resolution. Long names or deep ancestor searches that consumed extra
instruction budget are ineligible. Native callbacks, built-ins and
negative lookups never populate a site. Cached calls retain the usual
arity, stack and call-depth checks.

Method and ancestor edits invalidate both caches. Garbage collection clears
them before reclaiming objects. No entry keeps an object alive. The VM never
patches the bytecode, and dumping a function produces identical bytes before
and after its sites warm up.

Run `make build/tests/vm/sites && build/tests/vm/sites` for counter,
invalidation, metering and bytecode round-trip checks. The broader
`make test` target includes this test.
