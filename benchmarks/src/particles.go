package main

import "fmt"

type Particle struct {
	x, y, vx, vy float64
}

func (p *Particle) step(dt float64) {
	p.vy -= 9.81 * dt
	p.x += p.vx * dt
	p.y += p.vy * dt
	if p.y < 0.0 {
		p.y = -p.y
		p.vy = -p.vy * 0.9
	}
}

func main() {
	const COUNT = 5000
	ps := make([]Particle, COUNT)
	for i := 0; i < COUNT; i++ {
		fi := float64(i)
		ps[i] = Particle{fi * 0.1, fi*0.2 + 10.0, 1.5, 0.5}
	}
	for t := 0; t < 100; t++ {
		for i := 0; i < COUNT; i++ {
			ps[i].step(0.016)
		}
	}
	var sum float64
	for i := 0; i < COUNT; i++ {
		sum += ps[i].x + ps[i].y
	}
	fmt.Println(int64(sum))
}
