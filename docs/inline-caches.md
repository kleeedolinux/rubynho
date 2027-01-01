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
`cache_hits` counts calls using a cached resolution and `cache_misses` counts
probes that required full dispatch. A miss may still benefit from the
separate name cache. Both counters exclude sends that bypass site probing,
such as calls with explicit blocks, splats, keyword arguments, class
receivers and instances with singleton methods. Ordinary setter calls
can use a site. The assignment expression still returns its final argument.
The inline caches work with either JIT setting.

## Storage and correctness

Each state has 16 weak entries organized into eight pairs. An instruction
selects a pair using the bytecode offset and caller's code length. A hit
requires the exact caller function, instruction offset, receiver class and
immutable method symbol. When the first pair fills, the VM checks up
to three more adjacent pairs, wrapping around the table. This keeps
alternating receiver classes and nearby accessors from repeatedly
evicting each other. If all eight candidates are occupied, a new entry
replaces the older insertion in the first pair.

On a miss, ordinary dispatch runs first. A successful send can install a
bytecode method or generated accessor if the name cache still holds the matching
resolution. Long names or deep ancestor searches that consumed extra
instruction budget are ineligible. Native callbacks, built-ins and
negative lookups never populate a site. Cached calls retain the usual
arity, stack and call-depth checks.

A cached accessor carries the field name. On each call the interpreter
checks the current receiver's [layout and field name](shapes.md) before
reading or overwriting an existing slot. Writers preserve the previous
value for incremental GC. Creating a field and accessing long names
still use the ordinary hash path.

Method and ancestor edits invalidate both caches. Garbage collection clears
them before reclaiming objects. No entry keeps an object alive. The VM never
patches the bytecode, and dumping a function produces identical bytes before
and after its sites warm up.

Run `make build/tests/vm/sites && build/tests/vm/sites` for counter,
invalidation, metering and bytecode round-trip checks. The broader
`make test` target includes this test.

## Short methods

A site classifies the body of a fixed-arity method on a cold call. The
interpreter can inline a simple return, field read or assignment, binary
integer expression, or up to four consecutive arithmetic field updates.
Mutable string literals, closures, optional arguments, nested sends and
new fields take the ordinary path. The interpreter still checks the call
depth, operand stack peak, parameter count and remaining work.

An integer comparison can also select a simple return without creating
a frame. For example, the base case of a recursive method can return
an argument immediately. The VM checks the selected path, charges only
its executed instructions and uses the original source lines for errors.
An arm requiring allocation or an unrecognized call runs in the ordinary VM.

For `@x += dx`, the interpreter can use the same verified slot for the
read and the write. A subsequent `@y += @x` reads the new value of `@x`.
The VM checks all operands and stages the changes before writing.
On overflow, a type change, a missing field or a partial budget, it runs
the original method from the beginning with no speculative writes.
On a successful check, the interpreter polls for interruption at each
bytecode and publishes each assignment at its original instruction.

The [object send test](../tests/vm/object_send.c) compares a warm cache
with ordinary dispatch at every instruction budget through a sequence of
overlapping updates. It checks visible writes, error locations and costs
as well as invalidation after collection and method redefinition.

`inlined_calls` counts completed frame-free bytecode calls in both the
interpreter and [portable loop compiler](jit.md). A generated accessor
can hit a cache without incrementing that counter. Recompile C and C++
hosts against the matching header because 0.5.0 extends `rn_Stats`.

## Reusing recursive integer results

With the default JIT setting, a conditional site can also specialize a
short method with one required integer argument that calls itself. The
VM first checks the whole method, including both arms. Eligible bodies
use a comparison with a simple base case, local reads, integer constants,
arithmetic, branches and sends of the same method name. Every recursive
send must target the original receiver. Writes, field reads, blocks, other
method names and captured locals make a method ineligible.

For example, subproblems in this expression repeat within one call.

```ruby
def ways(n)
  return 1 if n <= 0
  ways(n - 2) + ways(n - 1)
end
puts ways(8)
# 55
```

The evaluator uses an explicit continuation stack and remembers up to 16
integer results during one invocation. A hit requires the exact argument,
sufficient work for the whole subtree and room for its peak operand use
and call depth at the new location. It never stores state across invocations.
The scratch values live above the current top of the fixed VM stack and
cannot be observed by guest code. The evaluator allocates no heap objects.

A plan spans at most 64 bytecodes. Each attempt executes at most 2,048
steps, polling for cancellation on each step. A collision replaces an
entry. An unsupported value, overflow, exception, insufficient budget or
failed guard discards all temporary results. The ordinary VM resumes at
the original call, preserving error locations and integer promotion.

This is a VM specialization. The counters for inlined calls, cache hits
and specialized operations include the logical work in reused subtrees.
It emits no executable pages and does not increment loop JIT entries.
Use `--no-jit` to disable reuse. The [limit tests](../tests/vm/recursive.c)
compare every instruction cutoff, stack pressure and depth limits.
