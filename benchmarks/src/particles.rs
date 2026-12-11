struct Particle {
    x: f64,
    y: f64,
    vx: f64,
    vy: f64,
}

impl Particle {
    fn step(&mut self, dt: f64) {
        self.vy -= 9.81 * dt;
        self.x += self.vx * dt;
        self.y += self.vy * dt;
        if self.y < 0.0 {
            self.y = -self.y;
            self.vy = -self.vy * 0.9;
        }
    }
}

fn main() {
    const COUNT: usize = 5000;
    let mut ps = Vec::with_capacity(COUNT);
    for i in 0..COUNT {
        let fi = i as f64;
        ps.push(Particle { x: fi * 0.1, y: fi * 0.2 + 10.0, vx: 1.5, vy: 0.5 });
    }
    for _ in 0..100 {
        for p in &mut ps {
            p.step(0.016);
        }
    }
    let mut sum = 0.0f64;
    for p in &ps {
        sum += p.x + p.y;
    }
    println!("{}", sum as i64);
}
