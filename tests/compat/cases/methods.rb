# case baseline method-locals
def blend(a, b)
  total = a * 3 + b
  total / 4
end
total = 91
puts blend(8, 16)
puts total
#=> 10
#=> 91

# case baseline early-return
def magnitude(n)
  if n < 0
    return -n
  end
  n
end
puts magnitude(-14)
puts magnitude(3)
#=> 14
#=> 3

# case baseline recursive-calls
def count_paths(n)
  if n < 2
    1
  else
    count_paths(n - 1) + count_paths(n - 2)
  end
end
puts count_paths(7)
#=> 21

# case extended dependent-default
def width(left, right = left + 5)
  right - left
end
puts width(7)
puts width(7, 11)
#=> 5
#=> 4

# case extended rest-argument
def span(first, *middle, last)
  last - first + middle.length
end
puts span(3, 6)
puts span(3, 5, 6, 7, 10)
#=> 3
#=> 10

# case extended keyword-order
def score(points:, bonus: 2)
  points + bonus
end
puts score(points: 9)
puts score(bonus: 5, points: 7)
#=> 11
#=> 12

# case extended splat-call
def digits(a, b, c)
  a * 100 + b * 10 + c
end
pair = [4, 2]
puts digits(1, *pair)
puts digits(*pair, 3)
#=> 142
#=> 423
