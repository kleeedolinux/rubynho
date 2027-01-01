# case extended rescue-message
begin
  raise "missing"
rescue => error
  puts error.message
end
#=> missing

# case extended rescue-order
begin
  raise ArgumentError, "out of range"
rescue TypeError
  puts "type"
rescue ArgumentError
  puts "argument"
rescue StandardError
  puts "other"
end
#=> argument

# case extended divide-by-zero
begin
  puts 9 / 0
rescue ZeroDivisionError
  puts "zero"
ensure
  puts "finished"
end
#=> zero
#=> finished

# case extended rescue-else
begin
  puts "try"
rescue
  puts "failed"
else
  puts "success"
ensure
  puts "done"
end
#=> try
#=> success
#=> done

# case extended rescue-modifier
value = Integer("invalid") rescue 17
puts value
#=> 17

# case extended ensure-on-return
def read_value
  begin
    return 42
  ensure
    puts "closed"
  end
end
puts read_value
#=> closed
#=> 42

# case extended reraise
begin
  begin
    raise "broken"
  rescue
    puts "inner"
    raise
  end
rescue RuntimeError => error
  puts error.message
end
#=> inner
#=> broken
