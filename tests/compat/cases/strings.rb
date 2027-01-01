# case baseline string-concatenation
stem = "stone"
puts stem + "work"
puts stem
#=> stonework
#=> stone

# case baseline quoted-newlines
puts "one\ntwo"
puts 'one\ntwo'
#=> one
#=> two
#=> one\ntwo

# case baseline string-length
puts "".length
puts "a b!".length
#=> 0
#=> 4

# case extended expression-interpolation
n = 5
puts "#{n} squared is #{n * n}"
puts '#{n}'
#=> 5 squared is 25
#=> #{n}

# case extended unicode-character-index
word = "café🍵"
puts word.length
puts word.bytesize
puts word[-2]
puts word[3, 2]
#=> 5
#=> 9
#=> é
#=> é🍵

# case extended embedded-null
data = "ab\0cd"
puts data.bytesize
puts data[3, 2]
#=> 5
#=> cd

# case extended repeated-trimmed-string
puts ("  Tap ".strip.downcase + "!") * 3
#=> tap!tap!tap!

# case extended string-split-limit
puts "a::b:".split(":", -1).join("|")
puts "a::b:".split(":").join("|")
#=> a||b|
#=> a||b
