# case baseline string-successor
puts "item-0099".succ
puts "zz".next
puts "ZZ99".succ
puts "9z".next
puts "**".succ
#=> item-0100
#=> aaa
#=> AAA00
#=> 10a
#=> *+

# case extended successor-separated-carry
puts "a.9".succ
puts "8.9".succ
puts "Z.z9!".next
puts "1-zz".next
puts "n99?".succ
#=> a.10
#=> 9.0
#=> AA.a0!
#=> 1-aaa
#=> o00?

# case extended successor-mutates-alias
s = "z9".dup
before = s.succ
other = s
puts s
puts before
puts s.succ!.equal?(other)
puts other.next!
puts before
puts s
empty = "".dup
puts empty.next!.equal?(empty)
#=> z9
#=> aa0
#=> true
#=> aa1
#=> aa0
#=> aa1
#=> true

# case extended successor-symbol-and-frozen
puts :zz.next
puts :item99.succ.class
puts :item99.succ
s = "8".freeze
puts s.succ.frozen?
begin
  s.next!
rescue FrozenError
  puts "frozen"
end
#=> aaa
#=> Symbol
#=> iten00
#=> false
#=> frozen

# case extended successor-utf8
puts "café".succ
puts "ö".next
puts "９９".succ
puts "あ".succ
puts "🍵".next
puts "z🍵".succ
puts "é-9".next
#=> cafê
#=> ø
#=> １００
#=> ぃ
#=> 🍶
#=> aa🍵
#=> ê-0

# case extended successor-respond
puts "v".respond_to?(:succ), "v".respond_to?(:next!)
puts :v.respond_to?(:next), :v.respond_to?(:succ!)
#=> true
#=> true
#=> true
#=> false
