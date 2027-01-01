# Integer specialization in the interpreter

The interpreter combines short instruction sequences when it sees integer
operands at runtime. This works from the first execution, including with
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

For a call like `step(n - 1)`, loading `self` can also compute the integer
argument. The VM reserves the original three stack slots before combining
the loads and arithmetic. The send still checks the current method.

The checks cover operand types, local and constant indices, lexical depth,
flags, instruction bounds and the original stack peak. Signed division
and remainder use Ruby's floor convention. Overflow, division by zero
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

## Observing specialization

```sh
make
build/rubynho --no-jit --stats bench/integers.rb
```

The `specialized_ops` field in `rn_stats` and `--stats` counts the original
instructions handled by this integer fast path after the initial local load.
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
charges. A registered native function anywhere in the state disables this
shortcut. Method edits and collection invalidate the cache. The ordinary
send path handles blocks, keyword calls and overridden methods.
