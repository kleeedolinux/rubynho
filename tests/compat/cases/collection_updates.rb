# case extended array-fetch-values-ruby4
a = [4, nil, 12]
puts a.fetch_values(-1, 0, 0, 1).join(",")
puts a.fetch_values(8, -7) { |missing| missing * 2 }.join(",")
puts a.fetch_values.length
begin
  a.fetch_values(1, 3)
rescue IndexError
  puts "absent"
end
#=> 12,4,4,
#=> 16,-14
#=> 0
#=> absent

# case extended fetch-values-live-mutation
a = ["x", "y"]
puts a.fetch_values(0, 7, -1) { |i| a.clear; i }.join(",")
h = Hash.new { |hash,k| hash[k] = 99 }
h[:x] = nil
puts h.fetch_values(:x, :y, :z) { |k| h[:z] = 4; k }.join(",")
puts h.keys.join(",")
begin
  h.fetch_values(:absent)
rescue KeyError
  puts "no default"
end
#=> x,7,-1
#=> ,y,4
#=> x,z
#=> no default

# case extended array-rotate-and-insert
a = [1, 2, 3, 4]
b = a.rotate(-6)
puts b.join, a.join
puts a.rotate!(5).equal?(a), a.join
a.insert(-2, 8, 9).insert(-1, 7)
puts a.join
puts [1].insert(3, [5, 6]).join(",")
puts [].rotate(17).length
#=> 3412
#=> 1234
#=> true
#=> 2341
#=> 2348917
#=> 1,,,5,6
#=> 0

# case extended array-fill-bounds
a = [1, 2, 3, 4]
puts a.fill(8, -8, 2).join
puts a.fill(7, 1...-1).join
puts a.fill(4, 6, 0).join(",")
puts a.fill(4..6) { |i| i * 2 }.join(",")
puts a.fill(1, nil, 2).join(",")
puts a.fill(0, -3..).join(",")
#=> 8834
#=> 8774
#=> 8,7,7,4,,
#=> 8,7,7,4,8,10,12
#=> 1,1,7,4,8,10,12
#=> 1,1,7,4,0,0,0

# case extended array-fill-callback
a = [1, 2]
x = a.fill(1, 4) { |i| break :done if i == 3; i * 3 }
puts x, a.join(",")
a.fill { |i| a.clear if i == 1; 4 }
puts a.length
#=> done
#=> 1,3,6,,
#=> 0

# case extended array-hash-association
row = [:box, 4, 5]
a = [1, [], [:other], row, [:box, 8]]
puts a.assoc(:box).equal?(row)
puts a.rassoc(4).join(","), a.rassoc(nil).nil?
h = {1 => "one", 2 => "two", 3 => "two"}
puts h.assoc(1.0).join(","), h.rassoc("two").join(",")
h.assoc(1)[1] = 4
puts h[1]
#=> true
#=> box,4,5
#=> true
#=> 1,one
#=> 2,two
#=> one

# case extended array-association-protocol
class Row
  def to_ary
    [:scene, 42]
  end
end
class Candidate
  def ==(other)
    other == :hit
  end
  def self.==(other)
    other == :class_hit
  end
end
puts [Row.new].assoc(:scene)[1]
puts [Row.new].rassoc(42)[0]
puts [[Candidate.new, 42]].assoc(:hit)[1]
puts [[Candidate, 43]].assoc(:class_hit)[1]
puts ({a: :hit}.rassoc(Candidate.new)[0])
#=> 42
#=> scene
#=> 42
#=> 43
#=> a

# case extended hash-compact-replace
h = Hash.new(15)
h[:x] = false
h[:y] = nil
h[:z] = 3
puts h.compact.default, h.compact!.equal?(h), h.compact!.nil?
puts h.keys.join(","), h[:x], h[:missing]
other = Hash.new { |m, k| m[k] = k * 2 }
other[4] = 10
puts h.replace(other).equal?(h), h[3], other.size
h[4] = 5
puts other[4], h.values.join(",")
#=> 15
#=> true
#=> true
#=> x,z
#=> false
#=> 15
#=> true
#=> 6
#=> 1
#=> 10
#=> 5,6

# case extended hash-subset
class Table
  def to_hash
    {1 => 2, 3 => false}
  end
end
a = {1 => 2}
b = {1 => 2.0}
c = {1 => 2, 3 => false}
puts a < b, a <= b, c > b, c >= a
puts ({1.0 => 2} <= c)
puts ({} < a), ({} >= {})
puts a < Table.new, b.replace(Table.new) == c
#=> false
#=> true
#=> true
#=> true
#=> false
#=> true
#=> true
#=> true
#=> true

# case extended hash-flatten-depth
h = {a: [1, [2, 3]], b: 4}
puts h.flatten(0).length, h.flatten.length
puts h.flatten(2).length, h.flatten(-1).join(",")
puts ({a: 1}.flatten(2).join(","))
#=> 2
#=> 4
#=> 5
#=> a,1,2,3,b,4
#=> a,1

# case extended collection-method-discovery
array_methods = [:fetch_values, :assoc, :rassoc, :insert, :fill, :rotate, :rotate!]
hash_methods = [:fetch_values, :assoc, :rassoc, :compact!, :replace, :flatten, :<, :<=, :>, :>=]
puts array_methods.all? { |name| [].respond_to?(name) }
puts hash_methods.all? { |name| {}.respond_to?(name) }
puts({}.respond_to?(:rotate!))
#=> true
#=> true
#=> false
