# case baseline array-index
items = [13, 21, 34]
puts items[0]
puts items[2]
#=> 13
#=> 34

# case baseline array-length
items = [1, [2, 3], 4]
puts items.length
puts items[1].length
#=> 3
#=> 2

# case baseline array-push
items = []
items.push(8)
items.push(5)
puts items[0] + items[1]
#=> 13

# case extended array-negative-index
items = [4, 5, 6]
puts items[-1]
puts items[-3]
puts items[-4] == nil
#=> 6
#=> 4
#=> true

# case extended array-shared-reference
row = [2, 3]
matrix = [row, row]
matrix[0][1] = 7
puts row[1]
puts matrix[1][1]
#=> 7
#=> 7

# case extended array-slice-bounds
items = [1, 2, 3, 4]
puts items[2, 5].join("-")
puts items[4, 1].length
puts items[5, 1] == nil
#=> 3-4
#=> 0
#=> true

# case extended array-sparse-write
items = [10]
items[3] = 40
puts items.length
puts items[1] == nil
puts items.pop
puts items.length
#=> 4
#=> true
#=> 40
#=> 3

# case extended array-concatenation
left = [1, 2]
right = left + [3]
right << 4
puts left.join(",")
puts right.join(",")
#=> 1,2
#=> 1,2,3,4
