window = []
i = 0
while i < 256
  window.push(i)
  i += 1
end

sum = 0
while i < 400000
  slot = i % 256
  sum += window[slot]
  window[slot] = i
  i += 1
end
puts sum
