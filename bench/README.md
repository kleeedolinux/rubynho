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
Rubynho builds. Use the default mode for an external mruby comparison.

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

In 0.2.0 the default VM peaked at 95,515 tracked bytes with 167 collections.
The compact VM under a 32 KiB limit peaked at 27,323 bytes with 971
collections. Smaller limits trade memory for more frequent full collections.
These numbers exclude host allocations and process overhead.
