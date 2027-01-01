# Loop compilation

Rubynho starts in the bytecode VM. The default JIT translates hot integer
loops into a compact sequence of checked operations. A portable C evaluator
runs this sequence and fuses simple counter loops with optional additive
reductions. It also recognizes sums and differences selected by comparing
the counter, a floor quotient, a remainder or a bit mask with a fixed
value. Both arms must leave the bound, stride, divisor and comparison
target unchanged. The last completed quotient remains visible after the
loop. Each arm retains its own work charge. No executable memory is needed
in this mode.

The optional native backend emits machine code on little-endian LP64
AArch64 and x86-64 systems running macOS or Linux. The host must explicitly
enable it. For example, run the same program in all three modes.

```sh
program='i = 0; s = 0; while i < 100000; s += i * 3; i += 1; end; puts s'
build/rubynho --no-jit --stats -e "$program"
build/rubynho --jit --stats -e "$program"
build/rubynho --native-jit --stats -e "$program"
```

Each prints `14999850000`. To opt into native code from C, set both
`jit` and `native_jit` on the configuration passed to `rn_newstate`.
The host can suspend and resume compilation and execution of existing
traces with `rn_setjit`. The cache belongs to each function and is freed
when the function is collected.

## Checked batch arithmetic

The portable compiler can evaluate a whole batch of an ascending loop
such as `while i < limit; sum += i; i += step; end`. The bound and
positive stride must stay fixed. It computes the number of iterations
from the remaining work budget, the guard and the batch limit. For a
nonnegative counter it can sum the arithmetic progression directly.
A batch must fit the counter updates, the reduction and every intermediate
operation in signed 64-bit integers. If any check fails, execution retries
the ordinary trace. The VM can then promote the first overflowing operation.

## Coverage and counters

On the 32nd taken backedge, the compiler tries to lower a loop
with one exit comparison (`<`, `<=`, `>`, `>=`, `==`, or `!=`).
Supported operands include signed 64-bit integer constants and locals
in the current scope. Operations include assignment, addition,
subtraction, multiplication, signed floor division, negation, bitwise
operations and signed remainders. Captured outer
variables and general method calls continue in the VM.

Integer division and remainder accept constants and computed divisors
of either sign. Only a positive constant power of two becomes a bit mask.
For example, `-7 / 3` and `7 / -3` both produce `-3`. A zero divisor
or `INT64_MIN / -1` exits before the C division. The interpreter replays
that iteration to raise `ZeroDivisionError` or promote the result to a
larger integer. Earlier completed iterations keep their writes and charges.
The corresponding `INT64_MIN % -1` returns zero without using C remainder.

For a straight-line loop over one array local, the portable evaluator can
compile integer reads and one in-bounds integer write per iteration. It
accepts negative indexes. A later read of the same element observes the
pending write. The evaluator commits it only after all guards succeed and
the host budget check passes. A change of type, an out-of-range index or
an overflowing operation returns control to the interpreter at the start
of that iteration.

The portable evaluator fuses counted loops that access a single element
per iteration. The index can be the counter, a masked counter, or a
remainder with a positive divisor. For example, `sum += a[i % 3]` and
`a[i] += 1` can use this path. The loop bound, stride and mask must stay
fixed. A read and a later write through the same index share a bounds
and type check. Each iteration still checks for interruption and charges
its full bytecode cost before writing. Other supported array traces use
the general evaluator.

The interpreter and JIT share a check for built-in array access. Each
trace entry requires a cached lookup showing no Ruby override, a check
for registered C overrides, and sufficient call depth. Collection and
method edits clear the cache. Even with native execution enabled, array
references remain in C and never enter generated machine code.

### Small array literals

The portable compiler also handles a fresh array of one to eight integer
expressions assigned to a local before any other assignment in the body.
For example, the following loop creates a new pair on every iteration.

```ruby
i = 0
sum = 0
while i < 100000
  row = [i, i + 1]
  sum += row[1]
  i += 1
end
```

The compiler checks that the loop never reads the previous array, passes
the new array to another method or gives it a second name. Indexed reads
and one in-bounds write operate on a private copy. After the guards pass,
the evaluator charges through the literal, allocates the real array and
charges the remaining bytecodes. It keeps the last completed array and
integer assignments visible to the caller, including a captured closure.

An iteration that could reach the collection threshold or exhaust the
memory quota runs in the interpreter. This preserves the safe point after
allocation, where both the old local and the new operand are still live.
Forced collection builds use the interpreter for these allocations.
Run `build/rubynho --stats bench/gc.rb` to inspect the counters.

### Conditional loops

The portable evaluator supports one additional integer comparison in
the loop body, such as an `if` or `unless`. It compiles both paths,
executes the common prefix once per iteration, and runs only the selected
branch. Native mode uses the portable evaluator for these branches,
division and remainders that cannot be reduced to a bit mask.

