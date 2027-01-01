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

### Allocation workload

`gc.rb` creates 100,000 short-lived two-element arrays, reads one element
from each and prints `5000050000`. Its time includes loop execution, array
creation, indexing, arithmetic and collection. Use the VM's own byte counts
to compare tracking across configurations.

```sh
make tiny
build/rubynho --stats bench/gc.rb
build/tiny/rubynho --memory 32768 --stats bench/gc.rb
```

The default VM peaked at 95,499 tracked bytes with 167 collections.
The compact VM under a 32 KiB limit peaked at 27,307 bytes with 971
collections. Smaller limits trade memory for more frequent full collections.
These numbers exclude host allocations and process overhead.
