# Rubynho

Rubynho is an embeddable Ruby runtime written in C11. It has its own lexer,
compiler, bytecode VM, garbage collector and loop JIT. The library builds
without Ruby, mruby, Lua, LLVM or a package manager.

**0.2.0 is experimental.** Rubynho targets a subset of Ruby 4.0. The core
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
usage, collections and JIT entries on stderr.

## Embed in C

Link `build/librubynho.a` and include [rubynho.h](include/rubynho.h).
The API uses a per-state value stack. Positive indices start at 1.
The top is -1. Protected calls report errors through return values.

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
- [Read the API guide](docs/api.md) for callback frames, conversions,
  containers, globals, persistent references and errors.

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
| `--jit` (default) | Compiles eligible hot integer loops and array accesses into specialized operations executed by portable C |
| `--native-jit` | Allows native AArch64 or x86-64 code on supported hosts, with portable and interpreter fallback |

The [JIT](docs/jit.md) checks input types, arithmetic overflow and the
remaining instruction budget. Native code pages transition from writable
to executable. Compile with `-DRN_NO_NATIVE_JIT` to omit executable mappings.

The non-moving mark-and-sweep collector traces cycles without recursion.
It can reuse storage for short-lived arrays within the state memory limit.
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

The [compatibility suite](tests/compat/README.md) checks 110 selected scripts
against outputs verified with CRuby 4.0.10. This is a regression suite.
It does not establish full Ruby 4 conformance. `RUBY_ENGINE` reports
`rubynho`, `RUBY_ENGINE_VERSION` reports the runtime release, and
`RUBY_VERSION` describes the language target.

Known gaps include regular expressions, complete Unicode handling, advanced
pattern matching and reflection. Some argument forwarding, exception and
Enumerator behavior also differs. The standard library, gems and the CRuby
extension ABI are unavailable. There is no native extension loader or guest
`require`.

## Verify and measure

| Command | Checks |
| --- | --- |
| `make test` | C tests, embedding examples, CLI and all selected Ruby cases |
| `make sanitize` | Test suite with AddressSanitizer and UndefinedBehaviorSanitizer |
| `make stress` | Sanitizers with frequent GC and executable mappings disabled |
| `make watchdog` | POSIX thread cancellation and VM recovery |
| `RUBY4=/path/to/ruby make compat` | Recheck expected outputs using an installed Ruby 4 interpreter |
| `RN_COMPAT_NATIVE=1 make compat` | Compare native-enabled execution with the interpreter |
| `NATIVE=1 make bench` | Compare all execution modes and an optional mruby executable |
| `BASELINE=/path/to/old/rubynho make bench` | Alternate two builds on the same inputs with default JIT settings |

The [benchmark guide](bench/README.md) explains checksums, timing and how
to supply a reference executable. Results depend strongly on the workload.

### Measured on macOS arm64

In [paired trials](bench/README.md#paired-measurements-for-020) against
0.1.0, Rubynho 0.2.0 ran the array workload **7.6× faster** and the branch
workload **3.2× faster**. The integer loop took 3.7% longer. Each number
compares the median of 21 runs with the default JIT.

The earlier [mruby 3.4.0 comparison](bench/README.md#sample-measurements-for-010)
used Rubynho 0.1.0. That build ran the integer and branch loops faster
than mruby. mruby was faster on recursion, dispatch, arrays, allocation
and strings.

A fresh 0.2.0 state used 46,016 tracked bytes. The compact build completed
the 100,000-array workload under a 32 KiB VM limit, peaking at 27,323 tracked
bytes. These counts exclude host and OS overhead.
