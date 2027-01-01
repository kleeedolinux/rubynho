# Loop compilation

Rubynho starts in the bytecode VM. The default JIT translates hot integer
loops into a compact sequence of checked operations. A portable C evaluator
runs this sequence and fuses simple counter loops with optional additive
reductions. It also recognizes sums and differences selected by comparing
a remainder or bit mask with a constant. The bound, stride and filter must
stay fixed. Each arm retains its own work charge. No executable memory is
needed in this mode.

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

## Coverage and counters

On the 32nd taken backedge, the compiler tries to lower a loop
with one exit comparison (`<`, `<=`, `>`, `>=`, `==`, or `!=`).
Supported operands include signed 64-bit integer constants and locals
in the current scope. Operations include assignment, addition,
subtraction, multiplication, signed floor division, negation, bitwise
operations and remainders with a positive constant divisor. Allocation, captured outer variables
and general method calls continue in the VM.

Integer division accepts constants and computed divisors of either sign.
For example, `-7 / 3` and `7 / -3` both produce `-3`. A zero divisor
or `INT64_MIN / -1` exits before the C division. The interpreter replays
that iteration to raise `ZeroDivisionError` or promote the result to a
larger integer. Earlier completed iterations keep their writes and charges.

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

The portable evaluator supports one additional integer comparison in
the loop body, such as an `if` or `unless`. It compiles both paths,
executes the common prefix once per iteration, and runs only the selected
branch. Native mode uses the portable evaluator for these branches,
division and remainders whose divisors are not powers of two.

### Object calls

A straight-line loop can call one short, fixed-arity Ruby method on an
invariant receiver local. Run `build/rubynho --stats bench/fields.rb`
to see the counters. The portable compiler translates integer field reads
and writes into temporary integer slots. An instance variable referenced
multiple times uses the same slot, including after an assignment.

Every batch rechecks the caller's inline cache, receiver class, absence
of singleton methods, exact arity, field layout, types and call depth.
It rebuilds the trace from the current method. The loop cache retains
no field addresses. A second send, changing receiver, conditional body
or incompatible method falls back to the interpreter. No guest pointer
enters native code. The portable evaluator commits finished iterations
and replays an incomplete iteration through the VM, including earlier
side effects and any exception in that iteration.

### Limits and counters

Each function tracks at most eight loops. A loop can contain up to
128 bytecodes including the backedge and any inlined method. Traces
have space for eight locals, eight constants and 16 temporary values.
Integer fields and the receiver use part of the local slot allowance.

| Field from `rn_stats` | Cumulative count |
| --- | --- |
| `jit_compiles` | Verified traces produced, including each recompiled object batch |
| `jit_entries` | Trace batches started, portable and native |
| `jit_native_entries` | Batches actually executed by the native backend |
| `jit_exits` | Batches ending early, including failed guards and arithmetic exceptions |

A trace can compile but never run if a local fails its integer type check.
A zero native entry count can also indicate unsupported hardware,
insufficient memory, or a host policy that disallows executable mappings.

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
