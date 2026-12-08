// Benchmark C11 : Fibonacci récursif (n = 36)
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>

// Calcule le n-ième nombre de Fibonacci de manière récursive.
static int64_t fib(int64_t n) {
    if (n <= 1) {
        return n;
    }
    return fib(n - 1) + fib(n - 2);
}

// Point d'entrée du benchmark C.
int main(void) {
    const int64_t n = 36;
    int64_t res = fib(n);
    printf("fib(%" PRId64 ") = %" PRId64 "\n", n, res);
    return 0;
}
