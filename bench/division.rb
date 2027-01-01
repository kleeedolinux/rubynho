i = 0
sum = 0
while i < 2000000
  part = i / 7
  if i >= 1500000
    sum -= part
  else
    sum += part
  end
  i += 1
end
puts sum
