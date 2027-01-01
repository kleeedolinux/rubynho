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
