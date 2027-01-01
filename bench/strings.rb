prefix = "item-"
sum = 0
i = 0
while i < 60000
  label = prefix + i.to_s
  sum += label.upcase.length
  i += 1
end
puts sum
