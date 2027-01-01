# case extended alternating-objects
class Stepper
  attr_accessor :n
  def initialize(n) = @n = n
  def step(x) = @n += x
end
class Backward < Stepper
  def step(x)
    @n -= x
    @n += 3
  end
end
a = Stepper.new(0)
b = Backward.new(7)
s = 0
i = 0
while i < 137
  s += a.step(i)
  tmp = a
  a = b
  b = tmp
  a.n += 2
  i += 1
end
p [s, a.n, b.n, tmp.n]
#=> [19244, -4275, 4828, 4828]
