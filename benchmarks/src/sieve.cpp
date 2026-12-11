#include <cstdint>
#include <iostream>
#include <vector>

int main() {
    const int32_t N = 1000000;
    std::vector<uint8_t> is_prime(N + 1, 1);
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
    std::cout << count << "\n";
    return 0;
}
