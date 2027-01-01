# Rubynho

Rubynho is an embeddable Ruby runtime written in C11. It has its own lexer,
compiler, bytecode VM, garbage collector and loop JIT. The library builds
without Ruby, mruby, Lua, LLVM or a package manager.

**0.8.0 is experimental.** Rubynho targets a subset of Ruby 4.0. The core
library deliberately leaves host I/O and process control to the embedder.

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
build/rubynho --compile build/demo.rnb -e 'puts 6 * 7'
build/rubynho -c --bytecode build/demo.rnb
build/rubynho --bytecode build/demo.rnb
# 42
```

Choose a new output path. The CLI refuses to overwrite existing files.
**Load only bytecode produced by your own trusted toolchain.** The loader
checks the format, checksum and instruction structure. It cannot establish
who produced an image. See the [CLI guide](docs/cli-bytecode.md) and the
[C API and format](docs/bytecode.md).

## Binary size

The [minimal C host](examples/minimal.c) takes **331.0 KiB** with Ruby
source support. The [bytecode host](examples/precompiled.c) takes
**264.9 KiB** including its precompiled script. Each links the compact
static library, opens a state, runs `6 * 7`, checks the integer result and
closes the state. Both run without the CLI or host I/O callbacks.

These are complete file sizes in bytes for Rubynho 0.8.0 on macOS 26.6
arm64 with Apple Clang 21.0.0. Each row links the same object files twice.
The second link discards unused code. Each pair of columns shows
the separate effect of removing symbols with `strip`.

| Minimal executable | Normal link | After `strip` | With `-dead_strip` | With `-dead_strip` and `strip` |
| --- | ---: | ---: | ---: | ---: |
| Ruby source | 358,408 | 339,856 | 355,824 | **338,984** |
| Embedded bytecode | 375,576 | 356,488 | 284,368 | **271,240** |

With symbols removed in both builds, discarding unused code saved
872 bytes for source and 85,248 bytes for bytecode. The source host
still needs the parser and compiler. The bytecode host omits both.

The compact library uses `-Os -DRN_NO_NATIVE_JIT -DRN_STACK_MAX=256`
and retains the portable JIT. Both hosts and their library use
`-ffunction-sections -fdata-sections`. The linker flag is
`-Wl,-dead_strip` on macOS and
`-Wl,--gc-sections` on Linux. On this Mac, `nm` confirmed that the
bytecode host retained `rn_loadbytecode` and `rn_pcall` while dropping
`rn_compile` and `lex_next`. Only load trusted bytecode.

| CLI executable | Before strip | After strip |
| --- | ---: | ---: |
| Default features, `-Os` | 393,160 | 374,032 (365.3 KiB) |
| Compact, `-Os` | 376,376 | 357,264 (348.9 KiB) |

```sh
make -j4 size-minimal    # build, run and measure the two minimal hosts
make -j4 sizes           # also measure CLI, callback example and archive
make -j4 size-lto        # optional link-time optimization with -flto
```

Adding `-flto` to the compact build with both stripping steps produced
**316,952 bytes (309.5 KiB)** for source and **267,256 bytes (261.0 KiB)**
for bytecode. The compact CLI in 0.6.0 measured 340,304 bytes (332.3 KiB)
after `strip` on the same machine.

The [Ubuntu 26.04 CI build](https://github.com/kleeedolinux/rubynho/actions/runs/53180751779/job/164683711000)
also ran both hosts with Clang. With `--gc-sections` and `strip`, the
source host took 362,984 bytes (354.5 KiB) and the bytecode host took
297,448 bytes (290.5 KiB).

The commands write separate builds under `build/sizes/`. Results vary
with the compiler, linker, platform alignment and the API calls used by
the host. File sizes exclude shared system libraries and runtime memory.
The archive includes unlinked object files and has a different size
from the final executable.

## Embed in C

Link `build/librubynho.a` and include [rubynho.h](include/rubynho.h).
The API uses a per-state value stack. Positive indices start at 1.
The top is -1. Protected calls report errors through return values.

**Upgrading from 0.4.x?** Recompile hosts and the runtime together.
The `inlined_calls` field added in 0.5.0 changed the size of `rn_Stats`.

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

- [Register a checked C function](examples/embed.c) with `rn_register`.
- [Reuse a method name](docs/api.md#calling-a-method-every-frame) with
  `rn_pushsymbol` and `rn_callmethodat`. Use `rn_callmethodatkw` for keywords.
- [Set limits and reuse compiled code](examples/sandbox.c) with `rn_loadstring` and `rn_pcall`.
- [Pass Ruby keywords](docs/api.md#passing-ruby-keywords) with `rn_pcallkw` and `rn_callmethodkw`.
- [Give Ruby an opaque native object](docs/userdata.md) with `rn_newuserdata`.
  Bind methods to its exact type with `rn_setusermethod`. Check the type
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
For independent integer field updates and some periodic sums it can
compute a batch directly, with overflow and work-budget checks.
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

Strings and symbols support [`succ` and `next`](tests/compat/cases/successor.rb).
[`String#upto` and string or symbol ranges](tests/compat/cases/upto.rb)
advance on demand, so `"0098".upto("101").take(3)` returns
`["0098", "0099", "0100"]`. Reverse traversal buffers a finite range
under the memory limit.
The runtime bundles [Unicode 17 property data and its license](src/string/successor_data.h)
for character carry. [Method reflection](tests/compat/cases/reflection.rb)
covers user definitions, accessors, aliases, mixins and singleton methods.
Built-in C handlers are absent from method lists. Explicit visibility
directives remain unsupported.

