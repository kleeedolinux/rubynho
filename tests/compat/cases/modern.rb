# case extended ruby4-leading-logical-operators
ready = false
        || true
        && 9
puts ready
#=> 9

# case extended ruby4-leading-keywords
if false
   or true
   and true
  puts "continued"
end
#=> continued

# case extended ruby4-reverse-find
puts [2, 3, 6, 7].rfind { |n| n % 2 == 0 }
#=> 6

# case extended ruby4-strip-selector
puts "---gem--".strip("-")
#=> gem

# case extended ruby4-math
puts Math.log1p(0)
puts Math.expm1(0)
#=> 0.0
#=> 0.0

# case extended implicit-it
puts [4, 9].map { it + 1 }
#=> 5
#=> 10

# case extended numbered-parameters
puts [3, 5].map { _1 * 2 }
#=> 6
#=> 10

# case extended endless-def
def triple(n) = n * 3
puts triple(11)
#=> 33

# case extended pattern-binding
case [1, 8]
in [1, value]
  puts value
else
  puts "miss"
end
#=> 8

# case extended omitted-hash-value
price = 29
item = { price: }
puts item[:price]
#=> 29
