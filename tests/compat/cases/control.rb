# case baseline if-else
items = 3
if items > 4
  puts "full"
else
  puts "room"
end
#=> room

# case baseline truthiness
if 0
  puts "zero"
end
if nil
  puts "nil"
else
  puts "missing"
end
#=> zero
#=> missing

# case baseline short-circuit
value = 7
false && (value = 9)
true || (value = 11)
puts value
puts nil || 5
puts 0 && 3
#=> 7
#=> 5
#=> 3

# case baseline while-sum
i = 1
total = 0
while i <= 100
  total = total + i
  i = i + 1
end
puts total
#=> 5050

# case extended branch-value
n = 0
label = if n < 0
  "negative"
elsif n == 0
  "zero"
else
  "positive"
end
puts label
#=> zero

# case extended unless-modifier
count = 2
count += 1 unless count > 2
count += 1 unless count > 2
puts count
#=> 3

# case extended case-alternatives
day = 7
case day
when 6, 7
  puts "weekend"
when 1, 2, 3, 4, 5
  puts "weekday"
else
  puts "unknown"
end
#=> weekend

# case extended loop-exits
i = 0
sum = 0
while i < 10
  i += 1
  next if i == 2
  break if i == 5
  sum += i
end
puts sum
puts i
#=> 8
#=> 5

# case extended until-countdown
seconds = 3
until seconds <= 0
  puts seconds
  seconds -= 1
end
#=> 3
#=> 2
#=> 1
