# Ruby 4 compatibility probes

Each snippet runs once with `--jit` and once with `--no-jit` in a fresh process.
A pass requires exit status zero and byte-for-byte expected stdout both times.
These selected examples cover part of the Ruby language and core library.
The reported counts apply only to these examples.

Run `make compat` for the full strict suite. Both `make test` and `make sanitize`
also run this suite. To test a specific binary, choose a mode below.

```sh
sh tests/compat/run.sh build/rubynho             # baseline
sh tests/compat/run.sh build/rubynho --extended  # also report exploratory cases
sh tests/compat/run.sh build/rubynho --strict    # require every case to pass
```

Use `make compat-bytecode` to compile each case once, verify the saved
image and repeat both executions from that image in fresh states.

Set `RN_COMPAT_NATIVE=1` to compare `--native-jit` against `--no-jit` instead.
The native path is opt-in and may fall back to portable execution. Identical
output alone cannot confirm that any native code ran.

Baseline failures, crashes, sanitizer diagnostics and differences between
execution modes fail every run. The extended report groups syntax and missing
method diagnostics under "unsupported" as a triage hint. Other unexpected
exits and wrong answers count as failures. Both categories require review.

All expected outputs were checked against CRuby 4.0.10. Ruby is optional.
To recheck against an installed Ruby 4.x, set `RUBY4` to the executable path.

```sh
RUBY4=ruby sh tests/compat/run.sh --oracle-only
RUBY4=ruby sh tests/compat/run.sh build/rubynho --extended
```

To add a probe, put it in a topic file in `cases/`. Give it a unique slug and
one `#=>` comment per output line. A bare `#=>` expects an empty output line.
The runner skips blank lines in the source. Keep fixtures deterministic,
finite and self-contained. Only run the oracle on trusted fixtures as it
executes the source using the full capabilities of the installed Ruby.

```ruby
# case extended example-total
prices = [2, 3, 5]
puts prices.sum
#=> 10
```

## Generated pattern comparisons

With Python 3 and an installed CRuby 4 interpreter, run the following from
the project root after building Rubynho.

```sh
RUBY4=/path/to/ruby python3 tests/compat/patterns.py build/rubynho
```

A fixed seed generates 2,000 array, range, alternative and hash pattern
expressions. Each batch runs through Ruby 4, the interpreter and the
native-enabled VM with one-unit incremental GC steps. These cases compare
boolean results. The regular fixtures also check bindings and exceptions.

## Generated object loops

```sh
RUBY4=/path/to/ruby python3 tests/compat/objects.py build/rubynho
```

This runs 512 loops in batches with a fixed seed. Each loop varies the
receiver classes, local assignments, integer field updates and iteration
count. The script compares printed values against CRuby 4, checks the
instruction total of each batch across all three VM settings and requires
at least one compiled loop. The focused C test in
[`tests/jit/polymorphic.c`](../jit/polymorphic.c) checks which loops compile
and verifies exception messages and visible writes at partial budgets.
