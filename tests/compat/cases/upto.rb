# case baseline string-upto-block
s = "az"
seen = []
keep = s.upto("bc", true) { |word| seen << (word << "!") }
p seen, keep.equal?(s), s
p s.respond_to?(:upto), :az.respond_to?(:upto)
p "9".upto("<").to_a, "".upto("").to_a, "z".upto("ab").to_a
#=> ["az!", "ba!", "bb!"]
#=> true
#=> "az"
#=> true
#=> false
#=> ["9", ":", ";", "<"]
#=> []
#=> []

# case extended string-upto-decimal
p "0098".upto("101").to_a
p "9".upto("0011", 0).to_a
p "99999999999999999999".upto("100000000000000000001").to_a
p "0".upto("99999999999999999999").take(3)
#=> ["0098", "0099", "0100", "0101"]
#=> ["9", "10"]
#=> ["99999999999999999999", "100000000000000000000", "100000000000000000001"]
#=> ["0", "1", "2"]

# case extended string-upto-utf8
p "ö".upto("ú").to_a
p "あ".upto("お",true).take(3)
#=> ["ö", "ø", "ù", "ú"]
#=> ["あ", "ぃ", "い"]

# case extended string-upto-cursor
e = "x8".upto("y1")
p e.size
p e.peek.equal?(e.next), e.next, e.take(2), e.next
p e.rewind.next, e.each_cons(2).take(2), e.each_slice(3).to_a
p e.with_index(3).take(2)
p e.each { |s| s }
#=> nil
#=> true
#=> "x9"
#=> ["x8", "x9"]
#=> "y0"
#=> "x8"
#=> [["x8", "x9"], ["x9", "y0"]]
#=> [["x8", "x9", "y0"], ["y1"]]
#=> [["x8", 3], ["x9", 4]]
#=> "x8"

# case extended string-upto-coercion
class Limit
  def to_str = "ac"
end
p "aa".upto(Limit.new).to_a
e = "a".upto(1)
p e.size
begin
  e.next
rescue TypeError
  puts "wrong endpoint"
end
#=> ["aa", "ab", "ac"]
#=> nil
#=> wrong endpoint

# case extended string-and-symbol-ranges
p ("az"..."bc").to_a
p (:az..:bb).to_a
p ("9".."12").map { |s| s.to_i }
p ("z"..).take(3)
p ("az".."bf").last(3), ("a".."db").first(5)
p ("001".."9").include?("3"), ("001".."9").include?("003")
p "aa".upto("ad").reverse_each.to_a
p (:aa...:ad).first(2), (:aa..:ae).last(3)
#=> ["az", "ba", "bb"]
#=> [:az, :ba, :bb]
#=> [9, 10, 11, 12]
#=> ["z", "aa", "ab"]
#=> ["bd", "be", "bf"]
#=> ["a", "b", "c", "d", "e"]
#=> false
#=> true
#=> ["ad", "ac", "ab", "aa"]
#=> [:aa, :ab]
#=> [:ac, :ad, :ae]

# case extended symbol-range-operator
p ("_".to_sym.."a".to_sym).to_a
#=> [:_, :`, :a]
