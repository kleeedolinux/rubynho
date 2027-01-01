# Bytecode specialization in the interpreter

The interpreter combines short instruction sequences when it sees small
Integer or Float operands. This works from the first execution, including with
`--no-jit`. It uses the original bytecode and allocates no code cache.
A function can therefore run on integers, switch to other Ruby values,
and be serialized without changing any instruction.

A local load can consume a second local or constant followed by a checked
binary operation. The interpreter also handles two common continuations
in the same dispatch.

| Ruby example | Additional work in that dispatch |
| --- | --- |
| `sum += i` as a statement | Store the result and discard the expression value |
| `if i < limit` | Consume the boolean and select the next instruction |

For a call like `step(n - 1)`, loading `self` can also compute the numeric
argument. The VM reserves the original three stack slots before combining
the loads and arithmetic. The send still checks the current method.

The checks cover operand types, local and constant indices, lexical depth,
flags, instruction bounds and the original stack peak. Signed integer division
and remainder use Ruby's floor convention. Integer overflow, division by zero
and unsupported operations fall back to the ordinary VM.
Taken jumps unwind rescue handlers as usual.

Each original instruction still costs one unit and polls for interruption.
If the remaining budget cannot cover a group, the VM can execute a shorter
prefix and resume normal dispatch. A store takes effect before the poll
for the following discard. An interrupt reports the corresponding source
line.

A direct assignment statement such as `previous = current` can combine
the local load, store and discard for any value type. The VM preserves
the original stack requirement and the incremental GC write barrier.
The store and discard contribute two specialized instructions.

## Floating point

For `x += dx` or `if x < limit`, either operand can be a Float.
The VM specializes addition, subtraction, multiplication, division and
comparisons. The same type checks apply to arithmetic on the operand
stack. A mixed comparison with an integer outside the range from
`-2**53` to `2**53` uses the exact numeric comparator. This preserves
`9007199254740993 > 9007199254740992.0`.

The ordinary division code handles both signs of zero, including
`1.0 / -0.0`. A comparison with NaN follows Ruby's unordered rules,
so `<=>` returns `nil`. Remainders, powers and heap integers also use
the general numeric implementation.

The [floating point tests](../tests/vm/float_ops.c) compare the local
and stack paths with ordinary arithmetic, including signed zero,
infinities, NaN and precision boundaries. They check each work budget
through a mixed update and comparison, including an exhausted stack.

## Observing specialization

```sh
make
build/rubynho --no-jit --stats bench/integers.rb
```

The `specialized_ops` field in `rn_stats` and `--stats` counts the additional
instructions combined with the initial instruction in each group.
A pair with its binary operation contributes two, a conditional jump raises
the count to three, and a store plus discard raises it to four. These units
are already included in `instructions`. JIT batches have separate counters.

Run `build/rubynho --no-jit --stats bench/division.rb` to inspect the
interpreter on the following workload. With the default JIT, Rubynho
0.4.1 also compiles the loop. Its expected output is `35713785715`.

```ruby
i = 0
sum = 0
while i < 2000000
  part = i / 7
  if i >= 1500000
    sum -= part
  else
    sum += part
  end
  i += 1
end
puts sum
```

## Local measurements

On arm64 macOS with Apple Clang 21 and `-O3`, two runs compared the earlier
operand-pair optimization with the extended dispatch above. The binaries
shared the CLI and all library objects except the interpreter. Each run
alternated binaries, discarded one warmup per binary and measured nine
`--no-jit` processes per binary. The table shows the range of the two
median process CPU times. Wall time varied with concurrent work.

| Workload | Earlier VM | Extended VM | Specialized instructions |
| --- | ---: | ---: | ---: |
| `bench/integers.rb` | 225–232 ms | 151–173 ms | 33,000,003 |
| Division and branches | 254–258 ms | 193–196 ms | 35,000,003 |

Both versions produced the same results and charged the same instruction
counts. Timing is machine dependent. The checks in `tests/vm/specialize.c`
cover bytecode stability, quota cutoffs, source lines, stack exhaustion,
invalid operands and fallback behavior.

## Common built-in calls

A zero-argument send can reuse the name cache after an unmetered lookup
found no Ruby override for the same receiver class and frozen symbol. The
interpreter uses this path for small integer `to_s`, string size, byte size,
emptiness and case conversion, plus array and hash size and emptiness.
It checks the call-depth budget and preserves the normal character scan
charges. When the host has registered native functions, the VM checks the
specific name before each shortcut. Method edits and collection invalidate
the cache. The ordinary send path handles blocks, keyword calls and
overridden methods.

## Strings in loops

Two combinations can avoid a temporary allocation after both operations
have warmed up. A cache miss, an override or a potential collection between
the two instructions sends execution through the ordinary operations.

| Expression | Work performed |
| --- | --- |
| `prefix + n.to_s` or `"id:#{n}"` | For a String prefix and a signed 64-bit Integer, emit decimal digits into a 20-byte local buffer. Allocate a fresh mutable String and extend the prefix hash with those digits. |
| `name.upcase.length` | For ASCII, the case conversion preserves byte and character counts. The VM returns the count directly. This also works for `downcase` and the queries `size` and `bytesize` when both lookups are cached. |

The first combination still charges for every byte in the result. The
second charges twice for the conversion and once more for a character
count. As usual, `bytesize` needs no character scan. Each combination
counts one extra specialized instruction. Non-ASCII case conversion follows
the normal mapping rules, including expansions such as `"ß".upcase`.

When two local loads precede a simple send, the VM can group the second
load and the send with the first load. It reserves both original stack
slots and roots both values before any fallback call. A built-in result
can also go directly into a local, including a checked integer update
such as `sum += name.length`. Pending collector work, arithmetic overflow
and short budgets leave these steps to ordinary dispatch.

Run `build/rubynho --no-jit --stats bench/strings.rb` to inspect the counts.
[The tests](../tests/string/chains.c) compare cold and warm dispatch at every
budget cutoff, with distinct source lines for each instruction. They also
exercise Ruby and native overrides, Unicode expansion and decimal boundaries.
