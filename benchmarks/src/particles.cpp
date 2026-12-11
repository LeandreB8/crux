#include <cstdint>
#include <iostream>
#include <vector>

struct Particle {
    double x, y, vx, vy;
    void step(double dt) {
        vy -= 9.81 * dt;
        x += vx * dt;
        y += vy * dt;
        if (y < 0.0) {
            y = -y;
            vy = -vy * 0.9;
        }
    }
};

int main() {
    const int32_t COUNT = 5000;
    std::vector<Particle> ps;
    ps.reserve(COUNT);
    for (int32_t i = 0; i < COUNT; i++) {
        double fi = static_cast<double>(i);
        ps.push_back({ fi * 0.1, fi * 0.2 + 10.0, 1.5, 0.5 });
    }
    for (int32_t t = 0; t < 100; t++) {
        for (int32_t i = 0; i < COUNT; i++) {
            ps[i].step(0.016);
        }
    }
    double sum = 0.0;
    for (const auto &p : ps) sum += p.x + p.y;
    std::cout << static_cast<int64_t>(sum) << "\n";
    return 0;
}
