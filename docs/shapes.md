# Instance variable shapes

Each Ruby instance keeps its values in its own insertion-ordered hash. A
shape describes the order of its instance variables. Instances that acquire
`@x` and then `@y` share the same two transitions, even across classes.
Instances that add the fields in reverse order follow a different path.
Updating an existing variable preserves the shape. Assigning `nil` still
defines the variable.

The VM, generated accessors and reflection use the same storage. A shape
maps a field's hash to a candidate index in the receiver's dense entry
array. Each access checks the index and verifies the actual symbol key by
identity or by length, hash and bytes. Hash collisions cannot redirect an
assignment to another variable. The temporary pointer is valid only for
the immediate load or store. No pointer into a Ruby object is cached.

## Bounds and fallback

- The per-state table holds up to 127 nonempty shapes with at most 16
  fields each. Each transition or slot search probes at most 16 entries.
- Names of 64 bytes or more stay on the metered hash path. Class object
  variables also use the regular hash implementation. The 16-field bound
  keeps direct updates below the first extra hash probe charge. Appending
  a new field always goes through the checked hash insertion path.
- The first eligible insertion can allocate the table, about 4.3 KiB on a
  64-bit build. The table must fit in one sixty-fourth of the memory quota
  and one quarter of the remaining allowance. All bytes count toward the
  memory limit. Failure to allocate this optional table leaves the
  assignment intact.
- If a transition cannot be recorded, the instance keeps using its hash.
  Under memory pressure the allocator releases the table before reporting
  quota exhaustion. Existing fields remain valid. A later table
  starts its IDs above all previous IDs, so old instances fall back to the
  regular path. New IDs stop before the 32-bit counter can wrap.

`rn_stats(L).shape_count` counts transitions created over the state's
lifetime. `shape_hits` counts verified slot lookups. The counters include
accesses from the VM, C runtime and Ruby reflection.

[Shape tests](../tests/object/shapes.c) exercise shared layouts, reversed
field order, values retained across GC, forced full-hash collisions,
capacity and memory pressure. Run them with `make test` or `make stress`.
