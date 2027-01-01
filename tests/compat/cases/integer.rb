# case baseline precedence
puts 25 - 3 * (4 + 2) + 12 / 4
#=> 10

# case baseline signed-negation
n = -13
puts -n + n * (-2)
#=> 39

# case baseline floor-division
puts (-19) / 4
puts 19 / (-4)
puts (-19) / (-4)
#=> -5
#=> -5
#=> 4

# case baseline modulo-sign
puts (-19) % 4
puts 19 % (-4)
puts (-19) % (-4)
#=> 1
#=> -1
#=> -3

# case extended exponent-binding
puts -2 ** 2
puts 2 ** 3 ** 2
#=> -4
#=> 512

# case extended max-plus-one
n = 9223372036854775807 + 1
puts n
puts n - 1
#=> 9223372036854775808
#=> 9223372036854775807

# case extended min-div-minus-one
n = -9223372036854775807 - 1
puts n / (-1)
puts n % (-1)
#=> 9223372036854775808
#=> 0

# case extended wide-product
n = 2 ** 40
puts n * n
puts (n * n + 7) % n
#=> 1208925819614629174706176
#=> 7
