# Rubynho

Rubynho is an embeddable Ruby runtime written in C11. It has its own lexer,
compiler, bytecode VM, garbage collector and loop JIT. The library builds
without Ruby, mruby, Lua, LLVM or a package manager.

**Rubynho 1.0.0** implements a [subset of Ruby 4.0](#ruby-compatibility).
The host decides which C functions, output and resources each script can
use. Read the [sandbox limits](docs/sandbox.md) before running guest code.

## What's in 1.0

| Feature | What it does |
| --- | --- |
| [Inline caches](docs/inline-caches.md) | Reuse method lookups and invalidate them when definitions change |
| [Object shapes](docs/shapes.md) | Share field layouts and guard direct instance variable access |
| [Bytecode specialization](docs/specialization.md) | Combine common operations while retaining limits and source locations |
| [Incremental GC](docs/gc.md) | Let the host schedule collector work between frames |
| [Native userdata](docs/userdata.md) | Bind typed C and C++ objects with traced slots and finalizers |
| [Serialized bytecode](docs/bytecode.md) | Run trusted v1 and compact v2 scripts without shipping source |

[Embed in C](#embed-in-c) · [Run a game loop](examples/frame.c) ·
[Use C++17](examples/userdata.cpp) · [Verify 11 benchmarks](#benchmark-checks)

## Run Ruby

With a C11 compiler, GNU Make and an archiver, run the following from the
project root.

```sh
make -j4
build/rubynho -e 'def square(n) = n * n; puts [1,2,3,4].map { square(it) }.sum'
# 30
build/rubynho --stats bench/integers.rb
make test
```

The CLI accepts a file, `-e` code or a complete script on stdin. Use `-c`
to check syntax, `--help` for options and `--stats` to see work units, heap
usage, collection steps, cache hits and JIT entries on stderr.

### Distribute a precompiled script

```sh
build/rubynho --compile-compact build/demo.rnb -e 'puts 6 * 7'
build/rubynho -c --bytecode build/demo.rnb
build/rubynho --bytecode build/demo.rnb
# 42
```

The compact v2 format preserves source locations. On the eleven scripts
in `make bench-bytecode`, the combined file size fell from 7,644 bytes in
v1 to 2,042 bytes in v2 (73.3% smaller). Use `--compile` to keep writing
v1. Both formats use the same loader and verifier. An embedding host can
write either version [directly into a C buffer](docs/bytecode.md#writing-to-a-fixed-buffer)
using `rn_dumpbuffer`.

Choose a new output path. The CLI refuses to overwrite existing files.
**Load only bytecode produced by your own trusted toolchain.** The loader
checks the format, checksum and instruction structure. It cannot establish
who produced an image. See the [CLI guide](docs/cli-bytecode.md) and the
[C API and format](docs/bytecode.md).

## Embed in C

Link `build/librubynho.a` and include [rubynho.h](include/rubynho.h).
The API uses a per-state value stack. Positive indices start at 1.
The top is -1. Protected calls report errors through return values.

Recompile pre-1.0 hosts with the matching header and library. Use
`RN_VERSION_MAJOR`, `RN_VERSION_MINOR` and `RN_VERSION_PATCH` at compile
time. Call `rn_version()` without a state to get the linked runtime's
version. The CLI and Ruby's `RUBY_ENGINE_VERSION` report the same value.

```c
#include "rubynho.h"
#include <inttypes.h>
#include <stdio.h>

int main(void) {
    rn_State *L = rn_open();
    if (!L) return 1;

    int ok = rn_eval(L, "[10, 20, 12].sum") == RN_OK && rn_isinteger(L, -1);
    if (ok) printf("%" PRId64 "\n", rn_tointeger(L, -1));
    else fprintf(stderr, "%s\n", rn_lasterror(L));

    rn_close(L);
    return ok ? 0 : 1;
}
```

```sh
cc -std=c11 -Iinclude host.c build/librubynho.a -lm -o host
```

For a **two-file integration**, `make amalgamation` writes
`build/dist/rubynho.c` and `build/dist/rubynho.h`. Copy both into your
project and compile the C file once. Only the generator uses Python 3.

```sh
make amalgamation
cc -std=c11 -Os -DRN_NO_NATIVE_JIT -Ibuild/dist \
   examples/embed.c build/dist/rubynho.c -lm -o build/host
build/host
# 42
```

- [Reorder callback arguments](docs/api.md#reordering-arguments) with
  `rn_absindex`, `rn_checkstack`, `rn_copy`, `rn_rotate`, `rn_insert`,
  `rn_remove` and `rn_replace`. Stack edits allocate no memory.
- [Register a checked C function](examples/embed.c) with `rn_register`.
- [Reuse a method name](docs/api.md#calling-a-method-every-frame) with
  `rn_pushsymbol` and `rn_callmethodat`. Use `rn_callmethodatkw` for keywords.
- [Set limits and reuse compiled code](examples/sandbox.c) with `rn_loadstring` and `rn_pcall`.
- [Pass Ruby keywords](docs/api.md#passing-ruby-keywords) with `rn_pcallkw` and `rn_callmethodkw`.
- [Give Ruby an opaque native object](docs/userdata.md) with `rn_newuserdata`.
  [Register several methods together](docs/userdata.md#binding-a-group-of-methods)
  with `rn_setusermethods`. Invalid input or a memory error leaves all
  previous bindings intact. Check the type
  and byte count in one call with `rn_checkpayload`. Run `make userdata`
  for the [C++17 counter](examples/userdata.cpp) with a destructor.
- [Attach Ruby values to a native object](docs/userdata.md#attaching-ruby-values-to-native-objects)
  with `rn_newuserdatauv`. The collector follows these slots and can
  reclaim cycles. It never scans the raw C payload.
- [Read the API guide](docs/api.md) for callback frames, conversions,
  containers, globals, persistent references and errors.

### Schedule collections in a game loop

The [120-frame example](examples/frame.c) compiles a Ruby scene once and
loads the resulting bytecode into a fresh state. Each frame has a budget of
10,000 work units. Ruby moves a sprite, then calls
`display.present(sprite.x, sprite.y)`. The host registers `present` only
for the display type, checks the payload and coordinates, and
verifies that its finalizer runs exactly once. It pushes `:frame` once
and reuses that stack slot for all 120 calls.

```sh
make build/frame
build/frame
# frame 120, x=15360, y=30720
```

Set an automatic step size when creating a state. You can also request
more collector work at the end of each frame.

```c
rn_Config cfg = rn_default_config();
cfg.gc_step = 32;
rn_State *L = rn_newstate(&cfg);
if (!L) return 1;

/* At the end of a frame, optionally advance the collector again. */
bool finished = rn_gcstep(L, 128);
(void)finished;
rn_close(L);
```

The default is full collection. A positive `gc_step` spreads work across
safe points. The host can use `rn_gcstep` with either mode. It returns true
when a cycle completes. A step limits work units. Root scanning, bulk edits
and native finalizers can still cause variable pauses. See
[collector scheduling and lifetime](docs/gc.md).

## Control guest code

Each state owns its heap, classes and globals. By default the VM limits
tracked memory to 16 MiB, execution to 100 million work units, output to
1 MiB and call depth to 96. Configure these with `rn_default_config()`
and `rn_newstate()`. The library discards output until the host installs
a writer. Only the CLI connects stdout by default.

```sh
build/rubynho --steps 10000 --memory 131072 --output 256 --depth 16 \
    -e 'while true; end'
# Exits with an instruction limit error
```

Guests cannot use Ruby rescue to reset resource limits. The host can
request cooperative cancellation with `rn_interrupt`. Registered C functions
are trusted capabilities. VM quotas do not bound callback time, total process
memory or wall-clock time. For untrusted programs, use a separate process
with minimal OS permissions. The optional [worker](docs/sandbox.md#run-a-script-in-a-separate-process)
limits CPU time and applies a deadline even when a pipe stalls. Linux
also enforces a system call allowlist and an address-space limit. Review
the [sandbox guarantees and limitations](docs/sandbox.md) before deployment.

```sh
make worker
printf 'puts 6 * 7\n' | build/worker/rubynho-worker --timeout-ms 500
# 42
```

## Execution and memory

| Mode | Behavior |
| --- | --- |
| `--no-jit` | Checked bytecode interpreter |
| `--jit` (default) | Compiles eligible integer loops, array accesses and short method calls into operations executed by portable C |
| `--native-jit` | Allows native AArch64 or x86-64 code on supported hosts, with portable and interpreter fallback |

The interpreter uses [bounded inline caches](docs/inline-caches.md)
for method calls, [shared shapes](docs/shapes.md) for instance variables
and [checked specialization](docs/specialization.md) for common operations.
A cached method can run without a new frame when its arguments, stack
requirements and operations pass the [inlining checks](docs/inline-caches.md#short-methods).
The portable JIT can follow several sends per iteration, including calls
that alternate between two objects. It rechecks receiver classes and
field positions at the start of every [object loop batch](docs/jit.md#object-calls).
For independent integer field updates, periodic sums and eligible
quotient and remainder loops it can compute a batch directly, with
overflow and work-budget checks. With the default JIT setting, the VM can
[reuse results within a recursive call](docs/inline-caches.md#reusing-recursive-integer-results)
for short, pure integer methods. Every hit still requires the original
instruction budget, call depth and stack capacity.
The interpreter also specializes
[float arithmetic and comparisons](docs/specialization.md#floating-point).
Caches belong to each state. Saved code contains no machine pointers,
warmed caches or executable pages.

The [JIT](docs/jit.md) checks input types, arithmetic overflow and the
remaining instruction budget. Signed integer division uses Ruby's floor
rounding and returns to the interpreter for zero divisors and overflow.
Native code pages transition from writable to executable.
Compile with `-DRN_NO_NATIVE_JIT` to omit executable mappings.

The non-moving mark-and-sweep collector traces cycles without recursion.
Automatic full collections and configured incremental sweeps recycle
storage for arrays of up to eight elements by capacity. These arrays and
short strings share one bounded allowance within the state memory limit.
Methods with no captured locals use the VM stack. The default stack holds
2,048 values. `make tiny` produces a size-optimized build in `build/tiny`
with 256 slots and native code generation disabled.

## Ruby compatibility

Supported features include classes and modules, closures, blocks, exceptions,
ranges, hashes, mutable strings, arbitrary-precision integer promotion and
selected Enumerable methods. The compiler distinguishes `f({x: 1})` from
`f(x: 1)` through ordinary calls, splats, forwarding, blocks and `super`.
Ruby 4 examples include leading logical operators, `rfind`, string strip
selectors, `Math.log1p`, `Math.expm1` and
[`Array#fetch_values`](tests/compat/cases/collection_updates.rb).

[Pattern matching](docs/patterns.md) supports nested arrays and hashes,
middle splats, find patterns, quoted hash labels, pins, guards and objects
that implement `deconstruct` or `deconstruct_keys`.

```ruby
event = {id: 7, path: [3, 8, 13, 21], team: "red"}
event => {id:, path: [start, *middle, finish], **extra}
puts id, middle.sum, extra[:team]
# 7
# 21
# red
```

Counted `min`, `max`, `min_by` and `max_by` keep up to the requested
number of candidates during selection. For example, to find two nearby
sprites without sorting the whole scene, use

```ruby
sprites = [[:far, 50], [:near, 3], [:left, -11], [:right, 8]]
p sprites.min_by(2) { |name, x| x * x }
# [[:near, 3], [:right, 8]]
```

On this Mac, `(1..50000).min_by(3) { |x| -x }` peaked at 48,858 tracked
bytes, compared with 3,745,884 for `(1..50000).sort_by { |x| -x }.first(3)`.
The [selection tests](tests/compat/cases/selection.rb) cover counts,
ranges, enumerators and blocks. The order of tied keys can differ from CRuby.

[String byte operations](tests/compat/cases/string_bytes.rb) include
`byteindex`, `byterindex`, `bytesplice`, `append_as_bytes` and `sum`.
Searches support literal strings. Strings and symbols support [`succ` and `next`](tests/compat/cases/successor.rb).
[`String#upto` and string or symbol ranges](tests/compat/cases/upto.rb)
advance on demand, so `"0098".upto("101").take(3)` returns
`["0098", "0099", "0100"]`. Reverse traversal buffers a finite range
under the memory limit.
The runtime bundles [Unicode 17 property data and its license](src/string/successor_data.h)
for character carry. [Method reflection](tests/compat/cases/reflection.rb)
covers user definitions, accessors, aliases, mixins and singleton methods.
Built-in C handlers are absent from method lists. Explicit visibility
directives remain unsupported.

The [compatibility suite](tests/compat/README.md) checks 193 selected scripts
against outputs verified with CRuby 4.0.10. This is a regression suite.
It does not establish full Ruby 4 conformance. `RUBY_ENGINE` reports
`rubynho`, `RUBY_ENGINE_VERSION` reports the runtime release, and
`RUBY_VERSION` describes the language target.

Known gaps include regular expressions, complete Unicode handling
and full reflection. Some argument forwarding, exception,
pattern deconstruction and Enumerator behavior also differs. The standard
library, gems and the CRuby extension ABI are unavailable. There is no
native extension loader or guest `require`.

## Benchmark checks

```sh
make -j4 check-benchmarks
# 11 benchmarks matched output and execution work in all five modes
```

The [test](tests/benchmarks.sh) runs all [11 workloads](bench/workloads.sh)
through the interpreter, portable JIT, native-enabled JIT and both
serialized formats. Native execution can fall back on unsupported code
or platforms. Each of the 55 runs must print the expected result and
charge the same execution work as the interpreter for that program.
The test subtracts the cost of loading the program before comparing work.

| Workload | Expected result | Workload | Expected result |
| --- | ---: | --- | ---: |
| [Startup](bench/startup.rb) | 42 | [Integer loop](bench/integers.rb) | 4,499,998,500,000 |
| [Branches](bench/branches.rb) | 734,997,550,000 | [Recursion](bench/recursion.rb) | 46,368 |
| [Dispatch](bench/dispatch.rb) | 750,000 | [Arrays](bench/arrays.rb) | 79,897,432,896 |
| [GC](bench/gc.rb) | 5,000,050,000 | [Strings](bench/strings.rb) | 588,890 |
| [Polymorphism](bench/polymorphic.rb) | 375,000 | [Fields](bench/fields.rb) | 1,250,000 |
| [Division](bench/division.rb) | 35,713,785,715 | | |

Use `make bench` for timings. See the [benchmark guide](bench/README.md)
for paired runs against mruby and measurements from previous versions.

## Verify and measure

| Command | Checks |
| --- | --- |
| `make test` | C tests, embedding examples, CLI and all selected Ruby cases |
| `make sanitize` | Test suite with AddressSanitizer and UndefinedBehaviorSanitizer |
| `make stress` | Sanitizers with frequent GC and executable mappings disabled |
| `make compat-bytecode` | Compile, validate and execute all selected scripts in both bytecode formats |
| `make bench-bytecode` | Measure both image formats and verify each program's output |
| `build/bench/pauses --heap` | After `make bench-pauses`, count live bytes and steps for sprites with zero through nine fields |
| `make bench-pauses` | Measure the longest collector call and total collection time |
| `build/bench/pauses --game` | After `make bench-pauses`, measure incremental steps while releasing sprite references |
| `make bench-host` | Compare calls by name and by Symbol, then measure native lookup across 1, 17 and 65 types |
| `make bench-embedded` | Time `rn_pcall` on the same 11 scripts after compilation |
| `MRUBY_CONFIG=/path/to/mruby-config make bench-paired` | Compare Rubynho and mruby after compilation in one C host |
| `make bench-literals` | Measure small array allocations at fixed and varying capacities |
| `make test-worker` | Process limits, blocked input and output deadlines, Linux system call filter |
| `make watchdog` | POSIX thread cancellation and VM recovery |
| `RUBY4=/path/to/ruby make compat` | Recheck expected outputs using an installed Ruby 4 interpreter |
| `RUBY4=/path/to/ruby python3 tests/compat/patterns.py` | Compare 2,000 generated patterns in two execution modes |
| `RUBY4=/path/to/ruby python3 tests/compat/objects.py` | Compare 512 generated object loops and check work charges in three modes |
| `RN_COMPAT_NATIVE=1 make compat` | Compare native-enabled execution with the interpreter |
| `RUBY4=/path/to/ruby python3 tests/compat/recursion.py` | Compare 1,024 generated recursive expressions and check work charges in three modes |
| `NATIVE=1 make bench` | Compare all execution modes and an optional mruby executable |
| `PAIR_MRUBY=/path/to/mruby REPEATS=21 make bench` | Alternate mruby and Rubynho using their default settings |
| `BASELINE=/path/to/old/rubynho make bench` | Alternate two builds on the same inputs with default JIT settings |

The [benchmark guide](bench/README.md) explains checksums, timing and how
to supply a reference executable. Results depend strongly on the workload.

## Binary size

The last size comparison used Rubynho 0.10.0. The [bytecode host](examples/precompiled.c) took **281.3 KiB** including
its v1 script. The [source host](examples/minimal.c) took **331.3 KiB**.
Both link the compact static library, open a state, run `6 * 7`, check
the integer result and close the state. Neither needs the CLI or host
I/O callbacks.

For a lower bound, the [state-only example](examples/state.c) took
**50.0 KiB**. It calls only `rn_open` and `rn_close` and cannot execute
scripts. Initializing the built-in modules directly lets the linker
discard the interpreter and JIT from this executable.

These are complete file sizes in bytes for Rubynho 0.10.0 on macOS 26.6
arm64 with Apple Clang 21.0.0. Each row links the same object files twice.
The second link discards unused code. Each pair of columns shows
the separate effect of removing symbols with `strip`.

| Minimal executable | Normal link | After `strip` | With `-dead_strip` | With `-dead_strip` and `strip` |
| --- | ---: | ---: | ---: | ---: |
| Open and close only | 375,224 | 356,528 | 52,936 | **51,184** |
| Embedded bytecode | 393,448 | 373,432 | 301,696 | **288,056** |
| Ruby source | 376,008 | 356,768 | 356,512 | **339,256** |

With symbols removed in both builds, discarding unused code saved
17,512 bytes for source and 85,376 bytes for bytecode. The source host
still needs the parser and compiler. The bytecode host omits both.
Compared with 0.9.0, the source executable grew by 96 bytes and the
bytecode executable by 128 bytes. Sharing one C11 comparison function
and letting the compiler choose which helpers to inline saved a 16 KiB
page in the source executable on this Mac.

The compact library uses `-Os -DRN_NO_NATIVE_JIT -DRN_STACK_MAX=256`
and retains the portable JIT. All three hosts and their library use
`-ffunction-sections -fdata-sections`. The linker flag is
`-Wl,-dead_strip` on macOS and
`-Wl,--gc-sections` on Linux. On this Mac, `nm` confirmed that the
bytecode host retained `rn_loadbytecode` and `rn_pcall` while dropping
`rn_compile` and `lex_next`. Only load trusted bytecode.

| CLI executable | Before strip | After strip |
| --- | ---: | ---: |
| Default features, `-Os` | 394,488 | 374,464 (365.7 KiB) |
| Compact, `-Os` | 394,216 | 374,208 (365.4 KiB) |

```sh
make -j4 size-minimal    # build, run and measure all three hosts
make -j4 sizes           # also measure CLI, callback example and archive
make -j4 size-lto        # optional link-time optimization with -flto
```

Adding `-flto` to the compact build with both stripping steps produced
**34,032 bytes (33.2 KiB)** for state initialization, **267,320 bytes
(261.1 KiB)** for bytecode and **333,512 bytes (325.7 KiB)** for source.
The compact CLI in 0.6.0 measured 340,304 bytes (332.3 KiB) after
`strip` on the same machine.

The [Ubuntu 26.04 CI build](https://github.com/kleeedolinux/rubynho/actions/runs/53186270222/job/164701150526)
also ran all three hosts with Clang. With `--gc-sections` and `strip`,
the state-only host took 31,048 bytes (30.3 KiB), the bytecode host
305,640 bytes (298.5 KiB) and the source host 375,272 bytes (366.5 KiB).

The commands write separate builds under `build/sizes/`. Results vary
with the compiler, linker, platform alignment and the API calls used by
the host. File sizes exclude shared system libraries and runtime memory.
The archive includes unlinked object files and has a different size
from the final executable.
