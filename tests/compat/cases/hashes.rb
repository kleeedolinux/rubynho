# case baseline hash-string-lookup
stock = {"pear" => 8, "lime" => 3}
puts stock["lime"]
#=> 3

# case baseline hash-length
prices = {12 => 99, 7 => 54}
puts prices.length
#=> 2

# case extended symbol-string-distinction
labels = {name: "symbol", "name" => "string"}
puts labels[:name]
puts labels["name"]
#=> symbol
#=> string

# case extended hash-replacement-order
scores = {gold: 5, bronze: 2}
scores[:gold] = 8
scores[:silver] = 4
puts scores.keys.join(",")
puts scores.values.join(",")
#=> gold,bronze,silver
#=> 8,2,4

# case extended hash-missing-or-nil
items = {saved: nil}
puts items.key?(:saved)
puts items.key?(:unknown)
puts items.fetch(:unknown, 42)
#=> true
#=> false
#=> 42

# case extended hash-delete-reinsert
bins = {"x" => 9, "y" => 4}
puts bins.delete("x")
bins["x"] = 5
puts bins.keys.join
#=> 9
#=> yx

# case extended hash-string-key-copy
key = "red".dup
colors = {key => 7}
key << "dish"
puts colors["red"]
puts colors.key?(key)
#=> 7
#=> false