The [compatibility suite](tests/compat/README.md) checks 176 selected scripts
against outputs verified with CRuby 4.0.10. This is a regression suite.
It does not establish full Ruby 4 conformance. `RUBY_ENGINE` reports
`rubynho`, `RUBY_ENGINE_VERSION` reports the runtime release, and
`RUBY_VERSION` describes the language target.

Known gaps include regular expressions, complete Unicode handling
and full reflection. Some argument forwarding, exception,
pattern deconstruction and Enumerator behavior also differs. The standard
library, gems and the CRuby extension ABI are unavailable. There is no
native extension loader or guest `require`.

## Verify and measure

| Command | Checks |
| --- | --- |
| `make test` | C tests, embedding examples, CLI and all selected Ruby cases |
| `make sanitize` | Test suite with AddressSanitizer and UndefinedBehaviorSanitizer |
| `make stress` | Sanitizers with frequent GC and executable mappings disabled |
| `make compat-bytecode` | Compile, validate and execute all selected scripts in fresh states |
| `make bench-pauses` | Measure the longest collector call and total collection time |
| `build/bench/pauses --game` | After `make bench-pauses`, measure incremental steps while releasing sprite references |
| `make bench-host` | Compare C method calls by name and by a reusable Symbol |
| `make bench-embedded` | Time `rn_pcall` on the same 11 scripts after compilation |
| `make bench-literals` | Measure small array allocations at fixed and varying capacities |
| `make test-worker` | Process limits, blocked input and output deadlines, Linux system call filter |
| `make watchdog` | POSIX thread cancellation and VM recovery |
| `RUBY4=/path/to/ruby make compat` | Recheck expected outputs using an installed Ruby 4 interpreter |
| `RUBY4=/path/to/ruby python3 tests/compat/patterns.py` | Compare 2,000 generated patterns in two execution modes |
| `RUBY4=/path/to/ruby python3 tests/compat/objects.py` | Compare 512 generated object loops and check work charges in three modes |
| `RN_COMPAT_NATIVE=1 make compat` | Compare native-enabled execution with the interpreter |
| `NATIVE=1 make bench` | Compare all execution modes and an optional mruby executable |
| `PAIR_MRUBY=/path/to/mruby REPEATS=21 make bench` | Alternate mruby and Rubynho using their default settings |
| `BASELINE=/path/to/old/rubynho make bench` | Alternate two builds on the same inputs with default JIT settings |

The [benchmark guide](bench/README.md) explains checksums, timing and how
to supply a reference executable. Results depend strongly on the workload.

### Measured on macOS arm64

In [21 paired trials per engine](bench/README.md#rubynho-080-and-mruby-340),
Rubynho 0.8.0 had lower median elapsed times than mruby 3.4.0 on all
eleven scripts. The sprite loop took **6.20 ms** with Rubynho and
**40.67 ms** with mruby, including startup. In a separate comparison
with Rubynho 0.7.0, recursion, division and array allocation took longer.

The [C embedding benchmark](bench/README.md#protected-call-timing) times
the call after compilation. Its sprite loop fell from 4,629 to 11 µs
of CPU time. The portable JIT groups independent integer updates in
this loop. Scripts with arbitrary callbacks cannot use that shortcut.

With [16,384 sprite references](bench/README.md#releasing-game-objects),
the median longest combined release and incremental step per cycle
fell from **351 to 24 µs**. This excludes the initial root snapshot.
It gives no worst-case guarantee.

A fresh state used 47,531 tracked bytes. The compact build completed the
100,000-array workload under a 32 KiB VM limit, peaking at 28,838 tracked
bytes. The counts exclude host and OS overhead. Use
[`make bench-pauses`](bench/README.md#scheduling-and-pauses) to measure the
longest collector call and total collection time on the target machine.
