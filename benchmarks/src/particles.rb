class Particle
  attr_accessor :x, :y, :vx, :vy
  def initialize(x, y, vx, vy)
    @x = x; @y = y; @vx = vx; @vy = vy
  end
  def step(dt)
    @vy -= 9.81 * dt
    @x += @vx * dt
    @y += @vy * dt
    if @y < 0.0
      @y = -@y
      @vy = -@vy * 0.9
    end
  end
end

COUNT = 5000
ps = Array.new(COUNT) { |i| Particle.new(i * 0.1, i * 0.2 + 10.0, 1.5, 0.5) }
100.times do
  ps.each { |p| p.step(0.016) }
end
sum = 0.0
ps.each { |p| sum += p.x + p.y }
puts sum.to_i
