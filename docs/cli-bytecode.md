# Compiling and running Rubynho bytecode

Use bytecode for programs built by your own trusted toolchain. Generate
artifacts with the same Rubynho build that will load them. Regenerate from
source when you change builds. The loader checks the format, checksum and
bytecode structure. These checks cannot establish who created an artifact.
Keep compiled files in a directory that guests cannot modify, and never load
bytecode supplied by a guest, even with `-c`.

## Compile once and run with different arguments

From the repository root after `make`, choose a fresh output path.

```sh
build/rubynho --compile build/greet.rnb -e 'puts "Hello " + ARGV[0]'
build/rubynho -c --bytecode build/greet.rnb
build/rubynho --bytecode build/greet.rnb Ada
build/rubynho --stats --no-jit --bytecode build/greet.rnb Grace
```

The first command compiles without executing the script. The second loads
and verifies the artifact, prints `Bytecode OK` and exits without executing it.
The two runs print `Hello Ada` and `Hello Grace`. All options must precede
`--bytecode`. Every argument after the artifact path goes to Ruby's `ARGV`,
including strings that look like options.

## Inputs and outputs

```sh
build/rubynho --compile build/loop.rnb bench/integers.rb
build/rubynho --compile-compact build/loop-v2.rnb bench/integers.rb
build/rubynho --bytecode build/loop-v2.rnb
printf '%s\n' 'puts 6 * 7' | build/rubynho --compile build/answer.rnb -
build/rubynho --steps 10000 --memory 8388608 --bytecode build/answer.rnb
```

- `--compile OUT` writes the original v1 format. `--compile-compact OUT`
  writes [compact v2](bytecode.md#compact-version-2), available since
  Rubynho 0.9.0. Both accept a source path, `-e CODE`, or stdin when the
  path is omitted or set to `-`. Both reject `-c` and guest arguments.
- The output must be a new file. The CLI refuses to replace existing files
  or follow an output symlink. Wait for a successful exit before using it.
- `--bytecode IN` detects either version from a named file. Use `./` for artifact names beginning
  with a dash. The `.rnb` suffix is conventional. Ordinary file arguments
  always select source mode. Ruby code has no bytecode file access.
- Source input is capped at 4 MiB. Binary input and output are each capped
  at 64 MiB. The CLI input buffer is separate from the VM allocation budget.
  `--output` controls guest output, including newlines.

## Execution and diagnostics

Each run creates a new VM. Set `--steps`, `--memory`, `--output` and `--depth`
before the program, as for source. Loading and calling each start a fresh
execution allowance. An artifact cannot enable native JIT. Use `--jit`,
`--no-jit` or `--native-jit` when invoking the CLI.

`--stats` writes cumulative counters to stderr, including instruction counts,
memory use, GC steps, JIT entries, method cache hits and misses, object shapes
and specialized operations. Runtime errors refer to the original source name.
Exit codes are 0 for success, 1 for load, execution or I/O failure, and 2 for
invalid command-line options. See [sandbox limits](sandbox.md) for accounting
and isolation details.
