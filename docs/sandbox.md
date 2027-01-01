# Embedding untrusted programs

A fresh state has separate classes, globals, methods, references, heap and JIT
cache. Ruby code has no built-in filesystem, environment, network, process
launch, native library loading or source evaluation facilities. The CLI reads
the requested source and connects a writer to stdout. The library discards
output by default. Even discarded output consumes the configured quota.

## Host boundary

Pass data through stack values, never through string interpolation into source.
Treat each C function registered in a state as a capability available to all
code in that state. A guest can invoke registered functions by name, including
via dynamic dispatch. Validate argument types, sizes, permissions and rates
inside the callback. Use [typed methods](userdata.md#registering-methods-per-type)
to require possession of a userdata receiver in this state. All holders
of an instance with the matching descriptor can call its methods. Check
the instance's own permissions in the callback. Keep secrets out of Ruby
values and diagnostics.

Accept [serialized bytecode](bytecode.md) only from your own trusted build
pipeline. The format verifier and checksum help catch malformed images.
Neither authenticates a producer. Do not expose loading, dumping, native
registration or raw [userdata](userdata.md) pointers to guests. A finalizer
runs with host privileges and must never call back into its state.

Use a fresh state for each independent security principal. A successful or
failed evaluation may change existing objects, classes and globals. Protected
calls restore the caller's stack and report errors. They do not roll back
guest mutations, delivered bytes or host side effects.

## Enforced limits

Initialize configuration with `rn_default_config()`. Zero numeric limits
select the corresponding default. The call limit also has a hard ceiling.

| Resource | Default | Accounting |
| --- | ---: | --- |
| Memory | 16 MiB | Bytes requested for the state, stack, objects, compiler buffers, tables, trace metadata and executable pages |
| Execution | 100,000,000 | Bytecode instructions and explicit charges in built-ins |
| Output | 1 MiB | Bytes passed to the output interface, including newlines |
| Call depth | 96 | Active guarded calls, including native callbacks and nested dispatch |
| Stack | 2,048 slots | Fixed capacity shared by all frames in a state, configurable at build time via `RN_STACK_MAX` |
| Source | 4 MiB | Bytes per buffer, also checked by the CLI for files and stdin |
| Parser | 128 | Guarded syntax nesting depth |

Loading and executing are distinct operations. Each outer protected operation
starts a fresh execution and output allowance. Nested calls on the same state
share the current allowance. Statistics are cumulative. Instruction exhaustion,
interruption, depth and output failures return `RN_LIMIT`. Memory exhaustion
returns `RN_MEMORY`. Ruby rescue clauses cannot consume these failures.
A partially emitted stream can contain a prefix of the requested output.

Memory accounting excludes allocator overhead, C call stacks, host input
buffers, host callbacks, operating system mappings outside the VM and
transient copies inside the allocator. A large allocation can fail even
if a later collection would reclaim enough space. Use `rn_gc` between runs
to reclaim unreachable objects deterministically. A state may fail to open
when its initial allocations exceed the memory limit.

## Interrupts and isolation

`rn_interrupt(L, true)` can be called from a watchdog thread while the state
is alive. The VM stops at a budget check. Set it to false before reusing the
state. Synchronize the watchdog with teardown. All other operations require
exclusive access to that state. Do not reenter the state from the output
writer. Callback code must return normally.

On a POSIX host, `make watchdog` tests cancellation from a separate thread
during an active script. It checks that a Ruby rescue cannot swallow the
interrupt, that the next call stays cancelled until the host clears the
flag, and that the state can then run a new program. Only this test host
needs pthreads.

The execution budget does not count CPU cycles. Parsing, allocation, garbage
collection and C library operations have variable cost. A native trace can
finish a bounded batch before observing cancellation. Host callbacks can
block independently of the VM. For hostile workloads, use a separate worker
process with OS memory and CPU limits, an external deadline and minimal OS
permissions. Keep native JIT disabled or compile with `-DRN_NO_NATIVE_JIT`.
The implementation has no formal memory-safety proof or independent
security audit.

## Run a script in a separate process

On Linux or macOS, build the optional single-use supervisor with
`make worker`. The library and normal CLI have no dependency on it.
Pass one script through stdin and close the pipe.

```sh
printf 'puts 6 * 7\n' | build/worker/rubynho-worker --timeout-ms 500
# 42
make test-worker
```

The supervisor forks a child and checks a monotonic deadline every
millisecond. The default is 2,000 ms. The only option accepts an integer
from 1 through 10,000 ms. Input, parsing, execution and writes all count.
On timeout the parent sends SIGKILL and waits for the child. Scheduling
delays and uninterruptible kernel I/O can delay termination. The parent
does no guest I/O. The child sets an alarm as a fallback.

| Child resource | Limit |
| --- | --- |
| Ruby source | 1 MiB from stdin |
| Tracked VM allocations | 16 MiB, excluding the source buffer |
| VM execution and depth | 10 million work units, 64 calls |
| Guest output | 256 KiB on stdout |
| CPU time | 1 second by `RLIMIT_CPU` |
| Extra file descriptors and core dump size | Zero |
| Linux virtual address space | 128 MiB by `RLIMIT_AS` |

The child preserves stricter inherited resource limits. It registers no
host callbacks beyond its output writer. The worker build omits native
code generation and accepts neither file names nor bytecode. A guest
can write arbitrary bytes, including terminal control sequences. Capture
stdout as untrusted data through a dedicated pipe, drain it concurrently
and discard partial results after failure. Error messages on stderr are
fixed strings. Use the process exit status for control flow.

| Exit | Meaning |
| --- | --- |
| 0 | Script finished |
| 1 | Syntax or runtime error |
| 2 | Invalid worker arguments |
| 3 | Source or VM quota reached |
| 124 | Supervisor deadline reached |
| 125 | Setup, I/O or supervisor failure, or child terminated by a signal such as the OS CPU limit |

Linux requires x86-64 or little-endian AArch64, `close_range` (Linux 5.9
or later) and seccomp filters. The worker closes extra descriptors,
sets `no_new_privs` and installs a [system call allowlist](../cli/worker_policy.h)
before reading the source. It permits reads on stdin, writes on stdout
and stderr, and a small set of runtime, memory and exit operations.
It denies opening files, creating sockets, launching processes and
requesting executable memory. Failure to install the filter stops the
worker. macOS runs with resource limits and the supervisor deadline.
It lacks this Linux system call filter and address-space cap.

Launch with minimal OS privileges, a clean environment and dedicated
standard streams. The forked child inherits process memory, credentials
and the working directory. Never put secrets in the worker environment.
For hostile input use an isolated account or container and a host policy
that limits filesystem access, networking and process memory. The worker
alone is not a complete security boundary. Use the standalone executable
from your application. Do not transplant its fork into a multithreaded
host.

## Collector

The non-moving mark-and-sweep collector supports full collections by
default and [incremental steps](gc.md) when requested. It marks
the stack, active frames, constants, object graph, closure environments,
pending exceptions and host references. The mark worklist uses links inside
object headers. Neither recursive traversal nor an extra heap allocation is
needed to mark a deep cycle. Each sweep releases unreachable buffers and
native code pages. Weak method cache entries are flushed before marking.

Automatic collection runs at safe points. The next threshold depends on
the live allocation count in bytes and remaining quota. To reduce allocator
traffic, an automatic full collection or a sweep in a state configured
with a positive `gc_step` can retain small arrays and short strings.
Configured incremental states release one unused cell per unit while
marking the next cycle. Under quota pressure, an allocation can release
multiple cells to make room. The shared cache is limited
to 64 KiB, one thirty-second of the memory quota and a fraction of the
next growth allowance, whichever is smallest. The VM counts all retained
bytes against the quota. It clears each cell or overwrites all elements
of an exact-size array copy before making the object visible. It releases
unused cells before reporting quota exhaustion, at the next collection
or when the state closes. Calling `rn_gc` explicitly leaves no spare cells.

Collection cost scales with the live graph and the number of allocated objects. There is no
hard pause-time bound. `make stress` runs the suite under ASan and UBSan
with native code disabled and requests a collection at the first safe point
after every object allocation.

See the [isolation checks](../tests/runtime/isolation.c),
[limit tests](../tests/core/sandbox.c), [heap tests](../tests/runtime/heap.c)
and [JIT budget tests](../tests/jit/limits.c).
