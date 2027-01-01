i = 0
sum = 0
while i < 100000
  row = [i, i + 1]
  sum += row[1]
  i += 1
end
puts sum
