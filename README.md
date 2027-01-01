# Rubynho

Rubynho is an embeddable Ruby runtime written in C11. It has its own lexer,
compiler, bytecode VM, garbage collector and loop JIT. The library builds
without Ruby, mruby, Lua, LLVM or a package manager.

**0.5.0 is experimental.** Rubynho targets a subset of Ruby 4.0. The core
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

## Embed in C

Link `build/librubynho.a` and include [rubynho.h](include/rubynho.h).
The API uses a per-state value stack. Positive indices start at 1.
The top is -1. Protected calls report errors through return values.

**Upgrading from 0.4.x?** Recompile hosts and the runtime together.
The new `inlined_calls` field changes the size of `rn_Stats`.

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
- [Set limits and reuse compiled code](examples/sandbox.c) with `rn_loadstring` and `rn_pcall`.
- [Pass Ruby keywords](docs/api.md#passing-ruby-keywords) with `rn_pcallkw` and `rn_callmethodkw`.
- [Give Ruby an opaque native object](docs/userdata.md) with `rn_newuserdata`.
  Its optional finalizer runs once at collection or shutdown.
  Run `make userdata` for the [C++17 example](examples/userdata.cpp).
- [Read the API guide](docs/api.md) for callback frames, conversions,
  containers, globals, persistent references and errors.

### Schedule collections in a game loop

The [120-frame example](examples/frame.c) compiles a Ruby scene once and
loads the resulting bytecode into a fresh state. Each frame has a budget of
10,000 work units. Ruby moves a sprite, then passes its coordinates to a
checked C callback. The host keeps the display in typed userdata and
verifies that its finalizer runs exactly once.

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
memory or wall-clock time. For hostile programs, use a separate process with
OS limits. See [sandbox guarantees and limitations](docs/sandbox.md).

## Execution and memory

| Mode | Behavior |
| --- | --- |
| `--no-jit` | Checked bytecode interpreter |
| `--jit` (default) | Compiles eligible integer loops, array accesses and short method calls into operations executed by portable C |
| `--native-jit` | Allows native AArch64 or x86-64 code on supported hosts, with portable and interpreter fallback |

The interpreter uses [two-way inline caches](docs/inline-caches.md)
for method calls, [shared shapes](docs/shapes.md) for instance variables
and [checked specialization](docs/specialization.md) for common operations.
A cached method can run without a new frame when its arguments, stack
requirements and operations pass the [inlining checks](docs/inline-caches.md#short-methods).
The portable JIT rechecks the receiver and field positions at the start
of every [object loop batch](docs/jit.md#object-calls).
Caches belong to each state. Saved code contains no machine pointers,
warmed caches or executable pages.

The [JIT](docs/jit.md) checks input types, arithmetic overflow and the
remaining instruction budget. Signed integer division uses Ruby's floor
rounding and returns to the interpreter for zero divisors and overflow.
Native code pages transition from writable to executable.
Compile with `-DRN_NO_NATIVE_JIT` to omit executable mappings.

The non-moving mark-and-sweep collector traces cycles without recursion.
Automatic full collections can reuse storage for short-lived arrays
and short strings within the state memory limit.
Methods with no captured locals use the VM stack. The default stack holds
2,048 values. `make tiny` produces a size-optimized build in `build/tiny`
with 256 slots and native code generation disabled.

## Ruby compatibility

Supported features include classes and modules, closures, blocks, exceptions,
ranges, hashes, mutable strings, arbitrary-precision integer promotion and
selected Enumerable methods. The compiler distinguishes `f({x: 1})` from
`f(x: 1)` through ordinary calls, splats, forwarding, blocks and `super`.
Ruby 4 examples include leading logical operators, `rfind`, string strip
selectors, `Math.log1p` and `Math.expm1`.

[Pattern matching](docs/patterns.md) supports nested arrays and hashes,
middle splats, find patterns, pinned expressions, guards and custom objects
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
The runtime bundles [Unicode 17 property data and its license](src/string/successor_data.h)
for character carry. [Method reflection](tests/compat/cases/reflection.rb)
covers user definitions, accessors, aliases, mixins and singleton methods.
Built-in C handlers are absent from method lists. Explicit visibility
directives remain unsupported.

The [compatibility suite](tests/compat/README.md) checks 152 selected scripts
against outputs verified with CRuby 4.0.10. This is a regression suite.
It does not establish full Ruby 4 conformance. `RUBY_ENGINE` reports
`rubynho`, `RUBY_ENGINE_VERSION` reports the runtime release, and
`RUBY_VERSION` describes the language target.

Known gaps include regular expressions, complete Unicode handling, quoted
pattern labels and full reflection. Some argument forwarding, exception,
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
| `make watchdog` | POSIX thread cancellation and VM recovery |
| `RUBY4=/path/to/ruby make compat` | Recheck expected outputs using an installed Ruby 4 interpreter |
| `RUBY4=/path/to/ruby python3 tests/compat/patterns.py` | Compare 2,000 generated patterns in two execution modes |
| `RN_COMPAT_NATIVE=1 make compat` | Compare native-enabled execution with the interpreter |
| `NATIVE=1 make bench` | Compare all execution modes and an optional mruby executable |
| `PAIR_MRUBY=/path/to/mruby REPEATS=21 make bench` | Alternate mruby and Rubynho using their default settings |
| `BASELINE=/path/to/old/rubynho make bench` | Alternate two builds on the same inputs with default JIT settings |

The [benchmark guide](bench/README.md) explains checksums, timing and how
to supply a reference executable. Results depend strongly on the workload.

### Measured on macOS arm64

Across [21 paired trials per engine](bench/README.md#rubynho-050-and-mruby-340),
Rubynho 0.5.0 finished six of eleven workloads sooner than mruby 3.4.0.
The method call loop took **15.51 ms** with Rubynho and **46.69 ms** with
mruby. The eight-field sprite took **27.00 ms** and **80.40 ms** respectively.
mruby finished startup, recursion, allocation, strings and alternating
receiver calls sooner. The medians include process startup and vary with
system load.

A fresh state used 47,459 tracked bytes. The compact build completed the
100,000-array workload under a 32 KiB VM limit, peaking at 28,766 tracked
bytes. The counts exclude host and OS overhead. Use
[`make bench-pauses`](bench/README.md#scheduling-and-pauses) to measure the
longest collector call and total collection time on the target machine.
