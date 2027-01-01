# case baseline times-block
3.times do |i|
  puts i + 1
end
#=> 1
#=> 2
#=> 3

# case baseline map-each
squares = [3, 5].map { |n| n * n }
squares.each { |n| puts n }
#=> 9
#=> 25

# case extended yield-result
def twice(x)
  yield(yield(x))
end
puts twice(4) { |n| n + 3 }
#=> 10

# case extended lambda-capture
offset = 2
shift = ->(n) { n + offset }
offset = 7
puts shift.call(10)
#=> 17

# case extended range-capture
total = 0
(2...6).each do |n|
  total += n
end
puts total
#=> 14

# case extended block-shadowing
n = 8
[1, 2].each do |n|
  [3].each { |m| puts n * m }
end
puts n
#=> 3
#=> 6
#=> 8

# case extended block-binding
def has_block(value)
  block_given?
end
inner = has_block has_block(0) { 1 }
outer = has_block has_block(0) do
  1
end
puts inner
puts outer
#=> false
#=> true
