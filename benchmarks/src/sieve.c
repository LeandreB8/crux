#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(void) {
    const int32_t N = 1000000;
    uint8_t *is_prime = (uint8_t *)malloc((size_t)(N + 1));
    memset(is_prime, 1, (size_t)(N + 1));
    is_prime[0] = 0;
    is_prime[1] = 0;
    for (int32_t p = 2; p * p <= N; p++) {
        if (is_prime[p]) {
            for (int32_t m = p * p; m <= N; m += p) {
                is_prime[m] = 0;
            }
        }
    }
    int64_t count = 0;
    for (int32_t i = 2; i <= N; i++) {
        if (is_prime[i]) count++;
    }
    printf("%lld\n", (long long)count);
    free(is_prime);
    return 0;
}
