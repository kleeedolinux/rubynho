# case extended pattern-tail-copy
values = [1, 2, 3]
values => [first, *tail]
tail << 4
puts first, tail.join(","), values.length
#=> 1
#=> 2,3,4
#=> 3

# case extended pattern-middle-rest
[5, 6, 7, 8, 9] => [head, *middle, before_last, last]
puts head, middle.join(","), before_last, last
#=> 5
#=> 6,7
#=> 8
#=> 9

# case extended pattern-rest-minimum
[3, 4] => [3, *gap, 4]
puts gap.length
case [3]
in [3, *, 3]
  puts "overlap"
else
  puts "short"
end
#=> 0
#=> short

# case extended pattern-hash-rest
entry = {name: "pear", count: 2, ripe: false}
entry => {name:, **details}
puts name, details.keys.join(","), details[:ripe]
puts entry.length
#=> pear
#=> count,ripe
#=> false
#=> 3

# case extended pattern-hash-closed
def classify(row)
  case row
  in {id:, **nil}
    id
  else
    "extra"
  end
end
puts classify({id: 5})
puts classify({id: 5, data: nil})
#=> 5
#=> extra

# case extended pattern-nested-rest
case {rows: [8, 4, 2], page: 9}
in {rows: [8, *body, 2], **meta} if body.length == 1
  puts body[0] + meta[:page]
else
  puts "miss"
end
#=> 13

# case extended pattern-deconstruct
class Pair
  def deconstruct
    [3, 8]
  end
end
Pair.new => [left, right]
puts right - left
#=> 5

# case extended pattern-qualified-array
class Point
  def deconstruct
    [2, 7]
  end
end
Point.new => Point[x, y]
puts x * y
Point.new => Point(2, second)
puts second
case [2, 7]
in Point[2, 7]
  puts "point"
else
  puts "array"
end
#=> 14
#=> 7
#=> array

# case extended pattern-qualified-keys
class Point
  def deconstruct_keys(keys)
    puts keys.join(",")
    {x: 7, y: 5, z: 3}
  end
end
Point.new => Point(y:, x:)
puts x - y
#=> y,x
#=> 2

# case extended pattern-all-keys
class Card
  def deconstruct_keys(keys)
    puts keys.nil?
    {rank: 8, suit: "clubs"}
  end
end
Card.new => {rank:, **rest}
puts rank, rest[:suit]
Card.new => {rank: 8, suit:, **nil}
puts suit
#=> true
#=> 8
#=> clubs
#=> true
#=> clubs

# case extended pattern-invalid-array
class BrokenPair
  def deconstruct
    "pair"
  end
end
begin
  BrokenPair.new => [a, b]
rescue TypeError
  puts "expected array"
end
#=> expected array

# case extended pattern-invalid-hash
class BrokenCard
  def deconstruct_keys(keys)
    nil
  end
end
begin
  BrokenCard.new => {name:}
rescue TypeError
  puts "expected hash"
end
#=> expected hash

# case extended pattern-pinned-ends
anchor = 6
case [6, 2, 6]
in [^anchor, *body, ^anchor]
  puts body[0]
else
  puts "miss"
end
case [6, 2, 7]
in [^anchor, *, ^anchor]
  puts "matched"
else
  puts "different"
end
#=> 2
#=> different

# case extended pattern-pinned-expression
start = 10
case {from: 10, to: 13}
in {from: ^start, to: ^(start + 3)}
  puts "valid"
else
  puts "miss"
end
#=> valid

# case extended pattern-find-window
[8, 3, 1, 3, 7, 9] => [*prefix, 3, 7, *suffix]
puts prefix.join(","), suffix.join(",")
#=> 8,3,1
#=> 9

# case extended pattern-find-first
[1, 2, 3, 2, 4] => [*, 2, next_item, *]
puts next_item
#=> 3

# case extended pattern-find-nested
case [0, {id: 3}, {id: 6, label: "ok"}, 9]
in [*, {id: 6, label:}, 9, *]
  puts label
else
  puts "miss"
end
#=> ok

