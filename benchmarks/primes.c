// Benchmark C11 : comptage des nombres premiers jusqu'à 200 000 (boucles & modulo)
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

// Teste si n est premier par divisions jusqu'à sqrt(n).
static bool is_prime(int64_t n) {
    if (n < 2) {
        return false;
    }
    int64_t d = 2;
    while (d * d <= n) {
        if (n % d == 0) {
            return false;
        }
        d += 1;
    }
    return true;
}

// Point d'entrée du benchmark primes en C.
int main(void) {
    const int64_t limit = 200000;
    int64_t count = 0;
    for (int64_t i = 2; i < limit; i++) {
        if (is_prime(i)) {
            count += 1;
        }
    }
    printf("primes(< %" PRId64 ") = %" PRId64 "\n", limit, count);
    return 0;
}
