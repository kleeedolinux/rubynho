# case baseline decimal-price
price = 1.25
puts 3 * price - 0.5
#=> 3.25

# case baseline floating-division
puts 7 / 2.0
puts 9.0 / 3
#=> 3.5
#=> 3.0

# case extended negative-rounding
value = -3.5
puts value.to_i
puts value.floor
puts value.round
#=> -3
#=> -4
#=> -4

# case extended decimal-conversion
puts "  -2.5e2 ms".to_f
puts "none".to_f
#=> -250.0
#=> 0.0

# case extended float-precision-boundary
count = 9007199254740993
puts count == count.to_f
puts count > count.to_f
#=> false
#=> true

# case extended signed-zero
puts 1.0 / 0.0
puts 1.0 / (-0.0)
puts 0.0 / 0.0
#=> Infinity
#=> -Infinity
#=> NaN
