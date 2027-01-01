class Counter
  def initialize
    @value = 0
  end

  def add(step)
    @value += step
  end

  def value
    @value
  end
end

counter = Counter.new
i = 0
while i < 250000
  counter.add(3)
  i += 1
end
puts counter.value