With a nonnegative counter increasing by one, the compiler can count
the matching iterations of a periodic condition such as `i % 3 == 0`
or `(i & 7) != 4`. It sums the counter or a constant per path, charges
each path its own cost and retains the last remainder if the program
saved it. To rule out an overflow hidden by later cancellation, it
checks each path's contribution in isolation and their combined effect.
The terms on each path have one sign, so these endpoints and the starting
value bound every prefix of the batch.

### Summing quotients and remainders

With a fixed nonzero divisor and a counter that increases by one, the
portable evaluator can sum consecutive floor quotients or remainders in
groups. The [division workload](../bench/division.rb) uses a counter
comparison to switch from addition to subtraction.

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
puts sum # 35713785715
```

The compiler splits a batch at zero and wherever the counter or its
quotient changes its relation to the comparison target. Each interval
then adds or subtracts terms of one sign. Checking every endpoint
catches overflow that the final sum alone could hide. Within an interval
the evaluator counts the initial partial period, full periods and tail.
For negative divisors it can reflect the interval and reverse the sign
of the remainders. The last computed quotient or remainder stays visible.

If a bound, divisor or stride changes, or the grouped arithmetic cannot
be proven safe, evaluation falls back to individual operations. The
[division tests](../tests/jit/divmod.c) check the scalar and grouped
results, charged work, exceptional exits and partial writes at individual
instruction limits.

### Object calls

A straight-line loop can call several short, fixed-arity Ruby methods
and generated readers or writers. The portable compiler maps integer
fields to temporary slots. Aliases for the same object see the latest
assignment to a field, including writes through a different local.

If the receiver changes, the compiler follows local assignments through
a second iteration. It accepts a pair only when every object local
returns to its original object. For example, the following loop can
alternate between two classes with different implementations of `amount`.

```ruby
while i < limit
  sum += a.amount
  tmp = a
  a = b
  b = tmp
  i += 1
end
```

A move such as `@x += @dx` followed by `@y -= @dy` can use two checked
multiplications to compute the displacement of a batch. Each destination
must have a single update per path and its increment must remain fixed
across both paths. When receivers alternate, the first path executes one
extra time in an odd batch. Each update uses its own path count. A later
read of the first update, such as `@y += @x`, keeps per-iteration execution.

Each path has its own operations, writes and instruction cost. A batch
ending after an odd number of iterations publishes the swapped bindings.
Run `build/rubynho --stats bench/polymorphic.rb` to inspect the counters.

Every batch rechecks the caller's inline cache, receiver class, absence
of singleton methods, exact arity, field layout, types and call depth.
It rebuilds the trace from the current method. The loop cache retains
no field addresses. Longer rotations, conditional bodies and incompatible
methods fall back to the interpreter. No guest pointer
enters native code. The portable evaluator commits finished iterations
and replays an incomplete iteration through the VM, including earlier
side effects and any exception in that iteration.

### Limits and counters

Each function tracks at most eight loops. A loop can contain up to
128 bytecodes per path including the backedge and inlined methods. Traces
have space for eight locals, eight constants and 16 temporary values.
Integer fields and object references use part of the local slot allowance.

| Field from `rn_stats` | Cumulative count |
| --- | --- |
| `jit_compiles` | Verified traces produced, including each recompiled object batch |
| `jit_entries` | Trace batches started, portable and native |
| `jit_native_entries` | Batches actually executed by the native backend |
| `jit_exits` | Batches ending early, including failed guards and arithmetic exceptions |

A trace can compile but never run if a local fails its integer type check.
A zero native entry count can also indicate unsupported hardware,
insufficient memory, or a host policy that disallows executable mappings.

The [batch tests](../tests/jit/batches.c) compare grouped execution
with the general trace evaluator, including odd lengths, divergent
field deltas, opposite updates and overflow. They also interrupt Ruby
loops at individual budget cutoffs and compare captured fields, locals,
error messages and work totals with the interpreter.

## Safety boundaries

The verifier checks every operation and slot reference. A temporary is
defined once, and each output refers to a defined temporary. The native
leaf takes only a fixed array of unboxed integers and an iteration limit.
It has no object pointers or callbacks. It uses bounded slot offsets and
local branches. Constants remain in data slots.

Every entry checks local types and available instruction budget. Batches
are capped at 65,536 complete iterations and at the number affordable by
the remaining budget. For conditional loops the cap uses the longer
path, and each successful iteration charges only the bytecodes it
executed, including the backedge. An overflow or failed loop guard
leaves that iteration uncommitted. The VM resumes at the loop header and handles
the final comparison, side effects, integer promotion, or partial budget
exactly as it would during interpretation.

Native code uses one private page per loop, charged to the state memory
limit. The page starts writable. Publication flushes the instruction cache
and changes the mapping to read/execute before use. If publication fails,
the portable evaluator runs. No entitlement bypass or writable/executable
mapping is requested.

Native entry relies on platform calling conventions and executable memory.
For hosts requiring static indirect-call validation such as Clang CFI,
or hosts disallowing generated code, compile with `-DRN_NO_NATIVE_JIT`.
This retains portable loop compilation. Memory and instruction quotas
limit VM work. They do not provide process isolation.