# case extended pattern-find-short
case [1]
in [*, 1, 2, *]
  puts "overlap"
else
  puts "short"
end
#=> short

# case extended pattern-qualified-alias
class Polar
  def deconstruct
    [5, 8]
  end
end
original = Polar.new
original => Polar[5, angle] => captured
puts angle, original.equal?(captured)
#=> 8
#=> true

# case extended pattern-instance-pin
class Player
  def initialize
    @id = 22
  end
  def match(item)
    item in {id: ^@id}
  end
end
player = Player.new
puts player.match({id: 22}), player.match({id: 23})
#=> true
#=> false

# case extended pattern-missing-key
entry = {x: 42}
begin
  entry => {y:}
rescue NoMatchingPatternKeyError => err
  puts err.key, entry.equal?(err.matchee), err.class.superclass, err.message
end
#=> y
#=> true
#=> NoMatchingPatternError
#=> {x: 42}: key not found: :y

# case extended pattern-nested-key-error
row = {name: "apple"}
begin
  [row] => [{price:}]
rescue NoMatchingPatternKeyError => err
  puts err.matchee.equal?(row), err.key, err.respond_to?(:key)
end
#=> true
#=> price
#=> true

# case extended pattern-case-key-error
begin
  case {item: 12}
  in {missing:}
    puts missing
  end
rescue NoMatchingPatternError => err
  puts err.class, err.key
end
#=> NoMatchingPatternKeyError
#=> missing

# case extended pattern-case-fallthrough
row = {price: 12}
case row
in {missing:}
  puts "bad"
in {price:}
  puts price
end
begin
  case row
  in {a:}
    puts a
  in {b:}
    puts b
  end
rescue NoMatchingPatternError => e
  puts e.class
end
#=> 12
#=> NoMatchingPatternError

# case extended pattern-find-key-retry
[{}, {x: 0}, {y: 9}] => [*, {y:}, *]
puts y
#=> 9

# case extended pattern-alternative-key-retry
case {b: 2}
in {a: 1} | {b: 2}
  puts "yes"
end
#=> yes

# case extended pattern-inline-list
[1, 2, 3, 4] => head, *middle, tail
puts head, middle.join(","), tail
#=> 1
#=> 2,3
#=> 4

# case extended pattern-inline-find
[4, 2, 9, 1] => *before, 2, 9, *after
puts before.join(","), after.join(",")
#=> 4
#=> 1

# case extended pattern-inline-guard
case [2, 5, 8]
in first, *rest if first == 2
  puts rest.sum
else
  puts 0
end
#=> 13

# case extended pattern-trailing-comma
[4, 8] => first,; puts first
puts (([1, 2, 3] in 1, 2, 3))
#=> 4
#=> true

# case extended quoted-pattern-shorthand
{"first": 4, 'last': 6, "tag-name": 2, more: 1} => {"first":, 'last':, "tag-name": tag, **rest}
puts first + last + tag, rest.keys.join(",")
#=> 12
#=> more

# case extended quoted-pattern-escaped
row = {"user-id": 7, 'zip code': "02110", "": 42}
row => {"user\x2did": id, 'zip code': zip, "": answer, **nil}
puts id, zip, answer
puts ({"user-id" => 1} in {"user-id": value})
#=> 7
#=> 02110
#=> 42
#=> false

# case extended quoted-pattern-protocol
class Record
  def deconstruct_keys(keys)
    puts keys.join(",")
    {"r-id": 8, size: 5, meta: {"x-y": 3}}
  end
end
Record.new => Record("r-id": number, "size":, meta: {'x-y': xy})
puts number * size + xy
#=> r-id,size,meta
#=> 43

# case extended quoted-pattern-missing
begin
  {foo: 1} => {"": value}
rescue NoMatchingPatternKeyError => error
  puts error.key == :"", error.matchee[:foo]
end
#=> true
#=> 1

# case extended quoted-pattern-implicit
key = "team"
record = {"#{key}-id": 3, 'score': 5}
case record
in "team-id": id, 'score': score if score > id
  puts score - id
end
#=> 2
