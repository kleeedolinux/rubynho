# Running the benchmarks

From the repository root, run `make bench`. The harness needs a POSIX host
and a C compiler. The reference interpreter is optional. To compare an
installed mruby and request native JIT trials, use

```sh
MRUBY=/path/to/mruby NATIVE=1 REPEATS=9 make bench
```

The runner checks `MRUBY`, `build/reference/mruby` and then `PATH`. The
reference interpreter only runs the same source files in a separate process.
For a reproducible reference, build upstream mruby 3.4.0 with its default
`rake` configuration. Record compiler flags, platform, processor and interpreter
versions with results.

Each cell is the median of five fresh processes by default, after one
untimed process. Timing starts before fork and ends after exit, including
startup, parsing, compilation, execution, output and cleanup. Every trial must
print the expected checksum and exit successfully. The startup row provides
a baseline for short workloads. Repeat on an idle machine before drawing
conclusions about small differences.

The VM column uses `--no-jit`. JIT requests the portable compiler and the
optional native column requests `--native-jit`. An asterisk means that an
untimed check recorded zero entries into the requested backend. These cells
include any fallback to the portable compiler or interpreter. To inspect a workload,
run `build/rubynho --stats --jit --steps 100000000 bench/integers.rb`.
To confirm native execution, replace `--jit` with `--native-jit` and check
for a positive `jit_native_entries` count. The same explicit instruction
budget applies to every Rubynho column.

## Comparing Rubynho builds

Use the optional `BASELINE` executable to compare two builds with the
default JIT. For example, compare with the previous source snapshot from
a separate build directory.

```sh
mkdir -p build/previous
git archive b731d3b | tar -x -C build/previous
make -C build/previous -j4
BASELINE=build/previous/build/rubynho REPEATS=21 make bench
```

This mode runs both executables on each script once to warm up, then
alternates the order for every pair of trials. The arguments and expected
output are identical. Each column reports the median elapsed milliseconds
for one build, including process startup. This mode only compares the two
Rubynho builds. To alternate between mruby and Rubynho use `PAIR_MRUBY`.

## Embedded runtime comparison

Use the optional [paired C host](paired.c) to measure CPU time after
compilation. Only this benchmark links mruby. The runtime, examples and
regular tests have no mruby dependency.

```sh
MRUBY_CONFIG=/path/to/mruby-config make bench-paired
make bench-embedded
```

For each script the paired host removes the final `puts` wrapper in
memory so both engines return the same integer. It creates fresh states,
compiles before timing, then measures `mrb_top_run` or `rn_pcall` with
`clock()`. It checks the result after every call. Each engine gets a
warmup and 21 timed calls. The first engine alternates between pairs.
The startup row only measures the trivial expression.

