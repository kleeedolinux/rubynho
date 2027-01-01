# Ruby pattern matching

A pattern can return a boolean with `in`, bind values with `=>`, or select a
`case` branch. A successful match binds local variables in the current
scope. Prefix a variable with `^` to compare against its current value.

```ruby
wanted = 7
event = {id: 7, points: [1, 2, 3, 4], team: "red"}
case event
in {id: ^wanted, points: [first, *middle, last], **metadata} if last > first
  puts metadata[:team], middle.sum
else
  puts "ignored"
end
# red
# 5
```

An array pattern without a splat requires the exact length. A middle
splat captures a new array between the fixed prefix and suffix. A pair
of outer splats searches for the first consecutive matching window.
A named splat copies the unmatched values on its side.

```ruby
[1, 2, 4, 2, 9, 7] => [*before, 2, 9, *after]
puts before.join(","), after.join(",")
# 1,2,4
# 7
```

A hash pattern with named fields allows extra keys by default. Use
`**nil` to require exactly those keys or `**rest` to collect everything
else. An empty pattern `{}` matches an empty hash. If a required hash
key is absent, a rightward assignment or single `in` clause without an
`else` raises `NoMatchingPatternKeyError`. Its `key` identifies the missing
symbol and its `matchee` is the deconstructed hash at that level. A
boolean match simply returns false.

A quoted label matches a Symbol. Quoting allows punctuation, spaces and
escaped characters. The compiler decodes the label once and checks
for duplicate keys. Patterns reject interpolation. Omit the binding
only if the source spelling inside the quotes is a valid local name.

```ruby
{"player-id": 8, score: 5} => {"player-id": player, "score":}
puts player * score
# 40
```

## Custom objects

Define `deconstruct` to expose positional fields and `deconstruct_keys`
for named fields. The key argument is a fresh array of requested symbols
in pattern order. It is nil when the match needs the complete hash.
Objects can check a class before calling either protocol.

```ruby
class Point
  def deconstruct
    [3, 4]
  end

  def deconstruct_keys(keys)
    {x: 3, y: 4}
  end
end

point = Point.new
point => Point[x, y]
puts x * x + y * y
point => Point(y: height)
puts height
# 25
# 4
```

A missing protocol is a mismatch. A protocol that returns a value of the
wrong type raises `TypeError`. A pattern alias such as `Point[3, 4] => p`
binds the original object. Calls to guest methods can have side effects
and an unsuccessful match can leave partial bindings. Search windows run
on the regular VM instruction budget. The usual memory and call-depth
limits apply to callbacks, temporary arrays and result hashes.

## Coverage

The [fixtures](../tests/compat/cases/patterns.rb) cover nested containers,
pinned expressions, constant-qualified and implicit array patterns, key
selection, quoted labels, find patterns and exceptions. The [C tests](../tests/compiler/pattern.c)
also exercise malformed patterns, dynamic lookup and constrained heaps.
Full diagnostic parity and exact deconstruction call
counts across successive clauses remain outside this coverage. Objects
with side effects in their deconstruction methods can observe differences
from CRuby.
