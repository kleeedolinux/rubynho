i = 0
score = 0
while i < 2100000
  if i % 3 == 0
    score += i
  else
    score -= 1
  end
  i += 1
end
puts score
