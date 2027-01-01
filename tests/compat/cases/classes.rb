# case baseline instance-method
class Fare
  def price(distance)
    4 + distance * 2
  end
end
puts Fare.new.price(6)
#=> 16

# case baseline instance-state
class Meter
  def initialize(start)
    @reading = start
  end
  def advance(delta)
    @reading = @reading + delta
  end
end
a = Meter.new(10)
b = Meter.new(4)
puts a.advance(2)
puts b.advance(5)
puts a.advance(1)
#=> 12
#=> 9
#=> 13

# case extended inherited-dispatch
class Label
  def render
    "[" + text + "]"
  end
  def text
    "plain"
  end
end
class Alert < Label
  def text
    "urgent"
  end
end
puts Alert.new.render
#=> [urgent]

# case extended super-forwarding
class Scale
  def apply(n)
    n * 3
  end
end
class ShiftedScale < Scale
  def apply(n)
    super + 2
  end
end
puts ShiftedScale.new.apply(5)
#=> 17

# case extended included-method
module Doubled
  def twice
    value * 2
  end
end
class Die
  include Doubled
  def value
    6
  end
end
puts Die.new.twice
#=> 12

# case extended generated-accessors
class Ticket
  attr_accessor :seat
end
ticket = Ticket.new
puts ticket.seat.nil?
ticket.seat = "A7"
puts ticket.seat
#=> true
#=> A7

# case extended class-reopening
class TrafficLight
  def color
    "red"
  end
end
signal = TrafficLight.new
puts signal.color
class TrafficLight
  def color
    "green"
  end
end
puts signal.color
#=> red
#=> green
