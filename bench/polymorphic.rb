class First
  def amount
    1
  end
end

class Second
  def amount
    2
  end
end

a = First.new
b = Second.new
total = 0
i = 0
while i < 250000
  total += a.amount
  tmp = a
  a = b
  b = tmp
  i += 1
end
puts total
