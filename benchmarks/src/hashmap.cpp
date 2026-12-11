#include <cstdint>
#include <iostream>
#include <unordered_map>

int main() {
    const int64_t N = 150000;
    std::unordered_map<int64_t, int64_t> map;
    int64_t k = 1;
    for (int64_t i = 0; i < N; i++) {
        k = (k * 1103515245 + 12345) % 2147483647;
        map[k % 100000] = i;
    }
    int64_t sum = 0;
    k = 1;
    for (int64_t i = 0; i < N; i++) {
        k = (k * 1103515245 + 12345) % 2147483647;
        auto it = map.find(k % 100000);
        if (it != map.end()) sum += it->second;
    }
    std::cout << sum << "\n";
    return 0;
}
