class Particle:
    __slots__ = ("x", "y", "vx", "vy")

    def __init__(self, x: float, y: float, vx: float, vy: float):
        self.x = x
        self.y = y
        self.vx = vx
        self.vy = vy

    def step(self, dt: float):
        self.vy -= 9.81 * dt
        self.x += self.vx * dt
        self.y += self.vy * dt
        if self.y < 0.0:
            self.y = -self.y
            self.vy = -self.vy * 0.9

COUNT = 5000
ps = [Particle(i * 0.1, i * 0.2 + 10.0, 1.5, 0.5) for i in range(COUNT)]
for _ in range(100):
    for p in ps:
        p.step(0.016)
total = 0.0
for p in ps:
    total += p.x + p.y
print(int(total))
