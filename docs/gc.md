# Scheduling garbage collection

Rubynho uses a non-moving, iterative mark-and-sweep collector per state.
The default mode favors throughput and performs a full collection at a VM
safe point when tracked memory reaches the next threshold. Games can spread
this work over many calls by choosing a positive `gc_step` when opening
the state.

```c
#include "rubynho.h"

rn_State *open_world(void)
{
    rn_Config cfg = rn_default_config();
    cfg.gc_step = 32;
    return rn_newstate(&cfg);
}

bool end_frame(rn_State *L)
{
    return rn_gcstep(L, 128);
}
```

In this example an automatic collection advances by at most 32 units per
safe point. The optional end-of-frame call schedules up to 128 additional
units. A call on an idle state starts a new cycle. A call on a busy collector
continues the current one. A true result means that cycle finished, so
the next call would start a new one. Work of zero requests 64 units.

Manual steps also work with the default configuration. If the heap reaches
its threshold during a manually started cycle, the VM helps finish it at
safe points, using 64 units when no automatic step size was configured.
Use `rn_gc(L)` between levels to finish any partial cycle and perform a
fresh full collection. Closing a state always releases both heap lists and
runs outstanding finalizers.

## Reuse across frames

The state can retain dead array cells with no external buffer and strings
with up to 31 bytes of original payload. Arrays have separate lists for
each inline capacity from zero through eight. Four buckets handle strings.
A cell must match the exact allocation size. Literals and array copies
replace every element before linking a reused cell into the heap.
Other allocations clear the cell before initialization.
The lists together can retain at most 64 KiB or one thirty-second of the
configured memory limit, whichever is smaller. The collector also trims
them to leave room within the next growth allowance. Retained storage
remains charged to the state. Userdata never enters these lists.

With a positive `gc_step`, swept cells are available immediately. For example,
a two-element array created mid-sweep can reuse a cell reclaimed by the last
step. The collector accounts for reuse between steps and releases unmatched
cells one at a time during the next mark. Near the memory limit, an allocation
can also release cells synchronously until it fits or the lists are empty.
Larger requests can therefore still cause longer pauses.

With `gc_step = 0`, automatic full collections keep cells until the next
collection or memory pressure. Calling `rn_gcstep` on this configuration
releases existing lists at the start and frees dead cells directly during
sweep. In either configuration, `rn_gc` and `rn_close` release all spare cells.

## What a step covers

One unit snapshots the roots, traces one small object, visits up to 16
values or eight hash entries in a larger object, changes phase, sweeps
one object or releases one excess cell in incremental mode. The root
snapshot includes the stack, live frames, state tables, pending exception
and unwind values. [Userdata slots](userdata.md#attaching-ruby-values-to-native-objects)
use the same 16-value limit as arrays. A userdata with zero slots needs
no separate tracing step because its slot count is fixed and the raw C
payload is opaque. Sweep still calls its finalizer. A partially scanned
array or hash can grow between steps. Its cursor is an index into the
current storage, with the scan length capped at the original length.

While scanning a container, the collector visits newly discovered Ruby
instances at the head of its worklist before reading another chunk.
Their field maps need no second cursor. For example, given an array of
distinct sprites with integer fields and a shared class already marked,
a 32-unit step starting at the array can read 16 elements, trace those
16 sprites, read 16 more elements and trace another 14 sprites. The
next step resumes with two sprites pending. This spreads out the reads
of scattered objects and keeps each instance near its first use.
The [incremental tests](../tests/runtime/incremental.c) check work counts
and parent cursor stability when the host grows the array mid-scan.

During marking the VM preserves overwritten references. A bulk edit that
moves entries across the cursor traces an unscanned container once before
moving its data. New allocations made during marking survive that cycle.
During sweep, new allocations go on a separate list. Objects dropped after
the root snapshot can remain until the next cycle. Leave memory headroom
for this overlap, especially at small step sizes. The hard allocation quota
still applies.

The work count is a scheduling aid. Elapsed time varies with root count,
allocator cost, page release and host finalizers. A bulk edit can add work
to the mutating instruction outside the step. There is no hard time bound.
Use short, non-reentrant [userdata finalizers](userdata.md) and schedule
expensive host jobs separately.

## Small instance variable maps

An object with no instance variables needs no field storage. The first
assignment allocates space for one immutable name and its value. Capacity
doubles up to eight fields. The collector traces these pairs while
visiting their owner, eliminating a separate object to mark and sweep.
On a 64-bit build a one-field instance occupies 96 tracked bytes, down
from 200 with a private hash. This excludes the field name itself, the
class, the optional shape cache and any objects referred to by the value.

The ninth field or a name at least 64 bytes long moves the entries into
an ordinary private hash. The collector then traces that hash separately.
During promotion both storage areas must fit in the quota. The owner
retains a 16-byte descriptor on a 64-bit build after the transition.
During marking an unscanned owner preserves its old references before
switching storage. The [field tests](../tests/runtime/fields.c) cover
this transition, cycles, mutable names and failed growth.

## Persistent references in games

The host can retain each Ruby game object with `rn_ref` and release its
handle with `rn_unref`. The collector marks the private registry itself
in the root snapshot. Its keys are integers, so each later unit can visit
up to 16 referenced values. Ordinary Ruby hashes still require checking
both keys and values and visit at most eight entries per unit.

Releasing a handle swaps the last entry into the vacant position. If
marking is active, the collector preserves the removed value and the
moved value in case either crosses the scan cursor. This avoids scanning
the entire registry during removal. The lookup index only needs repairs
within the affected cluster of slots. The operation allocates no memory,
but its duration can vary with collisions. The order of Ruby hash entries
is unaffected.

## Measuring

```sh
make bench-pauses
build/bench/pauses --game
make bench-literals
build/bench/literals --incremental
build/rubynho --stats --gc-step 32 bench/gc.rb
```

`rn_stats(L).gc_steps` counts incremental calls, including automatic ones.
`gc_max_step` records the most units performed in one such call. Full
collection work is excluded. The cumulative `collections` count includes
all completed cycles. The [pause benchmark](../bench/pauses.c) times
individual host calls with a monotonic clock and reports both the longest
call and total collector time for each mode.

The `--game` workload keeps 16,384 Ruby sprites alive with host references.
After a one-unit root snapshot, it releases one handle before each of the
first 128 steps and runs 32-unit steps until the cycle completes. It reports
the median across 21 cycles for the 99th percentile and maximum combined
release and step duration, release time, and total measured time. Each
cycle's percentile uses nearest rank over all steps, including those
without releases. The clock uses `CLOCK_MONOTONIC_RAW` when available. Setup, the root snapshot and the final correctness
checks are outside those timings.

The [literal benchmark](../bench/literals.c) reports new cells, peak bytes
and collection counts over one million arrays.
Use `--incremental` to repeat it with 32 units per automatic step.
