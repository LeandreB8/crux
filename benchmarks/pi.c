// Benchmark C11 : approximation de Pi par série de Leibniz (20 millions d'itérations f64)
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>

// Calcule Pi via la série de Leibniz sur `iters` termes.
static double compute_pi(int64_t iters) {
    double sum = 0.0;
    double sign = 1.0;
    for (int64_t i = 0; i < iters; i++) {
        sum += sign / (2.0 * (double)i + 1.0);
        sign = -sign;
    }
    return 4.0 * sum;
}

// Point d'entrée du benchmark Pi en C.
int main(void) {
    const int64_t iters = 20000000;
    double pi = compute_pi(iters);
    int64_t scaled = (int64_t)(pi * 1000000.0);
    printf("pi*1e6 = %" PRId64 "\n", scaled);
    return 0;
}
