class Sprite
  def initialize
    @width = 16
    @height = 32
    @layer = 1
    @frame = 0
    @dx = 3
    @dy = 2
    @x = 0
    @y = 0
  end

  def move
    @x += @dx
    @y += @dy
  end

  def position_sum
    @x + @y
  end
end

sprite = Sprite.new
i = 0
while i < 250000
  sprite.move
  i += 1
end
puts sprite.position_sum
