# case extended byteindex-multibyte
s = "é🐈:é:"
puts s.index(":"), s.byteindex(":"), s.byterindex(":")
puts s.byteindex("é", 2), s.byterindex("é", -3)
puts s.byteindex("", -1), s.byterindex("", 99), s.byterindex(":", 0).nil?
puts s.byteindex("é", -11).nil?, s.byteindex("", 11).nil?
#=> 2
#=> 6
#=> 9
#=> 7
#=> 7
#=> 9
#=> 10
#=> true
#=> true
#=> true

# case extended byteindex-offsets
s = "🎮.file"
begin
  s.byteindex("not found", 3)
rescue IndexError
  puts "inside"
end
begin
  s.byterindex(".", -8)
rescue IndexError
  puts "inside"
end
puts s.byteindex(".", 4.9), s.byterindex(".", 4)
puts s.byteindex(s.byteslice(0, 2)).nil?
puts "a\0b\0c".byterindex("\0")
#=> inside
#=> inside
#=> 4
#=> 4
#=> true
#=> 3

# case extended bytesplice-positions
s = "hélp"
puts s.bytesplice(1, 2, "á").equal?(s)
puts s.bytesplice(1...3, "i")
puts s.bytesplice(1, 1, "--🌑++", 2, 4)
puts s.bytesplice(1..-2, "🚀OK", -2..)
puts s.bytesplice(4.., "!")
puts s.bytesplice(1, 100, "ello")
#=> true
#=> hilp
#=> h🌑lp
#=> hOKp
#=> hOKp!
#=> hello

# case extended bytesplice-alias
s = "abc"
puts s.bytesplice(1..1, s)
puts s.bytesplice(2, 1, s, 1, 3)
puts s.bytesplice(..-2, s, 0...1)
puts s.bytesplice(2, 0, "!")
puts s.bytesplice(1..0, "_")
s = "abcdefg"
puts s.bytesplice(0, 0, s, 3, 4)
s = "abcdefg"
puts s.bytesplice(1, 3, s, 3, 1)
#=> aabcc
#=> aaabccc
#=> ac
#=> ac!
#=> a_c!
#=> dabcabcdefg
#=> afefg

# case extended bytesplice-errors
s = "é"
begin
  s.bytesplice(0, 1, "x")
rescue IndexError
  puts "split target"
end
begin
  s.bytesplice(0, 2, "二", 1, 2)
rescue IndexError
  puts "split source"
end
begin
  s.bytesplice(-4..0, "x")
rescue RangeError
  puts "range"
end
begin
  s.freeze.bytesplice(0, 2, "x")
rescue FrozenError
  puts "frozen"
end
puts s
#=> split target
#=> split source
#=> range
#=> frozen
#=> é

# case extended append-as-bytes
s = ""
puts s.append_as_bytes(195, 169).equal?(s), s, s.length
s.append_as_bytes(-1, 256, "!", 2**80 + 3, -(2**80) - 2)
puts s.bytes.join(","), s.valid_encoding?
p = "abc"
puts p.append_as_bytes("!", p, "#", p)
begin
  p.append_as_bytes(88, "ok", nil)
rescue TypeError
  puts p
end
#=> true
#=> é
#=> 1
#=> 195,169,255,0,33,3,254
#=> false
#=> abc!abc#abc
#=> abc!abc#abc

# case extended byte-sum-and-setbyte
s = "aé"
puts s.sum, s.sum(8), s.sum(1), s.sum(0), s.sum(-1)
n = 2**96 + 100
puts s.setbyte(0, n) == n, s
puts s.setbyte(0.5, 97.75), s
puts ("z" * 1024).sum, ("z" * 1024).sum(64)
#=> 461
#=> 205
#=> 1
#=> 461
#=> 461
#=> true
#=> dé
#=> 97.75
#=> aé
#=> 59392
#=> 124928

# case extended string-byte-coercion
class Delimiter
  def to_str
    "!"
  end
  def to_int
    1
  end
end
d = Delimiter.new
s = "!foo!"
puts s.byteindex(d, d), s.byterindex(d, 2)
puts s.start_with?(d), s.end_with?(d)
puts s.delete_prefix(d), s.delete_suffix(d)
puts s.bytesplice(1, d, d)
puts :"!foo!".start_with?("?", d), :"!foo!".end_with?(d)
#=> 4
#=> 0
#=> true
#=> true
#=> foo!
#=> !foo
#=> !!oo!
#=> true
#=> true

# case extended symbol-multibyte-edges
s = "é"
head = s.byteslice(0)
tail = s.byteslice(1)
puts s.start_with?(head), s.end_with?(tail), s.include?(tail)
puts s.delete_prefix!(head).nil?, s.delete_suffix!(tail).nil?, s
puts :"é".start_with?(head), :"é".end_with?(tail)
puts :"é".respond_to?(:start_with?), :"é".respond_to?(:end_with?)
puts :"é".respond_to?(:bytesplice), s.respond_to?(:bytesplice)
#=> false
#=> false
#=> false
#=> true
#=> true
#=> é
#=> false
#=> false
#=> true
#=> true
#=> false
#=> true