The first pair of columns reports this test. The last pair reports
[separate runs](#protected-call-timing) of `make bench-embedded`, which
keeps `puts` and captures its output. All times are median CPU
**microseconds**. Compare within each pair. Apple Clang 21.0.0 built
Rubynho 0.9.0 (`883a47b`) and 0.10.0 (`f3998fb`) with `-O3` and the
default portable JIT on macOS 26.6 arm64. The reference was mruby 3.4.0
with the default `rake` build. The machine was under heavy load. Repeat
on an idle machine before interpreting small differences.

| Script | mruby 3.4.0 | Rubynho 0.10 | 0.9 with output | 0.10 with output |
| --- | ---: | ---: | ---: | ---: |
| startup | 2 | 1 | 2 | 1 |
| integers | 113,736 | 16 | 10 | 9 |
| branches | 161,928 | 21 | 16 | 17 |
| recursion | 10,041 | 30 | 11,644 | 25 |
| dispatch | 21,290 | 10 | 10 | 9 |
| arrays | 43,972 | 3,081 | 3,141 | 3,141 |
| gc | 8,940 | 5,258 | 5,485 | 5,449 |
| strings | 13,642 | 13,727 | 14,224 | 14,499 |
| polymorphic | 22,967 | 27 | 12 | 14 |
| fields | 34,252 | 21 | 10 | 16 |
| division | 135,810 | 19 | 13 | 19 |

The integer, branch, dispatch, field and division examples allow the
portable JIT to compute entire groups of iterations at once. The
[recursive script](recursion.rb) calls `fib(24)` with many repeated
subproblems. Rubynho 0.10 can [reuse intermediate results](../docs/inline-caches.md#reusing-recursive-integer-results)
within that call. With output, both versions charged 1,725,569 work units
and recorded zero loop JIT entries. Work and loop entry counts also
matched on the other ten scripts. Strings took slightly longer in 0.10
in both comparisons. These results depend on the operations in each script.

### Native method lookup

Run `make bench-host`. The [host](host.c) measures 100,000 calls per
trial and reports the median CPU time per call over 21 trials. For
userdata it rotates the order of the three type counts. Every type
has a method named `id`. The oldest registration returns 42 and the
others return 0. Each call must find the oldest registration and return
42. The host checks the final stack height, tracked memory and work.

| Call | 0.9 (ns) | 0.10 (ns) |
| --- | ---: | ---: |
| Ruby method by C string | 149.1 | 167.8 |
| Ruby method by rooted symbol | 99.0 | 119.2 |
| Userdata, 1 type | 60.6 | 65.4 |
| Userdata, 17 types | 85.6 | 67.1 |
| Userdata, 65 types | 164.7 | 66.2 |

Both libraries used the 0.10 driver. The [userdata cache](../docs/userdata.md#binding-a-group-of-methods)
remembers a costly lookup while preserving its original charge. Both
versions charged 0, 1,600,000 and 6,400,000 units per trial respectively.
The single-type case and ordinary Ruby calls were slower in this run.

### Incremental steps with sprites

Run `make bench-pauses` and then `build/bench/pauses --game`. The
[driver](pauses.c) starts with 16,384 rooted sprites. It excludes the
initial root snapshot, then measures each 32-unit step together with
one handle release on each of the first 128 steps. It also times the
releases separately. Total time already includes the releases.

| Elapsed time in µs | 0.9 | 0.10 |
| --- | ---: | ---: |
| 99th percentile step | 2.75 | 1.21 |
| Longest step | 48.83 | 20.33 |
| All releases | 42.25 | 49.46 |
| All timed steps | 633.41 | 430.44 |

Both libraries used the 0.10 driver and a monotonic clock. Each run
warms up once and reports the median over 21 cycles. The driver takes
the nearest-rank 99th percentile within each cycle. Each cell above is
the median of nine runs, alternating the order of the two versions.
The longest step varied substantially with scheduling. The nine 0.10
runs reported values from 3.58 to 108.96 µs. These measurements cannot
bound frame time or predict the cost of host finalizers.

## Rubynho 0.9.0 and mruby 3.4.0

Apple Clang 21 compiled Rubynho 0.9.0 (`6553175`) and 0.8.0
(`0e57e7e`) with `-O3` on macOS 26.6 arm64. Both used the default
portable JIT. The upstream mruby 3.4.0 build used its default `rake`
configuration. Each command checks the expected output on every trial.

```sh
PAIR_MRUBY=/path/to/mruby REPEATS=21 make bench
BASELINE=/path/to/rubynho-0.8.0 REPEATS=21 make bench
make bench-embedded
```

The first two pairs of columns give median elapsed **milliseconds** for
21 alternating pairs of fresh processes after a warmup. Compare only
within each pair, since process startup varied between runs. The last
two columns show median **microseconds** of CPU time for [one protected
call](#protected-call-timing) after compilation. Each version ran
separately with one warmup and 21 timed calls in fresh states.

| Script | mruby (ms) | 0.9 vs mruby (ms) | 0.8 (ms) | 0.9 vs 0.8 (ms) | 0.8 call (µs) | 0.9 call (µs) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| startup | 8.05 | 6.51 | 12.24 | 11.36 | 2 | 1 |
| integers | 144.43 | 8.08 | 10.01 | 10.21 | 9 | 10 |
| branches | 119.40 | 4.17 | 6.26 | 6.38 | 14 | 14 |
| recursion | 23.66 | 25.58 | 12.06 | 12.42 | 11,168 | 10,650 |
| dispatch | 36.48 | 9.95 | 3.40 | 3.48 | 9 | 8 |
| arrays | 36.91 | 5.99 | 5.21 | 5.01 | 3,115 | 2,426 |
| gc | 15.36 | 9.69 | 7.95 | 7.70 | 5,333 | 4,532 |
| strings | 17.65 | 16.92 | 16.04 | 17.11 | 13,661 | 9,453 |
| polymorphic | 36.57 | 9.88 | 4.28 | 4.30 | 13 | 10 |
| fields | 55.68 | 13.05 | 4.86 | 4.83 | 10 | 8 |
| division | 97.69 | 5.11 | 22.86 | 9.22 | 12,537 | 10 |

Rubynho finished sooner on ten of the eleven scripts in the mruby
comparison. mruby finished recursion 1.92 ms sooner. In the C benchmark
the [division loop](division.rb) took 10 µs instead of 12,537 µs because
the JIT can now sum runs of consecutive quotients with a fixed divisor
and split the computation at the branch. It charged 48,500,017 work
units across 31 JIT entries in both versions. Arbitrary divisions,
per-iteration side effects and non-unit strides do not qualify for that
optimization. Differences of a few microseconds can be timer noise.
A separate run matched the output and instruction totals in all three
execution modes across both builds for all eleven scripts.

### Sprite memory

```sh
make bench-pauses
build/bench/pauses --heap
build/bench/pauses --game
```

For each field count, the [heap test](pauses.c) holds one array of 16,384
sprites in a fresh state, finishes a full collection, records total live
bytes charged to the state and counts calls to `rn_gcstep(L, 32)` in
the next cycle. The same driver was linked to each library.

| Fields per sprite | 0.8 bytes | 0.9 bytes | 0.8 steps | 0.9 steps |
| ---: | ---: | ---: | ---: | ---: |
| 0 | 1,228,054 | 1,228,054 | 1,062 | 1,062 |
| 1 | 3,589,857 | 1,885,921 | 2,086 | 1,062 |
| 2 | 3,589,924 | 2,279,204 | 2,086 | 1,062 |
| 4 | 4,900,874 | 3,065,866 | 2,086 | 1,062 |
| 8 | 7,522,774 | 4,639,190 | 2,086 | 1,062 |
| 9 | 14,863,001 | 15,125,145 | 2,598 | 2,598 |

The collector now visits up to eight short field names and values
directly on their owner. A ninth field triggers promotion to a hash.
The extra header then costs 16 bytes per object on this machine.

In the [host reference workload](#releasing-game-objects) the median
measured time per cycle fell from 767 to 518 µs. The median longest
step, including any release, rose from 18 to 31 µs. Each run used 21
cycles and excluded the initial root snapshot. These measurements
include scheduling noise and give no upper bound on a frame.

### Serialized script size

`make bench-bytecode` compiles the same eleven scripts to both formats,
executes each artifact and checks its output. From the repository root
with relative source names, the complete files total 7,644 bytes for
v1 and 2,042 for compact v2, including line information and checksums.
For example, `fields.rb` dropped from 1,382 to 403 bytes. Loading either
format constructs the same VM instructions.

## Rubynho 0.8.0 and mruby 3.4.0

On macOS 26.6 arm64, Apple Clang 21 built both Rubynho 0.8.0
(`3b4ef20`) and 0.7.0 (`886e3c9`) with `-O3`. Both used the default
portable JIT. Upstream mruby 3.4.0 used its default `rake` configuration.
Each run used one warmup and 21 alternating pairs of fresh processes.
The table gives median elapsed milliseconds including startup. Compare
within each pair of columns. Startup times varied between the two runs.

```sh
PAIR_MRUBY=/path/to/mruby REPEATS=21 make bench
BASELINE=/path/to/rubynho-0.7.0 REPEATS=21 make bench
```

| Script | mruby | 0.8.0 vs mruby | 0.7.0 | 0.8.0 vs 0.7.0 |
| --- | ---: | ---: | ---: | ---: |
| startup | 7.95 | 7.08 | 14.23 | 10.95 |
| integers | 150.49 | 8.23 | 8.70 | 5.62 |
| branches | 200.30 | 7.25 | 15.34 | 5.25 |
| recursion | 17.25 | 16.36 | 15.94 | 16.77 |
| dispatch | 41.69 | 10.24 | 12.19 | 7.14 |
| arrays | 53.68 | 9.34 | 13.88 | 13.42 |
| gc | 18.07 | 12.15 | 10.72 | 10.80 |
| strings | 28.56 | 24.49 | 20.41 | 19.81 |
| polymorphic | 30.69 | 5.98 | 13.01 | 6.93 |
| fields | 40.67 | 6.20 | 13.22 | 6.48 |
| division | 191.77 | 23.25 | 17.89 | 19.22 |

The new version had a lower median on every script in the mruby run.
Against 0.7.0 it took longer on recursion, division and the allocation
loop. A separate run checked identical output and work totals on all 11
scripts across both Rubynho builds and all three execution settings.

### Protected call timing

`make bench-embedded` links a [small C host](embedded.c) to the static
library. Each trial opens a fresh state and compiles the script before
starting the timer. The timer covers one `rn_pcall`, including any loop
compilation, collection and writes to an in-memory output buffer. The
host checks the expected output, stack height, work count and JIT entries
on every measured trial. Here the same driver ran against each version
separately, first 0.7.0 and then 0.8.0. Each cell reports the median of
21 CPU times in microseconds after one warmup. The work and JIT counts
matched between versions.

| Script | 0.7.0 (µs) | 0.8.0 (µs) | Work units | JIT entries |
| --- | ---: | ---: | ---: | ---: |
| startup | 1 | 1 | 5 | 0 |
| integers | 2,666 | 10 | 45,000,017 | 46 |
| branches | 9,779 | 16 | 44,800,017 | 33 |
| recursion | 10,318 | 10,827 | 1,725,569 | 0 |
| dispatch | 3,841 | 8 | 4,750,037 | 4 |
| arrays | 2,986 | 2,986 | 10,796,954 | 7 |
| gc | 5,079 | 5,015 | 2,400,017 | 163 |
| strings | 13,641 | 13,900 | 3,735,580 | 0 |
| polymorphic | 4,505 | 11 | 6,750,047 | 4 |
| fields | 4,629 | 11 | 5,750,060 | 4 |
| division | 11,477 | 12,345 | 48,500,017 | 31 |

The large changes come from [batching arithmetic](../docs/jit.md).
For example, `fields.rb` moves one sprite by fixed integer offsets
250,000 times. The JIT checks the offsets and applies the displacement
in four groups. It still charges 5,750,060 units. The 11 µs measurement
does not predict the cost of 250,000 distinct sprites or arbitrary
method calls. Clock resolution matters for the shortest measurements.
Recursion, strings and division consumed more CPU time in this run.

### Releasing game objects

```sh
make bench-pauses
build/bench/pauses --game
```

The [same driver](pauses.c) ran against both libraries for 21 cycles
each. The host holds 16,384 Ruby sprites and releases one handle before
each of the first 128 steps. Each step has a budget of 32 units. The
timings exclude setup, the initial root snapshot and final checks.

| Median per cycle, µs | 0.7.0 | 0.8.0 |
| --- | ---: | ---: |
| Longest step including any release | 351 | 24 |
| Time in all 128 releases | 9,252 | 45 |
| Total time in releases and steps | 10,029 | 891 |

The [registry](../docs/gc.md#persistent-references-in-games) now fills a
vacated position with its last entry. During marking the collector keeps
both affected references alive. These timings depend on the allocator
and OS scheduling. They give no fixed upper bound on frame time.

In the separate `build/bench/literals --incremental` test, one million
arrays of varying widths required 29,839 new cells in both versions.
Tracked peak memory was 99,459 bytes in 0.7.0 and 99,467 bytes in 0.8.0.

## Rubynho 0.7.0 and mruby 3.4.0

On macOS 26.6 arm64, Apple Clang 21 compiled Rubynho 0.7.0
(`1246e0e`) and 0.6.0 (`2a4b933`) with `-O3`. Both used their default
portable JIT. The reference was upstream mruby 3.4.0 built with its
default `rake` configuration. Each comparison used one warmup followed
by 21 alternating pairs per workload. Values are median milliseconds
per process, including startup. Compare within each pair of columns.
System load varied and both startup times were relatively high.

```sh
PAIR_MRUBY=/path/to/mruby REPEATS=21 make bench
BASELINE=/path/to/rubynho-0.6.0 REPEATS=21 make bench
```

| Script | mruby | 0.7.0 vs mruby | 0.6.0 | 0.7.0 vs 0.6.0 |
| --- | ---: | ---: | ---: | ---: |
| startup | 20.32 | 17.30 | 18.77 | 18.59 |
| integers | 202.91 | 19.75 | 21.92 | 19.62 |
| branches | 254.96 | 30.39 | 26.64 | 29.53 |
| recursion | 27.59 | 24.63 | 28.54 | 29.50 |
| dispatch | 46.19 | 19.61 | 16.79 | 15.90 |
| arrays | 77.90 | 15.96 | 16.07 | 14.53 |
| gc | 22.69 | 19.38 | 34.91 | 18.44 |
| strings | 27.84 | 28.88 | 41.41 | 29.61 |
| polymorphic | 40.03 | 17.39 | 17.24 | 16.24 |
| fields | 54.15 | 16.56 | 22.04 | 24.54 |
| division | 217.68 | 32.83 | 45.13 | 38.02 |

The small array allocation loop in `gc.rb` entered compiled execution
164 times in 0.7.0. It still created 100,000 arrays, collected 162 times
and used 2,400,017 work units. String temporaries dropped from the
`prefix + i.to_s` and `label.upcase.length` paths. The string workload
needed 90 collections versus 265 in 0.6.0, with 3,735,580 work units
in each. All eleven workloads produced the same output and consumed
the same work in both versions with the interpreter, portable JIT
and native JIT requested separately.

The branch, recursion and field loops took longer in 0.7.0 than in
0.6.0 in this run. mruby finished the string workload 1.04 ms sooner.
Small differences can change with the machine or other activity.

### Incremental allocation measurements

```sh
make bench-literals
build/bench/literals --incremental
```

The second command uses 32 units per automatic step. Each trial creates
one million arrays in a single state. The following counts cover the
same workload on each version with the 0.7.0 benchmark driver. A new
cell increases tracked memory during literal construction. The counts
exclude other allocations in the runtime.

| Width | 0.6.0 new cells | 0.7.0 new cells | 0.6.0 peak bytes | 0.7.0 peak bytes |
| --- | ---: | ---: | ---: | ---: |
| Two elements | 1,000,000 | 34,590 | 99,203 | 99,363 |
| Zero through eight | 1,000,000 | 29,839 | 99,635 | 99,459 |

This measures reuse and tracked peak memory. The change in allocation
count does not establish a bound on pauses. See [collector scheduling](../docs/gc.md)
for how to measure frame costs on the target system.

## Rubynho 0.6.0 and mruby 3.4.0

These are two independent runs on macOS arm64 with Apple Clang 21,
Rubynho `-O3` and its default portable JIT. The reference engine was
upstream mruby 3.4.0 built with the default `rake` configuration. The
previous Rubynho build was 0.5.0 (`8dd8bff`), and the new runtime was
0.6.0 (`1442637`). Each pair of columns reports the median elapsed time
in milliseconds for 21 alternating trials, including startup. Compare
within each pair since load changed between runs.

```sh
PAIR_MRUBY=/path/to/mruby REPEATS=21 make bench
BASELINE=/path/to/rubynho-0.5.0 REPEATS=21 make bench
```

| Script | mruby | 0.6.0 vs mruby | 0.5.0 | 0.6.0 vs 0.5.0 |
| --- | ---: | ---: | ---: | ---: |
| startup | 9.91 | 8.74 | 4.56 | 4.58 |
| integers | 138.18 | 10.31 | 7.68 | 7.98 |
| branches | 184.76 | 17.54 | 11.95 | 13.53 |
| recursion | 17.37 | 17.27 | 18.67 | 14.65 |
| dispatch | 30.55 | 10.97 | 5.88 | 6.08 |
| arrays | 55.38 | 10.47 | 5.38 | 5.36 |
| gc | 19.92 | 26.49 | 20.40 | 20.11 |
| strings | 25.79 | 35.26 | 34.25 | 27.47 |
| polymorphic | 33.12 | 11.76 | 48.46 | 11.08 |
| fields | 41.15 | 11.99 | 10.79 | 11.09 |
| division | 154.02 | 18.09 | 45.17 | 18.14 |

Both Rubynho builds printed the same results and charged the same work
on all eleven scripts with the interpreter, portable JIT and native JIT
enabled separately. The alternating receiver loop entered the portable
compiler four times in 0.6.0. The 0.5.0 interpreter handled every iteration.
The string workload used 265 collections in 0.6.0 and 345 in 0.5.0.
The branch loop took 13.53 ms versus 11.95 ms in the previous build.
Small increases also appeared in startup, integers, dispatch and fields.
See the [host and literal benchmarks](#host-calls-and-short-lived-arrays)
for CPU time and allocation measurements inside the embedding process.

## Rubynho 0.5.0 and mruby 3.4.0

These measurements used Apple Clang 21 on macOS arm64. We compared the
0.5.0 runtime (`a9e3351`, `-O3`, default portable JIT) with upstream mruby
3.4.0 (`a309524`, default `rake` build). Each script ran once per engine
to warm up and then in 21 alternating pairs. The runner checks every
result. Times are median milliseconds per process, including startup.

```sh
PAIR_MRUBY=/path/to/mruby REPEATS=21 make bench
```

| Script | mruby (ms) | Rubynho (ms) |
| --- | ---: | ---: |
| startup | 17.95 | 18.20 |
| integers | 198.05 | 21.57 |
| branches | 296.95 | 39.60 |
| recursion | 25.37 | 32.47 |
| dispatch | 46.69 | 15.51 |
| arrays | 83.35 | 18.53 |
| gc | 25.17 | 33.00 |
| strings | 46.60 | 103.51 |
| polymorphic | 65.80 | 87.58 |
| fields | 80.40 | 27.00 |
| division | 229.31 | 76.56 |

The default JIT entered four portable batches on each of `dispatch`
and `fields`. Each loop completed 249,999 inlined calls after one cold
call. The `polymorphic` loop changes receivers on every iteration, so it
remained in the interpreter with 249,998 inlined calls. mruby finished
that loop sooner. The allocation workload includes arithmetic and indexing.
See [the pause benchmark](#scheduling-and-pauses) for collector calls.

### Paired measurements for 0.5.0

A second run compared Rubynho 0.4.1 (`ac49378`) with 0.5.0 using
`BASELINE=/path/to/0.4.1/rubynho REPEATS=21 make bench`. Host load
varied substantially between runs. Compare the two columns within
each row. The absolute times from separate runs are not interchangeable.

| Script | 0.4.1 (ms) | 0.5.0 (ms) |
| --- | ---: | ---: |
| startup | 14.33 | 19.32 |
| integers | 17.75 | 18.95 |
| branches | 22.71 | 22.37 |
| recursion | 37.04 | 38.30 |
| dispatch | 97.20 | 23.38 |
| arrays | 21.47 | 20.69 |
| gc | 57.62 | 54.83 |
| strings | 73.40 | 71.29 |
| polymorphic | 76.04 | 70.97 |
| fields | 107.23 | 22.49 |
| division | 57.87 | 64.80 |

The method call and field loops took 75.9% and 79.0% less time respectively.
Startup, integers, recursion and division took longer in this run. Check
the target device before choosing a mode for a particular script.

## Rubynho 0.4.1 and mruby 3.4.0

The following command runs each interpreter with only a script path.
It alternates the order of the engines after one warmup per engine and
checks stdout and exit status on every execution.

```sh
PAIR_MRUBY=/path/to/mruby REPEATS=21 make bench
```

On macOS arm64 with Apple Clang 21, we built upstream mruby 3.4.0
(`a309524`) with the default `rake` configuration and Rubynho with
`make` (`-O3`, portable JIT). The medians include startup and teardown.
Each row compares paired trials. System load varied across rows, so use
these measurements to compare engines within a row.

| Script | mruby (ms) | Rubynho (ms) |
| --- | ---: | ---: |
| startup | 11.79 | 8.49 |
| integers | 127.52 | 10.81 |
| branches | 154.05 | 11.54 |
| recursion | 14.96 | 17.79 |
| dispatch | 20.02 | 31.97 |
| arrays | 37.25 | 6.43 |
| gc | 11.21 | 17.38 |
| strings | 17.21 | 32.94 |
| polymorphic | 23.04 | 38.44 |
| fields | 35.08 | 50.27 |
| division | 145.78 | 46.54 |

Rubynho had lower elapsed times for startup and four loops compiled
by the portable JIT. mruby finished the remaining six workloads sooner.
The GC script measures a full allocation workload, including array access
and arithmetic. See [the pause benchmark](#scheduling-and-pauses) for
individual collector calls.

In a separate 21-pair comparison of Rubynho builds, the division loop
took 348.88 ms on 0.4.0 and 67.29 ms on 0.4.1. Both returned
`35713785715` and charged 48,500,017 instructions. The new run entered
the portable JIT 31 times. See [checked division](../docs/jit.md).

## Paired measurements for 0.4.0

On macOS arm64 with Apple Clang 21 and `-O3`, the harness compared
`9b423c4` and `35f52b2` with the default JIT and 21 alternating trials per
build. The measurements include process startup and configuration.
Each run checked the result. All 11 workloads also returned the same
result and used the same instruction budget across releases in separate
checks with the interpreter, portable JIT and native JIT enabled.

| Script | 0.3.0 (ms) | 0.4.0 (ms) | Change |
| --- | ---: | ---: | ---: |
| startup | 10.03 | 8.56 | -14.7% |
| integers | 11.89 | 11.78 | -0.9% |
| branches | 14.05 | 14.18 | +0.9% |
| recursion | 20.41 | 19.71 | -3.4% |
| dispatch | 44.25 | 43.91 | -0.8% |
| arrays | 17.13 | 9.40 | -45.1% |
| gc | 23.68 | 23.93 | +1.1% |
| strings | 40.25 | 40.30 | +0.1% |
| polymorphic | 57.64 | 57.41 | -0.4% |
| fields | 77.06 | 58.31 | -24.3% |
| division | 177.26 | 184.66 | +4.2% |

The array loop uses the new [counted loop specialization](../docs/jit.md).
The sprite updates two position fields per iteration using
[verified slot hints](../docs/shapes.md). System load varied during
measurement. A separate run showed the same direction for these two
workloads, with elapsed time falling from 11.38 to 5.83 ms on arrays
and from 50.68 to 37.02 ms on fields. Division took longer in both runs.
Avoid inferring a general speedup from these measurements.

## Paired measurements for 0.3.0

On macOS arm64 with Apple Clang 21 and `-O3`, we compared `eb508f3` with
`1f568c0` using 21 alternating trials per executable and the default JIT.
The last three workloads were run in a second batch with the same paired
runner. A negative percentage means less elapsed time. All checksums and
work counts matched. System load varied, so small differences need more
measurements on the target host.

| Script | 0.2.0 (ms) | 0.3.0 (ms) | Change |
| --- | ---: | ---: | ---: |
| startup | 3.69 | 3.76 | +1.9% |
| integers | 6.76 | 6.73 | -0.4% |
| branches | 14.07 | 13.80 | -1.9% |
| recursion | 21.29 | 20.47 | -3.9% |
| dispatch | 42.78 | 42.44 | -0.8% |
| arrays | 12.38 | 13.08 | +5.7% |
| gc | 24.98 | 24.99 | +0.0% |
| strings | 50.43 | 46.73 | -7.3% |
| polymorphic | 77.96 | 71.58 | -8.2% |
| fields | 61.09 | 62.30 | +2.0% |
| division | 280.87 | 213.02 | -24.2% |

The polymorphic loop alternates two receiver classes at one instruction.
The new VM recorded 249,998 hits in 250,000 calls to `amount`. The sprite
workload recorded 1,500,002 shape hits across eight fields. That count
measures successful lookups and the elapsed time still rose slightly.
Integer division keeps the last loop in the interpreter, where the VM
specialized 35,000,003 of the 48,500,017 charged instructions. The array
loop was slower in this sample.

## Host calls and short-lived arrays

These C benchmarks report process CPU time. The Ruby process benchmarks
above use elapsed time. Each C benchmark runs 21 trials per case and
alternates the order. The following results are from a local macOS arm64
build of 0.6.0 with Apple Clang 21 and `-O3`.

`make bench-host` calls the same Ruby method 100,000 times with a varying
integer argument. It checks each result and verifies that the calls in
both groups consumed the same 400,000 work units. The caller prepares
the stack and runs a collection before timing starts.

| C API | CPU per call | Collections | Increase in tracked peak |
| --- | ---: | ---: | ---: |
| `rn_callmethod` | 148.1 ns | 141 | 47,811 B |
| `rn_callmethodat` | 97.8 ns | 0 | 0 B |

Reusing the method symbol avoids a temporary name allocation on each send.
The method in this test only adds one to a small integer. Ruby methods
that create objects can still allocate and trigger collections.

`make bench-literals` measures a million short-lived array literals using
the internal VM instruction handler. It includes collection and accounting.
At a fixed width of two, 34,175 literals required new cells. Cycling through
lengths zero to eight required 36,664 new cells. The same harness compiled
with 0.5.0 required 34,234 and 891,291 respectively. The new lists add
64 bytes per state on this platform and share the existing retention limit.

## Scheduling and pauses

`make bench-pauses` keeps 25,000 strings reachable, drops another 25,000
and measures the collector in a fresh state. Each mode has a warmup, then
21 timed cycles with alternating order. The host does no script work between
steps. Under the same platform and compiler settings, the median longest
call in each cycle fell from 978 µs for full collection to 68 µs for steps
of 32 work units. Median total time in collector calls rose from 978 µs to
1,118 µs across 1,617 steps. The per-call measurements include scheduling
noise. Repeated trials produced different maxima. This benchmark does not
predict frame times for a particular game.

## Paired measurements for 0.2.0

On macOS arm64 with Apple Clang 21 and `-O3`, the following medians
include 21 timed trials per build with the default JIT. The baseline was
`b731d3b` and the new runtime was `ef62b89`. Negative changes mean
less time. Both builds produced identical checksums and instruction
counts on these scripts in interpreter, default and native-enabled modes.

| Script | 0.1.0 (ms) | 0.2.0 (ms) | Change |
| --- | ---: | ---: | ---: |
| startup | 14.48 | 12.04 | -16.9% |
| integers | 12.93 | 13.41 | +3.7% |
| branches | 53.26 | 16.49 | -69.0% |
| recursion | 32.92 | 24.43 | -25.8% |
| dispatch | 73.38 | 50.63 | -31.0% |
| arrays | 146.57 | 19.41 | -86.8% |
| gc | 39.96 | 30.54 | -23.6% |
| strings | 75.38 | 52.13 | -30.8% |

The array loop entered the portable JIT in 0.2.0. The conditional loop
uses a fused integer reduction. The allocation workload still runs in the
interpreter and exercises both array storage reuse and cached indexing.
The integer loop was slightly slower in this run. Startup and system load
varied across sessions, so compare columns within each table. The mruby
measurements below came from a separate run with the earlier runtime.

## Sample measurements for 0.1.0

These are local results on macOS arm64 with Apple Clang 21, Rubynho
`-O3` and upstream mruby 3.4.0's default build. Reproduce the workload
with `NATIVE=1 REPEATS=7 make bench`. Entries are median milliseconds per
process. Differences of a few milliseconds are sensitive to system load.

| Script | Interpreter | Default JIT | Native enabled | mruby |
| --- | ---: | ---: | ---: | ---: |
| startup | 3.96 | 3.84 | 3.67 | 4.89 |
| integers | 193.75 | 6.64 | 6.71 | 92.33 |
| branches | 227.33 | 42.43 | 41.76 | 141.06 |
| recursion | 21.54 | 23.98 | 22.11 | 13.74 |
| dispatch | 52.99 | 47.21 | 46.37 | 22.31 |
| arrays | 72.70 | 76.30 | 77.99 | 36.39 |
| gc | 22.04 | 21.08 | 26.14 | 11.63 |
| strings | 44.25 | 43.47 | 74.46 | 21.00 |

Only `integers` entered native code. Both JIT configurations compiled
`branches` to portable operations. All other scripts used the interpreter.
Rubynho's JIT was faster than mruby on the two compiled loops. mruby was
faster on the other five computational workloads.

## Allocation workload

`gc.rb` creates 100,000 short-lived two-element arrays, reads one element
from each and prints `5000050000`. Its time includes loop execution, array
creation, indexing, arithmetic and collection. Use the VM's own byte counts
to compare tracking across configurations.

```sh
make tiny
build/rubynho --stats bench/gc.rb
build/tiny/rubynho --memory 32768 --stats bench/gc.rb
```

In 0.6.0 the default VM peaked at 98,579 tracked bytes with 162 collections.
The compact VM under a 32 KiB limit peaked at 28,830 bytes with 971
collections. Smaller limits trade memory for more frequent full collections.
These numbers exclude host allocations and process overhead.
