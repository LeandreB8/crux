#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct {
    double x, y, vx, vy;
} Particle;

static inline void particle_step(Particle *p, double dt) {
    p->vy -= 9.81 * dt;
    p->x += p->vx * dt;
    p->y += p->vy * dt;
    if (p->y < 0.0) {
        p->y = -p->y;
        p->vy = -p->vy * 0.9;
    }
}

int main(void) {
    const int32_t COUNT = 5000;
    Particle *ps = (Particle *)malloc((size_t)COUNT * sizeof(Particle));
    for (int32_t i = 0; i < COUNT; i++) {
        double fi = (double)i;
        ps[i] = (Particle){ fi * 0.1, fi * 0.2 + 10.0, 1.5, 0.5 };
    }
    for (int32_t t = 0; t < 100; t++) {
        for (int32_t i = 0; i < COUNT; i++) {
            particle_step(&ps[i], 0.016);
        }
    }
    double sum = 0.0;
    for (int32_t i = 0; i < COUNT; i++) {
        sum += ps[i].x + ps[i].y;
    }
    printf("%lld\n", (long long)(int64_t)sum);
    free(ps);
    return 0;
}
