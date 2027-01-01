# case extended counted-extrema-array
a = [8, 2, 6, 3, 2, 10, 7]
puts a.min(4).join(","), a.max(4).join(",")
puts a.min(3) { |x, y| y <=> x }.join(",")
puts a.max(20).join(","), a.min(nil), a.min(0).length
puts a.join(",")
puts [3, 5, 2].max(1.7).join(",")
#=> 2,2,3,6
#=> 10,8,7,6
#=> 10,8,7
#=> 10,8,7,6,3,2,2
#=> 2
#=> 0
#=> 8,2,6,3,2,10,7
#=> 5

# case extended counted-extrema-by
sprites = [[:far, 50], [:near, 3], [:left, -11], [:right, 8]]
calls = 0
nearest = sprites.min_by(2) { |name, x| calls += 1; x * x }
puts nearest.map { |row| row[0] }.join(","), calls
puts sprites.max_by(2) { |name, x| x.abs }.map { |row| row[0] }.join(",")
puts sprites.max_by(0) { raise }.length
puts sprites.min_by(nil) { |name, x| x }[0]
#=> near,right
#=> 4
#=> far,left
#=> 0
#=> left

# case extended counted-extrema-ranges
puts (1..).min(3).join(",")
puts (1...1000000000).max(3).join(",")
puts (2...5).min(8).join(","), (2...5).max(8).join(",")
puts (4...4).min(3).size, (9..4).max(5).size
puts (1..6).max(3) { |a, b| b <=> a }.join(",")
puts (9223372036854775806..9223372036854775810).max(3).join(",")
puts ("x".."z").max(2).join(",")
#=> 1,2,3
#=> 999999999,999999998,999999997
#=> 2,3,4
#=> 4,3,2
#=> 0
#=> 0
#=> 1,2,3
#=> 9223372036854775810,9223372036854775809,9223372036854775808
#=> z,y

# case extended counted-extrema-keys
e = [3, 8, 4, 5].max_by(2)
puts e.size, e.each { |x| -x }.join(",")
puts e.with_index(10) { |x, i| i }.join(",")
puts [3, 8, 4, 5].min_by.with_index { |x, i| -i }
puts ({red: 6, green: 1, blue: 3}.min_by(2) { |k, v| v }.map { |k, v| k }.join(","))
puts 12.times.max_by(3) { |n| -n }.join(",")
puts (1..9).each_slice(3).max_by(2) { |row| row.sum }.map { |row| row.first }.join(",")
#=> 4
#=> 3,4
#=> 5,4
#=> 5
#=> green,blue
#=> 0,1,2
#=> 7,4

# case extended counted-extrema-count-hook
class Count
  def to_int
    2
  end
end
puts [1, 3, 5, 4].max(Count.new).join(",")
puts (2..8).min(Count.new).join(",")
puts [1, 3, 5, 4].min_by(Count.new).each { |x| -x }.join(",")
#=> 5,4
#=> 2,3
#=> 5,4

# case extended counted-extrema-errors
begin
  [1,2].min(-1)
rescue ArgumentError
  puts "negative"
end
begin
  [1,2].max_by(-2).each { |x| x }
rescue ArgumentError
  puts "deferred"
end
begin
  [1,2].max(2) { nil }
rescue ArgumentError
  puts "comparison"
end
begin
  (1..).max(1)
rescue RangeError
  puts "unbounded"
end
begin
  [1].max_by("k") { |x| x }
rescue TypeError
  puts "count"
end
puts 100.times.min_by(2) { |x| break :done if x == 4; x }
#=> negative
#=> deferred
#=> comparison
#=> unbounded
#=> count
#=> done

# case extended enumerable-order
puts (1..4).sort { |a, b| b <=> a }.join(",")
puts (1..4).sort_by { |x| -x }.join(",")
puts ({a: 3, b: 1, c: 2}.sort_by { |k, v| v }.map { |k, v| k }.join(","))
puts (1..9).step(2).sort_by { |x| -x }.join(",")
puts [9, 2, 5].sort_by.with_index { |x, i| -i }.join(",")
puts 4.times.sort_by.size, (1..8).sort_by { |i| break :finish if i == 3; i }
puts [3, 1].sort_by.each { |x| x }.join(",")
#=> 4,3,2,1
#=> 4,3,2,1
#=> b,c,a
#=> 9,7,5,3,1
#=> 5,2,9
#=> 4
#=> finish
#=> 1,3

# case extended enumerable-order-discovery
puts [[], {}, (1..3), 3.times].all? { |x| [:min, :max, :min_by, :max_by, :sort, :sort_by].all? { |op| x.respond_to?(op) } }
puts [4, 2, 1].sort_by.class
puts (1..2).min_by(5).class
#=> true
#=> Enumerator
#=> Enumerator
