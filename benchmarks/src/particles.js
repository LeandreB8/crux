class Particle {
    constructor(x, y, vx, vy) {
        this.x = x; this.y = y; this.vx = vx; this.vy = vy;
    }
    step(dt) {
        this.vy -= 9.81 * dt;
        this.x += this.vx * dt;
        this.y += this.vy * dt;
        if (this.y < 0.0) {
            this.y = -this.y;
            this.vy = -this.vy * 0.9;
        }
    }
}
const COUNT = 5000;
const ps = new Array(COUNT);
for (let i = 0; i < COUNT; i++) {
    ps[i] = new Particle(i * 0.1, i * 0.2 + 10.0, 1.5, 0.5);
}
for (let t = 0; t < 100; t++) {
    for (let i = 0; i < COUNT; i++) ps[i].step(0.016);
}
let sum = 0.0;
for (let i = 0; i < COUNT; i++) sum += ps[i].x + ps[i].y;
console.log(Math.trunc(sum));
