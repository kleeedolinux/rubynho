# Instance variable shapes

Each Ruby instance keeps its values in its own insertion-ordered field map. A
shape describes the order of its instance variables. Instances that acquire
`@x` and then `@y` share the same two transitions, even across classes.
Instances that add these fields in reverse order follow a different path.
Updating an existing variable preserves the shape. Assigning `nil` still
defines the variable.

The VM, generated accessors and reflection use the same storage. Each
field name carries a one-byte hint for its last verified position in the
receiver's dense entry array. Zero means that the position is unknown.
On a hit the VM checks the active shape ID, the array bounds and the
actual symbol by identity or by comparing its length and bytes. A
single-field layout has only one possible position.

When the hint misses, the shape maps the field hash to candidate slots.
Each shape stores the low 32 bits of the new field's hash, a 16-bit
occupancy mask and sixteen four-bit slot indices. The mask distinguishes
slot zero from an empty bucket. Two layouts can share this map when their
fingerprints collide. Only a verified name match updates the hint.
A method can alternate between instances with different field orders.
Neither a stale hint nor a hash collision can redirect an assignment to
another field. The VM borrows the resulting pointer within an
allocation-free operation or loop batch.
It releases that binding before a callback, collection or return to
ordinary dispatch. The shape table stores no Ruby object pointers.

## Bounds and fallback

- A map starts with a [compact vector](gc.md#small-instance-variable-maps).
  On the ninth field or a name of 64 bytes or more it moves to a private
  hash, preserving the original order. Names and values in the old vector
  remain available if a budget check or allocation fails.
- The per-state table holds up to 127 nonempty shapes with at most 16
  fields each. Each transition or slot search probes at most 16 entries.
- Names of 64 bytes or more stay on the metered hash path. Class objects
  have the same storage choices for their own instance variables, with no
  shape cache. The 16-field bound keeps direct updates below the first
  extra hash probe charge.
- The first eligible insertion can allocate the table, 2,312 bytes on a
  64-bit build. The table must fit in one sixty-fourth of the memory quota
  and one quarter of the remaining allowance. All bytes count toward the
  memory limit. Failure to allocate this optional table leaves the
  assignment intact.
- If a transition cannot be recorded, the instance searches its field map
  directly.
  Under memory pressure the allocator releases the table before reporting
  quota exhaustion. Existing fields remain valid. A later table
  starts its IDs above all previous IDs, so old instances fall back to the
  regular path. New IDs stop before the 32-bit counter can wrap.

`rn_stats(L).shape_count` counts transitions created over the state's
lifetime. `shape_hits` counts verified slot lookups. The counters include
lookups from the VM, C runtime and Ruby reflection. The interpreter can
reuse one lookup for the read and write of an inlined `@x += dx`. Compiled
loops can resolve a field once per batch and reuse it across iterations.

[Shape tests](../tests/object/shapes.c) exercise shared layouts, reversed
field order, values retained across GC, forced full-hash collisions,
mutated names, out-of-range hints, capacity and memory pressure.
The [packed shape test](../tests/object/packed_shapes.c) fills all 16 buckets
from the last one, forces colliding fingerprints and checks the transition
back to ordinary hash access on field 17. Run them with `make test` or
`make stress`. The [fields benchmark](../bench/fields.rb)
updates an eight-field sprite and checks the sum of its coordinates.
