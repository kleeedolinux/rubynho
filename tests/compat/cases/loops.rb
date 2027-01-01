# case baseline descending-sum
i = 2048
sum = 0
while i > 0
  sum = sum + i
  i = i - 1
end
puts i
puts sum
#=> 0
#=> 2098176

# case baseline sequential-stores
i = 0
a = 6
b = 11
while i < 1001
  a = a + b
  b = a - b
  a = a - b
  i = i + 1
end
puts a
puts b
#=> 11
#=> 6

# case extended hot-overflow
count = 0
total = 9223372036854774807
while count < 2048
  count = count + 1
  total = total + 1
end
puts count
puts total
#=> 2048
#=> 9223372036854776855

# case extended warm-call-types
def accumulate(n, total)
  while n > 0
    total = total + n
    n = n - 1
  end
  total
end
puts accumulate(2048, 0)
puts accumulate(16, 0.5)
puts accumulate(1024, 1)
#=> 2098176
#=> 136.5
#=> 524801
