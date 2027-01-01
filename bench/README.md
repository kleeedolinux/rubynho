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
